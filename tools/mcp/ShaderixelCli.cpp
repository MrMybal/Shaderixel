#include "ai/McpPaths.h"
#include "ai/Character.h"
#include "ShaderixelMcpVersion.h"

#include <cymcp/http.hpp>
#include "ai/Trace.h"
#ifdef _WIN32
#include <wincrypt.h>
#else
#include <openssl/evp.h>
#include <signal.h>
#include <unistd.h>
#include <sys/syscall.h>
#include <fcntl.h>
#include <linux/fs.h>
#endif

#include <charconv>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>

namespace {
namespace fs = std::filesystem;
using cymcp::Error;
using cymcp::Json;

#ifdef _WIN32
std::string Utf8(const wchar_t* value) {
    if (!*value) return {};
    const int size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value, -1, nullptr, 0, nullptr, nullptr);
    if (!size) throw Error("InvalidArguments", "Arguments must be valid Unicode");
    std::string out(size, '\0');
    WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value, -1, out.data(), size, nullptr, nullptr);
    out.pop_back();
    return out;
}
#endif
std::string Utf8(const char* value) {return value;}

std::string ReadLimited(std::istream& stream, std::size_t maximum) {
    std::string data(maximum + 1, '\0');
    stream.read(data.data(), static_cast<std::streamsize>(data.size()));
    data.resize(static_cast<std::size_t>(stream.gcount()));
    if (stream.bad() || data.size() > maximum) throw Error("InvalidInput", "Unable to read the input or it exceeds the size limit");
    if (data.starts_with("\xef\xbb\xbf")) data.erase(0, 3);
    return data;
}

Json ReadJson(std::istream& input, std::size_t size) {
    return cymcp::parse_json(ReadLimited(input, size), size);
}

struct Connection {
    unsigned long pid;
    std::string url, token;
};

bool Running(unsigned long pid) {
#ifdef _WIN32
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
    if (!process) return false;
    std::wstring path(32768, L'\0');
    DWORD length = static_cast<DWORD>(path.size());
    const bool running = WaitForSingleObject(process, 0) == WAIT_TIMEOUT &&
                         QueryFullProcessImageNameW(process, 0, path.data(), &length);
    CloseHandle(process);
    if (!running) return false;
    path.resize(length);
    const auto name = fs::path(path).filename().wstring();
    return _wcsicmp(name.c_str(), L"Shaderixel.exe") == 0 ||
           _wcsicmp(name.c_str(), L"ShaderixelVk.exe") == 0;
#else
    if(!pid || kill(static_cast<pid_t>(pid),0)!=0)return false;
    std::error_code ec;auto exe=fs::read_symlink("/proc/"+std::to_string(pid)+"/exe",ec);
    return !ec && exe.filename()=="Shaderixel";
#endif
}

Connection ReadConnection(const fs::path& path) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) throw Error("InstanceUnavailable", "Could not open the Shaderixel instance descriptor");
    const auto data = ReadJson(stream, 16384);
    Connection connection{data.at("pid").get<unsigned long>(), data.at("url").get<std::string>(),
                          data.value("token", std::string())};
    const auto url = cymcp::parse_url(connection.url);
    if (data.at("host") != "Shaderixel" || !connection.url.starts_with("http://127.0.0.1:") ||
        !url.loopback || url.target != "/" || (data.contains("token") && connection.token.size() < 32) ||
        !Running(connection.pid))
        throw Error("InstanceUnavailable", "The Shaderixel instance descriptor is invalid or stale");
    return connection;
}

std::vector<Connection> Instances() {
    std::vector<Connection> connections;
    std::error_code ec;
    const auto path = sx::mcplocal::StateDirectory();
    if (!fs::exists(path, ec)) return connections;
    for (const auto& file : fs::directory_iterator(path)) {
        const auto name = file.path().filename().wstring();
        if (!name.starts_with(L"instance-") || !name.ends_with(L".json") || !file.is_regular_file()) continue;
        try { connections.push_back(ReadConnection(file.path())); }
        catch (const std::exception&) { /* A crashed instance can leave a stale descriptor. */ }
    }
    return connections;
}

Connection ResolveInstance(std::optional<unsigned long> pid, const fs::path& descriptor) {
    if (!descriptor.empty()) return ReadConnection(descriptor);
    if (pid) return ReadConnection(sx::mcplocal::ConnectionPath(*pid));
    const auto candidates = Instances();
    if (candidates.empty()) throw Error("InstanceUnavailable", "Start the MCP server from Shaderixel's AI Assistant panel");
    if (candidates.size() != 1) throw Error("InstanceRequired", "Several Shaderixel instances are open. Run instances and select --instance PID");
    return candidates.front();
}

Json Call(const Connection& connection, const Json& message) {
    cymcp::HttpRequest request;
    request.url = connection.url + "/v1";
    request.method = "POST";
    request.headers["Content-Type"] = "application/json";
    if (!connection.token.empty()) request.headers["Authorization"] = "Bearer " + connection.token;
    request.body = message.dump();
    const auto name = message.value("name", std::string());
    if (name.starts_with("shaderixel.character.") || name.starts_with("character."))
        request.timeout = std::chrono::minutes(50);
    else if (!name.empty())
        request.timeout = std::chrono::minutes(16);  // (the editor itself gives a long operation 15 minutes)
    const auto response = cymcp::HttpClient().perform(request);
    if (response.status == 401) throw Error("AuthenticationRequired", "The Shaderixel instance token is no longer valid");
    const auto value = cymcp::parse_json(response.body, request.max_response_bytes);
    if (response.status != 200 && value.is_object() && value.contains("error")) {
        const auto& error = value.at("error");
        throw Error(error.value("code", "OperationFailed"), error.value("message", "Shaderixel rejected the operation"));
    }
    if (response.status != 200) throw Error("NetworkError", "Unexpected response from Shaderixel");
    return value;
}

std::string Decode(const std::string& text) {
    if (text.empty()) return {};
#ifdef _WIN32
    DWORD count = 0;
    if (!CryptStringToBinaryA(text.data(), static_cast<DWORD>(text.size()), CRYPT_STRING_BASE64 | CRYPT_STRING_STRICT,
                              nullptr, &count, nullptr, nullptr))
        throw Error("InvalidResource", "Invalid base64 resource");
    std::string bytes(count, '\0');
    if (!CryptStringToBinaryA(text.data(), static_cast<DWORD>(text.size()), CRYPT_STRING_BASE64 | CRYPT_STRING_STRICT,
                              reinterpret_cast<BYTE*>(bytes.data()), &count, nullptr, nullptr))
        throw Error("InvalidResource", "Invalid base64 resource");
    return bytes;
#else
    if(text.size()%4 || text.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/=")!=text.npos)throw Error("InvalidResource","Invalid base64 resource");
    auto padding=text.ends_with("==")?2:text.ends_with("=")?1:0;
    if(text.find('=')<text.size()-padding)throw Error("InvalidResource","Invalid base64 resource");
    std::string bytes(text.size()/4*3,'\0');
    int n=EVP_DecodeBlock(reinterpret_cast<unsigned char*>(bytes.data()),reinterpret_cast<const unsigned char*>(text.data()),text.size());
    if(n<0)throw Error("InvalidResource","Invalid base64 resource");
    bytes.resize(n-padding);return bytes;
#endif
}

Json Download(const Connection& connection, std::string uri, const fs::path& destination, bool overwrite) {
    if (destination.empty()) throw Error("InvalidArguments", "Choose an output file");
    if (fs::exists(destination) && (!overwrite || !fs::is_regular_file(destination)))
        throw Error("FileExists", overwrite ? "The output is not a regular file" : "Choose a new output file, or add --overwrite to replace it");
    fs::path temp = destination;
    temp += ".part-" + cymcp::random_token(16);
    std::size_t offset = 0;
    try {
        auto output = cymcp::open_private_output_file(temp);
        for (;;) {
            const auto reply = Call(connection, {{"method", "read"}, {"uri", uri}});
            const auto& part = reply.at("contents").at(0);
            if (!reply.contains("_meta")) {
                const auto manifest = cymcp::parse_json(part.at("text").get<std::string>());
                if (offset != 0 || manifest.at("type") != "cymcp.resource.v1")
                    throw Error("InvalidResource", "Unexpected resource manifest");
                const auto next = manifest.at("firstUri").get<std::string>();
                if (!next.starts_with("cymcp:") || next == uri) throw Error("InvalidResource", "Invalid resource chunk");
                uri = next;
                continue;
            }
            const auto& page = reply.at("_meta").at("com.cymcp/chunk");
            const auto bytes = part.contains("blob") ? Decode(part.at("blob").get<std::string>()) :
                                                       part.at("text").get<std::string>();
            if (page.at("offset") != offset || page.at("bytes") != bytes.size())
                throw Error("InvalidResource", "Resource chunks are out of order");
            if (std::fwrite(bytes.data(), 1, bytes.size(), output.get()) != bytes.size())
                throw Error("FileError", "Could not write the resource");
            offset += bytes.size();
            if (page.at("eof") == true) {
                if (page.at("totalBytes") != offset) throw Error("InvalidResource", "Resource is incomplete");
                break;
            }
            if (bytes.empty()) throw Error("InvalidResource", "Resource chunk is empty");
            uri = page.at("nextUri").get<std::string>();
        }
        const bool closed = std::fclose(output.release()) == 0;
#ifdef _WIN32
        const bool moved = closed && MoveFileExW(temp.c_str(), destination.c_str(), overwrite ? MOVEFILE_REPLACE_EXISTING : 0);
#else
        const bool moved = closed && syscall(SYS_renameat2, AT_FDCWD, temp.c_str(), AT_FDCWD, destination.c_str(), overwrite ? 0 : RENAME_NOREPLACE) == 0;
#endif
        if (!moved)
            throw Error("FileError", "Could not finalize the output file");
    } catch (...) {
        std::error_code ignored;
        fs::remove(temp, ignored);
        throw;
    }
    return {{"path", cymcp::path_utf8(destination)}, {"bytes", offset}};
}

void Help() {
    std::cout << "ShaderixelCli [--instance PID | --connection PATH | --headless] COMMAND\n"
                 "  help | version | instances\n"
                 "  list | describe NAME\n"
                 "  invoke NAME [JSON | @FILE | -]\n"
                 "  --headless COMMAND works without an open editor: a private hidden Shaderixel is started and stopped (Windows)\n"
                 "  --headless list gives what needs no graphics card, --headless list all every operation\n"
                 "  --headless run @FILE runs {\"steps\": [{\"id\", \"op\", \"args\"}]} in one session,\n"
                 "      \"$id.field.0\" in args takes a value of an earlier result\n"
                 "  resources | read URI | grep TEXT [CURSOR]\n"
                 "  download URI PATH [--overwrite]\n"
                 "Start the local MCP server from the AI Assistant panel or with Shaderixel.exe --mcp.\n";
}

Json Arguments(const char* value) {
    const std::string arg(value);
    if (arg == "-") return ReadJson(std::cin, 1024 * 1024);
    if (arg.starts_with("@")) {
        std::ifstream stream(sx::Utf8Path(arg.substr(1)), std::ios::binary);
        if (!stream) throw Error("FileError", "Could not open the JSON arguments file");
        return ReadJson(stream, 1024 * 1024);
    }
    return cymcp::parse_json(Utf8(value));
}

Json Headless(const Json& request) {
    auto name=request.value("name",std::string{});
    if (name.starts_with("character.")) name="shaderixel."+name;
    Json list=Json::array();
    for (const auto& op:sx::character::Operations()) {
        if (!name.empty() && name!=op.name) continue;
        auto schema=Json::parse(op.schema.Dump(0));
        Json info={{"name",op.name},{"description",op.description},{"inputSchema",schema},{"readOnly",false}};
        if (request.at("method")=="describe") {
            if (!name.empty()) return info;
            list.push_back(info);
        } else if (request.at("method")=="invoke" && name==op.name) {
            const auto& input=request.at("arguments");
            cymcp::validate(input,schema);
            sx::Json args;
            if (!sx::Json::Parse(input.dump(),args)) throw Error("InvalidArguments","Bad character parameters");
            return Json::parse(sx::character::Run(name,args).Dump(0));
        }
    }
    if (!list.empty()) return list;
    throw Error("InvalidArguments","Use --headless list for supported character operations");
}

#ifdef _WIN32
// A hidden Shaderixel of our own: temporary profile, its own state directory, stopped with this process.
class Worker {
public:
    Worker() {
        std::wstring path(32768, L'\0');
        path.resize(GetModuleFileNameW(nullptr, path.data(), DWORD(path.size())));
        const auto app = fs::path(path).parent_path() / L"Shaderixel.exe";
        if (!fs::is_regular_file(app)) throw Error("InstanceUnavailable", "Shaderixel.exe is expected beside ShaderixelCli.exe");
        profile = fs::temp_directory_path() / ("shaderixel-" + cymcp::random_token(16));
        try { Start(app); }
        catch (...) { Stop(); throw; }
    }
    ~Worker() { Stop(); }
    Connection connection;

private:
    fs::path profile;
    HANDLE process = nullptr, job = nullptr;

    void Start(const fs::path& app) {
        fs::create_directories(profile / "config");
        std::ofstream(profile / "batch-worker.json") << "{}";
        std::ofstream(profile / "config" / "shaderixel_settings.json") << R"({"updates":{"checkAtStartup":false},"ai":{"mcpProfile":"free"}})";
        const auto state = profile / "state";
        SetEnvironmentVariableW(L"SHADERIXEL_BATCH_PROFILE", profile.c_str());
        SetEnvironmentVariableW(L"SHADERIXEL_MCP_STATE_DIR", state.c_str());
        SetEnvironmentVariableW(L"SHADERIXEL_LINK_DISABLE", L"1");
        // The worker never outlives this command, even when it is killed.
        job = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!job || !SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits)))
            throw Error("InstanceUnavailable", "Could not prepare the private Shaderixel");
        STARTUPINFOW startup{sizeof(startup)};
        PROCESS_INFORMATION info{};
        std::wstring command = L"\"" + app.wstring() + L"\" --mcp";
        if (!CreateProcessW(app.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED, nullptr, profile.c_str(), &startup, &info))
            throw Error("InstanceUnavailable", "Could not start the private Shaderixel");
        process = info.hProcess;
        const bool owned = AssignProcessToJobObject(job, process);
        if (owned) ResumeThread(info.hThread);
        CloseHandle(info.hThread);
        if (!owned) throw Error("InstanceUnavailable", "Could not own the private Shaderixel");
        const auto descriptor = state / ("instance-" + std::to_string(info.dwProcessId) + ".json");
        for (const auto start = std::chrono::steady_clock::now();;) {
            if (WaitForSingleObject(process, 50) != WAIT_TIMEOUT) throw Error("InstanceUnavailable", "The private Shaderixel stopped at startup");
            if (std::chrono::steady_clock::now() - start > std::chrono::minutes(3)) throw Error("InstanceUnavailable", "The private Shaderixel did not start");
            std::error_code ec;
            if (!fs::exists(descriptor, ec)) continue;
            try { connection = ReadConnection(descriptor); }
            catch (const std::exception&) { continue; }  // being written
            break;
        }
        if (!Call(connection, {{"method", "invoke"}, {"name", "api.status"}, {"arguments", Json::object()}}).value("batchWorker", false))
            throw Error("InstanceUnavailable", "The private Shaderixel does not confirm its isolation");
    }
    void Stop() {
        if (process) {
            TerminateProcess(process, 0);
            WaitForSingleObject(process, 20000);
            CloseHandle(process);
        }
        if (job) CloseHandle(job);
        std::error_code ec;
        fs::remove_all(profile, ec);
    }
};

// "$id.field.0": a value of an earlier result. "$$text" is the text "$text".
Json Resolve(const Json& value, const Json& results) {
    if (value.is_array() || value.is_object()) {
        Json out = value;
        for (auto& [key, item] : out.items()) item = Resolve(item, results);
        return out;
    }
    if (!value.is_string() || !value.get_ref<const std::string&>().starts_with("$")) return value;
    const auto text = value.get<std::string>().substr(1);
    if (text.starts_with("$")) return text;
    const Json* found = &results;
    for (std::size_t from = 0; from <= text.size();) {
        const auto to = std::min(text.find('.', from), text.size());
        const auto key = text.substr(from, to - from);
        std::size_t row = 0;
        const bool number = std::from_chars(key.data(), key.data() + key.size(), row).ptr == key.data() + key.size() && !key.empty();
        if (found->is_object() && found->contains(key)) found = &(*found)[key];
        else if (found->is_array() && number && row < found->size()) found = &(*found)[row];
        else throw Error("InvalidArguments", "Unknown reference $" + text);
        from = to + 1;
    }
    return *found;
}

Json RunSteps(const Json& script) {
    const Json& steps = script.is_object() && script.contains("steps") ? script.at("steps") : script;
    if (!steps.is_array() || steps.empty()) throw Error("InvalidArguments", "Expected {\"steps\": [...]}");
    for (const auto& step : steps)
        if (!step.is_object() || !step.contains("op") || !step.at("op").is_string() || !step.value("args", Json::object()).is_object())
            throw Error("InvalidArguments", "Each step needs op, and args as an object");
    Worker worker;
    Json results = Json::object();
    for (std::size_t i = 0; i < steps.size(); ++i) {
        const auto id = steps[i].value("id", std::to_string(i));
        const auto op = steps[i].at("op").get<std::string>();
        try {
            results[id] = Call(worker.connection, {{"method", "invoke"}, {"name", op}, {"arguments", Resolve(steps[i].value("args", Json::object()), results)}});
        } catch (const Error& error) {
            throw Error(error.code, "step " + id + " (" + op + "): " + error.what());
        }
    }
    return {{"results", results}};
}
#endif

int Run(int argc, char** argv) {
    int index = 1;
    std::optional<unsigned long> pid;
    fs::path descriptor;
    const bool headless=index<argc && std::string_view(argv[index])=="--headless";
    if (headless) ++index;
    else if (index + 1 < argc && std::string_view(argv[index]) == "--instance") {
        const auto text = Utf8(argv[index + 1]);
        unsigned long value = 0;
        const auto decoded = std::from_chars(text.data(), text.data() + text.size(), value);
        if (decoded.ec != std::errc{} || decoded.ptr != text.data() + text.size() || value == 0)
            throw Error("InvalidArguments", "Expected a positive process ID");
        pid = value;
        index += 2;
    } else if (index + 1 < argc && std::string_view(argv[index]) == "--connection") {
        descriptor = sx::Utf8Path(argv[index + 1]);
        index += 2;
    }

    const auto command = index < argc ? Utf8(argv[index++]) : "help";
    int count = argc - index;
    // Without a graphics card, list gives what runs here (character.*). "list all" asks a private Shaderixel.
    const bool everything = headless && command == "list" && count == 1 && Utf8(argv[index]) == "all";
    if (everything) count = 0;
    if ((command == "help" || command == "--help" || command == "-h") && count == 0) { Help(); return 0; }
    Json reply;
#ifdef _WIN32
    if (headless && command == "run" && count == 1) {
        std::cout << RunSteps(Arguments(argv[index])).dump() << '\n';
        return std::cout.good() ? 0 : 1;
    }
#endif
    if (headless && command!="list" && command!="describe" && command!="invoke")
        throw Error("InvalidArguments","Expected --headless list, describe, invoke or run");
    if (command == "version" && count == 0) {
        reply = {{"version", SX_APP_VERSION}, {"sdkVersion", cymcp::version}, {"sdkRevision", SX_CYMCP_REVISION}};
#ifdef _WIN32
        reply["paint3dBatch"] = 1;
        reply["headless"] = 1;
        reply["surfaceGenerate"] = 1;
        reply["paint3dRecipes"] = 1;
        reply["paint3dGenerate"] = 1;
        reply["paint3dMorphology"] = 1;
        reply["paint3dStudio"] = 1;
        reply["paint3dHybrid"] = 1;
        reply["paint3dIceValidation"] = 1;
#endif
    } else if (command == "instances" && count == 0) {
        reply = Json::array();
        for (const auto& instance : Instances()) reply.push_back({{"pid", instance.pid}, {"mcpUrl", instance.url + "/mcp"}});
    } else {
        Json request;
        if (command == "list" && count == 0) request = {{"method", "describe"}};
        else if (command == "describe" && count == 1) request = {{"method", "describe"}, {"name", Utf8(argv[index])}};
        else if (command == "invoke" && (count == 1 || count == 2))
            request = {{"method", "invoke"}, {"name", Utf8(argv[index])},
                       {"arguments", count == 2 ? Arguments(argv[index + 1]) : Json::object()}};
        else if (command == "resources" && count == 0) request = {{"method", "resources"}};
        else if (command == "read" && count == 1) request = {{"method", "read"}, {"uri", Utf8(argv[index])}};
        else if (command == "grep" && (count == 1 || count == 2))
            request = {{"method", "grep"}, {"text", Utf8(argv[index])}, {"cursor", count == 2 ? Utf8(argv[index + 1]) : ""}};
        else if (command == "download" && (count == 2 || (count == 3 && Utf8(argv[index + 2]) == "--overwrite"))) {
            reply = Download(ResolveInstance(pid, descriptor), Utf8(argv[index]), sx::Utf8Path(argv[index + 1]), count == 3);
        } else throw Error("InvalidArguments", "See ShaderixelCli --help");
#ifdef _WIN32
        // character.* needs no graphics card: it runs here, without starting an editor.
        const auto name = request.is_object() ? request.value("name", std::string()) : std::string();
        if (headless && !request.is_null() && (everything || !name.empty()) && !name.starts_with("character.") && !name.starts_with("shaderixel.character.")) {
            Worker worker;
            reply = Call(worker.connection, request);
            request = {};
        }
#endif
        if (!request.is_null()) reply = headless ? Headless(request) : Call(ResolveInstance(pid, descriptor), request);
    }
    std::cout << reply.dump() << '\n';
    return std::cout.good() ? 0 : 1;
}
}  // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
    sx::mcp::TraceSession trace;
    CYMCP_INSIGHT_SCOPE("Shaderixel/CLI");
    try {
#ifdef _WIN32
        std::vector<std::string> encoded;for(int i=0;i<argc;++i)encoded.push_back(Utf8(argv[i]));
        std::vector<char*> arguments;for(auto& value:encoded)arguments.push_back(value.data());
        return Run(argc,arguments.data());
#else
        return Run(argc, argv);
#endif
    } catch (const Error& error) {
        std::cerr << Json{{"error", {{"code", error.code}, {"message", cymcp::redact_error_message(error.what())}}}}.dump() << '\n';
        return error.code == "InvalidArguments" || error.code == "InvalidJson" ? 2 : 1;
    } catch (const std::exception& error) {
        std::cerr << Json{{"error", {{"code", "InvalidRequest"}, {"message", cymcp::redact_error_message(error.what())}}}}.dump() << '\n';
        return 1;
    }
}

#include "core/Updates.h"
#include "platform/Native.h"
#include <fstream>
#include <iostream>
#include <functional>
#include <source_location>
using namespace sx;
namespace fs = std::filesystem;
#ifdef _WIN32
constexpr char ExecutableSuffix[] = ".exe";
#else
constexpr char ExecutableSuffix[] = "";
#endif
int failures = 0;
void Test(bool ok, const char* message) { if (!ok) { ++failures; std::cerr << message << '\n'; } }
void Wait(const std::function<bool()>& ready, const std::source_location location = std::source_location::current()) {
    auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    while (!ready()) {
        if (std::chrono::steady_clock::now() > limit) throw std::runtime_error("Adapter test timed out at line " + std::to_string(location.line()));
        Sleep(10);
    }
}
void Env(const wchar_t* key, const std::string& value) {
#ifdef _WIN32
    SetEnvironmentVariableW(key, Widen(value).c_str());
#else
    setenv(Narrow(key).c_str(), value.c_str(), 1);
#endif
}
int main(int argc, char** argv) {
    try {
        if (argc != 2) return 2;
        const auto root = fs::temp_directory_path() / ("Shaderixel adapter " + std::to_string(GetCurrentProcessId()));
        fs::create_directories(root / "_cyinstall");
        const auto cli = root / (std::string("_cyinstall/cyinstall") + ExecutableSuffix);
        const auto ui = root / (std::string("_cyinstall/cyinstall-ui") + ExecutableSuffix);
        fs::copy_file(Utf8Path(argv[1]), cli, fs::copy_options::overwrite_existing);
        fs::copy_file(Utf8Path(argv[1]), ui, fs::copy_options::overwrite_existing);
        Test(!ReadInstallationPaths(root).managed, "An engine alone is not a managed installation");
        Json receipt = Json::Object();
        receipt["schema_version"] = 1; receipt["app_id"] = CyInstallerAppId;
        receipt["install_dir"] = PathUtf8(root);
        for (auto key : {"config", "data", "cache", "logs"})
            receipt["paths"][key] = PathUtf8(root / key);
        { std::ofstream file(root / "_cyinstall/app-install.json"); file << receipt.Dump(0); }
        Test(ReadInstallationPaths(root).managed, "A matching binding resolves the installation");
        Test(ReadInstallationPaths(root).config == root / "config", "Use the config path supplied by the engine");
        fs::remove(ui);
        Test(!ReadInstallationPaths(root).managed && ReadInstallationPaths(root).config == root / "config",
             "A broken engine keeps the saved data paths while requiring repair");
        fs::copy_file(Utf8Path(argv[1]), ui);
        receipt["app_id"] = "other.application";
        { std::ofstream file(root / "_cyinstall/app-install.json"); file << receipt.Dump(0); }
        Test(!ReadInstallationPaths(root).managed, "Reject another application binding");
        receipt["app_id"] = CyInstallerAppId;
        { std::ofstream file(root / "_cyinstall/app-install.json"); file << receipt.Dump(0); }
        const Json installedReceipt = receipt;
        receipt["portable"] = true;
        receipt["install_dir"] = ".";
        for (auto key : {"config", "data", "cache", "logs"})
            receipt["paths"][key] = std::string("UserData/") + key;
        { std::ofstream file(root / "_cyinstall/app-install.json"); file << receipt.Dump(0); }
        { std::ofstream file(root / "_cyinstall/portable.json"); file << "{\"portable_format\":1,\"app_id\":\"mrmybal.shaderixel\"}"; }
        Test(ReadInstallationPaths(root).managed && ReadInstallationPaths(root).portable,
             "A generated portable binding uses this copy's engine");
        Test(ReadInstallationPaths(root).config == fs::weakly_canonical(root) / "UserData/config",
             "Portable configuration stays local to its own root");
        const auto moved = root.parent_path() / (root.filename().string() + " moved");
        fs::rename(root, moved);
        Test(ReadInstallationPaths(moved).data == fs::weakly_canonical(moved) / "UserData/data" && ReadInstallationPaths(moved).managed,
             "Moving a portable copy keeps its relative data and engine paths");
        fs::rename(moved, root);
        receipt["paths"]["config"] = "../outside";
        { std::ofstream file(root / "_cyinstall/app-install.json"); file << receipt.Dump(0); }
        try { ReadInstallationPaths(root); Test(false, "Escaping portable path accepted"); } catch (const std::runtime_error&) {}
        fs::remove(root / "_cyinstall/app-install.json");
        try { ReadInstallationPaths(root); Test(false, "Portable copy without receipt used global data"); } catch (const std::runtime_error&) {}
        fs::remove(root / "_cyinstall/portable.json");
        receipt = installedReceipt;
        { std::ofstream file(root / "_cyinstall/app-install.json"); file << receipt.Dump(0); }
        const auto builtinShaders = root / "builtin-shaders";
        fs::create_directories(builtinShaders / "effects");
        { std::ofstream(builtinShaders / "common.slang") << "default-v1"; }
        { std::ofstream(builtinShaders / "effects/example.slang") << "effect-v1"; }
        InstallationPaths debPaths;
        debPaths.deb = true; debPaths.data = root / "debian-user-data";
        const auto editableShaders = PrepareShaderDirectory(debPaths, builtinShaders);
        Test(editableShaders == debPaths.data / "Shaders", "Debian shaders belong to the user's data directory");
        { std::ofstream(editableShaders / "effects/example.slang") << "personal edit"; }
        { std::ofstream(editableShaders / "user.slang") << "personal addition"; }
        { std::ofstream(builtinShaders / "common.slang") << "default-v2"; }
        { std::ofstream(builtinShaders / "effects/example.slang") << "effect-v2"; }
        PrepareShaderDirectory(debPaths, builtinShaders);
        std::string copied, edited, added;
        ReadTextFile(PathUtf8(editableShaders / "common.slang"), copied);
        ReadTextFile(PathUtf8(editableShaders / "effects/example.slang"), edited);
        ReadTextFile(PathUtf8(editableShaders / "user.slang"), added);
        Test(copied == "default-v2" && edited == "personal edit" && added == "personal addition",
             "Debian refreshes unchanged defaults without replacing personal edits or additions");
        auto result = updates::ParseEngineResult(100, {"not json", "{\"code\":0,\"type\":\"result\"}", "{\"type\": \"result\", \"code\":100}"});
        Test(result.code == 100 && result.result["code"].I() == 100, "Parse the last result event structurally");
        try { updates::ParseEngineResult(0, {"{\"type\":\"progress\"}"}); Test(false, "Missing result accepted"); } catch (...) {}
        try { updates::ParseEngineResult(0, {"{\"type\":\"result\",\"code\":5}"}); Test(false, "Inconsistent result accepted"); } catch (...) {}
        const auto log = root / "commands.txt";
        Env(L"SX_CY_FIXTURE_LOG", Narrow(log.wstring()));
        Env(L"SX_CY_FIXTURE_MODE", "");
        {
            updates::Client client(root);
            client.Startup();
            client.SetPreferences(false, true, true);
            client.CheckNow(true);
            client.ConfirmStartup();
            Wait([&] { return !client.Get().busy; });
            Test(client.Get().phase == updates::Phase::Available && client.Get().version == "1.2.3", "Engine owns version discovery");
            Test(fs::exists(root / "config/cyinstaller-preferences-v1.json"), "Legacy preferences imported once");
            std::string commands; ReadTextFile(Narrow(log.wstring()), commands);
            Test(commands.find("--json|startup|") == 0, "Startup runs before confirmation");
            Test(commands.find("check|--auto|") != std::string::npos, "Automatic checks include --auto");
            Test(commands.find("config|set|auto_check|false|") != std::string::npos, "Saved startup preference reaches CyInstaller");
            client.CheckNow(false);
            Wait([&] { return !client.Get().busy; });
            ReadTextFile(Narrow(log.wstring()), commands);
            Test(commands.find("--json|check|\r\n") != std::string::npos || commands.find("--json|check|\n") != std::string::npos,
                 "Manual checks omit --auto");
            Test(client.OpenWindow(), "Launch the installed UI with an explicit process id");
            Test(client.OpenWindow(), "Reuse the one live update window");
            Wait([&] { return !client.Get().windowOpen; });
            ReadTextFile(Narrow(log.wstring()), commands);
            Test(commands.find("update|ui|--wait-pid|" + std::to_string(GetCurrentProcessId()) + "|--relaunch|") != std::string::npos,
                 "The UI receives the actual app PID and relaunch request");
        }
        Env(L"SX_CY_FIXTURE_MODE", "error");
        {
            updates::Client client(root);
            client.CheckNow(); Wait([&] { return !client.Get().busy; });
            Test(client.Get().phase == updates::Phase::Error && client.Get().error.find("offline fixture error") != std::string::npos,
                 "A failed check keeps the engine error and never means up to date");
        }
        Env(L"SX_CY_FIXTURE_MODE", "rollback");
        {
            updates::Client client(root);
            client.Startup(); client.ConfirmStartup();
            Wait([&] { return !client.Get().busy; });
            Test(client.Get().phase == updates::Phase::Rollback, "103 requires recovery and suppresses confirmation");
        }
        Env(L"SX_CY_FIXTURE_MODE", "missing");
        {
            updates::Client client(root);
            client.CheckNow(); Wait([&] { return !client.Get().busy; });
            Test(client.Get().phase == updates::Phase::Error, "Missing final result fails closed");
        }
        Env(L"SX_CY_FIXTURE_MODE", "hang");
        const auto start = std::chrono::steady_clock::now();
        {
            updates::Client client(root);
            client.CheckNow(); Sleep(200); client.Cancel();
        }
        Test(std::chrono::steady_clock::now() - start < std::chrono::seconds(5), "Shutdown cancels a silent child");
        std::cout << "CyInstaller adapter: " << failures << " failures; " << Narrow(root.wstring()) << '\n';
        return failures ? 1 : 0;
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}

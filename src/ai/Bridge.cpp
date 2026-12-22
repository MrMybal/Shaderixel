#include "ai/Bridge.h"
#include "ai/McpPaths.h"
#include "ai/ToolSurface.h"
#include "core/AppPaths.h"

#include <cymcp/changes.hpp>
#include <cymcp/http.hpp>
#include <cymcp/mcp.hpp>
#include <cymcp/performance.hpp>
#include <cymcp/insight.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;
using namespace std::chrono_literals;

namespace sx {
namespace {

using cymcp::LocalAccessProfile;
bool IsPngOperation(const std::string& id) {
    return id == "shaderixel.render" || id == "shaderixel.ui_capture" || id == "shaderixel.paint3d_preview" || id == "shaderixel.paint3d_preview_parts" ||
           id == "shaderixel.paint3d_mask_preview";
}
// Operations about the application, its library or a document they open: no tab to choose.
bool WorksOnDocument(const std::string& id) {
    if (!id.starts_with("shaderixel.")) return false;
    const auto name = id.substr(11);
    for (const char* prefix : {"api_", "ui_", "character.", "library_", "actions_", "tool_", "particles_", "resource_", "effect_graph_ops",
                               "effects_list", "documents", "document_new", "document_open", "document_tab", "paint3d_new",
                               "graph_catalog", "shader_errors", "paint3d_export_presets"})
        if (name.starts_with(prefix)) return false;
    return true;
}

// Exports, bakes and renders of a 4K project can last several minutes; the others answer within a few frames.
std::chrono::seconds TimeLimit(const std::string& id) {
    if (id.starts_with("shaderixel.character.")) return 3000s;
    for (const char* slow : {"export", "bake", "render", "preview", "import", "open", "save", "_new", "reproject", "transfer", "generate",
                             "smart_material", "features", "semantic", "vision", "review", "studio", "growth", "fungi", "action_run"})
        if (id.find(slow) != std::string::npos) return 900s;
    return 120s;
}

constexpr McpAccessOption accessOptions[] = {
    {LocalAccessProfile::free, "free", "Free"},
    {LocalAccessProfile::local_controlled, "local_controlled", "Local contrôlé"},
    {LocalAccessProfile::token_only, "token_only", "Jeton seul"},
    {LocalAccessProfile::protected_access, "protected", "Protégé"},
};

Json ErrorJson(const std::string& code, const std::string& message) {
    Json j = Json::Object();
    j["error"]["code"] = code;
    j["error"]["message"] = message;
    return j;
}

cymcp::Json ToSdk(const Json& j) {
    return cymcp::Json::parse(j.Dump(0));
}

Json FromSdk(const cymcp::Json& j) {
    Json value;
    if (!Json::Parse(j.dump(), value))
        throw cymcp::Error("InvalidJson", "Shaderixel could not read the structured arguments");
    return value;
}

// Each render owns a distinct private directory. Keep it alive until both the
// worker and the main-thread readback have dropped the call.
struct RenderWorkspace {
    fs::path directory;
    ~RenderWorkspace() {
        std::error_code ignored;
        fs::remove(directory / "render.png", ignored);
        fs::remove(directory, ignored);
    }
};

cymcp::Json OutputSchema(const std::string& id) {
    using J = cymcp::Json;
    const J object = {{"type", "object"}}, integer = {{"type", "integer"}};
    const J array = {{"type", "array"}}, string = {{"type", "string"}};
    const J boolean = {{"type", "boolean"}};
    const auto schema = [](J properties, J required) {
        return J{{"type", "object"}, {"properties", std::move(properties)}, {"required", std::move(required)}};
    };
    if (id == "shaderixel.document_info")
        return {{"type", "object"}, {"properties", {{"name", string}, {"width", integer}, {"height", integer},
                {"mode", string}, {"layers", array}, {"hasSelection", boolean}}},
                {"required", {"name", "width", "height", "mode", "layers", "hasSelection"}}};
    if (id == "shaderixel.effects_list")
        return {{"type", "object"}, {"properties", {{"effects", array}, {"total", integer}, {"nextOffset", integer}}},
                {"required", {"effects"}}};
    if (id == "shaderixel.render" || id == "shaderixel.ui_capture")
        return {{"type", "object"}, {"properties", {{"width", integer}, {"height", integer}, {"reference", object}}},
                {"required", {"width", "height", "reference"}}};
    if (id == "shaderixel.document_save")
        return {{"type", "object"}, {"properties", {{"path", string}, {"note", string}}},
                {"required", {"path", "note"}}};
    if (id == "shaderixel.document_new") return schema({{"width", integer}, {"height", integer}}, {"width", "height"});
    if (id == "shaderixel.layer_add" || id == "shaderixel.layer_update")
        return schema({{"id", integer}, {"warning", string}}, {"id"});
    if (id == "shaderixel.filter_add") return schema({{"index", integer}, {"warning", string}}, {"index"});
    if (id == "shaderixel.effect_set_code") return schema({{"name", string}, {"metadataError", string}, {"note", string}}, {"name", "note"});
    if (id == "shaderixel.shader_errors") return schema({{"failed", array}}, {"failed"});
    if (id == "shaderixel.image_import") return schema({{"activeLayer", integer}}, J::array());
    if (id == "shaderixel.paint_stroke") return schema({{"dabs", integer}}, {"dabs"});
    if (id == "shaderixel.graph_catalog") return schema({{"family", string}, {"items", array}}, {"family", "items"});
    if (id == "shaderixel.graph_info")
        return schema({{"mode", string}, {"output", integer}, {"activeNode", integer}, {"nodes", array}, {"note", string}}, {"mode", "output", "nodes"});
    if (id == "shaderixel.node_add" || id == "shaderixel.node_update")
        return schema({{"id", integer}, {"kind", string}, {"name", string}, {"pos", array}, {"inputs", array},
                       {"outputs", array}, {"op", string}, {"value", object}, {"warning", string}}, {"id", "kind", "name", "pos", "inputs", "outputs"});
    if (id == "shaderixel.effect_graph_ops") return schema({{"ops", array}, {"example", object}}, {"ops", "example"});
    if (id == "shaderixel.effect_graph_get")
        return schema({{"graph", object}, {"hlsl", string}, {"params", object}, {"palettes", array}, {"error", string}}, {"graph", "hlsl"});
    if (id == "shaderixel.effect_graph_unreal")
        return schema({{"python", string}, {"hlsl", string}, {"mode", string}, {"parent", string}, {"instance", string},
                       {"paletteNode", integer}, {"inputs", array}}, {"python", "mode", "parent", "paletteNode", "inputs"});
    if (id == "shaderixel.effect_graph_set") return schema({{"hlsl", string}}, {"hlsl"});
    if (id == "shaderixel.effect_from_hlsl")
        return schema({{"name", string}, {"inputs", array}, {"outputs", array}, {"parameters", array},
                       {"saved", string}, {"created", string}}, {"name", "inputs", "outputs", "parameters"});
    if (id == "shaderixel.path_from_selection")
        return schema({{"id", integer}, {"name", string}, {"anchors", integer}, {"subpaths", integer}},
                      {"id", "name", "anchors", "subpaths"});
    return object;
}

}  // namespace

struct AiBridge::Sdk {
    explicit Sdk(AiBridge& owner) : host(owner),
        registry(std::make_shared<cymcp::Registry>(cymcp::Policy::allow_all())),
        resources(std::make_shared<cymcp::ResourceRegistry>(cymcp::Policy::allow_all())) {}

    AiBridge& host;
    std::shared_ptr<cymcp::Registry> registry;
    std::shared_ptr<cymcp::ResourceRegistry> resources;
    std::shared_ptr<cymcp::ChangeFeed> changes;
    std::shared_ptr<cymcp::PerformanceMonitor> performance;
    std::shared_ptr<const cymcp::Registry> gateway, exposed;
    bool codeMode = false, documentationIndex = false;
    std::unique_ptr<cymcp::McpServer> mcp;
    std::unique_ptr<cymcp::LocalHttpServer> http;
    fs::path state, connection;
    std::string token, url;
    bool cacheDiscovery = true;
    cymcp::LocalAccessSettings access = cymcp::local_access_settings(LocalAccessProfile::free);

    cymcp::Json Invoke(const std::string& name, const cymcp::Json& arguments, const cymcp::CallContext& ctx) {
        CYMCP_INSIGHT_SCOPE("Shaderixel/Operation");
        auto cancellation = ctx.cancellation.child();
        cancellation.deadline = std::min(cancellation.deadline, cymcp::Clock::now() + TimeLimit(name));
        auto promise = std::make_shared<std::promise<AiResult>>();
        auto future = promise->get_future();
        Call call;
        call.op = name;
        call.params = FromSdk(arguments);
        std::shared_ptr<RenderWorkspace> render;
        if (IsPngOperation(name)) {
            if (state.empty()) throw cymcp::Error("FileError", "Private result directory is unavailable");
            render = std::make_shared<RenderWorkspace>();
            render->directory = state / "work" / cymcp::random_token(16);
            cymcp::private_directory(render->directory);
            if (name == "shaderixel.render") call.params["file"] = "render.png";
            call.workspace = cymcp::path_utf8(render->directory);
        }
        call.cancelled = [cancellation] {
            return cancellation.cancelled() || cymcp::Clock::now() >= cancellation.deadline;
        };
        call.finish = [promise, keepWorkspace = render](const AiResult& done) {
            AiResult result;
            result.result = done.result;
            result.errorCode = done.errorCode;
            result.errorMessage = done.errorMessage;
            promise->set_value(std::move(result));
        };
        if (!host.Queue(std::move(call))) throw cymcp::Error("Busy", "Shaderixel is closing or its operation queue is full");
        const auto probeDeadline = cymcp::Clock::now() + 5s;
        while (future.wait_for(20ms) != std::future_status::ready) {
            cancellation.check();
            if (name == "shaderixel.api_status" && cymcp::Clock::now() >= probeDeadline) {
                std::lock_guard lock(host.mutex);
                throw cymcp::Error("NotReady", "Éditeur sans réponse depuis 5 s. Dernière activité connue : " +
                    host.activity + ". Réessayez api.status dans 2 s avant tout nouvel envoi.");
            }
        }
        const auto reply = future.get();
        if (!reply.errorCode.empty()) throw cymcp::Error(reply.errorCode, reply.errorMessage);
        if (!render) return ToSdk(reply.result.IsObject() ? reply.result : Json::Object());
        cancellation.check();
        auto storageContext = ctx;
        storageContext.cancellation = cancellation;
        auto reference = resources->store_stream([&](std::ostream& sink, const cymcp::CallContext& c) {
            std::ifstream file(render->directory / "render.png", std::ios::binary);
            if (!file) throw cymcp::Error("FileError", "Shaderixel could not read its PNG export");
            char bytes[64 * 1024];
            while (file.read(bytes, sizeof(bytes)) || file.gcount() > 0) {
                c.cancellation.check();
                sink.write(bytes, file.gcount());
            }
            if (!file.eof()) throw cymcp::Error("FileError", "Shaderixel could not read its PNG export");
        }, "image/png", storageContext, true);
        cymcp::Json image = {{"width", reply.result["width"].I()}, {"height", reply.result["height"].I()}, {"reference", reference}};
        if (reply.result.Has("settings")) image["settings"] = ToSdk(reply.result["settings"]);
        return image;
    }
};

std::span<const McpAccessOption> McpAccessOptions() { return accessOptions; }

AiSettings::AiSettings() : mcpProfile(LocalAccessProfile::free), codeMode(mcp::CodeModeAvailable()) {}

Json AiSettings::ToJson() const {
    Json j = Json::Object();
    j["python"] = python;
    j["modelHubService"] = modelHubService;
    j["subjectModelId"] = subjectModelId;
    j["autoStart"] = autoStart;
    for (const auto& option : McpAccessOptions())
        if (option.profile == mcpProfile) j["mcpProfile"] = option.id;
    j["allowWrites"] = allowWrites;
    j["allowFiles"] = allowFiles;
    j["compactTools"] = compactTools;
    j["codeMode"] = codeMode;
    j["documentationIndex"] = documentationIndex;
    j["documentationEntries"] = documentationEntries;
    j["spoolResults"] = spoolResults;
    j["cacheDiscovery"] = cacheDiscovery;
    j["notifyChanges"] = notifyChanges;
    j["measureCalls"] = measureCalls;
    j["keepChatHistory"] = keepChatHistory;
    j["contextKiB"] = contextKiB;
    j["imageProvider"] = imageProvider;
    j["openaiEndpoint"] = openaiEndpoint;
    j["openaiModel"] = openaiModel;
    j["openaiKeyEnv"] = openaiKeyEnv;
    j["geminiEndpoint"] = geminiEndpoint;
    j["geminiModel"] = geminiModel;
    j["geminiKeyEnv"] = geminiKeyEnv;
    j["comfyEndpoint"] = comfyEndpoint;
    j["comfyWorkflow"] = comfyWorkflow;
    j["comfyCheckpoint"] = comfyCheckpoint;
    j["comfyNegative"] = comfyNegative;
    j["comfySteps"] = comfySteps;
    j["comfyDenoise"] = comfyDenoise;
    j["assistantConnector"] = assistantConnector;
    j["assistantModel"] = assistantModel;
    j["assistantEndpoint"] = assistantEndpoint;
    j["assistantKeyEnv"] = assistantKeyEnv;
    return j;
}

void AiSettings::FromJson(const Json& j) {
    const AiSettings d;
    python = j["python"].S(d.python);
    modelHubService = j["modelHubService"].S(d.modelHubService);
    subjectModelId = j["subjectModelId"].S(d.subjectModelId);
    autoStart = j["autoStart"].B(d.autoStart);
    mcpProfile = d.mcpProfile;
    if (j.Has("mcpProfile")) {
        mcpProfile = LocalAccessProfile::protected_access;
        const auto id = j["mcpProfile"].S();
        for (const auto& option : McpAccessOptions())
            if (id == option.id) mcpProfile = option.profile;
    }
    allowWrites = j["allowWrites"].B(d.allowWrites);
    allowFiles = j["allowFiles"].B(d.allowFiles);
    compactTools = j["compactTools"].B(d.compactTools);
    codeMode = j["codeMode"].B(d.codeMode);
    documentationIndex = j["documentationIndex"].B(d.documentationIndex);
    documentationEntries = j.Has("documentationEntries") ? j["documentationEntries"] : d.documentationEntries;
    spoolResults = j["spoolResults"].B(d.spoolResults);
    cacheDiscovery = j["cacheDiscovery"].B(d.cacheDiscovery);
    notifyChanges = j["notifyChanges"].B(d.notifyChanges);
    measureCalls = j["measureCalls"].B(d.measureCalls);
    keepChatHistory = j["keepChatHistory"].B(d.keepChatHistory);
    contextKiB = std::clamp(j["contextKiB"].I(d.contextKiB), 0, 1024);
    imageProvider = j["imageProvider"].S(d.imageProvider);
    openaiEndpoint = j["openaiEndpoint"].S(d.openaiEndpoint);
    openaiModel = j["openaiModel"].S(d.openaiModel);
    openaiKeyEnv = j["openaiKeyEnv"].S(d.openaiKeyEnv);
    geminiEndpoint = j["geminiEndpoint"].S(d.geminiEndpoint);
    geminiModel = j["geminiModel"].S(d.geminiModel);
    geminiKeyEnv = j["geminiKeyEnv"].S(d.geminiKeyEnv);
    comfyEndpoint = j["comfyEndpoint"].S(d.comfyEndpoint);
    comfyWorkflow = j["comfyWorkflow"].S(d.comfyWorkflow);
    comfyCheckpoint = j["comfyCheckpoint"].S(d.comfyCheckpoint);
    comfyNegative = j["comfyNegative"].S(d.comfyNegative);
    comfySteps = j["comfySteps"].I(d.comfySteps);
    comfyDenoise = j["comfyDenoise"].F(d.comfyDenoise);
    assistantConnector = j["assistantConnector"].S(d.assistantConnector);
    assistantModel = j["assistantModel"].S(d.assistantModel);
    assistantEndpoint = j["assistantEndpoint"].S(d.assistantEndpoint);
    assistantKeyEnv = j["assistantKeyEnv"].S(d.assistantKeyEnv);
}

AiBridge::AiBridge() : sdk(std::make_unique<Sdk>(*this)) {}
AiBridge::~AiBridge() { Shutdown(); }

void AiBridge::Configure(const AiSettings& settings) {
    CYMCP_INSIGHT_SCOPE("Shaderixel/ConfigureTools");
    sdk->codeMode = settings.codeMode;
    sdk->documentationIndex = settings.documentationIndex;
    sdk->access = cymcp::local_access_settings(settings.mcpProfile);
    allowWrites = settings.allowWrites;
    allowFiles = settings.allowFiles;
    sdk->cacheDiscovery = settings.cacheDiscovery;
    cymcp::ResourceOptions storage;
    storage.max_disk_bytes = 512u * 1024 * 1024;
    storage.result_ttl = 15min;
    try {
        sdk->state = mcplocal::StateDirectory();
        cymcp::private_directory(sdk->state);
        if (settings.spoolResults)
            storage.disk_directory = sdk->state / ("results-" + std::to_string(GetCurrentProcessId()));
        if (settings.measureCalls) {
            cymcp::PerformanceOptions options;
            options.jsonl_file = sdk->state / ("performance-" + std::to_string(GetCurrentProcessId()) + ".jsonl");
            sdk->performance = std::make_shared<cymcp::PerformanceMonitor>(options);
            sdk->registry->set_performance_monitor(sdk->performance);
        }
        sdk->resources = std::make_shared<cymcp::ResourceRegistry>(cymcp::Policy::allow_all(), storage);
    } catch (const std::exception& e) {
        Log("MCP state: %s", e.what());
        sdk->state.clear();
    }
    if (settings.notifyChanges) {
        sdk->changes = std::make_shared<cymcp::ChangeFeed>();
        sdk->registry->set_change_feed(sdk->changes);
        sdk->resources->set_change_feed(sdk->changes);
    }
    cymcp::ToolGatewayOptions gatewayOptions;
    if (settings.documentationIndex)
        gatewayOptions = mcp::Documentation(ApplicationDirectory() / "Documentation",
            ToSdk(settings.documentationEntries), sdk->resources);
    sdk->gateway = mcp::Tools(sdk->registry, sdk->resources, std::move(gatewayOptions), settings.codeMode);
    sdk->exposed = (settings.compactTools || settings.codeMode || settings.documentationIndex) ? sdk->gateway : sdk->registry;
    using J = cymcp::Json;
    sdk->registry->add({"shaderixel.resource_read", "Read a Shaderixel resource or one chunk of a retained result by URI",
        {{"type", "object"}, {"properties", {{"uri", {{"type", "string"}}}}}, {"required", {"uri"}}},
        {{"type", "object"}}, true, [resources = sdk->resources](const J& parameters, const cymcp::CallContext& context) {
            return resources->read(parameters.at("uri").get<std::string>(), context);
        }});
    sdk->registry->add({"shaderixel.resource_grep", "Search registered Shaderixel documentation. For retained results, context and pagination use cy_resources_grep.",
        {{"type", "object"}, {"properties", {{"text", {{"type", "string"}}}, {"cursor", {{"type", "string"}}}}}, {"required", {"text"}}},
        {{"type", "object"}}, true, [resources = sdk->resources](const J& parameters, const cymcp::CallContext& context) {
            return resources->grep(parameters.at("text").get<std::string>(), true, parameters.value("cursor", std::string()), context);
        }});
}

void AiBridge::Register(AiOperation op) {
    if (!op.inputSchema.IsObject()) op.inputSchema = Json::Object();
    if (!op.inputSchema.Has("type")) op.inputSchema["type"] = "object";
    if (!op.inputSchema.Has("properties")) op.inputSchema["properties"] = Json::Object();
    const std::string id = op.id;
    if (WorksOnDocument(id) && !op.inputSchema["properties"].Has("document")) {
        Json field = Json::Object();
        field["type"] = "integer";
        op.inputSchema["properties"]["document"] = field;
        op.targeted = true;
    }
    const auto alias = mcp::DomainName(id);
    op.alias = alias;
    if (Find(id) || Find(alias)) {
        Log("Operation already registered: %s (%s)", id.c_str(), alias.c_str());
        return;
    }
    try {
        const auto output = op.outputSchema.IsObject() ? ToSdk(op.outputSchema) : OutputSchema(id);
        // SDK calls receive local capture paths. MCP wraps those files in resource references.
        if (IsPngOperation(id)) {
            op.remoteOutput = FromSdk(output);
            op.outputSchema = FromSdk({{"type", "object"}, {"properties", {{"file", {{"type", "string"}}},
                {"width", {{"type", "integer"}}}, {"height", {{"type", "integer"}}}}}});
            if (op.remoteOutput["properties"].Has("settings")) op.outputSchema["properties"]["settings"] = op.remoteOutput["properties"]["settings"];
        } else if (!op.outputSchema.IsObject()) op.outputSchema = FromSdk(output);
        cymcp::Operation operation{id, op.description, ToSdk(op.inputSchema), output,
            !op.write, [this, id](const cymcp::Json& args, const cymcp::CallContext& c) { return sdk->Invoke(id, args, c); }};
        sdk->registry->add(operation);
        if (alias != id) {
            operation.name = alias;
            try { sdk->registry->add(std::move(operation)); }
            catch (...) { sdk->registry->remove(id); throw; }
        }
    } catch (const std::exception& e) {
        // An older native plugin can still run locally. Invalid schemas must not enter MCP.
        Log("MCP registration %s: %s", id.c_str(), e.what());
        op.schemaError = e.what();
    }
    std::lock_guard lock(opsMutex);
    ops.push_back(std::move(op));
}

void AiBridge::Unregister(const std::string& id) {
    std::lock_guard lock(opsMutex);
    const auto it = std::find_if(ops.begin(), ops.end(), [&](const AiOperation& op) { return op.id == id; });
    if (it == ops.end()) return;
    const bool registered = it->schemaError.empty();
    ops.erase(it);
    if (!registered) return;
    try { sdk->registry->remove(id); }
    catch (const cymcp::Error&) { return; }  // Invalid legacy plugin schemas were never added.
    const auto domain = mcp::DomainName(id);
    if (domain != id) sdk->registry->remove(domain);
}

std::shared_ptr<const cymcp::Registry> AiBridge::ChatTools(bool compact) const {
    return (compact || sdk->codeMode || sdk->documentationIndex) ? sdk->gateway : sdk->registry;
}

std::shared_ptr<cymcp::PerformanceMonitor> AiBridge::Performance() const { return sdk->performance; }

bool AiBridge::Start(const std::string&) {
    if (server.Running()) return true;
    pluginToken = net::RandomToken(32);
    const int base = 39500 + static_cast<int>(GetCurrentProcessId() % 500);
    return !pluginToken.empty() &&
           server.Start(base, 41000, [this](const net::Request& r, std::string& out) { return Handle(r, out); });
}

bool AiBridge::ControlsOperations() const { return sdk->access.control_operations; }

bool AiBridge::SetMcpProfile(LocalAccessProfile profile, std::string& error) {
    const auto access = cymcp::local_access_settings(profile);
    if (sdk->access == access) return true;
    const bool restart = sdk->http != nullptr;
    if (restart) StopMcp();
    sdk->access = access;
    return !restart || StartMcp(error);
}

bool AiBridge::StartMcp(std::string& error) {
    if (sdk->http) return true;
    try {
        if (sdk->state.empty()) throw cymcp::Error("FileError", "Private MCP state directory is unavailable");
        cymcp::McpServerOptions options;
        options.resources = sdk->resources;
        options.changes = sdk->changes;
        options.performance = sdk->performance;
        options.cache_ttl = sdk->cacheDiscovery ? 30s : 0s;
        sdk->mcp = std::make_unique<cymcp::McpServer>(*sdk->exposed, "Shaderixel", options);
        const auto endpoint = [this](const cymcp::Json& request, const cymcp::CallContext& context) -> cymcp::Json {
            if (request.contains("jsonrpc")) return sdk->mcp->handle(request, context);
            const auto method = request.value("method", std::string());
            if (method == "describe" && request.contains("name")) {
                const auto name = request.at("name").get<std::string>();
                return (name.starts_with("cy_") ? sdk->gateway : sdk->registry)->describe(name);
            }
            if (method == "read") return sdk->resources->read(request.at("uri").get<std::string>(), context);
            if (method == "resources") return sdk->resources->list();
            if (method == "grep")
                return sdk->resources->grep(request.at("text").get<std::string>(), request.value("ignoreCase", false),
                                            request.value("cursor", std::string()), context);
            if (method == "invoke" && request.value("name", std::string()).starts_with("cy_"))
                return cymcp::dispatch_app(*sdk->gateway, request, context);
            return cymcp::dispatch_app(*sdk->registry, request, context);
        };
        cymcp::LocalMcpEndpoint advertisement;
        advertisement.name = "Shaderixel";
        advertisement.version = cymcp::version;
        // Profiles restart the transport, so workers use this immutable snapshot.
        advertisement.requires_token = [required = sdk->access.require_token] { return required; };
        advertisement.handler = [this](const cymcp::Json& request, const cymcp::CallContext& context) {
            return sdk->mcp->handle(request, context);
        };
        if (sdk->access.require_token) {
            sdk->token = cymcp::random_token();
            sdk->http = std::make_unique<cymcp::LocalHttpServer>(
                sdk->token, endpoint, 4, cymcp::provider_message_limit, advertisement);
        } else {
            sdk->http = std::make_unique<cymcp::LocalHttpServer>(
                cymcp::LocalHttpServer::UnauthenticatedLoopback{}, endpoint,
                4, cymcp::provider_message_limit, advertisement);
        }
        const int port = sdk->http->start();
        sdk->url = "http://127.0.0.1:" + std::to_string(port);
        const DWORD pid = GetCurrentProcessId();
        sdk->connection = mcplocal::ConnectionPath(pid);
        cymcp::Json descriptor{
            {"pid", pid}, {"url", sdk->url}, {"host", "Shaderixel"},
            {"sdkVersion", cymcp::version}
        };
        if (!sdk->token.empty()) descriptor["token"] = sdk->token;
        const auto data = descriptor.dump();
        auto connection = cymcp::open_private_output_file(sdk->connection);
        if (std::fwrite(data.data(), 1, data.size(), connection.get()) != data.size() ||
            std::fflush(connection.get()) != 0)
            throw cymcp::Error("FileError", "Could not write the private instance descriptor");
        Log("Shaderixel MCP listening on 127.0.0.1:%d", port);
        return true;
    } catch (const std::exception& e) {
        error = e.what();
        StopMcp();
        return false;
    }
}

void AiBridge::StopMcp() {
    if (sdk->mcp) sdk->mcp->cancel_all();
    sdk->http.reset();
    sdk->mcp.reset();
    if (!sdk->connection.empty()) {
        std::error_code ignored;
        fs::remove(sdk->connection, ignored);
        sdk->connection.clear();
    }
    sdk->url.clear();
    sdk->token.clear();
}

std::string AiBridge::McpUrl() const { return sdk->url.empty() ? "" : sdk->url + "/mcp"; }

std::string AiBridge::McpConfiguration() const {
    if (sdk->url.empty()) return {};
    cymcp::Json configuration{{"type", "http"}, {"url", McpUrl()}};
    if (!sdk->token.empty()) configuration["headers"]["Authorization"] = "Bearer " + sdk->token;
    return cymcp::Json{{"mcpServers", {{"shaderixel", std::move(configuration)}}}}.dump(2);
}

void AiBridge::Shutdown() {
    std::deque<Call> waiting;
    {
        std::lock_guard lock(mutex);
        if (closing) return;
        closing = true;
        waiting.swap(queue);
    }
    const auto closed = AiResult::Fail("EditorClosed", "Shaderixel s'est fermé");
    for (auto& c : waiting) c.finish(closed);
    for (auto& p : pending) p.call.finish(closed);
    pending.clear();
    StopMcp();
    server.Stop();
    std::lock_guard lock(mutex);
    calls.clear();
}

Json AiBridge::Metadata(const AiOperation& op, bool schemas) {
    Json o = Json::Object();
    o["id"] = op.id;
    o["alias"] = op.alias;
    o["description"] = op.description;
    o["writes"] = op.write;
    o["mcp"] = op.schemaError.empty();
    if (!op.schemaError.empty()) o["schemaError"] = op.schemaError;
    o["files"] = (op.fileAccess || op.id == "shaderixel.document_save") ? "required" :
        (!op.inputFiles.empty() || op.id == "shaderixel.effect_from_hlsl" || op.id == "shaderixel.ui_activate") ? "conditional" : "none";
    if (schemas) {
        o["inputSchema"] = op.inputSchema;
        o["outputSchema"] = op.outputSchema;
        if (op.remoteOutput.IsObject()) o["mcpOutputSchema"] = op.remoteOutput;
        for (const auto& name : op.inputFiles) o["inputFiles"].Push(name);
    }
    return o;
}

std::string AiBridge::Describe() const {
    Json result = Json::Object();
    result["schemaVersion"] = 1;
    result["protocolVersion"] = "1.0";
    result["id"] = "Shaderixel";
    result["name"] = "Shaderixel";
    result["version"] = SX_APP_VERSION;
    result["operations"] = Json::Array();
    std::lock_guard lock(opsMutex);
    for (const auto& op : ops) {
        Json o = Metadata(op);
        o["name"] = op.id;
        result["operations"].Push(std::move(o));
    }
    return result.Dump(0);
}

int AiBridge::Handle(const net::Request& req, std::string& out) {
    const auto auth = req.headers.find("authorization");
    if (req.headers.count("origin") || auth == req.headers.end() ||
        !cymcp::constant_time_equal(auth->second, "Bearer " + pluginToken)) return 403;
    if (req.method != "POST" || req.path != "/shaderixel/v1") return 404;
    Json request;
    if (!Json::Parse(req.body, request) || !request.IsObject()) {
        out = ErrorJson("InvalidRequest", "JSON invalide").Dump(0);
        return 400;
    }
    const auto method = request["method"].S();
    if (method == "describe") {
        out = Describe();
        return 200;
    }
    const auto id = request["callId"].S();
    if (method == "ack") {
        std::lock_guard lock(mutex);
        // Acknowledgements only release completed requests.
        if (auto it = calls.find(id); it != calls.end() && it->second.wait_for(0s) == std::future_status::ready)
            calls.erase(it);
        out = "{\"acknowledged\":true}";
        return 200;
    }
    if (method != "invoke" || id.empty() || id.size() > 128) {
        out = ErrorJson("InvalidRequest", "Méthode ou identifiant invalide").Dump(0);
        return 400;
    }
    std::shared_future<std::string> future;
    {
        std::lock_guard lock(mutex);
        if (closing) return 503;
        if (const auto it = calls.find(id); it != calls.end()) {
            future = it->second;
        } else {
            if (calls.size() >= 1024 || queue.size() >= 128) return 503;
            auto promise = std::make_shared<std::promise<std::string>>();
            future = promise->get_future().share();
            Call call;
            call.op = request["operation"].S();
            call.params = request.Has("parameters") ? request["parameters"] : Json::Object();
            call.workspace = request["workspace"].S();
            call.trusted = true;
            call.finish = [promise](const AiResult& r) {
                Json response = ErrorJson(r.errorCode, r.errorMessage);
                if (r.errorCode.empty()) {
                    response = Json::Object();
                    response["result"] = r.result.IsObject() ? r.result : Json::Object();
                }
                promise->set_value(response.Dump(0));
            };
            calls.emplace(id, future);
            queue.push_back(std::move(call));
        }
    }
    if (future.wait_for(4s) != std::future_status::ready) return 0;
    out = future.get();
    return 200;
}

bool AiBridge::Queue(Call call) {
    std::lock_guard lock(mutex);
    if (closing || queue.size() >= 128) return false;
    queue.push_back(std::move(call));
    return true;
}

void AiBridge::Finish(const Call& call, const AiResult& result) {
    call.finish(result);
}

AiResult AiBridge::Check(const std::string& id, const Json& args, bool trusted) const {
    const auto* op = Find(id);
    if (!op) return AiResult::Fail("UnknownOperation", "Opération inconnue : " + id);
    if (!args.IsObject()) return AiResult::Fail("InvalidParameters", "Un objet JSON est attendu");
    if (!trusted && !op->schemaError.empty()) return AiResult::Fail("InvalidSchema", op->schemaError);
    if (op->schemaError.empty()) {
        try { cymcp::validate(ToSdk(args), ToSdk(op->inputSchema)); }
        catch (const std::exception& e) { return AiResult::Fail("InvalidParameters", e.what()); }
    }
    if (!trusted && op->write && !CanWrite())
        return AiResult::Fail("AccessDenied", "Autorisez les modifications dans le panneau Assistant IA");
    const bool save = op->id == "shaderixel.document_save";
    const bool files = op->fileAccess || save ||
        std::ranges::any_of(op->inputFiles, [&](const auto& name) { return !args[name].S().empty(); }) ||
        (op->id == "shaderixel.effect_from_hlsl" && args["target"].S() == "library") ||
        (op->id == "shaderixel.ui_activate" && args["kind"].S() == "menu");
    if (!trusted && files && !CanAccessFiles())
        return AiResult::Fail("AccessDenied", "Autorisez l’accès aux fichiers dans le panneau Assistant IA");
    if (!trusted && save) {
        auto path = Utf8Path(args["path"].S());
        if (!path.is_absolute()) return AiResult::Fail("InvalidParameters", "Un chemin absolu est requis pour la sauvegarde");
        if (!args["overwrite"].B(false) && fs::exists(path))
            return AiResult::Fail("ConfirmationRequired", "Le fichier existe. Confirmez son remplacement avec overwrite.");
    }
    Json info = Json::Object();
    info["id"] = op->id;
    info["writes"] = op->write;
    info["files"] = files;
    return AiResult::Ok(std::move(info));
}

AiResult AiBridge::Invoke(const std::string& id, const Json& args, const std::string& workspace, bool trusted) {
    try {
        auto check = Check(id, args, trusted);
        if (!check.errorCode.empty()) return check;
        // A plugin callback can register other operations and reallocate ops.
        const auto* op = Find(id);
        auto run = op->run;
        if (!op->targeted || !args.Has("document") || !selectDocument) return run(args, workspace);
        const auto error = selectDocument(args["document"].U());
        if (!error.empty()) return AiResult::Fail("NoDocument", error);
        struct Restore { AiBridge& b; ~Restore() { b.selectDocument(0); } } restore{*this};
        Json own = args;
        own.Erase("document");
        return run(own, workspace);
    } catch (const std::exception& e) {
        return AiResult::Fail("InternalError", e.what());
    }
}

bool AiBridge::Submit(std::string id, Json args, std::string workspace, std::function<void(const AiResult&)> finish, bool trusted) {
    Call call;
    call.trusted = trusted;
    call.op = std::move(id);
    call.params = std::move(args);
    call.workspace = std::move(workspace);
    call.finish = std::move(finish);
    return Queue(std::move(call));
}

bool AiBridge::NeedsFrame() {
    std::lock_guard lock(mutex);
    return !queue.empty() || !pending.empty();
}

void AiBridge::SetActivity(std::string operation) {
    std::lock_guard lock(mutex);
    activity = std::move(operation);
}

void AiBridge::Pump() {
    std::deque<Call> work;
    std::string phase;
    {
        std::lock_guard lock(mutex);
        work.swap(queue);
        phase = activity;
    }
    const auto cancelled = AiResult::Fail("Cancelled", "Opération annulée");
    for (auto& call : work) {
        if (call.cancelled && call.cancelled()) { Finish(call, cancelled); continue; }
        SetActivity(call.op);
        AiResult result = Invoke(call.op, call.params, call.workspace, call.trusted);
        SetActivity(phase);
        if (result.done || !result.poll) Finish(call, result);
        else pending.push_back({std::move(call), std::move(result)});
    }
    for (auto it = pending.begin(); it != pending.end();) {
        if (it->call.cancelled && it->call.cancelled()) {
            Finish(it->call, cancelled);
        } else {
            try {
                // A poller may replace its output with AiResult::Ok/Fail. Keep the
                // executing closure and its captures alive until the call returns.
                auto poll = std::move(it->result.poll);
                // The rest of a call aimed at a tab runs on that tab too.
                const auto* op = Find(it->call.op);
                const bool targeted = selectDocument && op && op->targeted && it->call.params.Has("document");
                const auto error = targeted ? selectDocument(it->call.params["document"].U()) : std::string();
                bool finished = true;
                if (!error.empty()) it->result = AiResult::Fail("NoDocument", error);
                else {
                    struct Restore { AiBridge* b; ~Restore() { if (b) b->selectDocument(0); } } restore{targeted ? this : nullptr};
                    finished = poll(it->result);
                }
                if (!finished) {
                    if (!it->result.poll) it->result.poll = std::move(poll);
                    ++it;
                    continue;
                }
                Finish(it->call, it->result);
            } catch (const std::exception& e) {
                Finish(it->call, AiResult::Fail("InternalError", e.what()));
            }
        }
        it = pending.erase(it);
    }
}

}  // namespace sx

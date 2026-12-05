#include "ai/ToolSurface.h"
#include "ai/Trace.h"
#include <fstream>
#include <future>
#include <iostream>

using namespace cymcp;
void Check(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
template<class F> void ErrorCode(const char* code, F fn) {
    try { fn(); } catch (const Error& e) {
        if (e.code != code) throw std::runtime_error(std::string("Expected ") + code + ", got " + e.code);
        return;
    }
    throw std::runtime_error("Expected a rejected operation");
}

void Run(bool codeMode) {
    const auto directory = std::filesystem::temp_directory_path() / ("shaderixel-gateway-" + random_token(16));
    std::filesystem::create_directory(directory);
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::error_code ec; std::filesystem::remove_all(path, ec); } } cleanup{directory};
    const std::string privateBody = "PRIVATE_DOCUMENT_SENTINEL\nShaderixel document guide\n";
    std::ofstream(directory / "AssistantGuide.md") << privateBody;
    auto resources = std::make_shared<ResourceRegistry>(Policy::allow_all());
    auto registry = std::make_shared<Registry>(Policy::allow_all());
    std::atomic<int> calls{0};
    registry->add({"document.info", "Read dimensions and document metadata", {{"type", "object"}},
        {{"type", "object"}}, true, [&](const Json&, const CallContext& c) {
            c.cancellation.check(); ++calls; return Json{{"width", 80}, {"height", 40}};
        }});
    registry->add({"layer.logs", "Read shader diagnostics with context", {{"type", "object"}},
        {{"type", "object"}}, false, [&](const Json&, const CallContext& c) {
            c.cancellation.check(); ++calls; return Json{{"a", "needle"}, {"b", "needle"}, {"c", "needle"}};
        }});
    CallContext context; context.principal = "owner";
    auto options = sx::mcp::Documentation(directory, Json::array(), resources);
    options.page_size = 1;
    auto tools = sx::mcp::Tools(registry, resources, options, codeMode);
    const auto bootstrap = tools->describe().dump();
    Check(bootstrap.find("PRIVATE_DOCUMENT_SENTINEL") == std::string::npos, "Document leaked in bootstrap");
    Check(bootstrap.find("shaderixel://assistant/guide") == std::string::npos, "Link leaked in bootstrap");
    Check(tools->describe().size() == (codeMode ? 6u : 5u), "Unexpected gateway size");
    auto categories = tools->invoke("cy_tools_search", {{"view", "categories"}}, context);
    Check(categories.at("total_categories") == 2 && categories.at("total_functions") == 2, "Category totals");
    auto selected = tools->invoke("cy_tools_search", {{"category", "document"}, {"query", "dimensions"}}, context);
    Check(selected.at("tools").size() == 1 && selected["tools"][0]["name"] == "document.info", "Category search");
    Check(calls == 0, "Discovery invoked a business operation");
    auto disabled = sx::mcp::Tools(registry, resources, {}, false);
    ErrorCode("InvalidParameters", [&] { disabled->invoke("cy_tools_search", {{"view", "documentation"}}, context); });
    auto customResources = std::make_shared<ResourceRegistry>(Policy::allow_all());
    const Json customEntries = Json::array({
        {{"id", "api"}, {"title", "API reference"}, {"uri", "https://example.invalid/openapi.json"}, {"format", "openapi"}},
        {{"id", "pdf"}, {"title", "PDF reference"}, {"uri", "https://example.invalid/manual.pdf"}, {"format", "pdf"}},
        {{"id", "custom"}, {"title", "Custom reference"}, {"uri", "help+custom://manual/start"}, {"format", "custom"}}
    });
    auto customOptions = sx::mcp::Documentation(directory, customEntries, customResources);
    customOptions.page_size = 1;
    auto custom = sx::mcp::Tools(registry, customResources, customOptions, codeMode);
    Json docQuery = {{"view", "documentation"}};
    int docCount = 0;
    do {
        const auto docPage = custom->invoke("cy_tools_search", docQuery, context);
        Check(docPage["total_documents"] == 3 && !docPage["documentation"][0]["readable"].get<bool>(), "Custom link grants I/O");
        ++docCount;
        if (!docPage.contains("nextCursor")) break;
        docQuery["cursor"] = docPage["nextCursor"];
    } while (docCount < 4);
    Check(docCount == 3, "Documentation pagination");
    tools->invoke("cy_tools_describe", {{"name", "document.info"}}, context);
    auto result = tools->invoke("cy_tools_call", {{"name", "document.info"}}, context);
    Check(result.at("width") == 80 && calls == 1, "Simple call");
    Json grep = {{"text", "needle"}, {"ignore_case", true}, {"limit", 1}, {"context_lines", 1}};
    ErrorCode("InvalidParameters", [&] { tools->invoke("cy_tools_call",
        {{"name", "layer.logs"}, {"grep", {{"text", "needle"}, {"limit", 0}}}}, context); });
    Check(calls == 1, "Invalid grep executed the command");
    auto page = tools->invoke("cy_tools_call", {{"name", "layer.logs"}, {"grep", grep}}, context);
    const auto uri = page.at("resource").at("uri");
    Check(page.at("matches").size() == 1 && !page.at("complete").get<bool>(), "First grep page");
    Check(!page["matches"][0]["before"].empty(), "Missing grep context");
    int matches = 1;
    while (page.contains("nextCursor")) {
        grep["uri"] = uri; grep["cursor"] = page["nextCursor"];
        page = tools->invoke("cy_resources_grep", grep, context);
        matches += static_cast<int>(page.at("matches").size());
    }
    Check(matches == 3 && calls == 2, "Paged grep replayed the operation");
    auto other = context; other.principal = "other";
    ErrorCode("ResourceNotFound", [&] { resources->read(uri.get<std::string>(), other); });
    auto documents = tools->invoke("cy_tools_search", {{"view", "documentation"}, {"kind", "ai"}}, context);
    Check(documents["documentation"][0]["readable"] == true, "Guide not readable");
    const auto guide = tools->invoke("cy_resources_read", {{"uri", "shaderixel://assistant/guide"}}, context);
    Check(guide.dump().find("PRIVATE_DOCUMENT_SENTINEL") != std::string::npos, "Cannot read guide");
    std::filesystem::remove(directory / "AssistantGuide.md");
    // Index access must remain metadata-only even when the file is no longer present.
    tools->invoke("cy_tools_search", {{"view", "documentation"}}, context);
    ErrorCode("ResourceChanged", [&] { resources->read("shaderixel://assistant/guide", context); });
    const auto before = calls.load();
    auto cancelled = context; cancelled.cancellation = Cancellation{}; cancelled.cancellation.cancel();
    ErrorCode("Cancelled", [&] { tools->invoke("cy_tools_call", {{"name", "document.info"}}, cancelled); });
    Check(calls == before, "Cancelled operation executed");
    if (codeMode) {
        const auto chain = tools->invoke("cy_tools_execute", {{"code",
            "const a = await tools.call('document.info', {}); const b = await tools.call('layer.logs', {}); return {width:a.width,found:b.a};"}}, context);
        Check(chain.at("calls") == 2 && chain["result"]["width"] == 80 && chain["result"]["found"] == "needle", "API chain");
        const auto sandbox = tools->invoke("cy_tools_execute", {{"code", "return [typeof require, typeof process, typeof fetch];"}}, context);
        Check(sandbox["result"] == Json::array({"undefined", "undefined", "undefined"}), "Host capabilities leaked");
        const auto filtered = tools->invoke("cy_tools_execute", {{"code",
            "const p = await tools.call('layer.logs', {}, {grep:{text:'needle',limit:1,context_lines:1}}); const n = resources.grep({uri:p.resource.uri,text:'needle',limit:1,context_lines:1,cursor:p.nextCursor}); return {first:p.matches.length,next:n.matches.length};"}}, context);
        Check(filtered["result"] == Json{{"first", 1}, {"next", 1}} && filtered["calls"] == 1, "Native grep in VM");
        std::vector<std::future<Json>> parallel;
        for (int i = 0; i != 4; ++i) parallel.push_back(std::async(std::launch::async, [tools, context] {
            return tools->invoke("cy_tools_execute", {{"code", "return (await tools.call('document.info', {})).height;"}}, context);
        }));
        for (auto& pending : parallel) Check(pending.get()["result"] == 40, "Concurrent VM result");
    }
    // A denied Registry policy remains authoritative through either gateway.
    auto denied = std::make_shared<Registry>();
    denied->add({"private.read", "Denied operation", {{"type", "object"}}, {{"type", "object"}}, true,
        [](const Json&, const CallContext&) { return Json::object(); }});
    auto guarded = sx::mcp::Tools(denied, resources, {}, codeMode);
    ErrorCode("AccessDenied", [&] { guarded->invoke("cy_tools_call", {{"name", "private.read"}}, context); });
    if (codeMode) Check(guarded->invoke("cy_tools_execute", {{"code",
        "try { await tools.call('private.read', {}); } catch(e) { return e.code; }"}}, context)["result"] == "AccessDenied",
        "Script bypassed Registry policy");
    Check(sx::mcp::DomainName("shaderixel.document_info") == "document.info", "Domain name");
    Check(sx::mcp::DomainName("plugin.extraire") == "plugin.extraire", "Plugin category changed");
}

int main() {
    sx::mcp::TraceSession trace;
    CYMCP_INSIGHT_SCOPE("Shaderixel/GatewayTests");
    try {
        Check(sx::mcp::CodeModeAvailable() ==
#ifdef CYMCP_HAS_CODE_MODE
            true,
#else
            false,
#endif
            "Build capability does not match Code Mode default");
        Run(false);
#ifdef CYMCP_HAS_CODE_MODE
        Run(true);
#else
        ErrorCode("Unsupported", [] { sx::mcp::Tools(std::make_shared<Registry>(), std::make_shared<ResourceRegistry>(), {}, true); });
#endif
        std::cout << "Shaderixel gateway tests passed\n";
        return 0;
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}

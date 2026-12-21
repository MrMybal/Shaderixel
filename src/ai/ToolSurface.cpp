#include "ai/ToolSurface.h"
#include <cymcp/insight.hpp>
#ifdef CYMCP_HAS_CODE_MODE
#include <cymcp/code_mode.hpp>
#endif
#include <fstream>

namespace sx::mcp {
namespace {
std::string FileUri(const std::filesystem::path& file) {
    const auto path = std::filesystem::absolute(file).generic_u8string();
    std::string uri = path.starts_with(u8"/") ? "file://" : "file:///";
    constexpr char hex[] = "0123456789ABCDEF";
    for (const auto byte : path) {
        const auto c = static_cast<unsigned char>(byte);
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '/' || c == ':' || c == '-' || c == '_' || c == '.' || c == '~')
            uri += static_cast<char>(c);
        else { uri += '%'; uri += hex[c >> 4]; uri += hex[c & 15]; }
    }
    return uri;
}

void AddDocument(const std::filesystem::path& path, const char* uri, const char* title,
                 const std::shared_ptr<cymcp::ResourceRegistry>& resources) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) return;
    const auto size = std::filesystem::file_size(path);
    const auto modified = std::filesystem::last_write_time(path);
    cymcp::Resource resource;
    resource.uri = uri;
    resource.name = title;
    resource.mime_type = "text/markdown";
    resource.description = "Shipped offline application documentation; read only on request";
    resource.size = static_cast<size_t>(size);
    resource.read = [path, size, modified](size_t offset, size_t length, const cymcp::CallContext& context) {
        CYMCP_INSIGHT_SCOPE("Shaderixel/DocumentationRead");
        context.cancellation.check();
        const auto check = [&] {
            std::error_code sizeError, timeError;
            const auto currentSize = std::filesystem::file_size(path, sizeError);
            const auto currentTime = std::filesystem::last_write_time(path, timeError);
            if (sizeError || timeError || currentSize != size || currentTime != modified)
                throw cymcp::Error("ResourceChanged", "Documentation changed; restart Shaderixel before reading it");
        };
        check();
        if (offset >= size) return std::string{};
        const auto count = std::min(length, static_cast<size_t>(size - offset));
        std::ifstream input(path, std::ios::binary);
        input.seekg(static_cast<std::streamoff>(offset));
        std::string bytes(count, '\0');
        if (!input.read(bytes.data(), static_cast<std::streamsize>(count)))
            throw cymcp::Error("FileError", "Cannot read shipped documentation");
        check();
        context.cancellation.check();
        return bytes;
    };
    resources->add(std::move(resource));
}
}

bool CodeModeAvailable() {
#ifdef CYMCP_HAS_CODE_MODE
    return true;
#else
    return false;
#endif
}

std::string DomainName(const std::string& operation) {
    if (!operation.starts_with("shaderixel.")) return operation;
    auto name = operation.substr(std::string_view("shaderixel.").size());
    if (name.starts_with("character.")) return name;
    if (name == "render") return "render.image";
    if (name == "documents") return "document.list";
    if (name == "effects_list") return "effect.list";
    if (name == "actions_list") return "action.list";
    if (name == "undo" || name == "redo") return "history." + name;
    if (name == "fill" || name == "select") return "paint." + name;
    const auto separator = name.find('_');
    if (separator == std::string::npos) return "application." + name;
    name[separator] = '.';
    return name;
}

cymcp::ToolGatewayOptions Documentation(const std::filesystem::path& directory,
    const cymcp::Json& entries, const std::shared_ptr<cymcp::ResourceRegistry>& resources) {
    CYMCP_INSIGHT_SCOPE("Shaderixel/DocumentationIndex");
    cymcp::ToolGatewayOptions options;
    if (!entries.is_array()) throw cymcp::Error("InvalidConfiguration", "documentationEntries must be an array");
    if (entries.empty()) {
        cymcp::DocumentationLink guide;
        guide.id = "ai-guide"; guide.title = "Shaderixel assistant guide";
        guide.uri = "shaderixel://assistant/guide"; guide.kind = "ai";
        guide.format = "markdown"; guide.mime_type = "text/markdown"; guide.language = "en";
        options.documentation.push_back(guide);
        auto manual = guide;
        manual.id = "app-manual"; manual.title = "Shaderixel complete CyDoc manual";
        manual.uri = FileUri(directory / "Documentation.html") + "#/en/getting-started";
        manual.kind = "app"; manual.format = "cydoc"; manual.mime_type = "text/html";
        options.documentation.push_back(manual);
        for (const std::string language : {"en", "fr"}) {
            auto text = guide;
            text.id = "manual-text-" + language; text.title = "Shaderixel complete manual (" + language + ")";
            text.uri = "shaderixel://documentation/manual-" + language;
            text.kind = "app"; text.language = language;
            options.documentation.push_back(std::move(text));
        }
    } else {
        for (const auto& entry : entries) {
            cymcp::DocumentationLink link;
            link.id = entry.at("id").get<std::string>();
            link.title = entry.at("title").get<std::string>();
            link.uri = entry.at("uri").get<std::string>();
            link.kind = entry.value("kind", "app"); link.format = entry.value("format", "link");
            link.mime_type = entry.value("mime_type", ""); link.description = entry.value("description", "");
            link.language = entry.value("language", ""); link.version = entry.value("version", "");
            options.documentation.push_back(std::move(link));
        }
    }
    // Validate metadata before publishing any resources. This neither opens nor fetches links.
    cymcp::ToolGateway validation(std::make_shared<cymcp::Registry>(), options, resources);
    AddDocument(directory / "AssistantGuide.md", "shaderixel://assistant/guide", "Shaderixel assistant guide", resources);
    AddDocument(directory / "DocAI.md", "shaderixel://documentation/integration", "CyDoc integration guide", resources);
    AddDocument(directory / "Manual.en.md", "shaderixel://documentation/manual-en", "Shaderixel manual (en)", resources);
    AddDocument(directory / "Manual.fr.md", "shaderixel://documentation/manual-fr", "Shaderixel manual (fr)", resources);
    return options;
}

std::shared_ptr<const cymcp::Registry> Tools(std::shared_ptr<const cymcp::Registry> registry,
    std::shared_ptr<cymcp::ResourceRegistry> resources, cymcp::ToolGatewayOptions options, bool codeMode) {
    if (codeMode) {
#ifdef CYMCP_HAS_CODE_MODE
        cymcp::CodeModeOptions code;
        code.gateway = std::move(options);
        return cymcp::CodeModeGateway(std::move(registry), code, std::move(resources)).tools();
#else
        throw cymcp::Error("Unsupported", "Code Mode requires a build with CYMCP_BUILD_CODE_MODE=ON");
#endif
    }
    return cymcp::ToolGateway(std::move(registry), std::move(options), std::move(resources)).tools();
}
}

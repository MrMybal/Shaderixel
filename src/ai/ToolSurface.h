#pragma once
#include <cymcp/resources.hpp>

namespace sx::mcp {
bool CodeModeAvailable();
// Domain names supplement the stable shaderixel.* API, including its schemas.
std::string DomainName(const std::string& operation);

// Only application-owned files are registered. Custom index links never grant I/O.
// An empty entries array selects the shipped guide and CyDoc reader.
cymcp::ToolGatewayOptions Documentation(const std::filesystem::path& directory,
    const cymcp::Json& entries, const std::shared_ptr<cymcp::ResourceRegistry>& resources);

std::shared_ptr<const cymcp::Registry> Tools(std::shared_ptr<const cymcp::Registry> registry,
    std::shared_ptr<cymcp::ResourceRegistry> resources, cymcp::ToolGatewayOptions options,
    bool codeMode);
}

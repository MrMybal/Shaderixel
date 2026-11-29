#pragma once

#include <cymcp/core.hpp>
#include "core/AppPaths.h"
#include "core/Common.h"
#ifdef _WIN32
#include <windows.h>
#endif
#ifdef _WIN32
#include <shlobj.h>
#endif

namespace sx::mcplocal {

inline std::filesystem::path StateDirectory() {
#ifdef _WIN32
    const DWORD count = GetEnvironmentVariableW(L"SHADERIXEL_MCP_STATE_DIR", nullptr, 0);
    if (count != 0) {
        std::wstring value(count, L'\0');
        const DWORD length = GetEnvironmentVariableW(L"SHADERIXEL_MCP_STATE_DIR", value.data(), count);
        if (length == 0 || length >= count) throw cymcp::Error("InvalidConfiguration", "Invalid MCP state directory");
        value.resize(length);
        const std::filesystem::path path(value);
        if (!path.is_absolute()) throw cymcp::Error("InvalidConfiguration", "The MCP state directory must be absolute");
        return path;
    }
#else
    if(const char* value=getenv("SHADERIXEL_MCP_STATE_DIR")) {
        const auto path=Utf8Path(value);
        if(!path.is_absolute())throw cymcp::Error("InvalidConfiguration","The MCP state directory must be absolute");
        return path;
    }
#endif
    const auto directory = UserDataDirectory("Mcp");
    if (directory.empty()) throw cymcp::Error("FileError", "Windows LocalAppData is unavailable");
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(directory.data()), directory.size()));
}

inline std::filesystem::path ConnectionPath(unsigned long pid) {
    return StateDirectory() / ("instance-" + std::to_string(pid) + ".json");
}

}  // namespace sx::mcplocal

#include "ui/App.h"
#include "ai/Trace.h"

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>

namespace {
std::wstring QuoteArgument(const std::wstring& value) {
    std::wstring out = L"\"";
    size_t slashes = 0;
    for (auto c : value) {
        if (c == L'\\') { ++slashes; continue; }
        out.append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
        slashes = 0; out += c;
    }
    out.append(slashes * 2, L'\\');
    return out + L"\"";
}
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
#ifndef SX_VULKAN
    // CyInstaller relaunches the manifest's main executable. Forward its explicit
    // backend selection before starting the application or counting a startup.
    int argc = 0;
    auto argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool vulkan = false;
    for (int i = 1; argv && i + 1 < argc; ++i)
        if (std::wstring_view(argv[i]) == L"--cy-backend" && std::wstring_view(argv[i + 1]) == L"vulkan") vulkan = true;
    if (vulkan) {
        const auto exe = sx::ApplicationDirectory() / L"ShaderixelVk.exe";
        auto command = QuoteArgument(exe.wstring());
        for (int i = 1; i < argc; ++i) command += L" " + QuoteArgument(argv[i]);
        LocalFree(argv);
        STARTUPINFOW startup{sizeof(startup)};
        PROCESS_INFORMATION child{};
        if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                            nullptr, exe.parent_path().c_str(), &startup, &child)) {
            MessageBoxW(nullptr, L"Could not relaunch Vulkan. Repair Shaderixel with CyInstaller.", L"Shaderixel", MB_OK | MB_ICONERROR);
            return 1;
        }
        CloseHandle(child.hThread); CloseHandle(child.hProcess);
        return 0;
    }
    if (argv) LocalFree(argv);
#endif
    sx::mcp::TraceSession trace;
    CYMCP_INSIGHT_SCOPE("Shaderixel/Run");
    sx::App app;
    return app.Run();
}
#else
#include <signal.h>
#include <clocale>
int main() {
    std::setlocale(LC_CTYPE, "");
    signal(SIGPIPE, SIG_IGN);
    sx::mcp::TraceSession trace;
    CYMCP_INSIGHT_SCOPE("Shaderixel/Run");
    sx::App app;
    return app.Run();
}
#endif

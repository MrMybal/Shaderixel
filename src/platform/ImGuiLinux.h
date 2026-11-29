#pragma once
#include <SDL.h>
#include <imgui_impl_sdl2.h>
// Preserve the call sites shared with the Win32 front end.
inline void ImGui_ImplWin32_EnableDpiAwareness() { SDL_InitSubSystem(SDL_INIT_VIDEO | SDL_INIT_TIMER); }
inline float LinuxDpi(int display) {
    float dpi = 96.f;
    if (SDL_GetDisplayDPI(display, nullptr, &dpi, nullptr) != 0)
        return 1.f;
    return std::clamp(dpi / 96.f, 0.75f, 3.f);
}
inline int MonitorFromPoint(POINT, unsigned) { return 0; }
constexpr unsigned MONITOR_DEFAULTTOPRIMARY = 1;
inline float ImGui_ImplWin32_GetDpiScaleForMonitor(int display) { return LinuxDpi(display); }
inline float ImGui_ImplWin32_GetDpiScaleForHwnd(SDL_Window *w) { return LinuxDpi(SDL_GetWindowDisplayIndex(w)); }
inline bool ImGui_ImplWin32_Init(SDL_Window *w) {
    const bool ok = ImGui_ImplSDL2_InitForVulkan(w);
    if (!(ImGui::GetIO().BackendFlags & ImGuiBackendFlags_PlatformHasViewports))
        ImGui::GetIO().ConfigFlags &= ~ImGuiConfigFlags_ViewportsEnable;
    return ok;
}
inline void ImGui_ImplWin32_Shutdown() { ImGui_ImplSDL2_Shutdown(); }
inline void ImGui_ImplWin32_NewFrame() { ImGui_ImplSDL2_NewFrame(); }

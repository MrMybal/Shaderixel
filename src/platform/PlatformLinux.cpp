#include "platform/Platform.h"
#include <SDL.h>
#include <SDL_vulkan.h>
#include <imgui.h>
#include <imgui_impl_sdl2.h>
#include <dlfcn.h>
#include <spawn.h>
#include <sys/wait.h>
#include <fstream>
#include <sstream>
#include <csignal>

extern char **environ;
namespace {
HWND mainWindow = nullptr;
bool quitRequested = false, ignoreInput = false, screenCoordinates = false;
volatile std::sig_atomic_t closeSignal = 0;
void RequestClose(int) { closeSignal = 1; }
RECT titleDrag{};
std::vector<sx::PointerSample> samples;
sx::PointerSample lastSample{};
std::function<void(sx::u32, sx::u32)> resized;
std::function<void(const std::string &)> dropped;
float dropX = 0, dropY = 0;
SDL_HitTestResult HitTest(SDL_Window *, const SDL_Point *p, void *) {
    int w, h;
    SDL_GetWindowSize(mainWindow, &w, &h);
    const bool left = p->x < 6, right = p->x >= w - 6, top = p->y < 6, bottom = p->y >= h - 6;
    if (top)
        return left ? SDL_HITTEST_RESIZE_TOPLEFT : right ? SDL_HITTEST_RESIZE_TOPRIGHT : SDL_HITTEST_RESIZE_TOP;
    if (bottom)
        return left ? SDL_HITTEST_RESIZE_BOTTOMLEFT : right ? SDL_HITTEST_RESIZE_BOTTOMRIGHT : SDL_HITTEST_RESIZE_BOTTOM;
    if (left)
        return SDL_HITTEST_RESIZE_LEFT;
    if (right)
        return SDL_HITTEST_RESIZE_RIGHT;
    return p->x >= titleDrag.left && p->x < titleDrag.right && p->y >= titleDrag.top && p->y < titleDrag.bottom ? SDL_HITTEST_DRAGGABLE
                                                                                                                : SDL_HITTEST_NORMAL;
}
std::string Dialog(bool save, const wchar_t *filter, const wchar_t *ext) {
    std::vector<std::string> args = {"zenity", "--file-selection", "--title=Shaderixel"};
    if (save) {
        args.push_back("--save");
        args.push_back("--confirm-overwrite");
        if (ext)
            args.push_back("--filename=Untitled." + sx::Narrow(ext));
    }
    for (auto p = filter; p && *p;) {
        const auto name = sx::Narrow(p);
        p += wcslen(p) + 1;
        if (!*p)
            break;
        auto patterns = sx::Narrow(p);
        p += wcslen(p) + 1;
        std::replace(patterns.begin(), patterns.end(), ';', ' ');
        args.push_back("--file-filter=" + name + " | " + patterns);
    }
    std::vector<char *> argv;
    for (auto &a : args)
        argv.push_back(a.data());
    argv.push_back(nullptr);
    int fds[2];
    if (pipe(fds))
        return {};
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, fds[1], STDOUT_FILENO);
    posix_spawn_file_actions_addclose(&actions, fds[0]);
    posix_spawn_file_actions_addclose(&actions, fds[1]);
    pid_t pid;
    int error = posix_spawnp(&pid, "zenity", &actions, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    close(fds[1]);
    if (error) {
        close(fds[0]);
        MessageBoxW(mainWindow, L"Install zenity to use native file dialogs.", L"Shaderixel", MB_ICONERROR);
        return {};
    }
    std::string out;
    char buf[4096];
    ssize_t n;
    while ((n = read(fds[0], buf, sizeof(buf))) > 0)
        out.append(buf, n);
    close(fds[0]);
    int status;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
        return {};
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r'))
        out.pop_back();
    return out;
}
} // namespace
namespace sx::platform {
HWND CreateMainWindow(const wchar_t *title, int w, int h) {
    // CyInstaller's graceful close uses SIGTERM on Linux. Let the frame loop
    // offer the ordinary save/cancel dialog before exiting.
    std::signal(SIGTERM, RequestClose);
    std::signal(SIGINT, RequestClose);
    if (SDL_InitSubSystem(SDL_INIT_VIDEO | SDL_INIT_TIMER) != 0) {
        Log("SDL: %s", SDL_GetError());
        return nullptr;
    }
    mainWindow =
        SDL_CreateWindow(Narrow(title).c_str(), SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, w, h,
                         SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI | SDL_WINDOW_HIDDEN | SDL_WINDOW_BORDERLESS);
    if (mainWindow)
        SDL_SetWindowHitTest(mainWindow, HitTest, nullptr);
    else
        Log("SDL window: %s", SDL_GetError());
    return mainWindow;
}
void PollEvents() {
    if (closeSignal) {
        closeSignal = 0;
        quitRequested = true;
    }
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        if (ImGui::GetCurrentContext() && !ignoreInput)
            ImGui_ImplSDL2_ProcessEvent(&e);
        if (e.type == SDL_QUIT ||
            (e.type == SDL_WINDOWEVENT && e.window.windowID == SDL_GetWindowID(mainWindow) && e.window.event == SDL_WINDOWEVENT_CLOSE))
            quitRequested = true;
        if (e.type == SDL_WINDOWEVENT && e.window.windowID == SDL_GetWindowID(mainWindow) &&
            e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED && resized && e.window.data1 > 0 && e.window.data2 > 0) {
            int w, h;
            SDL_Vulkan_GetDrawableSize(mainWindow, &w, &h);
            resized(w, h);
        }
        if (e.type == SDL_DROPFILE) {
            int x, y;
            SDL_GetMouseState(&x, &y);
            dropX = x;
            dropY = y;
            if (dropped && !ignoreInput)
                dropped(e.drop.file);
            SDL_free(e.drop.file);
        }
        if (!ignoreInput && (e.type == SDL_MOUSEMOTION || e.type == SDL_MOUSEBUTTONDOWN || e.type == SDL_MOUSEBUTTONUP)) {
            int x, y;
            SDL_GetMouseState(&x, &y);
            if (screenCoordinates)
                SDL_GetGlobalMouseState(&x, &y);
            lastSample = {float(x), float(y), 1.f, false, false, 0, 0, 0, SDL_GetTicks64() / 1000.};
            samples.push_back(lastSample);
        }
    }
}
void SetTitleBarDragArea(RECT r) { titleDrag = r; }
std::vector<PointerSample> TakeSamples() {
    auto result = std::move(samples);
    samples.clear();
    return result;
}
float LastPressure() { return 1.f; }
bool PenActive() { return false; }
void SetIgnoreUserInput(bool b) { ignoreInput = b; }
const PointerSample &LastPenSample() { return lastSample; }
void SetScreenCoordinates(bool b) { screenCoordinates = b; }
bool SetTabletApi(TabletApi api) { return api == TabletApi::WindowsInk; }
TabletApi GetTabletApi() { return TabletApi::WindowsInk; }
bool WintabAvailable() { return false; }
std::string TabletStatus() { return "Linux SDL pointer input (mouse); pen pressure/tilt unavailable"; }
void SetResizeCallback(std::function<void(u32, u32)> f) { resized = std::move(f); }
void SetDropCallback(std::function<void(const std::string &)> f) { dropped = std::move(f); }
void LastDropPos(float &x, float &y) {
    x = dropX;
    y = dropY;
}
bool IsQuitRequested() { return quitRequested; }
void ClearQuitRequest() { quitRequested = false; }
std::string OpenFileDialog(HWND, const wchar_t *filter) { return Dialog(false, filter, nullptr); }
std::string SaveFileDialog(HWND, const wchar_t *filter, const wchar_t *ext) { return Dialog(true, filter, ext); }
void SetTitle(HWND w, const std::string &title) { SDL_SetWindowTitle(w, title.c_str()); }
} // namespace sx::platform
BOOL GetClientRect(HWND w, RECT *r) {
    int x, y;
    SDL_Vulkan_GetDrawableSize(w, &x, &y);
    *r = {0, 0, x, y};
    return TRUE;
}
BOOL GetCursorPos(POINT *p) {
    int x, y;
    SDL_GetGlobalMouseState(&x, &y);
    *p = {x, y};
    return TRUE;
}
BOOL SetCursorPos(int x, int y) { return SDL_WarpMouseGlobal(x, y) == 0; }
BOOL ClientToScreen(HWND w, POINT *p) {
    int x, y;
    SDL_GetWindowPosition(w, &x, &y);
    p->x += x;
    p->y += y;
    return TRUE;
}
BOOL IsIconic(HWND w) { return (SDL_GetWindowFlags(w) & SDL_WINDOW_MINIMIZED) != 0; }
BOOL IsZoomed(HWND w) { return (SDL_GetWindowFlags(w) & SDL_WINDOW_MAXIMIZED) != 0; }
BOOL ShowWindow(HWND w, int state) {
    if (state == SW_HIDE)
        SDL_HideWindow(w);
    else {
        SDL_ShowWindow(w);
        if (state == SW_SHOWMAXIMIZED)
            SDL_MaximizeWindow(w);
        if (state == SW_RESTORE)
            SDL_RestoreWindow(w);
    }
    return TRUE;
}
BOOL SetForegroundWindow(HWND w) {
    SDL_RaiseWindow(w);
    return TRUE;
}
BOOL SetWindowPos(HWND w, HWND, int x, int y, int width, int height, unsigned) {
    SDL_SetWindowPosition(w, x, y);
    SDL_SetWindowSize(w, width, height);
    return TRUE;
}
BOOL SystemParametersInfoW(unsigned, unsigned, RECT *r, unsigned) {
    SDL_Rect b{0, 0, 1600, 960};
    SDL_GetDisplayUsableBounds(0, &b);
    *r = {b.x, b.y, b.x + b.w, b.y + b.h};
    return TRUE;
}
BOOL PostMessageW(HWND w, unsigned message, WPARAM command, LPARAM) {
    if (message == WM_CLOSE || (message == WM_SYSCOMMAND && command == SC_CLOSE))
        quitRequested = true;
    else if (command == SC_MINIMIZE)
        SDL_MinimizeWindow(w);
    else if (command == SC_MAXIMIZE)
        SDL_MaximizeWindow(w);
    else if (command == SC_RESTORE)
        SDL_RestoreWindow(w);
    return TRUE;
}
int MessageBoxW(HWND w, const wchar_t *text, const wchar_t *title, unsigned) {
    sx::Log("%s: %s", sx::Narrow(title).c_str(), sx::Narrow(text).c_str());
    return SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, sx::Narrow(title).c_str(), sx::Narrow(text).c_str(), w);
}
intptr_t ShellExecuteW(HWND, const wchar_t *, const wchar_t *file, const wchar_t *parameters, const wchar_t *, int) {
    std::string target = sx::Narrow(file);
    if (target == "explorer.exe" && parameters) {
        target = sx::Narrow(parameters);
        auto first = target.find('"'), last = target.rfind('"');
        if (first != target.npos && last > first)
            target = target.substr(first + 1, last - first - 1);
        if (!std::filesystem::is_directory(sx::Utf8Path(target)))
            target = sx::Utf8Path(target).parent_path().string();
    }
    char *argv[] = {const_cast<char *>("xdg-open"), target.data(), nullptr};
    pid_t pid;
    int result = posix_spawnp(&pid, "xdg-open", nullptr, nullptr, argv, environ);
    if (!result)
        std::thread([pid] {
            int status;
            while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
            }
        }).detach();
    return result ? 0 : 33;
}
HMODULE LoadLibraryExW(const char *p, void *, unsigned) { return dlopen(p, RTLD_NOW | RTLD_LOCAL); }
intptr_t ShellExecuteW(HWND owner, const wchar_t *verb, const char *file, const wchar_t *args, const wchar_t *cwd, int show) {
    return ShellExecuteW(owner, verb, sx::Widen(file).c_str(), args, cwd, show);
}
HMODULE LoadLibraryExW(const wchar_t *p, void *x, unsigned f) { return LoadLibraryExW(sx::Narrow(p).c_str(), x, f); }
void *GetProcAddress(HMODULE m, const char *p) { return dlsym(m, p); }
BOOL FreeLibrary(HMODULE m) { return dlclose(m) == 0; }
std::string LinuxKnownFolder(int id) {
    const char *home = getenv("HOME");
    if (!home)
        return {};
    const char *names[] = {"", "PICTURES", "DOCUMENTS", "DESKTOP", "DOWNLOAD"};
    const char *defaults[] = {"", "Pictures", "Documents", "Desktop", "Downloads"};
    std::filesystem::path config = getenv("XDG_CONFIG_HOME") ? getenv("XDG_CONFIG_HOME") : std::string(home) + "/.config";
    std::ifstream f(config / "user-dirs.dirs");
    std::string line, key = "XDG_" + std::string(names[id]) + "_DIR=\"";
    while (std::getline(f, line))
        if (line.starts_with(key) && line.ends_with('"')) {
            auto value = line.substr(key.size(), line.size() - key.size() - 1);
            if (value.starts_with("$HOME"))
                value.replace(0, 5, home);
            if (std::filesystem::path(value).is_absolute())
                return value;
        }
    return std::string(home) + "/" + defaults[id];
}

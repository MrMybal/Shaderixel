#include "platform/Splash.h"
#include "core/AppPaths.h"
#include "core/Common.h"
#include <SDL.h>
#include <stb_image.h>
#include <stb_image_write.h>
namespace sx::splash {
namespace {
SDL_Window *window = nullptr;
SDL_Surface *logo = nullptr;
std::string version;
void Draw(SDL_Surface *surface, float progress) {
    SDL_FillRect(surface, nullptr, SDL_MapRGB(surface->format, 24, 27, 34));
    if (logo) {
        SDL_Rect r{80, 20, 240, 240};
        SDL_BlitScaled(logo, nullptr, surface, &r);
    }
    SDL_Rect track{40, 280, 320, 6}, bar{40, 280, int(320 * std::clamp(progress, 0.f, 1.f)), 6};
    SDL_FillRect(surface, &track, SDL_MapRGB(surface->format, 55, 60, 70));
    SDL_FillRect(surface, &bar, SDL_MapRGB(surface->format, 66, 161, 235));
}
void LoadLogo() {
    if (logo)
        return;
    auto path = ApplicationDirectory() / "logo.png";
    int w, h, n;
    auto px = stbi_load(PathUtf8(path).c_str(), &w, &h, &n, 4);
    if (px) {
        auto src = SDL_CreateRGBSurfaceWithFormatFrom(px, w, h, 32, w * 4, SDL_PIXELFORMAT_RGBA32);
        logo = SDL_ConvertSurfaceFormat(src, SDL_PIXELFORMAT_RGBA32, 0);
        SDL_FreeSurface(src);
        stbi_image_free(px);
    }
}
} // namespace
void Show(const char *v) {
    if (window)
        return;
    SDL_InitSubSystem(SDL_INIT_VIDEO);
    version = v;
    LoadLogo();
    window = SDL_CreateWindow(("Shaderixel " + version).c_str(), SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 400, 310,
                              SDL_WINDOW_BORDERLESS | SDL_WINDOW_ALWAYS_ON_TOP);
    Step(0, "Loading");
}
void Step(float progress, const std::string &text) {
    if (!window)
        return;
    SDL_SetWindowTitle(window, ("Shaderixel " + version + " - " + text).c_str());
    auto surface = SDL_GetWindowSurface(window);
    if (surface) {
        Draw(surface, progress);
        SDL_UpdateWindowSurface(window);
    }
}
void Close() {
    if (window)
        SDL_DestroyWindow(window);
    window = nullptr;
    if (logo)
        SDL_FreeSurface(logo);
    logo = nullptr;
}
bool Active() { return window != nullptr; }
bool SavePng(const std::string &path, float progress, const std::string &, const char *) {
    LoadLogo();
    auto surface = SDL_CreateRGBSurfaceWithFormat(0, 400, 310, 32, SDL_PIXELFORMAT_RGBA32);
    if (!surface)
        return false;
    Draw(surface, progress);
    bool ok = stbi_write_png(path.c_str(), surface->w, surface->h, 4, surface->pixels, surface->pitch) != 0;
    SDL_FreeSurface(surface);
    return ok;
}
} // namespace sx::splash

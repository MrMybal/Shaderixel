#include "io/ColorMgmt.h"
#include "core/AppPaths.h"
#include <lcms2.h>
#include <memory>
#include <mutex>
#include <cstdlib>

namespace sx::color {
namespace {
using Profile = std::unique_ptr<std::remove_pointer_t<cmsHPROFILE>, decltype(&cmsCloseProfile)>;
Profile Open(const std::string &path) {
    return Profile(path.empty() ? cmsCreate_sRGBProfile() : cmsOpenProfileFromFile(path.c_str(), "r"), cmsCloseProfile);
}
std::string Name(cmsHPROFILE p) {
    char name[1024]{};
    cmsGetProfileInfoASCII(p, cmsInfoDescription, "en", "US", name, sizeof(name));
    return name;
}
} // namespace
std::string UserProfileDir() { return PathUtf8(AppPaths().data / "profiles"); }
std::string SrgbPath() {
    static std::mutex mutex;
    std::lock_guard lock(mutex);
    auto path = Utf8Path(UserProfileDir()) / "sRGB.icc";
    if (!std::filesystem::exists(path)) {
        std::filesystem::create_directories(path.parent_path());
        auto p = Open("");
        if (!p || !cmsSaveProfileToFile(p.get(), path.c_str()))
            return {};
    }
    return PathUtf8(path);
}
const std::vector<ProfileInfo> &Profiles(bool rescan) {
    static std::vector<ProfileInfo> profiles;
    static bool loaded = false;
    if (loaded && !rescan)
        return profiles;
    loaded = true;
    profiles.clear();
    SrgbPath();
    std::vector<std::filesystem::path> dirs = {Utf8Path(UserProfileDir()), "/usr/share/color/icc", "/usr/local/share/color/icc",
                                               "/var/lib/colord/icc"};
    if (const char *h = getenv("HOME"))
        dirs.emplace_back(std::string(h) + "/.local/share/icc");
    for (auto &dir : dirs) {
        std::error_code ec;
        for (auto &e : std::filesystem::recursive_directory_iterator(dir, std::filesystem::directory_options::skip_permission_denied, ec)) {
            auto ext = e.path().extension().string();
            for (auto &c : ext)
                c = tolower((unsigned char)c);
            if (ext != ".icc" && ext != ".icm")
                continue;
            auto p = Open(PathUtf8(e.path()));
            if (!p)
                continue;
            auto space = cmsGetColorSpace(p.get());
            profiles.push_back(
                {PathUtf8(e.path()), Name(p.get()), space == cmsSigRgbData, space == cmsSigCmykData, space == cmsSigGrayData});
        }
    }
    return profiles;
}
std::string DefaultCmykPath() {
    for (auto &p : Profiles())
        if (p.cmyk)
            return p.path;
    return {};
}
std::string MonitorPath(void *) {
    const char *p = getenv("SX_MONITOR_ICC");
    return p && std::filesystem::is_regular_file(Utf8Path(p)) ? p : "";
}
std::string ProfileName(const std::string &path) {
    auto p = Open(path);
    return p ? Name(p.get()) : "";
}
bool TransformRgb(const std::vector<std::string> &chain, int intent, const float *rgb, size_t count, float *out, std::vector<u8> *gamut) {
    if (chain.empty()) {
        std::copy(rgb, rgb + count * 3, out);
        if (gamut)
            gamut->assign(count, 0);
        return true;
    }
    std::vector<Profile> owned;
    std::vector<cmsHPROFILE> profiles;
    for (auto &name : chain) {
        owned.push_back(Open(name));
        if (!owned.back())
            return false;
        profiles.push_back(owned.back().get());
    }
    if (profiles.size() == 1) {
        owned.push_back(Open(""));
        profiles.push_back(owned.back().get());
    }
    auto transform = cmsCreateMultiprofileTransform(profiles.data(), profiles.size(), TYPE_RGB_FLT, TYPE_RGB_FLT, intent,
                                                    cmsFLAGS_BLACKPOINTCOMPENSATION);
    if (!transform)
        return false;
    for (size_t i = 0; i < count; i += 65536)
        cmsDoTransform(transform, rgb + i * 3, out + i * 3, std::min<size_t>(count - i, 65536));
    cmsDeleteTransform(transform);
    if (gamut) {
        gamut->assign(count, 0);
        if (chain.size() > 1) {
            // Round-trip the proof space, as on Windows, without global alarm colours.
            std::vector<std::string> roundtrip = {chain.front(), chain[1], chain.front()};
            std::vector<float> proof(count * 3);
            if (TransformRgb(roundtrip, Relative, rgb, count, proof.data(), nullptr))
                for (size_t i = 0; i < count; ++i) {
                    auto a = SrgbToLab({rgb[i * 3], rgb[i * 3 + 1], rgb[i * 3 + 2], 1}),
                         b = SrgbToLab({proof[i * 3], proof[i * 3 + 1], proof[i * 3 + 2], 1});
                    (*gamut)[i] = (std::abs(a.x - b.x) + std::abs(a.y - b.y) + std::abs(a.z - b.z)) > 5.f;
                }
        }
    }
    return true;
}
bool RgbToCmyk(const std::string &rgbProfile, const std::string &cmykProfile, int intent, const u8 *rgb, size_t count, u8 *cmyk) {
    auto a = Open(rgbProfile), b = Open(cmykProfile);
    if (!a || !b || cmykProfile.empty())
        return false;
    auto t = cmsCreateTransform(a.get(), TYPE_RGB_8, b.get(), TYPE_CMYK_8, intent, cmsFLAGS_BLACKPOINTCOMPENSATION);
    if (!t)
        return false;
    for (size_t i = 0; i < count; i += 65536)
        cmsDoTransform(t, rgb + i * 3, cmyk + i * 4, std::min<size_t>(count - i, 65536));
    cmsDeleteTransform(t);
    return true;
}
bool CmykToRgb(const std::string &cmykProfile, const std::string &rgbProfile, int intent, const u8 *cmyk, size_t count, u8 *rgb) {
    auto a = Open(cmykProfile), b = Open(rgbProfile);
    if (!a || !b || cmykProfile.empty())
        return false;
    auto t = cmsCreateTransform(a.get(), TYPE_CMYK_8, b.get(), TYPE_RGB_8, intent, cmsFLAGS_BLACKPOINTCOMPENSATION);
    if (!t)
        return false;
    for (size_t i = 0; i < count; i += 65536)
        cmsDoTransform(t, cmyk + i * 4, rgb + i * 3, std::min<size_t>(count - i, 65536));
    cmsDeleteTransform(t);
    return true;
}
bool BuildLut(const std::vector<std::string> &chain, int intent, int n, bool gamutCheck, std::vector<float> &rgba) {
    if (n < 2 || n > 256)
        return false;
    const size_t count = size_t(n) * n * n;
    std::vector<float> in(count * 3), out(count * 3);
    size_t i = 0;
    for (int b = 0; b < n; ++b)
        for (int g = 0; g < n; ++g)
            for (int r = 0; r < n; ++r) {
                in[i++] = r / float(n - 1);
                in[i++] = g / float(n - 1);
                in[i++] = b / float(n - 1);
            }
    std::vector<u8> gamut;
    if (!TransformRgb(chain, intent, in.data(), count, out.data(), gamutCheck ? &gamut : nullptr))
        return false;
    rgba.resize(count * 4);
    for (i = 0; i < count; ++i) {
        for (int c = 0; c < 3; ++c)
            rgba[i * 4 + c] = out[i * 3 + c];
        rgba[i * 4 + 3] = gamutCheck && gamut[i] ? 0.f : 1.f;
    }
    return true;
}
} // namespace sx::color

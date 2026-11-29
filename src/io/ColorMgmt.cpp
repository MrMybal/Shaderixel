// Color management through the Windows color system (ICM / mscms).
#include "io/ColorMgmt.h"

#include <windows.h>
#include <icm.h>
#include <stb_image.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>

#pragma comment(lib, "mscms.lib")

namespace sx::color {

namespace {

std::string ExeDirectory() {
    wchar_t buf[MAX_PATH] = L"";
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    return PathUtf8(std::filesystem::path(buf).parent_path());
}

std::string ColorDir() {
    wchar_t buf[MAX_PATH] = L"";
    DWORD size = sizeof(buf);
    if (!GetColorDirectoryW(nullptr, buf, &size)) return "";
    return Narrow(buf);
}

u32 BE32(const u8* p) { return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }

// Profile class / color space read from the file header (bytes 12..19).
bool ReadHeader(const std::string& path, u32& cls, u32& space) {
    std::ifstream f(Utf8Path(path), std::ios::binary);
    u8 h[24] = {};
    if (!f.read((char*)h, sizeof(h))) return false;
    cls = BE32(h + 12);
    space = BE32(h + 16);
    return BE32(h + 0) > 128;
}

struct Profile {
    HPROFILE h = nullptr;
    ~Profile() { if (h) CloseColorProfile(h); }
};

HPROFILE OpenProfile(const std::string& path) {
    std::wstring w = Widen(path.empty() ? SrgbPath() : path);
    PROFILE p = {};
    p.dwType = PROFILE_FILENAME;
    p.pProfileData = (PVOID)w.c_str();
    p.cbDataSize = (DWORD)((w.size() + 1) * sizeof(wchar_t));
    return OpenColorProfileW(&p, PROFILE_READ, FILE_SHARE_READ, OPEN_EXISTING);
}

// Transforms are cached by chain + intent + flags (creation is the expensive part).
std::mutex gMutex;
std::map<std::string, HTRANSFORM> gTransforms;

HTRANSFORM GetTransform(const std::vector<std::string>& chain, int intent, DWORD flags) {
    std::string key;
    for (auto& c : chain) key += (c.empty() ? SrgbPath() : c) + "|";
    key += std::to_string(intent) + "|" + std::to_string(flags);
    auto it = gTransforms.find(key);
    if (it != gTransforms.end()) return it->second;
    std::vector<Profile> profs(chain.size());
    std::vector<HPROFILE> hs;
    for (size_t i = 0; i < chain.size(); ++i) {
        profs[i].h = OpenProfile(chain[i]);
        if (!profs[i].h) {
            Log("ICC: cannot open %s", chain[i].c_str());
            return nullptr;
        }
        hs.push_back(profs[i].h);
    }
    // One intent per profile (the call rejects nProfiles - 1 for longer chains).
    std::vector<DWORD> intents(chain.size(), (DWORD)intent);
    HTRANSFORM t = CreateMultiProfileTransform(hs.data(), (DWORD)hs.size(), intents.data(), (DWORD)intents.size(), flags, INDEX_DONT_CARE);
    if (!t) t = CreateMultiProfileTransform(hs.data(), (DWORD)hs.size(), intents.data(), 1, flags, INDEX_DONT_CARE);
    if (!t) Log("ICC: transform failed (%lu) for %s", GetLastError(), key.c_str());
    gTransforms[key] = t;
    return t;
}

}  // namespace

std::string SrgbPath() {
    static std::string p = [] {
        wchar_t buf[MAX_PATH] = L"";
        DWORD size = sizeof(buf);
        if (GetStandardColorSpaceProfileW(nullptr, LCS_sRGB, buf, &size)) return Narrow(buf);
        return ColorDir() + "\\sRGB Color Space Profile.icm";
    }();
    return p;
}

std::string UserProfileDir() { return ExeDirectory() + "/profiles"; }

const std::vector<ProfileInfo>& Profiles(bool rescan) {
    static std::vector<ProfileInfo> list;
    static bool scanned = false;
    if (scanned && !rescan) return list;
    scanned = true;
    list.clear();
    std::error_code ec;
    for (const std::string& dir : {ColorDir(), UserProfileDir()}) {
        if (dir.empty()) continue;
        for (auto& e : std::filesystem::directory_iterator(Utf8Path(dir), ec)) {
            std::string ext = PathUtf8(e.path().extension());
            for (auto& c : ext) c = (char)tolower((unsigned char)c);
            if (ext != ".icc" && ext != ".icm") continue;
            ProfileInfo pi;
            pi.path = PathUtf8(e.path());
            pi.name = PathUtf8(e.path().stem());
            u32 cls = 0, space = 0;
            if (!ReadHeader(pi.path, cls, space)) continue;
            pi.rgb = space == 'RGB ';
            pi.cmyk = space == 'CMYK';
            pi.gray = space == 'GRAY';
            if (cls == 'link' || cls == 'abst' || cls == 'nmcl') continue;
            if (pi.rgb || pi.cmyk || pi.gray) list.push_back(pi);
        }
    }
    std::sort(list.begin(), list.end(), [](auto& a, auto& b) { return a.name < b.name; });
    return list;
}

std::string DefaultCmykPath() {
    std::string first;
    for (auto& p : Profiles()) {
        if (!p.cmyk) continue;
        if (first.empty()) first = p.path;
        std::string n = p.name;
        for (auto& c : n) c = (char)tolower((unsigned char)c);
        if (n.find("swop") != std::string::npos || n.find("fogra") != std::string::npos) return p.path;
    }
    return first;
}

std::string MonitorPath(void* hwnd) {
    HDC dc = GetDC((HWND)hwnd);
    wchar_t buf[MAX_PATH] = L"";
    DWORD size = MAX_PATH;
    BOOL ok = GetICMProfileW(dc, &size, buf);
    ReleaseDC((HWND)hwnd, dc);
    if (!ok) return "";
    std::string p = Narrow(buf);
    return std::filesystem::path(buf).filename() == std::filesystem::path(SrgbPath()).filename() ? "" : p;
}

std::string ProfileName(const std::string& path) {
    if (path.empty()) return "sRGB IEC61966-2.1";
    return PathUtf8(Utf8Path(path).stem());
}

bool TransformRgb(const std::vector<std::string>& chain, int intent, const float* rgb, size_t count, float* out, std::vector<u8>* gamut) {
    std::lock_guard lock(gMutex);
    if (chain.size() < 2) return false;
    HTRANSFORM t = GetTransform(chain, intent, BEST_MODE);
    if (!t) return false;
    // 16 bits per channel, R G B order (BM_16b_RGB).
    std::vector<u16> src(count * 3), dst(count * 3);
    // The ICM triplet formats are stored B, G, R in memory: swap on the way in and out.
    for (size_t i = 0; i < count; ++i)
        for (int k = 0; k < 3; ++k) src[i * 3 + 2 - k] = (u16)std::lround(std::clamp(rgb[i * 3 + k], 0.0f, 1.0f) * 65535.0f);
    if (!TranslateBitmapBits(t, src.data(), BM_16b_RGB, (DWORD)count, 1, 0, dst.data(), BM_16b_RGB, 0, nullptr, 0)) {
        Log("ICC: TranslateBitmapBits failed (%lu)", GetLastError());
        return false;
    }
    for (size_t i = 0; i < count; ++i)
        for (int k = 0; k < 3; ++k) out[i * 3 + k] = dst[i * 3 + 2 - k] / 65535.0f;
    if (gamut) {
        gamut->assign(count, 0);
        HTRANSFORM g = GetTransform({chain[0], chain[1]}, intent, BEST_MODE | ENABLE_GAMUT_CHECKING);
        if (g) {
            // CheckBitmapBits works on 8-bit RGB triplets.
            std::vector<u8> s8(count * 3);
            for (size_t i = 0; i < count * 3; ++i) s8[i] = (u8)(src[i] >> 8);
            CheckBitmapBits(g, s8.data(), BM_RGBTRIPLETS, (DWORD)count, 1, 0, gamut->data(), nullptr, 0);
        }
    }
    return true;
}

bool RgbToCmyk(const std::string& rgbProfile, const std::string& cmykProfile, int intent, const u8* rgb, size_t count, u8* cmyk) {
    std::lock_guard lock(gMutex);
    HTRANSFORM t = GetTransform({rgbProfile, cmykProfile}, intent, BEST_MODE);
    if (!t) return false;
    // Memory order: triplets B G R, CMYK quads K Y M C.
    std::vector<u8> bgr(count * 3), kymc(count * 4);
    for (size_t i = 0; i < count; ++i) for (int k = 0; k < 3; ++k) bgr[i * 3 + 2 - k] = rgb[i * 3 + k];
    if (!TranslateBitmapBits(t, bgr.data(), BM_RGBTRIPLETS, (DWORD)count, 1, 0, kymc.data(), BM_CMYKQUADS, 0, nullptr, 0)) return false;
    for (size_t i = 0; i < count; ++i) for (int k = 0; k < 4; ++k) cmyk[i * 4 + k] = kymc[i * 4 + 3 - k];
    return true;
}

bool CmykToRgb(const std::string& cmykProfile, const std::string& rgbProfile, int intent, const u8* cmyk, size_t count, u8* rgb) {
    std::lock_guard lock(gMutex);
    HTRANSFORM t = GetTransform({cmykProfile, rgbProfile}, intent, BEST_MODE);
    if (!t) return false;
    std::vector<u8> bgr(count * 3), kymc(count * 4);
    for (size_t i = 0; i < count; ++i) for (int k = 0; k < 4; ++k) kymc[i * 4 + 3 - k] = cmyk[i * 4 + k];
    if (!TranslateBitmapBits(t, kymc.data(), BM_CMYKQUADS, (DWORD)count, 1, 0, bgr.data(), BM_RGBTRIPLETS, 0, nullptr, 0)) return false;
    for (size_t i = 0; i < count; ++i) for (int k = 0; k < 3; ++k) rgb[i * 3 + k] = bgr[i * 3 + 2 - k];
    return true;
}

bool BuildLut(const std::vector<std::string>& chain, int intent, int n, bool gamutCheck, std::vector<float>& rgba) {
    const size_t count = (size_t)n * n * n;
    std::vector<float> in(count * 3), out(count * 3);
    for (int b = 0; b < n; ++b)
        for (int g = 0; g < n; ++g)
            for (int r = 0; r < n; ++r) {
                size_t i = ((size_t)b * n + g) * n + r;
                in[i * 3] = r / float(n - 1);
                in[i * 3 + 1] = g / float(n - 1);
                in[i * 3 + 2] = b / float(n - 1);
            }
    std::vector<u8> gamut;
    if (!TransformRgb(chain, intent, in.data(), count, out.data())) return false;
    if (gamutCheck && chain.size() >= 2) {
        // Out of gamut: the colorimetric round trip through the proofing space moves the color
        // (Delta E > 12 once both whites are matched; generic profiles such as RSWOP have no gamut
        // tag, and their round trips drift by a few units on reproducible colors).
        std::vector<float> rt(count * 3);
        if (TransformRgb({chain[0], chain[1], chain[0]}, Relative, in.data(), count, rt.data())) {
            const size_t w = count - 1;  // grid corner (1, 1, 1)
            float wr = std::max(rt[w * 3], 0.01f), wg = std::max(rt[w * 3 + 1], 0.01f), wb = std::max(rt[w * 3 + 2], 0.01f);
            gamut.resize(count);
            for (size_t i = 0; i < count; ++i) {
                float4 a = SrgbToLab({in[i * 3], in[i * 3 + 1], in[i * 3 + 2], 1});
                float4 b = SrgbToLab({std::min(rt[i * 3] / wr, 1.0f), std::min(rt[i * 3 + 1] / wg, 1.0f), std::min(rt[i * 3 + 2] / wb, 1.0f), 1});
                float de = std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) + (a.z - b.z) * (a.z - b.z));
                gamut[i] = de > 12.0f ? 255 : 0;
            }
        }
    }
    rgba.resize(count * 4);
    for (size_t i = 0; i < count; ++i) {
        rgba[i * 4] = out[i * 3];
        rgba[i * 4 + 1] = out[i * 3 + 1];
        rgba[i * 4 + 2] = out[i * 3 + 2];
        rgba[i * 4 + 3] = gamut.empty() || gamut[i] < 8 ? 1.0f : 0.0f;
    }
    return true;
}


} // namespace sx::color

// Shared colour math and ICC/TIFF container I/O (all platforms).
#include "io/ColorMgmt.h"
#include "core/Deflate.h"
#include <stb_image.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
namespace sx::color {
namespace { u32 BE32(const u8* p) {return (u32)p[0]<<24|(u32)p[1]<<16|(u32)p[2]<<8|p[3];} }
// ------------------------------------------------------------------ Lab

namespace {
float ToLin(float c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }
float ToSrgb(float c) { return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(std::max(c, 0.0f), 1 / 2.4f) - 0.055f; }
// sRGB (D65) -> XYZ D50 (Bradford), and the inverse.
const float kToXyz[9] = {0.4360747f, 0.3850649f, 0.1430804f, 0.2225045f, 0.7168786f, 0.0606169f, 0.0139322f, 0.0971045f, 0.7141733f};
const float kToRgb[9] = {3.1338561f, -1.6168667f, -0.4906146f, -0.9787684f, 1.9161415f, 0.0334540f, 0.0719453f, -0.2289914f, 1.4052427f};
const float kWhite[3] = {0.9642f, 1.0f, 0.8251f};
float F(float t) { return t > 216.0f / 24389.0f ? std::cbrt(t) : (24389.0f / 27.0f * t + 16) / 116.0f; }
float Finv(float f) { float t = f * f * f; return t > 216.0f / 24389.0f ? t : (116 * f - 16) / (24389.0f / 27.0f); }
}  // namespace

float4 SrgbToLab(float4 s) {
    float l[3] = {ToLin(s.x), ToLin(s.y), ToLin(s.z)};
    float xyz[3];
    for (int i = 0; i < 3; ++i) xyz[i] = (kToXyz[i * 3] * l[0] + kToXyz[i * 3 + 1] * l[1] + kToXyz[i * 3 + 2] * l[2]) / kWhite[i];
    float fx = F(xyz[0]), fy = F(xyz[1]), fz = F(xyz[2]);
    return {116 * fy - 16, 500 * (fx - fy), 200 * (fy - fz), 1};
}

float4 LabToSrgb(float4 lab) {
    float fy = (lab.x + 16) / 116, fx = fy + lab.y / 500, fz = fy - lab.z / 200;
    float xyz[3] = {Finv(fx) * kWhite[0], Finv(fy) * kWhite[1], Finv(fz) * kWhite[2]};
    float r[3];
    for (int i = 0; i < 3; ++i) r[i] = std::clamp(ToSrgb(kToRgb[i * 3] * xyz[0] + kToRgb[i * 3 + 1] * xyz[1] + kToRgb[i * 3 + 2] * xyz[2]), 0.0f, 1.0f);
    return {r[0], r[1], r[2], 1};
}

// ------------------------------------------------------------------ embedded profiles

std::vector<u8> ReadEmbeddedIcc(const std::string& path) {
    std::ifstream f(Utf8Path(path), std::ios::binary);
    std::vector<u8> d((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    std::vector<u8> icc;
    if (d.size() > 8 && d[0] == 0x89 && d[1] == 'P' && d[2] == 'N' && d[3] == 'G') {
        // PNG: iCCP = name \0 method(0) zlib data.
        size_t p = 8;
        while (p + 12 <= d.size()) {
            u32 len = BE32(&d[p]);
            if (p + 12 + len > d.size()) break;
            if (!memcmp(&d[p + 4], "iCCP", 4)) {
                const u8* c = &d[p + 8];
                size_t nameLen = strnlen((const char*)c, std::min<size_t>(len, 80));
                if (nameLen + 2 <= len) {
                    int outLen = 0;
                    char* out = stbi_zlib_decode_malloc((const char*)c + nameLen + 2, (int)(len - nameLen - 2), &outLen);
                    if (out) {
                        icc.assign(out, out + outLen);
                        free(out);
                    }
                }
                break;
            }
            if (!memcmp(&d[p + 4], "IDAT", 4)) break;
            p += 12 + len;
        }
    } else if (d.size() > 4 && d[0] == 0xFF && d[1] == 0xD8) {
        // JPEG: APP2 "ICC_PROFILE\0" seq count data, possibly split.
        std::map<int, std::vector<u8>> parts;
        size_t p = 2;
        while (p + 4 <= d.size() && d[p] == 0xFF) {
            u8 m = d[p + 1];
            if (m == 0xDA || m == 0xD9) break;
            u32 len = (u32)d[p + 2] << 8 | d[p + 3];
            if (m == 0xE2 && len > 16 && p + 2 + len <= d.size() && !memcmp(&d[p + 4], "ICC_PROFILE", 12)) {
                int seq = d[p + 16];
                parts[seq].assign(d.begin() + p + 18, d.begin() + p + 2 + len);
            }
            p += 2 + len;
        }
        for (auto& [k, v] : parts) icc.insert(icc.end(), v.begin(), v.end());
    }
    return icc;
}

std::vector<u8> ReadProfile(const std::string& path) {
    std::ifstream f(Utf8Path(path), std::ios::binary);
    std::vector<u8> icc((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (icc.size() < 132 || memcmp(&icc[36], "acsp", 4)) icc.clear();
    return icc;
}

std::string WithIcc(std::string file, const std::vector<u8>& icc) {
    if (icc.empty()) return file;
    auto be = [](std::string& to, u32 v, int bytes) { while (bytes--) to += (char)(v >> (bytes * 8)); };
    std::string add;
    if (file.size() > 33 && !file.compare(1, 3, "PNG")) {
        // One iCCP chunk, right after the header.
        std::string body = "iCCPICC profile";
        body.append(2, '\0');  // end of the name, then the method: deflate
        const std::vector<u8> z = deflate::ZlibCompress(icc.data(), icc.size());
        body.append((const char*)z.data(), z.size());
        u32 crc = ~0u;
        for (const char c : body) {
            crc ^= (u8)c;
            for (int k = 0; k < 8; ++k) crc = crc >> 1 ^ (crc & 1 ? 0xEDB88320u : 0);
        }
        be(add, (u32)body.size() - 4, 4);
        add += body;
        be(add, ~crc, 4);
        file.insert(33, add);
    } else if (file.size() > 20 && (u8)file[0] == 0xFF && (u8)file[1] == 0xD8) {
        // APP2 segments of 64 KB at most, after the JFIF one.
        const size_t part = 65519, count = (icc.size() + part - 1) / part;
        if (count > 255) return file;
        for (size_t i = 0; i < count; ++i) {
            const size_t n = std::min(part, icc.size() - i * part);
            be(add, 0xFFE2, 2);
            be(add, (u32)n + 16, 2);
            add.append("ICC_PROFILE", 12);
            be(add, (u32)i + 1, 1);
            be(add, (u32)count, 1);
            add.append((const char*)&icc[i * part], n);
        }
        const size_t jfif = (u8)file[2] == 0xFF && (u8)file[3] == 0xE0 ? 2 + ((size_t)(u8)file[4] << 8 | (u8)file[5]) : 0;
        file.insert(std::min(2 + jfif, file.size()), add);
    }
    return file;
}

std::string StoreEmbeddedIcc(const std::vector<u8>& icc) {
    if (icc.size() < 132) return "";
    // sRGB-like profiles: keep the document in sRGB (description tag mentions sRGB).
    std::string text(icc.begin(), icc.end());
    if (text.find("sRGB") != std::string::npos || text.find("s\0R\0G\0B", 0, 7) != std::string::npos) return "";
    if (BE32(&icc[16]) != 'RGB ') return "";
    Hasher h;
    h.Bytes(icc.data(), icc.size());
    std::error_code ec;
    std::filesystem::create_directories(Utf8Path(UserProfileDir()), ec);
    char name[64];
    snprintf(name, sizeof(name), "/embedded_%016llx.icc", (unsigned long long)h.h);
    std::string path = UserProfileDir() + name;
    if (!std::filesystem::exists(Utf8Path(path), ec)) {
        std::ofstream o(Utf8Path(path), std::ios::binary);
        o.write((const char*)icc.data(), (std::streamsize)icc.size());
        o.close();
        if (!o) {  // disk full, read-only folder: no half profile under this name
            std::filesystem::remove(Utf8Path(path), ec);
            return "";
        }
        Profiles(true);
    }
    return path;
}

// ------------------------------------------------------------------ TIFF

bool WriteCmykTiff(const std::string& path, const u8* cmyk, u32 w, u32 h, const std::string& iccPath) {
    std::vector<u8> icc;
    if (!iccPath.empty()) {
        std::ifstream f(Utf8Path(iccPath), std::ios::binary);
        icc.assign((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    }
    // Written beside, then renamed: a full disk leaves the previous file as it was.
    const std::string part = path + ".part";
    std::ofstream o(Utf8Path(part), std::ios::binary);
    if (!o) return false;
    auto u16le = [&](u16 v) { o.put((char)(v & 255)); o.put((char)(v >> 8)); };
    auto u32le = [&](u32 v) { for (int i = 0; i < 4; ++i) o.put((char)((v >> (i * 8)) & 255)); };
    const u32 dataSize = w * h * 4;
    // Layout: header (8), pixel data, bits per sample (4 x u16), ICC, IFD.
    const u32 dataOff = 8, bpsOff = dataOff + dataSize, iccOff = bpsOff + 8, ifdOff = (iccOff + (u32)icc.size() + 1) & ~1u;
    o.write("II", 2);
    u16le(42);
    u32le(ifdOff);
    o.write((const char*)cmyk, dataSize);
    for (int i = 0; i < 4; ++i) u16le(8);
    o.write((const char*)icc.data(), (std::streamsize)icc.size());
    if (o.tellp() & 1) o.put(0);
    struct Tag { u16 tag, type; u32 count, value; };
    std::vector<Tag> tags = {
        {256, 4, 1, w}, {257, 4, 1, h}, {258, 3, 4, bpsOff}, {259, 3, 1, 1}, {262, 3, 1, 5},  // photometric: separated (CMYK)
        {273, 4, 1, dataOff}, {277, 3, 1, 4}, {278, 4, 1, h}, {279, 4, 1, dataSize}, {284, 3, 1, 1}, {332, 3, 1, 1},  // InkSet CMYK
    };
    if (!icc.empty()) tags.push_back({34675, 7, (u32)icc.size(), iccOff});
    u16le((u16)tags.size());
    for (auto& t : tags) {
        u16le(t.tag);
        u16le(t.type);
        u32le(t.count);
        if (t.type == 3 && t.count == 1) { u16le((u16)t.value); u16le(0); }
        else u32le(t.value);
    }
    u32le(0);
    o.close();
    std::error_code ec;
    if (o) std::filesystem::rename(Utf8Path(part), Utf8Path(path), ec);
    if (o && !ec) return true;
    std::filesystem::remove(Utf8Path(part), ec);
    return false;
}

}  // namespace sx::color

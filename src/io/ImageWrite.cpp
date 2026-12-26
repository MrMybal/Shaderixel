#include "io/ImageWrite.h"

#include <stb_image_write.h>
#include <stb_image_resize2.h>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>

namespace sx {

std::string WriteThenRename(const std::string& path, const std::function<bool(const std::string&)>& encode) try {
    namespace fs = std::filesystem;
    static std::atomic<u32> serial{0};
    const auto dest = Utf8Path(path);
    std::error_code ec;
    if (dest.has_parent_path()) fs::create_directories(dest.parent_path(), ec);
    // The extension stays: some encoders choose the format from it.
    auto temporary = dest;
    temporary.replace_filename(Utf8Path(".sx-" + std::to_string((u64)std::chrono::steady_clock::now().time_since_epoch().count()) + "-" + std::to_string(++serial) + "-" +
                                        PathUtf8(dest.filename())));
    std::string error;
    bool ok = false;
    try { ok = encode(PathUtf8(temporary)); }
    catch (const std::exception& e) { error = e.what(); }
    if (ok) {
        fs::rename(temporary, dest, ec);
        if (!ec) return {};
        error = ec.message();
    }
    fs::remove(temporary, ec);
    return error.empty() ? "écriture impossible : " + path : error;
} catch (const std::exception& e) {
    return e.what();
}

bool EncodeToFile(const std::string& path, const std::function<bool(void (*)(void*, void*, int), void*)>& encode) {
    std::ofstream file(Utf8Path(path), std::ios::binary | std::ios::trunc);
    if (!file) return false;
    const bool ok = encode([](void* to, void* data, int size) { static_cast<std::ofstream*>(to)->write((const char*)data, size); }, &file);
    file.close();
    return ok && !file.fail();
}

std::string WritePngFile(const std::string& path, const std::vector<u8>& rgba, u32 w, u32 h, bool opaque) {
    if (!w || !h || rgba.size() < (size_t)w * h * 4) return "image incomplète";
    std::vector<u8> solid;
    if (opaque) {
        solid = rgba;
        for (size_t i = 3; i < solid.size(); i += 4) solid[i] = 255;
    }
    const u8* pixels = opaque ? solid.data() : rgba.data();
    return WriteThenRename(path, [&](const std::string& file) {
        return EncodeToFile(file, [&](auto write, void* to) { return stbi_write_png_to_func(write, to, (int)w, (int)h, 4, pixels, (int)w * 4) != 0; });
    });
}

std::vector<u8> ResizeRgba8(const u8* rgba, int w, int h, int outW, int outH, bool srgb) {
    if (!rgba || w < 1 || h < 1 || outW < 1 || outH < 1) return {};
    if (w == outW && h == outH) return {rgba, rgba + (size_t)w * h * 4};
    std::vector<u8> out((size_t)outW * outH * 4);
    const auto resize = srgb ? stbir_resize_uint8_srgb : stbir_resize_uint8_linear;
    if (!resize(rgba, w, h, 0, out.data(), outW, outH, 0, STBIR_4CHANNEL)) out.clear();
    return out;
}

std::vector<u16> ResizeRgba16(const u16* rgba, int w, int h, int outW, int outH) {
    if (!rgba || w < 1 || h < 1 || outW < 1 || outH < 1) return {};
    if (w == outW && h == outH) return {rgba, rgba + (size_t)w * h * 4};
    std::vector<u16> out((size_t)outW * outH * 4);
    if (!stbir_resize(rgba, w, h, 0, out.data(), outW, outH, 0, STBIR_4CHANNEL, STBIR_TYPE_UINT16, STBIR_EDGE_CLAMP, STBIR_FILTER_DEFAULT)) out.clear();
    return out;
}

std::string EncodePng(const std::vector<u8>& rgba, u32 w, u32 h) {
    std::string out;
    if (!w || !h || rgba.size() < (size_t)w * h * 4) return out;
    stbi_write_png_to_func([](void* c, void* data, int size) { static_cast<std::string*>(c)->append((const char*)data, size); }, &out,
                           (int)w, (int)h, 4, rgba.data(), (int)w * 4);
    return out;
}

}  // namespace sx

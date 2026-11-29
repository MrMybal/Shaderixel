#include "io/GifWriter.h"
#include <gif_lib.h>
#include <cmath>
namespace sx {
struct GifWriter::Impl {
    GifFileType *file = nullptr;
    u32 fps = 0, maxWidth = 0, loops = 0, w = 0, h = 0;
    bool ok = true;
};
bool GifWriter::Open(const std::string &path, u32 fps, u32 maxWidth, std::string *error, u32 loops) {
    Close();
    int code = 0;
    auto f = EGifOpenFileName(path.c_str(), false, &code);
    if (!f) {
        if (error)
            *error = GifErrorString(code) ? GifErrorString(code) : "Cannot create GIF";
        return false;
    }
    EGifSetGifVersion(f, true);
    impl = new Impl{f, std::max(fps, 1u), maxWidth, loops};
    return true;
}
bool GifWriter::Write(const u8 *rgba, u32 width, u32 height) { return Write(rgba, width, height, impl ? 1. / impl->fps : 0); }
bool GifWriter::Write(const u8 *rgba, u32 width, u32 height, double seconds) {
    if (!impl || !rgba || !width || !height)
        return false;
    auto &p = *impl;
    if (!p.w) {
        float scale = p.maxWidth && width > p.maxWidth ? float(p.maxWidth) / width : 1.f;
        p.w = std::max(1u, u32(width * scale));
        p.h = std::max(1u, u32(height * scale));
        if (p.w > 65535 || p.h > 65535) {
            p.ok = false;
            return false;
        }
        p.ok = EGifPutScreenDesc(p.file, p.w, p.h, 8, 0, nullptr) != GIF_ERROR;
        const u8 repeat[] = {1, u8(p.loops & 255), u8(p.loops >> 8)};
        p.ok = p.ok && EGifPutExtensionLeader(p.file, APPLICATION_EXT_FUNC_CODE) != GIF_ERROR &&
               EGifPutExtensionBlock(p.file, 11, "NETSCAPE2.0") != GIF_ERROR && EGifPutExtensionBlock(p.file, 3, repeat) != GIF_ERROR &&
               EGifPutExtensionTrailer(p.file) != GIF_ERROR;
    }
    if (!p.ok)
        return false;
    const size_t count = size_t(p.w) * p.h;
    std::vector<GifByteType> red(count), green(count), blue(count), index(count), alpha(count);
    for (u32 y = 0; y < p.h; ++y)
        for (u32 x = 0; x < p.w; ++x) {
            size_t i = size_t(y) * p.w + x;
            u64 sum[4] = {}, n = 0;
            auto x0 = u32(uint64_t(x) * width / p.w), x1 = std::max(x0 + 1, u32(uint64_t(x + 1) * width / p.w));
            auto y0 = u32(uint64_t(y) * height / p.h), y1 = std::max(y0 + 1, u32(uint64_t(y + 1) * height / p.h));
            for (auto sy = y0; sy < y1 && sy < height; ++sy)
                for (auto sx = x0; sx < x1 && sx < width; ++sx) {
                    auto px = rgba + (size_t(sy) * width + sx) * 4;
                    for (int c = 0; c < 4; ++c)
                        sum[c] += px[c];
                    ++n;
                }
            red[i] = sum[0] / n;
            green[i] = sum[1] / n;
            blue[i] = sum[2] / n;
            alpha[i] = sum[3] / n;
        }
    auto map = GifMakeMapObject(256, nullptr);
    if (!map) {
        p.ok = false;
        return false;
    }
    int colors = 255;
    std::vector<GifColorType> quant(256);
    p.ok = GifQuantizeBuffer(p.w, p.h, &colors, red.data(), green.data(), blue.data(), index.data(), quant.data()) != GIF_ERROR;
    map->Colors[0] = {0, 0, 0};
    for (int i = 0; i < colors; ++i)
        map->Colors[i + 1] = quant[i];
    for (size_t i = 0; i < count; ++i)
        index[i] = alpha[i] < 128 ? 0 : index[i] + 1;
    const int delay = std::clamp(int(std::lround(seconds * 100.)), 1, 65535);
    u8 control[] = {u8((DISPOSE_BACKGROUND << 2) | 1), u8(delay & 255), u8(delay >> 8), 0};
    p.ok = p.ok && EGifPutExtension(p.file, GRAPHICS_EXT_FUNC_CODE, 4, control) != GIF_ERROR &&
           EGifPutImageDesc(p.file, 0, 0, p.w, p.h, false, map) != GIF_ERROR;
    for (u32 y = 0; y < p.h && p.ok; ++y)
        p.ok = EGifPutLine(p.file, index.data() + size_t(y) * p.w, p.w) != GIF_ERROR;
    GifFreeMapObject(map);
    return p.ok;
}
bool GifWriter::Close() {
    if (!impl)
        return true;
    auto p = impl;
    impl = nullptr;
    int error = 0;
    bool ok = p->ok;
    ok = EGifCloseFile(p->file, &error) != GIF_ERROR && ok;
    delete p;
    return ok;
}
} // namespace sx

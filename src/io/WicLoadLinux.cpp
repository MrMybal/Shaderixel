#include "io/WicLoad.h"
#include <png.h>
#include <tiffio.h>
#include <webp/decode.h>
#include <libheif/heif.h>
#include <stb_image.h>
#include <fstream>
#include <cstring>

namespace sx {
bool IsRawExtension(const std::string &e) {
    for (auto x : {".dng", ".cr2", ".cr3", ".crw", ".nef", ".nrw", ".arw", ".srf", ".sr2", ".orf", ".rw2", ".raf", ".pef", ".srw",
                   ".x3f", ".3fr", ".fff", ".erf", ".kdc", ".dcr", ".mrw", ".mos", ".mef", ".iiq", ".rwl", ".raw", ".gpr", ".cap"})
        if (e == x)
            return true;
    return false;
}
bool SavePng16(const std::string &path, const std::vector<u16> &rgba, int w, int h, std::string *error) {
    if (w <= 0 || h <= 0 || rgba.size() < size_t(w) * h * 4)
        return false;
    FILE *f = fopen(path.c_str(), "wb");
    if (!f) {
        if (error)
            *error = strerror(errno);
        return false;
    }
    auto p = png_create_write_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
    auto info = p ? png_create_info_struct(p) : nullptr;
    if (!p || !info) {
        if (p)
            png_destroy_write_struct(&p, nullptr);
        fclose(f);
        return false;
    }
    if (setjmp(png_jmpbuf(p))) {
        png_destroy_write_struct(&p, &info);
        fclose(f);
        if (error)
            *error = "PNG encoding failed";
        return false;
    }
    png_init_io(p, f);
    png_set_IHDR(p, info, w, h, 16, PNG_COLOR_TYPE_RGBA, PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
    png_write_info(p, info);
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    png_set_swap(p);
#endif
    for (int y = 0; y < h; ++y)
        png_write_row(p, reinterpret_cast<png_const_bytep>(rgba.data() + size_t(y) * w * 4));
    png_write_end(p, info);
    png_destroy_write_struct(&p, &info);
    return fclose(f) == 0;
}
bool SaveTiff16(const std::string &path, const u16 *rgba, int w, int h, bool alpha, std::string *error, const std::vector<u8> &icc) {
    auto t = TIFFOpen(path.c_str(), "w");
    if (!t) {
        if (error)
            *error = "Cannot create TIFF";
        return false;
    }
    int channels = alpha ? 4 : 3;
    TIFFSetField(t, TIFFTAG_IMAGEWIDTH, w);
    TIFFSetField(t, TIFFTAG_IMAGELENGTH, h);
    TIFFSetField(t, TIFFTAG_SAMPLESPERPIXEL, channels);
    TIFFSetField(t, TIFFTAG_BITSPERSAMPLE, 16);
    TIFFSetField(t, TIFFTAG_ORIENTATION, ORIENTATION_TOPLEFT);
    TIFFSetField(t, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
    TIFFSetField(t, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_RGB);
    TIFFSetField(t, TIFFTAG_COMPRESSION, COMPRESSION_ADOBE_DEFLATE);
    TIFFSetField(t, TIFFTAG_PREDICTOR, PREDICTOR_HORIZONTAL);
    TIFFSetField(t, TIFFTAG_ROWSPERSTRIP, TIFFDefaultStripSize(t, 0));
    uint16_t extra = EXTRASAMPLE_UNASSALPHA;
    if (alpha)
        TIFFSetField(t, TIFFTAG_EXTRASAMPLES, 1, &extra);
    if (!icc.empty())
        TIFFSetField(t, TIFFTAG_ICCPROFILE, uint32_t(icc.size()), icc.data());
    std::vector<u16> row(size_t(w) * channels);
    bool ok = true;
    for (int y = 0; y < h && ok; ++y) {
        for (int x = 0; x < w; ++x)
            for (int c = 0; c < channels; ++c)
                row[size_t(x) * channels + c] = rgba[(size_t(y) * w + x) * 4 + c];
        ok = TIFFWriteScanline(t, row.data(), y, 0) >= 0;
    }
    TIFFClose(t);
    if (!ok && error)
        *error = "TIFF encoding failed";
    return ok;
}
bool LoadWicFloat(const std::string &path, std::vector<float> &rgba, int &w, int &h, std::string *error) {
    auto ext = Utf8Path(path).extension().string();
    for (auto &c : ext)
        c = tolower((unsigned char)c);
    std::vector<u8> pixels;
    if (ext == ".tif" || ext == ".tiff") {
        auto t = TIFFOpen(path.c_str(), "r");
        if (!t) {
            if (error)
                *error = "Cannot read TIFF";
            return false;
        }
        uint32_t width = 0, height = 0;
        uint16_t bps = 8, spp = 0, photo = 0, planar = 0, sampleFormat = SAMPLEFORMAT_UINT, orientation = ORIENTATION_TOPLEFT;
        TIFFGetField(t, TIFFTAG_IMAGEWIDTH, &width);
        TIFFGetField(t, TIFFTAG_IMAGELENGTH, &height);
        TIFFGetFieldDefaulted(t, TIFFTAG_BITSPERSAMPLE, &bps);
        TIFFGetFieldDefaulted(t, TIFFTAG_SAMPLESPERPIXEL, &spp);
        TIFFGetFieldDefaulted(t, TIFFTAG_PHOTOMETRIC, &photo);
        TIFFGetFieldDefaulted(t, TIFFTAG_PLANARCONFIG, &planar);
        TIFFGetFieldDefaulted(t, TIFFTAG_SAMPLEFORMAT, &sampleFormat);
        TIFFGetFieldDefaulted(t, TIFFTAG_ORIENTATION, &orientation);
        if (!width || !height || uint64_t(width) * height > (1ull << 28)) {
            TIFFClose(t);
            if (error)
                *error = "Invalid TIFF dimensions";
            return false;
        }
        w = width;
        h = height;
        rgba.assign(size_t(w) * h * 4, 1.f);
        bool linear = sampleFormat == SAMPLEFORMAT_IEEEFP && bps == 32;
        if (planar == PLANARCONFIG_CONTIG &&
            (photo == PHOTOMETRIC_RGB || photo == PHOTOMETRIC_MINISBLACK || photo == PHOTOMETRIC_MINISWHITE) &&
            (bps == 8 || bps == 16 || linear) && orientation <= ORIENTATION_BOTLEFT && !TIFFIsTiled(t)) {
            std::vector<u8> row(TIFFScanlineSize(t));
            bool ok = true;
            for (int y = 0; y < h && ok; ++y) {
                ok = TIFFReadScanline(t, row.data(), y, 0) >= 0;
                if (!ok)
                    break;
                for (int x = 0; x < w; ++x) {
                    int ox = (orientation == ORIENTATION_TOPRIGHT || orientation == ORIENTATION_BOTRIGHT) ? w - 1 - x : x,
                        oy = orientation >= ORIENTATION_BOTRIGHT ? h - 1 - y : y;
                    for (int c = 0; c < 4; ++c) {
                        int sc = photo == PHOTOMETRIC_RGB ? c : (c == 3 ? 1 : 0);
                        float v = 1;
                        if (sc < spp) {
                            size_t i = size_t(x) * spp + sc;
                            v = linear      ? reinterpret_cast<const float *>(row.data())[i]
                                : bps == 16 ? reinterpret_cast<const u16 *>(row.data())[i] / 65535.f
                                            : row[i] / 255.f;
                        }
                        if (photo == PHOTOMETRIC_MINISWHITE && c < 3)
                            v = 1 - v;
                        rgba[(size_t(oy) * w + ox) * 4 + c] = c == 3 || linear ? v : SrgbToLinear(v);
                    }
                }
            }
            TIFFClose(t);
            if (!ok && error)
                *error = "TIFF scanline decoding failed";
            return ok;
        }
        std::vector<uint32_t> raster(size_t(w) * h);
        bool ok = TIFFReadRGBAImageOriented(t, w, h, raster.data(), ORIENTATION_TOPLEFT, 0) != 0;
        TIFFClose(t);
        if (!ok) {
            if (error)
                *error = "TIFF decoding failed";
            return false;
        }
        for (size_t i = 0; i < raster.size(); ++i) {
            auto p = raster[i];
            float a = TIFFGetA(p) / 255.f;
            rgba[i * 4 + 3] = a;
            rgba[i * 4] = SrgbToLinear(a > 0 ? TIFFGetR(p) / 255.f / a : 0);
            rgba[i * 4 + 1] = SrgbToLinear(a > 0 ? TIFFGetG(p) / 255.f / a : 0);
            rgba[i * 4 + 2] = SrgbToLinear(a > 0 ? TIFFGetB(p) / 255.f / a : 0);
        }
        return true;
    } else if (ext == ".heic" || ext == ".heif" || ext == ".avif") {
        auto ctx = heif_context_alloc();
        heif_image_handle *handle = nullptr;
        heif_image *image = nullptr;
        auto e = heif_context_read_from_file(ctx, path.c_str(), nullptr);
        if (e.code == heif_error_Ok)
            e = heif_context_get_primary_image_handle(ctx, &handle);
        if (e.code == heif_error_Ok)
            e = heif_decode_image(handle, &image, heif_colorspace_RGB, heif_chroma_interleaved_RGBA, nullptr);
        bool ok = e.code == heif_error_Ok;
        if (ok) {
            w = heif_image_get_primary_width(image);
            h = heif_image_get_primary_height(image);
            int stride = 0;
            auto src = heif_image_get_plane_readonly(image, heif_channel_interleaved, &stride);
            pixels.resize(size_t(w) * h * 4);
            for (int y = 0; y < h; ++y)
                memcpy(pixels.data() + size_t(y) * w * 4, src + size_t(y) * stride, size_t(w) * 4);
        } else if (error)
            *error = e.message;
        if (image)
            heif_image_release(image);
        if (handle)
            heif_image_handle_release(handle);
        heif_context_free(ctx);
        if (!ok)
            return false;
    } else if (ext == ".webp") {
        std::ifstream f(Utf8Path(path), std::ios::binary);
        std::vector<u8> bytes((std::istreambuf_iterator<char>(f)), {});
        auto data = WebPDecodeRGBA(bytes.data(), bytes.size(), &w, &h);
        if (!data) {
            if (error)
                *error = "WebP decoding failed";
            return false;
        }
        pixels.assign(data, data + size_t(w) * h * 4);
        WebPFree(data);
    } else {
        if (error)
            *error = "Unsupported image format (RAW files require LibRaw)";
        return false;
    }
    rgba.resize(size_t(w) * h * 4);
    for (size_t i = 0; i < pixels.size(); ++i)
        rgba[i] = i % 4 == 3 ? pixels[i] / 255.f : SrgbToLinear(pixels[i] / 255.f);
    return true;
}
} // namespace sx

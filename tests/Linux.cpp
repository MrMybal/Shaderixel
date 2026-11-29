// Native codec and Unicode path checks using actual files and encoders.
#include "core/Common.h"
#include "io/WicLoad.h"
#include "io/ColorMgmt.h"
#include "io/GifWriter.h"
#include "io/VideoWriter.h"
#include "io/TextRaster.h"
#include "io/uasset/gpu_decode.h"
#include <cymcp/process.hpp>
#include <stb_image.h>
#include <webp/encode.h>
#include <fstream>
#include <iostream>
#include <csignal>
#include <cstring>

namespace {
void Check(bool ok, const char *message) {
    if (!ok)
        throw std::runtime_error(message);
}
} // namespace
int main() {
    using namespace sx;
    signal(SIGPIPE, SIG_IGN);
    auto pattern = PathUtf8(std::filesystem::temp_directory_path() / "shaderixel-codecs-XXXXXX");
    std::vector<char> temporary(pattern.begin(), pattern.end());
    temporary.push_back(0);
    const auto created = mkdtemp(temporary.data());
    if (!created)
        return 1;
    const auto workspace = Utf8Path(created);
    auto root = workspace / std::filesystem::path(u8"caf\u00e9 \"shared\" #1");
    try {
        Check(std::filesystem::create_directories(root), "Choose a fresh codec test profile");
        const auto home = PathUtf8(root / "home");
        std::filesystem::create_directories(Utf8Path(home));
        setenv("HOME", home.c_str(), 1);
        for (const auto &[name, child] : std::vector<std::pair<const char *, const char *>>{
                 {"XDG_CONFIG_HOME", "config"}, {"XDG_DATA_HOME", "data"}, {"XDG_CACHE_HOME", "cache"}, {"XDG_STATE_HOME", "state"}})
            setenv(name, PathUtf8(root / child).c_str(), 1);
        constexpr int w = 24, h = 20;
        std::vector<u16> pixels(w * h * 4);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                size_t i = (y * w + x) * 4;
                pixels[i] = u16(x * 2000 + 123);
                pixels[i + 1] = u16(y * 2500 + 57);
                pixels[i + 2] = 32123;
                pixels[i + 3] = x % 2 ? 65535 : 32768;
            }
        std::string error;
        const auto png = PathUtf8(root / "16-bit.png"), tif = PathUtf8(root / "16-bit.tif");
        Check(SavePng16(png, pixels, w, h, &error), "16-bit PNG export");
        int width = 0, height = 0, channels = 0;
        auto decoded = stbi_load_16(png.c_str(), &width, &height, &channels, 4);
        Check(decoded && width == w && height == h, "16-bit PNG reopening");
        Check(std::equal(pixels.begin(), pixels.end(), decoded), "16-bit PNG changed sample byte order or alpha");
        stbi_image_free(decoded);
        Check(SaveTiff16(tif, pixels.data(), w, h, true, &error), "16-bit TIFF export");
        std::vector<float> image;
        Check(LoadWicFloat(tif, image, width, height, &error) && width == w && height == h, "16-bit TIFF reopening");
        for (size_t i = 0; i < pixels.size(); ++i) {
            float expected = pixels[i] / 65535.f;
            if (i % 4 != 3)
                expected = SrgbToLinear(expected);
            Check(std::abs(image[i] - expected) < 0.00002f, "TIFF precision or alpha changed");
        }
        std::vector<u8> rgba(w * h * 4);
        for (size_t i = 0; i < rgba.size(); ++i)
            rgba[i] = u8(pixels[i] >> 8);
        uint8_t *webp = nullptr;
        auto bytes = WebPEncodeLosslessRGBA(rgba.data(), w, h, w * 4, &webp);
        Check(bytes > 0, "WebP fixture encoding");
        auto web = PathUtf8(root / "lossless.webp");
        {
            std::ofstream out(Utf8Path(web), std::ios::binary);
            out.write(reinterpret_cast<char *>(webp), bytes);
        }
        WebPFree(webp);
        Check(LoadWicFloat(web, image, width, height, &error) && width == w && height == h, "WebP decoding");
        for (size_t i = 0; i < rgba.size(); ++i) {
            float expected = rgba[i] / 255.f;
            if (i % 4 != 3)
                expected = SrgbToLinear(expected);
            Check(std::abs(image[i] - expected) < 0.00002f, "WebP colour or alpha changed");
        }
        const float rgb[] = {0.1f, 0.3f, 0.7f, 0.95f, 0.8f, 0.2f};
        float transformed[6]{};
        auto profile = color::SrgbPath();
        Check(!profile.empty(), "sRGB ICC profile creation");
        Check(color::TransformRgb({profile, profile}, color::Relative, rgb, 2, transformed), "ICC transform");
        for (int i = 0; i < 6; ++i)
            Check(std::abs(rgb[i] - transformed[i]) < 0.0001f, "sRGB ICC identity changed colour");
        std::vector<float> lut;
        Check(color::BuildLut({profile, profile}, color::Relative, 4, false, lut) && lut.size() == 4 * 4 * 4 * 4, "display colour LUT");
        Check(!DefaultFontPath().empty(), "Linux font discovery");
        TextStyle text;
        text.content = "Shaderixel";
        text.size = 24;
        Rect bounds;
        Check(RasterizeText(text, 256, 64, image, bounds) && !image.empty(), "text layer rasterization");
        auto gifPath = PathUtf8(root / "animation.gif");
        GifWriter gif;
        Check(gif.Open(gifPath, 10, 16, &error), "GIF creation");
        Check(gif.Write(rgba.data(), w, h, 0.1) && gif.Write(rgba.data(), w, h, 0.2) && gif.Close(), "animated GIF encoding");
        std::ifstream input(Utf8Path(gifPath), std::ios::binary);
        std::vector<u8> encoded((std::istreambuf_iterator<char>(input)), {});
        int *delays = nullptr, frames = 0;
        auto animation = stbi_load_gif_from_memory(encoded.data(), encoded.size(), &delays, &width, &height, &frames, &channels, 4);
        Check(animation && width == 16 && frames == 2 && delays[0] == 100 && delays[1] == 200, "GIF frame count, scale or duration");
        stbi_image_free(animation);
        stbi_image_free(delays);
        auto videoPath = PathUtf8(root / "video.mp4");
        VideoWriter video;
        Check(video.Open(videoPath, 23, 19, 5, &error), "MP4 creation (ffmpeg/libx264)");
        Check(video.Write(rgba.data(), w, h) && video.Write(rgba.data(), w, h) && video.Close(), "MP4 encoding");
        cymcp::ProcessOptions options;
        options.executable = cymcp::find_executable("ffprobe");
        options.arguments = {"-v", "error", "-select_streams", "v:0", "-show_entries", "stream=width,height", "-of", "csv=p=0", videoPath};
        cymcp::Process probe(options);
        probe.close_input();
        cymcp::ProcessLine line;
        std::string dimensions;
        cymcp::Cancellation cancellation;
        cancellation.deadline = cymcp::Clock::now() + std::chrono::seconds(30);
        while (probe.next(line, cancellation))
            if (!line.stderr_stream)
                dimensions += line.text;
        Check(probe.wait(cancellation) == 0 && dimensions == "22,18", "MP4 cannot be reopened at the intended even dimensions");
        const u8 bc1[] = {0x00, 0xf8, 0x00, 0x00, 0, 0, 0, 0};
        std::vector<u8> block;
        std::wstring why;
        Check(GpuDecodeBlocks(DXGI_FORMAT_BC1_UNORM, 3, 3, bc1, sizeof(bc1), false, block, why) && block.size() == 36,
              "Unreal BC1 edge block decoding");
        for (size_t i = 0; i < block.size(); i += 4)
            Check(block[i] == 255 && block[i + 1] == 0 && block[i + 2] == 0 && block[i + 3] == 255, "Unreal BC1 colour changed");
        Check(!GpuDecodeBlocks(DXGI_FORMAT_BC1_UNORM, 3, 3, bc1, 7, false, block, why), "Truncated Unreal data accepted");
        const u8 bc4[] = {0x81, 0x7f, 0, 0, 0, 0, 0, 0};
        Check(GpuDecodeBlocks(DXGI_FORMAT_BC4_SNORM, 4, 4, bc4, sizeof(bc4), true, block, why), "Unreal signed BC4 decoding");
        float signedRed = 0;
        std::memcpy(&signedRed, block.data(), sizeof(signedRed));
        Check(signedRed == -1.f, "Signed Unreal texture values were clamped or quantized");
        std::cout << "Linux PNG16, TIFF16, WebP, ICC/LUT, fonts, animated GIF, MP4 and Unreal BC decoding passed.\n";
        std::filesystem::remove_all(workspace);
        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << "; fixtures: " << PathUtf8(root) << "\n";
        return 1;
    }
}

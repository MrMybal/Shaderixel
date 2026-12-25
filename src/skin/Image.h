#pragma once
// Float images for the skin tools: linear values, any size, CPU only.

#include "core/Common.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <thread>
#include <vector>

namespace sx::skin {

// f(begin, end) over ranges of 0..n. The result never depends on the number of threads.
template <class F>
void Parallel(size_t n, size_t step, F&& f) {
    std::atomic<size_t> next{0};
    auto work = [&] { for (size_t i; (i = next.fetch_add(step)) < n;) f(i, std::min(n, i + step)); };
    const size_t count = std::min<size_t>(std::clamp(std::thread::hardware_concurrency(), 1u, 32u), (n + step - 1) / step);
    std::vector<std::jthread> pool;
    for (size_t i = 1; i < count; ++i) pool.emplace_back(work);
    work();
}
template <class F>
void Rows(int h, F&& f) {
    Parallel(size_t(h), 8, [&](size_t a, size_t b) { for (size_t y = a; y < b; ++y) f(int(y)); });
}

struct Image {
    int w = 0, h = 0, c = 0;
    std::vector<float> v;

    Image() = default;
    Image(int w_, int h_, int c_, float value = 0) : w(w_), h(h_), c(c_), v(size_t(w_) * h_ * c_, value) {}
    size_t Count() const { return size_t(w) * h; }
    float* At(size_t i) { return v.data() + i * c; }
    const float* At(size_t i) const { return v.data() + i * c; }
    explicit operator bool() const { return !v.empty(); }
    // Bilinear, borders repeated. Pixel centers stand at 0.5.
    void Sample(float x, float y, float* out) const;
    float Sample1(float x, float y) const { float r; Sample(x, y, &r); return r; }
};

inline float Smooth(float x, float a, float b) {
    const float t = std::clamp((x - a) / (b - a), 0.f, 1.f);
    return t * t * (3 - 2 * t);
}
inline float Luma(const float* rgb) { return .2126f * rgb[0] + .7152f * rgb[1] + .0722f * rgb[2]; }

void Lab(const float* rgb, float* lab);  // linear Rec.709 to CIE Lab, D65

Image Blur(const Image& in, float sigma);
// Blur of in * weight over blur of weight (1 channel). `total` receives the blurred weight.
Image WeightedBlur(const Image& in, const Image& weight, float sigma, Image* total = nullptr);
Image Resize(const Image& in, int w, int h);  // area average down, bilinear up
// Distance in pixels to the nearest non-zero texel. A huge value when there is none.
std::vector<float> Distance(const std::vector<u8>& seeds, int w, int h);
// Copies the rim of the filled texels into the empty ones around it.
void Pad(Image& image, std::vector<u8> filled, int texels);
// Connected areas (4 neighbours) of the non-zero texels, 1-based; returns their count.
int Components(const std::vector<u8>& mask, int w, int h, std::vector<int>& labels);
// Colors spread smoothly from the weighted texels into the others, coarse to fine.
Image Spread(const Image& in, const Image& weight);
double Median(std::vector<float>& values);  // reorders its input
double Quantile(std::vector<float>& values, double q);

struct ReadOptions { bool color = true; int channels = 3; int maxSide = 16384; };
// PNG 8 or 16 bits, JPG, TGA, BMP. Colors come out linear, alpha and data as stored. Throws.
Image Read(const std::string& path, const ReadOptions& options, int* storedChannels = nullptr);
// 8 or 16 bits per sample. Colors are encoded in sRGB. Throws.
void Write(const std::filesystem::path& path, const Image& image, bool color, int bits = 16);

// Refuses a job before it starts when the free memory cannot hold it.
void NeedMemory(double bytes);

}  // namespace sx::skin

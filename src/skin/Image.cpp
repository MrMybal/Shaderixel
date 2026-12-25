#include "skin/Image.h"

#include "io/PngWriter.h"

#include <stb_image.h>

#include <array>
#include <cstring>
#include <fstream>
#include <memory>
#include <stdexcept>
#ifdef _WIN32
#include <windows.h>
#endif

namespace sx::skin {

void Image::Sample(float x, float y, float* out) const {
    x = std::clamp(x - .5f, 0.f, float(w - 1));
    y = std::clamp(y - .5f, 0.f, float(h - 1));
    const int i = std::min(int(x), std::max(0, w - 2)), j = std::min(int(y), std::max(0, h - 2));
    const float a = x - i, b = y - j;
    const float* p = v.data() + (size_t(j) * w + i) * c;
    const float* q = h > 1 ? p + size_t(w) * c : p;
    const int right = w > 1 ? c : 0;
    for (int k = 0; k < c; ++k)
        out[k] = (p[k] * (1 - a) + p[k + right] * a) * (1 - b) + (q[k] * (1 - a) + q[k + right] * a) * b;
}

void Lab(const float* c, float* lab) {
    auto f = [](float t) { return t > .008856f ? std::cbrt(t) : 7.787f * t + 16.f / 116; };
    const float x = f((.4124f * c[0] + .3576f * c[1] + .1805f * c[2]) / .9505f), y = f(.2126f * c[0] + .7152f * c[1] + .0722f * c[2]);
    const float z = f((.0193f * c[0] + .1192f * c[1] + .9505f * c[2]) / 1.089f);
    lab[0] = 116 * y - 16; lab[1] = 500 * (x - y); lab[2] = 200 * (y - z);
}

namespace {
std::vector<float> Kernel(float sigma) {
    const int r = std::max(1, int(std::ceil(3.2f * sigma)));
    std::vector<float> k(2 * r + 1);
    float sum = 0;
    for (int i = -r; i <= r; ++i) sum += k[i + r] = std::exp(-.5f * i * i / (sigma * sigma));
    for (float& x : k) x /= sum;
    return k;
}

Image Convolve(const Image& in, const std::vector<float>& kernel) {
    const int r = int(kernel.size()) / 2, c = in.c;
    const size_t row = size_t(in.w) * c;
    Image mid(in.w, in.h, c);
    Parallel(size_t(in.h), 8, [&](size_t y0, size_t y1) {
        std::vector<float> line(row + 2 * size_t(r) * c);
        for (size_t y = y0; y < y1; ++y) {
            const float* src = in.v.data() + y * row;
            for (int i = 0; i < r; ++i) for (int k = 0; k < c; ++k) {
                line[size_t(i) * c + k] = src[k];
                line[size_t(r + in.w + i) * c + k] = src[row - c + k];
            }
            std::memcpy(line.data() + size_t(r) * c, src, row * sizeof(float));
            float* dst = mid.v.data() + y * row;
            for (int t = 0; t <= 2 * r; ++t) {
                const float weight = kernel[t];
                const float* from = line.data() + size_t(t) * c;
                for (size_t x = 0; x < row; ++x) dst[x] += weight * from[x];
            }
        }
    });
    Image out(in.w, in.h, c);
    Parallel(size_t(in.h), 8, [&](size_t y0, size_t y1) {
        for (size_t y = y0; y < y1; ++y) {
            float* dst = out.v.data() + y * row;
            for (int t = -r; t <= r; ++t) {
                const float weight = kernel[t + r];
                const float* from = mid.v.data() + size_t(std::clamp(int(y) + t, 0, in.h - 1)) * row;
                for (size_t x = 0; x < row; ++x) dst[x] += weight * from[x];
            }
        }
    });
    return out;
}

// One texel of the small image covers `f` texels. The last one may be cut.
Image Shrink(const Image& in, int f) {
    Image out((in.w + f - 1) / f, (in.h + f - 1) / f, in.c);
    Rows(out.h, [&](int y) {
        const int y1 = std::min(in.h, (y + 1) * f);
        for (int x = 0; x < out.w; ++x) {
            const int x1 = std::min(in.w, (x + 1) * f);
            float* dst = out.At(size_t(y) * out.w + x);
            for (int j = y * f; j < y1; ++j) for (int i = x * f; i < x1; ++i) {
                const float* src = in.At(size_t(j) * in.w + i);
                for (int k = 0; k < in.c; ++k) dst[k] += src[k];
            }
            const float n = 1.f / ((y1 - y * f) * (x1 - x * f));
            for (int k = 0; k < in.c; ++k) dst[k] *= n;
        }
    });
    return out;
}
}  // namespace

Image Blur(const Image& in, float sigma) {
    if (sigma < .05f) return in;
    const int f = std::max(1, int(sigma / 4));
    if (f == 1) return Convolve(in, Kernel(sigma));
    const Image small = Convolve(Shrink(in, f), Kernel(sigma / f));
    Image out(in.w, in.h, in.c);
    Rows(in.h, [&](int y) {
        for (int x = 0; x < in.w; ++x) small.Sample((x + .5f) / f, (y + .5f) / f, out.At(size_t(y) * in.w + x));
    });
    return out;
}

Image WeightedBlur(const Image& in, const Image& weight, float sigma, Image* total) {
    Image packed(in.w, in.h, in.c + 1);
    Parallel(in.Count(), 1 << 14, [&](size_t a, size_t b) {
        for (size_t i = a; i < b; ++i) {
            const float w = weight.v[i];
            float* p = packed.At(i);
            for (int k = 0; k < in.c; ++k) p[k] = in.At(i)[k] * w;
            p[in.c] = w;
        }
    });
    packed = Blur(packed, sigma);
    Image out(in.w, in.h, in.c);
    if (total) *total = Image(in.w, in.h, 1);
    Parallel(in.Count(), 1 << 14, [&](size_t a, size_t b) {
        for (size_t i = a; i < b; ++i) {
            const float* p = packed.At(i);
            const float n = 1 / std::max(p[in.c], 1e-6f);
            for (int k = 0; k < in.c; ++k) out.At(i)[k] = p[k] * n;
            if (total) total->v[i] = p[in.c];
        }
    });
    return out;
}

Image Resize(const Image& in, int w, int h) {
    if (w == in.w && h == in.h) return in;
    Image out(w, h, in.c);
    const double sx = double(in.w) / w, sy = double(in.h) / h;
    Rows(h, [&](int y) {
        for (int x = 0; x < w; ++x) {
            float* dst = out.At(size_t(y) * w + x);
            if (sx <= 1 && sy <= 1) { in.Sample(float((x + .5) * sx), float((y + .5) * sy), dst); continue; }
            const double x0 = x * sx, x1 = std::min<double>(in.w, x0 + std::max(1., sx)), y0 = y * sy, y1 = std::min<double>(in.h, y0 + std::max(1., sy));
            double sum = 0;
            std::array<double, 8> acc{};
            for (int j = int(y0); j < std::min(in.h, int(std::ceil(y1))); ++j) for (int i = int(x0); i < std::min(in.w, int(std::ceil(x1))); ++i) {
                const double a = (std::min(x1, i + 1.) - std::max(x0, double(i))) * (std::min(y1, j + 1.) - std::max(y0, double(j)));
                if (a <= 0) continue;
                const float* src = in.At(size_t(j) * in.w + i);
                for (int k = 0; k < in.c; ++k) acc[k] += a * src[k];
                sum += a;
            }
            for (int k = 0; k < in.c; ++k) dst[k] = float(acc[k] / std::max(sum, 1e-12));
        }
    });
    return out;
}

std::vector<float> Distance(const std::vector<u8>& seeds, int w, int h) {
    // Exact Euclidean transform: columns, then the lower envelope of the parabolas of each row.
    constexpr float none = 1e10f;
    std::vector<float> d(seeds.size());
    Parallel(size_t(w), 64, [&](size_t x0, size_t x1) {
        for (int y = 0; y < h; ++y) for (size_t x = x0; x < x1; ++x) {
            const size_t i = size_t(y) * w + x;
            d[i] = seeds[i] ? 0 : y ? d[i - w] + 1 : 1e5f;
        }
        for (int y = h - 2; y >= 0; --y) for (size_t x = x0; x < x1; ++x) {
            const size_t i = size_t(y) * w + x;
            d[i] = std::min(d[i], d[i + w] + 1);
        }
    });
    Parallel(size_t(h), 8, [&](size_t y0, size_t y1) {
        std::vector<int> at(w);
        std::vector<double> from(w + 1), f(w);
        for (size_t y = y0; y < y1; ++y) {
            float* row = d.data() + y * w;
            int k = -1;
            for (int x = 0; x < w; ++x) {
                if (row[x] >= 1e5f) continue;
                f[x] = double(row[x]) * row[x];
                double s = -1e30;
                while (k >= 0) {
                    const int p = at[k];
                    s = ((f[x] + double(x) * x) - (f[p] + double(p) * p)) / (2. * (x - p));
                    if (s > from[k]) break;
                    --k;
                }
                if (k < 0) s = -1e30;
                at[++k] = x;
                from[k] = s;
            }
            if (k < 0) { std::fill_n(row, w, none); continue; }
            for (int x = 0, j = 0; x < w; ++x) {
                while (j < k && from[j + 1] < x) ++j;
                row[x] = float(std::sqrt(f[at[j]] + double(x - at[j]) * (x - at[j])));
            }
        }
    });
    return d;
}

void Pad(Image& image, std::vector<u8> filled, int texels) {
    std::vector<u32> rim, next;
    const int w = image.w, h = image.h;
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
        const size_t i = size_t(y) * w + x;
        if (filled[i] && ((x && !filled[i - 1]) || (x + 1 < w && !filled[i + 1]) || (y && !filled[i - w]) || (y + 1 < h && !filled[i + w])))
            rim.push_back(u32(i));
    }
    for (int step = 0; step < texels && !rim.empty(); ++step) {
        next.clear();
        for (u32 i : rim) {
            const int x = int(i % w), y = int(i / w);
            for (auto [dx, dy] : {std::pair{-1, 0}, {1, 0}, {0, -1}, {0, 1}}) {
                if (x + dx < 0 || y + dy < 0 || x + dx >= w || y + dy >= h) continue;
                const size_t j = size_t(y + dy) * w + x + dx;
                if (filled[j]) continue;
                filled[j] = 1;
                std::memcpy(image.At(j), image.At(i), image.c * sizeof(float));
                next.push_back(u32(j));
            }
        }
        rim.swap(next);
    }
}

int Components(const std::vector<u8>& mask, int w, int h, std::vector<int>& labels) {
    labels.assign(mask.size(), 0);
    std::vector<u32> stack;
    int count = 0;
    for (size_t s = 0; s < mask.size(); ++s) {
        if (!mask[s] || labels[s]) continue;
        labels[s] = ++count;
        stack.push_back(u32(s));
        while (!stack.empty()) {
            const u32 i = stack.back();
            stack.pop_back();
            const int x = int(i % w), y = int(i / w);
            auto visit = [&](size_t j) { if (mask[j] && !labels[j]) { labels[j] = count; stack.push_back(u32(j)); } };
            if (x) visit(i - 1);
            if (x + 1 < w) visit(size_t(i) + 1);
            if (y) visit(i - w);
            if (y + 1 < h) visit(size_t(i) + w);
        }
    }
    return count;
}

Image Spread(const Image& in, const Image& weight) {
    std::vector<Image> levels(1, Image(in.w, in.h, in.c + 1));
    Parallel(in.Count(), 1 << 14, [&](size_t a, size_t b) {
        for (size_t i = a; i < b; ++i) {
            for (int k = 0; k < in.c; ++k) levels[0].At(i)[k] = in.At(i)[k] * weight.v[i];
            levels[0].At(i)[in.c] = weight.v[i];
        }
    });
    const auto kernel = std::vector<float>{.0625f, .25f, .375f, .25f, .0625f};
    while (levels.back().w > 2 || levels.back().h > 2) levels.push_back(Shrink(Convolve(levels.back(), kernel), 2));
    Image out(levels.back().w, levels.back().h, in.c);
    for (size_t l = levels.size(); l-- > 0;) {
        const Image& level = levels[l];
        const Image coarse = std::move(out);
        out = Image(level.w, level.h, in.c);
        Rows(level.h, [&](int y) {
            std::array<float, 8> below{};
            for (int x = 0; x < level.w; ++x) {
                const size_t i = size_t(y) * level.w + x;
                const float* p = level.At(i);
                if (l + 1 < levels.size()) coarse.Sample((x + .5f) * .5f, (y + .5f) * .5f, below.data());
                const float n = p[in.c], keep = l + 1 < levels.size() ? std::clamp(n * 4, 0.f, 1.f) : 1.f;
                for (int k = 0; k < in.c; ++k) out.At(i)[k] = below[k] * (1 - keep) + p[k] / std::max(n, 1e-6f) * keep;
            }
        });
    }
    return out;
}

double Quantile(std::vector<float>& values, double q) {
    if (values.empty()) return 0;
    const auto at = values.begin() + std::clamp<std::ptrdiff_t>(std::ptrdiff_t(q * double(values.size() - 1) + .5), 0, std::ptrdiff_t(values.size()) - 1);
    std::nth_element(values.begin(), at, values.end());
    return *at;
}
double Median(std::vector<float>& values) { return Quantile(values, .5); }

Image Read(const std::string& path, const ReadOptions& options, int* stored) {
    namespace fs = std::filesystem;
    const auto file = Utf8Path(path);
    auto fail = [&](const char* text) { throw std::runtime_error(std::string(text) + " : " + path); };
    std::error_code ec;
    if (!file.is_absolute() || !fs::is_regular_file(file, ec)) fail("Image introuvable, chemin absolu attendu");
    const auto size = fs::file_size(file, ec);
    if (ec || size < 24 || size > size_t(INT_MAX)) fail("Image vide ou de plus de 2 Gio");
    std::vector<u8> bytes(static_cast<size_t>(size));
    if (!std::ifstream(file, std::ios::binary).read(reinterpret_cast<char*>(bytes.data()), std::streamsize(size))) fail("Image illisible");
    int w = 0, h = 0, c = 0;
    if (!stbi_info_from_memory(bytes.data(), int(size), &w, &h, &c)) fail("Format non reconnu (PNG, JPG, TGA, BMP)");
    if (w > options.maxSide || h > options.maxSide) fail(("Image de plus de " + std::to_string(options.maxSide) + " pixels").c_str());
    if (stored) *stored = c;
    const bool deep = stbi_is_16_bit_from_memory(bytes.data(), int(size)) != 0;
    const int n = options.channels, colors = n >= 3 ? 3 : 1;
    std::unique_ptr<void, void (*)(void*)> raw(deep ? static_cast<void*>(stbi_load_16_from_memory(bytes.data(), int(size), &w, &h, &c, n))
                                                    : stbi_load_from_memory(bytes.data(), int(size), &w, &h, &c, n), stbi_image_free);
    if (!raw) fail("Image illisible");
    std::vector<float> table(deep ? 65536 : 256);
    for (size_t i = 0; i < table.size(); ++i) {
        const float x = float(i) / float(table.size() - 1);
        table[i] = options.color ? SrgbToLinear(x) : x;
    }
    Image out(w, h, n);
    Rows(h, [&](int y) {
        for (size_t i = size_t(y) * w * n, end = i + size_t(w) * n; i < end; ++i) {
            const u32 code = deep ? static_cast<u16*>(raw.get())[i] : static_cast<u8*>(raw.get())[i];
            out.v[i] = int(i % n) < colors ? table[code] : float(code) / float(table.size() - 1);
        }
    });
    return out;
}

void Write(const std::filesystem::path& path, const Image& image, bool color, int bits) {
    const size_t samples = size_t(image.w) * image.c, row = samples * bits / 8 + 1;
    std::vector<u8> bytes(row * image.h);
    Rows(image.h, [&](int y) {
        const float* src = image.v.data() + size_t(y) * samples;
        u8* dst = bytes.data() + size_t(y) * row + 1;
        for (size_t i = 0; i < samples; ++i) {
            float x = src[i];
            if (color && int(i % image.c) < 3) x = LinearToSrgb(x);
            x = x > 0 ? std::min(x, 1.f) : 0;  // also turns NaN into 0
            if (bits == 16) {
                const u32 v = u32(x * 65535.f + .5f);
                *dst++ = u8(v >> 8); *dst++ = u8(v);
            } else *dst++ = u8(x * 255.f + .5f);
        }
    });
    WritePng(path, bytes, image.w, image.h, image.c, bits, color);
}

void NeedMemory(double bytes) {
    double available = 0;
#ifdef _WIN32
    MEMORYSTATUSEX status{sizeof(status)};
    if (GlobalMemoryStatusEx(&status)) available = double(status.ullAvailPhys);
#else
    std::ifstream info("/proc/meminfo");
    std::string key, unit;
    for (double value; info >> key >> value; std::getline(info, unit)) if (key == "MemAvailable:") available = value * 1024;
#endif
    if (available > 0 && bytes > available * .9)
        throw std::runtime_error("Mémoire insuffisante : environ " + std::to_string(int(bytes / 1048576)) + " Mio nécessaires, " +
                                 std::to_string(int(available / 1048576)) + " Mio libres. Réduisez la taille de la texture.");
}

}  // namespace sx::skin

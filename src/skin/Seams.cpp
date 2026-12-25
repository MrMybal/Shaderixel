#include "skin/Skin.h"

#include <array>
#include <unordered_map>

namespace sx::skin {

namespace {
int Steps(const Seam& s) {
    return std::clamp(int(std::ceil(1.5f * std::max(Length(float2{s.a1.x - s.a0.x, s.a1.y - s.a0.y}), Length(float2{s.b1.x - s.b0.x, s.b1.y - s.b0.y})))), 1, 4096);
}
float2 Along(float2 p, float2 q, float t) { return {p.x + (q.x - p.x) * t, p.y + (q.y - p.y) * t}; }

// The four texels read at a point, and their weights.
struct Reads { std::array<size_t, 4> at; std::array<float, 4> w; };
Reads Footprint(const Image& m, float2 p) {
    const float x = std::clamp(p.x - .5f, 0.f, float(m.w - 1)), y = std::clamp(p.y - .5f, 0.f, float(m.h - 1));
    const int i = std::min(int(x), std::max(0, m.w - 2)), j = std::min(int(y), std::max(0, m.h - 2));
    const float a = x - i, b = y - j;
    const size_t o = size_t(j) * m.w + i;
    return {{o, o + 1, o + m.w, o + m.w + 1}, {(1 - a) * (1 - b), a * (1 - b), (1 - a) * b, a * b}};
}
}  // namespace

std::vector<Seam> FindSeams(const Surface& s) {
    struct Side { u32 a, b; };
    std::unordered_map<u64, Side> open;
    std::vector<Seam> out;
    open.reserve(s.mesh.indices.size());
    const auto texel = [&](u32 v) { const float2 uv = s.Uv(v); return float2{uv.x * s.w, uv.y * s.h}; };
    for (size_t t = 0; t < s.painted.size(); ++t) {
        if (!s.painted[t]) continue;
        for (int k = 0; k < 3; ++k) {
            u32 a = s.mesh.indices[3 * t + k], b = s.mesh.indices[3 * t + (k + 1) % 3];
            if (s.weld[a] == s.weld[b]) continue;
            if (s.weld[a] > s.weld[b]) std::swap(a, b);
            const u64 key = u64(s.weld[a]) << 32 | s.weld[b];
            const auto [it, fresh] = open.try_emplace(key, Side{a, b});
            if (fresh) continue;
            const Seam seam{texel(a), texel(b), texel(it->second.a), texel(it->second.b), Length(s.mesh.vertices[a].pos - s.mesh.vertices[b].pos)};
            if (Length(float2{seam.a0.x - seam.b0.x, seam.a0.y - seam.b0.y}) > .05f || Length(float2{seam.a1.x - seam.b1.x, seam.a1.y - seam.b1.y}) > .05f) out.push_back(seam);
        }
    }
    return out;
}

SeamGap MeasureSeams(const std::vector<Seam>& seams, const Image& image) {
    SeamGap gap;
    std::vector<float> all;
    for (const auto& s : seams) {
        const int n = Steps(s);
        gap.length += s.length;
        for (int i = 0; i < n; ++i) {
            const float t = (i + .5f) / n;
            std::array<float, 8> a, b;
            const float2 p = Along(s.a0, s.a1, t), q = Along(s.b0, s.b1, t);
            image.Sample(p.x, p.y, a.data());
            image.Sample(q.x, q.y, b.data());
            float worst = 0;
            for (int c = 0; c < std::min(3, image.c); ++c) worst = std::max(worst, 255 * std::abs(LinearToSrgb(a[c]) - LinearToSrgb(b[c])));
            all.push_back(worst);
        }
    }
    if (all.empty()) return gap;
    for (float v : all) { gap.mean += v / double(all.size()); gap.worst = std::max(gap.worst, double(v)); }
    gap.p95 = Quantile(all, .95);
    return gap;
}

void CloseSeams(const Surface& s, const std::vector<Seam>& seams, Image& image) {
    const auto inside = s.Mask();
    Pad(image, inside, 16);
    if (seams.empty()) return;
    // A broad step first: half of the difference on each side, fading over 3 mm.
    Image offset(image.w, image.h, image.c), weight(image.w, image.h, 1);
    std::array<float, 8> a, b;
    auto each = [&](auto&& f) {
        for (const auto& seam : seams) {
            const int n = Steps(seam);
            for (int i = 0; i < n; ++i) {
                const float t = (i + .5f) / n;
                const float2 p = Along(seam.a0, seam.a1, t), q = Along(seam.b0, seam.b1, t);
                image.Sample(p.x, p.y, a.data());
                image.Sample(q.x, q.y, b.data());
                f(p, q);
            }
        }
    };
    std::vector<u8> line(image.Count());
    each([&](float2 p, float2 q) {
        for (int side = 0; side < 2; ++side) {
            const auto reads = Footprint(image, side ? q : p);
            for (int k = 0; k < 4; ++k) {
                for (int c = 0; c < image.c; ++c) offset.At(reads.at[k])[c] += reads.w[k] * .5f * (side ? a[c] - b[c] : b[c] - a[c]);
                weight.v[reads.at[k]] += reads.w[k];
                line[reads.at[k]] = 1;
            }
        }
    });
    Parallel(image.Count(), 1 << 14, [&](size_t from, size_t to) {
        for (size_t i = from; i < to; ++i) if (weight.v[i] > 0) for (int c = 0; c < image.c; ++c) offset.At(i)[c] /= weight.v[i];
    });
    const float reach = std::max(3.f, .3f * s.pxPerCm);
    const Image broad = WeightedBlur(offset, weight, std::max(1.f, reach / 4));
    const auto distance = Distance(line, image.w, image.h);
    Parallel(image.Count(), 1 << 14, [&](size_t from, size_t to) {
        for (size_t i = from; i < to; ++i) {
            const float k = 1 - Smooth(distance[i], 0, reach);
            if (k > 0) for (int c = 0; c < image.c; ++c) image.At(i)[c] = std::max(0.f, image.At(i)[c] + k * broad.At(i)[c]);
        }
    });
    // Then the texels read on the seam itself, a little closer at every turn.
    std::vector<u32> touched;
    for (size_t i = 0; i < line.size(); ++i) if (line[i]) touched.push_back(u32(i));
    for (int turn = 0; turn < 24; ++turn) {
        for (u32 i : touched) { weight.v[i] = 0; std::fill_n(offset.At(i), image.c, 0.f); }
        each([&](float2 p, float2 q) {
            for (int side = 0; side < 2; ++side) {
                const auto reads = Footprint(image, side ? q : p);
                float square = 0;
                for (float w : reads.w) square += w * w;
                for (int k = 0; k < 4; ++k) {
                    for (int c = 0; c < image.c; ++c) offset.At(reads.at[k])[c] += reads.w[k] * reads.w[k] / square * .5f * (side ? a[c] - b[c] : b[c] - a[c]);
                    weight.v[reads.at[k]] += reads.w[k];
                }
            }
        });
        for (u32 i : touched) for (int c = 0; c < image.c; ++c) image.At(i)[c] = std::max(0.f, image.At(i)[c] + offset.At(i)[c] / std::max(weight.v[i], 1e-3f));
    }
}

}  // namespace sx::skin

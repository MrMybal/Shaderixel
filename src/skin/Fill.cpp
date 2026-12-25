// Skin no photo shows: copied from the other side when it was seen there, otherwise the tone of its
// neighbours under a grain laid in space. Tone, grain and fades are read by position, so seams agree.
#include "render/Inpaint.h"
#include "skin/Cloud.h"
#include "skin/Skin.h"

#include <array>
#include <numeric>
#include <optional>
#include <stdexcept>

namespace sx::skin {

namespace {
float Log(float x) { return std::log(std::max(x, 1e-4f)); }

struct Random {  // same numbers on every machine
    u64 state;
    u64 Next() {
        u64 z = (state += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
    int Below(int n) { return int((Next() >> 32) * u64(n) >> 32); }
};

// Small dark spots, which must not appear twice: moles, isolated hairs.
std::vector<u8> Spots(const Surface& s, const Image& luma, const Image& seen, const Image& features) {
    const size_t count = s.tri.size();
    const Image around = WeightedBlur(luma, seen, .35f * s.pxPerCm), fine = WeightedBlur(luma, seen, std::max(.6f, .015f * s.pxPerCm));
    std::vector<u8> dark(count);
    Parallel(count, 1 << 14, [&](size_t a, size_t b) {
        for (size_t i = a; i < b; ++i) dark[i] = seen.v[i] > .5f && features.v[i] < .3f && Log(fine.v[i]) - Log(around.v[i]) < -.2f;
    });
    std::vector<int> labels;
    struct Box { int x0 = 1 << 30, y0 = 1 << 30, x1 = -1, y1 = -1; };
    std::vector<Box> boxes(Components(dark, s.w, s.h, labels) + 1);
    for (int y = 0; y < s.h; ++y) for (int x = 0; x < s.w; ++x) if (const int l = labels[size_t(y) * s.w + x]) {
        auto& b = boxes[l];
        b = {std::min(b.x0, x), std::min(b.y0, y), std::max(b.x1, x), std::max(b.y1, y)};
    }
    const float largest = .7f * s.pxPerCm;
    for (size_t i = 0; i < count; ++i) if (dark[i]) { const auto& b = boxes[labels[i]]; dark[i] = std::max(b.x1 - b.x0, b.y1 - b.y0) < largest; }
    const auto distance = Distance(dark, s.w, s.h);
    for (size_t i = 0; i < count; ++i) dark[i] = distance[i] <= .06f * s.pxPerCm;
    return dark;
}

// A clean square of cheek, or of any well seen skin, turned into a sheet that repeats without a border.
struct Grain {
    std::vector<Image> levels;  // each one half as fine
    float density = 0;          // px per cm
    int x = 0, y = 0, side = 0; // where it was taken
    void At(float3 p, float3 n, float detail, float* rgb) const {
        float w[3] = {std::pow(std::abs(n.x), 5.f), std::pow(std::abs(n.y), 5.f), std::pow(std::abs(n.z), 5.f)};
        const float sum = w[0] + w[1] + w[2] + 1e-6f, norm = std::sqrt(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]) / sum + 1e-6f;
        const float level = std::clamp(std::log2(std::max(density / std::max(detail, 1e-3f), 1.f)), 0.f, float(levels.size() - 1));
        const int l0 = int(level), l1 = std::min(l0 + 1, int(levels.size()) - 1);
        const float uv[3][2] = {{p.y, p.z}, {p.x, p.z}, {p.x, p.y}};
        std::fill_n(rgb, 3, 0.f);
        for (int k = 0; k < 3; ++k) {
            if (w[k] / sum < .002f) continue;
            for (int l : {l0, l1}) {
                const float part = l0 == l1 ? .5f : l == l0 ? 1 - (level - l0) : level - l0;
                const Image& sheet = levels[l];
                const float scale = density / float(1 << l);
                float u = uv[k][0] * scale + 500 + k * 611.f, v = uv[k][1] * scale + 900 + k * 377.f;
                u -= sheet.w * std::floor(u / sheet.w); v -= sheet.h * std::floor(v / sheet.h);
                const int i = int(u) % sheet.w, j = int(v) % sheet.h, i1 = (i + 1) % sheet.w, j1 = (j + 1) % sheet.h;
                const float a = u - std::floor(u), b = v - std::floor(v);
                const float *p00 = sheet.At(size_t(j) * sheet.w + i), *p10 = sheet.At(size_t(j) * sheet.w + i1);
                const float *p01 = sheet.At(size_t(j1) * sheet.w + i), *p11 = sheet.At(size_t(j1) * sheet.w + i1);
                for (int c = 0; c < 3; ++c) rgb[c] += part * w[k] / sum / norm * ((p00[c] * (1 - a) + p10[c] * a) * (1 - b) + (p01[c] * (1 - a) + p11[c] * a) * b);
            }
        }
    }
};

std::optional<Grain> TakeGrain(const Surface& s, const Image& color, const Image& luma, const std::vector<u8>& usable, const Image& cheeks, u64 seed) {
    // Sums over rectangles: usable texels, cheek, and how much the fine detail varies.
    const Image fine = Blur(luma, 1), wide = WeightedBlur(luma, [&] { Image m(s.w, s.h, 1); for (size_t i = 0; i < usable.size(); ++i) m.v[i] = usable[i]; return m; }(), .25f * s.pxPerCm);
    std::vector<std::array<double, 3>> sums(size_t(s.w + 1) * (s.h + 1));
    for (int y = 0; y < s.h; ++y) {
        std::array<double, 3> row{};
        for (int x = 0; x < s.w; ++x) {
            const size_t i = size_t(y) * s.w + x;
            const double e = usable[i] ? std::min(.5, double(std::abs(Log(fine.v[i]) - Log(wide.v[i])))) : 0;
            row[0] += usable[i]; row[1] += cheeks ? cheeks.v[i] : 0; row[2] += e * e;
            auto& to = sums[size_t(y + 1) * (s.w + 1) + x + 1];
            const auto& up = sums[size_t(y) * (s.w + 1) + x + 1];
            for (int k = 0; k < 3; ++k) to[k] = up[k] + row[k];
        }
    }
    Grain g;
    for (float cm = 2.4f; cm > .35f && !g.side; cm *= .8f) {
        const int side = std::min({int(cm * s.pxPerCm), s.w - 2, s.h - 2});
        if (side < 24) break;
        double best = -1e30;
        for (int y = 0; y + side < s.h; y += std::max(1, side / 12)) for (int x = 0; x + side < s.w; x += std::max(1, side / 12)) {
            auto sum = [&](int k) {
                const size_t w = size_t(s.w) + 1;
                return sums[(y + side) * w + x + side][k] - sums[y * w + x + side][k] - sums[(y + side) * w + x][k] + sums[y * w + x][k];
            };
            const double area = double(side) * side;
            if (sum(0) < area * .999) continue;
            const double score = .6 * sum(1) / area - 60 * sum(2) / area;
            if (score > best) { best = score; g.side = side; g.x = x; g.y = y; }
        }
    }
    if (!g.side) return {};
    const int side = g.side;
    Image patch(side, side, 3), whole(side, side, 1, 1);
    std::vector<float> density;
    for (int y = 0; y < side; ++y) for (int x = 0; x < side; ++x) {
        const size_t i = size_t(g.y + y) * s.w + g.x + x;
        std::copy_n(color.At(i), 3, patch.At(size_t(y) * side + x));
        if (s.Has(i)) density.push_back(1 / std::sqrt(std::max(s.TexelArea(s.tri[i]), 1e-12f)));
    }
    g.density = float(Median(density));
    const Image soft = Blur(patch, std::max(1.5f, .085f * g.density));
    for (size_t i = 0; i < patch.v.size(); ++i) patch.v[i] = std::clamp(patch.v[i] / std::max(soft.v[i], 1e-5f), .75f, 1.25f) - 1;
    // Overlapping pieces drawn at random, turned by quarters.
    const int size = 1024, piece = std::clamp(side / 3 / 8 * 8, 16, 96), half = piece / 2;
    std::vector<float> window(piece);
    for (int i = 0; i < piece; ++i) window[i] = .5f - .5f * std::cos(2 * 3.14159265f * (i + .5f) / piece);
    Image sheet(size, size, 3), power(size, size, 1);
    Random random{seed};
    for (int y = 0; y < size; y += half) for (int x = 0; x < size; x += half) {
        const int px = random.Below(side - piece + 1), py = random.Below(side - piece + 1), turn = random.Below(4);
        for (int j = 0; j < piece; ++j) for (int i = 0; i < piece; ++i) {
            const int a = turn == 0 ? i : turn == 1 ? piece - 1 - j : turn == 2 ? piece - 1 - i : j;
            const int b = turn == 0 ? j : turn == 1 ? i : turn == 2 ? piece - 1 - j : piece - 1 - i;
            const size_t to = size_t((y + j) % size) * size + (x + i) % size;
            const float w = window[i] * window[j];
            const float* from = patch.At(size_t(py + b) * side + px + a);
            for (int c = 0; c < 3; ++c) sheet.At(to)[c] += from[c] * w;
            power.v[to] += w * w;
        }
    }
    for (size_t i = 0; i < sheet.Count(); ++i) for (int c = 0; c < 3; ++c) sheet.At(i)[c] /= std::sqrt(std::max(power.v[i], 1e-6f));
    g.levels.push_back(std::move(sheet));
    while (g.levels.size() < 6) g.levels.push_back(Resize(g.levels.back(), g.levels.back().w / 2, g.levels.back().h / 2));
    return g;
}

// Where the other side of the face stands, by the symmetry X = 0.
struct Twin { float2 texel; float3 pos; float trust = 0; };
Twin Mirror(const Surface& s, float3 p, float3 n) {
    p.x = -p.x; n.x = -n.x;
    // Both halves of a face differ by a few millimetres: the closest surface with the same direction is the one.
    float best = 2;
    Twin twin;
    for (const float from : {.15f, .6f, 1.5f}) for (const float side : {1.f, -1.f}) {
        const float3 start = p + n * (from * side), direction = n * -side;
        float t = 0;
        u32 triangle = 0;
        float3 w;
        if (!s.rays.Ray(start, direction, from + best, nullptr, nullptr, &t, &triangle, &w)) continue;
        const float off = std::abs(t - from), facing = Dot(s.Mix(triangle, {w.y, w.z}, &MeshVertex::normal), n);
        if (off >= best || !s.painted[triangle] || facing < .3f) continue;
        best = off;
        twin = {s.Texel(triangle, {w.y, w.z}), start + direction * t, (1 - Smooth(off, 1.2f, 2)) * Smooth(facing, .3f, .6f)};
    }
    return twin;
}

// The end of a photo often holds hair roots, a jewel or some backdrop: skin that departs from its own tone
// there, in contact with the edge, is given up. The features of the face are left alone.
size_t TrimEdges(const Surface& s, const Image& color, const Image& features, Image& seen) {
    const size_t count = s.tri.size();
    std::vector<u8> gone(count);
    for (size_t i = 0; i < count; ++i) gone[i] = s.Has(i) && seen.v[i] <= 0;
    const auto edge = Distance(gone, s.w, s.h);
    Image deep(s.w, s.h, 1), total;
    for (size_t i = 0; i < count; ++i) deep.v[i] = seen.v[i] > 0 ? Smooth(edge[i], .25f * s.pxPerCm, .7f * s.pxPerCm) * (1 - features.v[i]) : 0;
    const Image around = WeightedBlur(color, deep, .6f * s.pxPerCm, &total), fine = WeightedBlur(color, seen, std::max(.7f, .03f * s.pxPerCm));
    std::vector<u8> odd(count);
    Parallel(count, 1 << 14, [&](size_t a, size_t b) {
        for (size_t i = a; i < b; ++i) {
            if (!(seen.v[i] > 0) || edge[i] > .8f * s.pxPerCm || features.v[i] > .3f || total.v[i] < 1e-3f) continue;
            const float *p = fine.At(i), *q = around.At(i);
            const float light = std::abs(Log(Luma(p)) - Log(Luma(q))), hue = std::abs(Log(p[0]) - Log(p[2]) - Log(q[0]) + Log(q[2]));
            odd[i] = light / .15f + hue / .3f > 1;
        }
    });
    std::vector<int> labels;
    std::vector<u8> touching(Components(odd, s.w, s.h, labels) + 1);
    for (size_t i = 0; i < count; ++i) if (odd[i] && edge[i] < 2) touching[labels[i]] = 1;
    size_t cut = 0;
    for (size_t i = 0; i < count; ++i) if (odd[i] && !touching[labels[i]]) odd[i] = 0;
    const auto distance = Distance(odd, s.w, s.h);
    for (size_t i = 0; i < count; ++i) if (seen.v[i] > 0 && distance[i] <= .06f * s.pxPerCm && features.v[i] < .3f) { seen.v[i] = 0; ++cut; }
    return cut;
}
}  // namespace

FillResult FillUnseen(const Surface& s, const Image& input, const Image& confidence, const FillOptions& o) {
    const size_t count = s.tri.size();
    FillResult out;
    Image color = input, luma(s.w, s.h, 1), seen(s.w, s.h, 1), features(s.w, s.h, 1), cheeks;
    if (s.face) { features = ZoneMask(s, {FaceZone(s, "eyes"), FaceZone(s, "brows"), FaceZone(s, "mouth")}); cheeks = ZoneMask(s, {FaceZone(s, "cheeks")}); }
    double area = 0, seenArea = 0;
    for (size_t i = 0; i < count; ++i) {
        if (!s.Has(i)) continue;
        seen.v[i] = confidence.v[i] > .5f;
        luma.v[i] = Luma(color.At(i));
        area += s.TexelArea(s.tri[i]);
        if (seen.v[i] > 0) seenArea += s.TexelArea(s.tri[i]);
    }
    size_t trimmed = 0;
    if (o.trim) {
        Image alone = features;
        if (s.face) alone = ZoneMask(s, {FaceZone(s, "eyes"), FaceZone(s, "brows"), FaceZone(s, "mouth"), FaceZone(s, "nose"), FaceZone(s, "ears")});
        trimmed = TrimEdges(s, color, alone, seen);
    }
    if (seenArea <= 0) throw std::runtime_error("La confiance ne garde aucune peau vue");
    // Below this size a cube holds nothing: a body gets larger ones than a face.
    const float cell = std::max(.04f, float(std::sqrt(area)) / 1000);

    // Share of the surface around a point shown by the photos. Zero on their edge, so nothing is cut sharply.
    using Two = Cloud<2>;
    const auto shown = Two::Gather(s, cell, [&](size_t i, Two::Value& v) { v = {seen.v[i] * s.TexelArea(s.tri[i]), s.TexelArea(s.tri[i])}; return true; });
    const Two tight(shown, std::max(o.fade * .5f, cell)), broad(shown, std::max(o.neckFade * .5f, cell));
    auto photo = [&](float3 p) {
        auto share = [&](const Two& cloud) { const auto v = cloud.At(p); return Smooth(v[1] > 0 ? v[0] / v[1] : 0, .5f, .97f); };
        const float neck = s.face ? Smooth(-p.z, 8.5f, 11.f) : 0;
        const float k = share(tight);
        return neck > 0 ? k * (1 - neck) + std::min(k, share(broad)) * neck : k;
    };
    Image keep(s.w, s.h, 1);
    Parallel(count, 4096, [&](size_t a, size_t b) { for (size_t i = a; i < b; ++i) if (s.Has(i) && seen.v[i] > 0) keep.v[i] = photo(s.Position(i)); });

    const auto spots = Spots(s, luma, seen, features);
    // Tone of the skin the photos show, at growing distances. Hair, jewels and burnt spots do not count.
    std::vector<float> tones;
    for (size_t i = 0; i < count; i += 7) if (seen.v[i] > 0 && features.v[i] < .3f && (!cheeks || cheeks.v[i] > .5f)) tones.push_back(Log(luma.v[i]));
    if (tones.size() < 64) { tones.clear(); for (size_t i = 0; i < count; i += 7) if (seen.v[i] > 0) tones.push_back(Log(luma.v[i])); }
    const float normal = float(Median(tones));
    using Four = Cloud<4>;
    std::array<double, 4> all{};
    std::vector<u8> usable(count);
    for (size_t i = 0; i < count; ++i) {
        const float d = Log(luma.v[i]) - normal;
        usable[i] = seen.v[i] > 0 && confidence.v[i] > .9f && features.v[i] < .3f && !spots[i] && d > -.9f && d < .5f;
    }
    const auto skin = Four::Gather(s, cell, [&](size_t i, Four::Value& v) {
        const float d = Log(luma.v[i]) - normal, w = s.TexelArea(s.tri[i]);
        if (confidence.v[i] < .9f || seen.v[i] <= 0 || spots[i] || d < -.9f || d > .5f || (features.v[i] > .3f && s.face && s.Position(i).z > -3)) return false;
        v = {color.At(i)[0] * w, color.At(i)[1] * w, color.At(i)[2] * w, w};
        return true;
    });
    if (skin.pos.empty()) throw std::runtime_error("Aucune peau vue ne donne son ton");
    for (const auto& v : skin.value) for (int c = 0; c < 4; ++c) all[c] += v[c];
    std::vector<Four> rings;
    std::vector<float> reach;
    for (float r : {.12f, .4f, 1.2f, 3.6f, 9.f, 27.f}) if (r > cell) { rings.emplace_back(skin, r); reach.push_back(r); }
    auto tone = [&](float3 p) {
        float3 sum{};
        float done = 0;
        for (size_t k = 0; k < rings.size() && done < .999f; ++k) {
            const auto v = rings[k].At(p);
            const float a = Smooth(v[3] / (reach[k] * reach[k]), .02f, .35f) * (1 - done);
            if (a > 0) { sum = sum + float3{v[0], v[1], v[2]} * (a / v[3]); done += a; }
        }
        return sum + float3{float(all[0]), float(all[1]), float(all[2])} * ((1 - done) / float(all[3]));
    };

    std::optional<Grain> grain;
    if (o.grain) grain = TakeGrain(s, color, luma, usable, cheeks, o.seed);

    // The other side, without its moles, brought to the tone of the photo next to it.
    Image other, trust;
    if (o.mirror) {
        Image clean(s.w, s.h, 1);
        for (size_t i = 0; i < count; ++i) clean.v[i] = seen.v[i] > 0 && !spots[i];
        Image source = color;
        const Image patch = WeightedBlur(color, clean, .1f * s.pxPerCm);
        for (size_t i = 0; i < count; ++i) if (spots[i] && seen.v[i] > 0) std::copy_n(patch.At(i), 3, source.At(i));
        Pad(source, [&] { std::vector<u8> m(count); for (size_t i = 0; i < count; ++i) m[i] = seen.v[i] > 0; return m; }(), 4);
        other = Image(s.w, s.h, 3);
        trust = Image(s.w, s.h, 1);
        Parallel(count, 2048, [&](size_t a, size_t b) {
            for (size_t i = a; i < b; ++i) {
                if (!s.Has(i)) continue;
                const float3 p = s.Position(i);
                const auto twin = Mirror(s, p, s.Normal(i));
                if (!(twin.trust > 0)) continue;
                trust.v[i] = photo(twin.pos) * twin.trust;
                if (trust.v[i] > 0) source.Sample(twin.texel.x, twin.texel.y, other.At(i));
            }
        });
        using Seven = Cloud<7>;
        const auto both = Seven::Gather(s, cell, [&](size_t i, Seven::Value& v) {
            const float w = std::min(keep.v[i], trust.v[i]) * s.TexelArea(s.tri[i]);
            if (!(w > 0) || spots[i]) return false;
            for (int c = 0; c < 3; ++c) { v[c] = color.At(i)[c] * w; v[3 + c] = other.At(i)[c] * w; }
            v[6] = w;
            return true;
        });
        std::vector<Seven> gains;
        const std::array<float, 3> size{1.2f, 3.6f, 9.f};
        for (float r : size) gains.emplace_back(both, r);
        Parallel(count, 4096, [&](size_t a, size_t b) {
            for (size_t i = a; i < b; ++i) {
                if (!(trust.v[i] > 0) || keep.v[i] >= 1) continue;
                float gain[3] = {}, done = 0;
                for (size_t k = 0; k < size.size() && done < .999f; ++k) {
                    const auto v = gains[k].At(s.Position(i));
                    const float w = Smooth(v[6] / (size[k] * size[k]), .02f, .3f) * (1 - done);
                    if (w > 0) for (int c = 0; c < 3; ++c) gain[c] += w * std::clamp(v[c] / std::max(v[3 + c], 1e-6f * v[6]), .55f, 1.7f);
                    done += w;
                }
                for (int c = 0; c < 3; ++c) other.At(i)[c] *= gain[c] + 1 - done;
            }
        });
    }

    out.color = Image(s.w, s.h, 3);
    out.origin = Image(s.w, s.h, 3);
    out.confidence = Image(s.w, s.h, 1);
    std::array<std::atomic<u64>, 3> tally{};
    Parallel(count, 4096, [&](size_t a, size_t b) {
        std::array<double, 3> part{};
        for (size_t i = a; i < b; ++i) {
            if (!s.Has(i)) continue;
            const float real = keep.v[i], copied = other ? trust.v[i] * (1 - real) : 0, made = std::max(0.f, 1 - real - copied);
            float3 base = float3{color.At(i)[0], color.At(i)[1], color.At(i)[2]} * real;
            if (copied > 0) base = base + float3{other.At(i)[0], other.At(i)[1], other.At(i)[2]} * copied;
            if (made > 0) {
                const float3 p = s.Position(i);
                float3 t = o.tone ? tone(p) : float3{float(all[0]), float(all[1]), float(all[2])} * (1 / float(all[3]));
                if (grain) {
                    float g[3];
                    grain->At(p, s.Normal(i), 1 / std::sqrt(std::max(s.TexelArea(s.tri[i]), 1e-12f)), g);
                    t = {t.x * (1 + o.grainStrength * g[0]), t.y * (1 + o.grainStrength * g[1]), t.z * (1 + o.grainStrength * g[2])};
                }
                base = base + t * made;
            }
            out.color.At(i)[0] = base.x; out.color.At(i)[1] = base.y; out.color.At(i)[2] = base.z;
            out.origin.At(i)[0] = real; out.origin.At(i)[1] = copied; out.origin.At(i)[2] = made;
            out.confidence.v[i] = real + copied * .97f;
            const double cm2 = s.TexelArea(s.tri[i]);
            part[0] += real * cm2; part[1] += copied * cm2; part[2] += made * cm2;
        }
        for (int k = 0; k < 3; ++k) tally[k] += u64(part[k] * 1e6 + .5);
    });

    // Small holes in the middle of real skin, a reflection or a loose hair, continue what surrounds them.
    int holes = 0;
    if (o.inpaint) {
        std::vector<u8> gap(count);
        for (size_t i = 0; i < count; ++i) gap[i] = s.Has(i) && out.origin.At(i)[2] > .5f;
        std::vector<int> labels;
        struct Hole { int x0 = 1 << 30, y0 = 1 << 30, x1 = -1, y1 = -1; double cm2 = 0; bool open = false; };
        std::vector<Hole> list(Components(gap, s.w, s.h, labels) + 1);
        for (int y = 0; y < s.h; ++y) for (int x = 0; x < s.w; ++x) {
            const size_t i = size_t(y) * s.w + x;
            if (!labels[i]) continue;
            auto& h = list[labels[i]];
            h.x0 = std::min(h.x0, x); h.x1 = std::max(h.x1, x); h.y0 = std::min(h.y0, y); h.y1 = std::max(h.y1, y);
            h.cm2 += s.TexelArea(s.tri[i]);
            h.open |= !x || !y || x + 1 == s.w || y + 1 == s.h || !s.Has(i - 1) || !s.Has(i + 1) || !s.Has(i - s.w) || !s.Has(i + s.w);
        }
        for (size_t l = 1; l < list.size(); ++l) {
            const auto& h = list[l];
            const int size = std::max(h.x1 - h.x0, h.y1 - h.y0) + 1;
            if (h.open || h.cm2 > 1 || size > 2 * s.pxPerCm || size < 2) continue;
            const int margin = std::clamp(size, 24, 128), x0 = std::max(0, h.x0 - margin), y0 = std::max(0, h.y0 - margin);
            const int w = std::min(s.w, h.x1 + margin + 1) - x0, hh = std::min(s.h, h.y1 + margin + 1) - y0;
            std::vector<float> rgba(size_t(w) * hh * 4, 1);
            std::vector<u8> hole(size_t(w) * hh);
            std::vector<u8> own(size_t(w) * hh);
            size_t sources = 0;
            for (int y = 0; y < hh; ++y) for (int x = 0; x < w; ++x) {
                const size_t i = size_t(y0 + y) * s.w + x0 + x, j = size_t(y) * w + x;
                for (int c = 0; c < 3; ++c) rgba[j * 4 + c] = LinearToSrgb(out.color.At(i)[c]);
                own[j] = labels[i] == int(l);
                hole[j] = !s.Has(i) || out.origin.At(i)[0] < .9f || spots[i];
                sources += !hole[j];
            }
            if (sources < size_t(w) * hh / 5 || !Inpaint(rgba, w, hh, hole)) continue;
            const auto distance = Distance(own, w, hh);
            for (int y = 0; y < hh; ++y) for (int x = 0; x < w; ++x) {
                const size_t i = size_t(y0 + y) * s.w + x0 + x, j = size_t(y) * w + x;
                const float k = 1 - Smooth(distance[j], 0, 3 + .1f * s.pxPerCm);
                if (!s.Has(i) || k <= 0 || !hole[j]) continue;
                for (int c = 0; c < 3; ++c) out.color.At(i)[c] += (SrgbToLinear(rgba[j * 4 + c]) - out.color.At(i)[c]) * k;
            }
            ++holes;
        }
    }

    const auto seams = FindSeams(s);
    Pad(out.color, s.Mask(), 16);
    const auto before = MeasureSeams(seams, out.color);
    CloseSeams(s, seams, out.color);
    const auto after = MeasureSeams(seams, out.color);
    const double sum = double(tally[0] + tally[1] + tally[2]);
    out.report["photo_share"] = double(tally[0]) / sum;
    out.report["mirrored_share"] = double(tally[1]) / sum;
    out.report["invented_share"] = double(tally[2]) / sum;
    out.report["small_holes"] = holes;
    out.report["trimmed_share"] = double(trimmed) / double(s.covered);
    auto gap = [](const SeamGap& g) { Json j; j["mean"] = g.mean; j["p95"] = g.p95; j["worst"] = g.worst; return j; };
    out.report["seam_cm"] = after.length;
    out.report["seam_levels_before"] = gap(before);
    out.report["seam_levels"] = gap(after);
    if (grain) {
        out.report["grain"]["px_per_cm"] = grain->density;
        for (int v : {grain->x, grain->y, grain->side}) out.report["grain"]["square_px"].Push(v);
    } else if (o.grain) out.report["warning"] = "Pas de carré de peau nette pour prendre le grain : teinte unie";
    return out;
}

}  // namespace sx::skin

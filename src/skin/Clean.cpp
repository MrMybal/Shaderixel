// What an open eye and a closed mouth print on the skin: lashes, their shadow, the dark line between the lips.
// Colors are compared as ratios with the skin beside them, so that one setting serves every skin.
#include "skin/Skin.h"

#include <array>
#include <stdexcept>

namespace sx::skin {

namespace {
struct Window {
    int x = 0, y = 0, w = 0, h = 0, full = 0;
    size_t Count() const { return size_t(w) * h; }
    size_t Full(size_t i) const { return (y + i / w) * size_t(full) + x + i % w; }
    Image Crop(const Image& in) const {
        Image out(w, h, in.c);
        Parallel(Count(), 4096, [&](size_t a, size_t b) { for (size_t i = a; i < b; ++i) std::copy_n(in.At(Full(i)), in.c, out.At(i)); });
        return out;
    }
};

// Box around the texels closer to the rim than reach.
Window Around(const Surface& s, const Image& d, float reach) {
    int x0 = s.w, y0 = s.h, x1 = 0, y1 = 0;
    for (int y = 0; y < s.h; ++y) for (int x = 0; x < s.w; ++x) if (d.v[size_t(y) * s.w + x] < reach) {
        x0 = std::min(x0, x); x1 = std::max(x1, x); y0 = std::min(y0, y); y1 = std::max(y1, y);
    }
    if (x1 < x0) throw std::runtime_error("L’ouverture ne touche pas la texture");
    return {x0, y0, x1 - x0 + 1, y1 - y0 + 1, s.w};
}

// Largest (or smallest) value in a square, in both directions one after the other.
Image Extreme(const Image& in, int radius, bool largest) {
    Image out = in;
    if (radius < 1) return out;
    auto better = [&](float a, float b) { return largest ? std::max(a, b) : std::min(a, b); };
    auto line = [&](std::vector<float>& v) {
        const int n = int(v.size()), k = 2 * radius + 1;
        const float none = largest ? -1e9f : 1e9f;
        std::vector<float> p(n + 2 * radius, none), l(p.size()), r(p.size());
        std::ranges::copy(v, p.begin() + radius);
        const int m = int(p.size());
        for (int i = 0; i < m; ++i) l[i] = i % k ? better(l[i - 1], p[i]) : p[i];
        for (int i = m; i-- > 0;) r[i] = i == m - 1 || (i + 1) % k == 0 ? p[i] : better(r[i + 1], p[i]);
        for (int i = 0; i < n; ++i) v[i] = better(r[i], l[i + 2 * radius]);
    };
    Rows(in.h, [&](int y) { std::vector<float> v(out.v.begin() + size_t(y) * in.w, out.v.begin() + size_t(y + 1) * in.w); line(v); std::ranges::copy(v, out.v.begin() + size_t(y) * in.w); });
    Rows(in.w, [&](int x) { std::vector<float> v(in.h); for (int y = 0; y < in.h; ++y) v[y] = out.v[size_t(y) * in.w + x]; line(v); for (int y = 0; y < in.h; ++y) out.v[size_t(y) * in.w + x] = v[y]; });
    return out;
}
Image Close(const Image& in, int radius) { return Extreme(Extreme(in, radius, true), radius, false); }
Image Open(const Image& in, int radius) { return Extreme(Extreme(in, radius, false), radius, true); }

// Natural logarithm of a color as lightness, red against green, green against blue.
void ToTone(const float* rgb, float* t) {
    const float r = std::log(std::max(rgb[0], 1e-3f)), g = std::log(std::max(rgb[1], 1e-3f)), b = std::log(std::max(rgb[2], 1e-3f));
    t[0] = .25f * r + .65f * g + .1f * b; t[1] = r - g; t[2] = g - b;
}
void ToColor(const float* t, float* rgb) {
    const float g = t[0] - .25f * t[1] + .1f * t[2];
    rgb[0] = std::exp(g + t[1]); rgb[1] = std::exp(g); rgb[2] = std::exp(g - t[2]);
}
Image Channel(const Image& in, int c) {
    Image out(in.w, in.h, 1);
    for (size_t i = 0; i < in.Count(); ++i) out.v[i] = in.At(i)[c];
    return out;
}
void Mix(float* a, const float* b, float k, int n = 3) { for (int c = 0; c < n; ++c) a[c] += (b[c] - a[c]) * k; }

// A square of plain skin, laid elsewhere by small pieces taken anywhere in it and melted together: no visible repeat.
struct Patch {
    int x = 0, y = 0, size = 0;
    bool any = false;
    struct Piece { size_t from; float weight; };
    std::array<Piece, 4> At(int u, int v, int w) const {
        const int cell = std::max(4, size / 4);
        const float px = float(u) / cell, py = float(v) / cell, fx = Smooth(px - std::floor(px), 0, 1), fy = Smooth(py - std::floor(py), 0, 1);
        std::array<Piece, 4> out;
        float sum = 0;
        for (int k = 0; k < 4; ++k) {
            const int cx = u / cell + (k & 1), cy = v / cell + (k >> 1);
            u32 h = u32(cx) * 0x8DA6B343u ^ u32(cy) * 0xD8163841u ^ 0x5BD1E995u;
            h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15;
            const int free = size - 2 * cell, ox = int(h & 0xFFFF) % (free + 1), oy = int(h >> 16) % (free + 1);
            const float weight = (k & 1 ? fx : 1 - fx) * (k >> 1 ? fy : 1 - fy);
            out[k] = {size_t(y + oy + v - (cy - 1) * cell) * w + x + ox + u - (cx - 1) * cell, weight};
            sum += weight * weight;
        }
        for (auto& p : out) p.weight /= std::sqrt(sum);  // pieces that do not match keep the depth of the grain
        return out;
    }
};
Patch FindPatch(const Image& cost, int size) {
    Patch best;
    if (size < 8) return best;  // smaller than two of its pieces (a face of few pixels): no grain to take
    float least = 1e9f;
    for (int y = 0; y + size <= cost.h; y += 4) for (int x = 0; x + size <= cost.w; x += 4) {
        float sum = 0;
        for (int v = 0; v < 9; ++v) for (int u = 0; u < 9; ++u) sum += cost.v[size_t(y + v * (size - 1) / 8) * cost.w + x + u * (size - 1) / 8];
        if (sum < least) { least = sum; best = {x, y, size, sum < 81 * .5f}; }
    }
    return best;
}

struct Area {
    Window at;
    Image tone;             // lightness and tint
    Image d;                // to the rim
    std::vector<u8> has;
    std::vector<float3> pos;
    float s = 1;            // texels of the reference texture to texels of this one
};
Area OpenArea(const Surface& s, const Image& color, const Image& distance, float reach) {
    Area a;
    a.at = Around(s, distance, reach);
    a.d = a.at.Crop(distance);
    a.tone = Image(a.at.w, a.at.h, 3);
    a.has.resize(a.at.Count());
    a.pos.resize(a.at.Count());
    a.s = s.pxPerCm / 110;
    for (size_t i = 0; i < a.at.Count(); ++i) {
        const size_t f = a.at.Full(i);
        if ((a.has[i] = s.Has(f))) { a.pos[i] = s.Position(f); ToTone(color.At(f), a.tone.At(i)); }
    }
    return a;
}
Image Weight(const Area& a) { Image w(a.at.w, a.at.h, 1); for (size_t i = 0; i < w.v.size(); ++i) w.v[i] = a.has[i]; return w; }

// The dark line that runs along the lid, without the lashes across it.
Image Crease(const Area& a, const Image& light) {
    const int w = a.at.w, h = a.at.h;
    const Image field = WeightedBlur(a.d, Weight(a), 8 * a.s);
    Image line = light;
    constexpr int steps = 11;
    Rows(h, [&](int y) {
        for (int x = 0; x < w; ++x) {
            const size_t i = size_t(y) * w + x;
            if (!a.has[i] || a.d.v[i] > .9f || a.d.v[i] < 0) continue;
            const float gx = field.Sample1(x + 3.5f, y + .5f) - field.Sample1(x - 2.5f, y + .5f), gy = field.Sample1(x + .5f, y + 3.5f) - field.Sample1(x + .5f, y - 2.5f);
            const float turn = std::atan2(gx, -gy);
            float darkest = 1e9f;
            for (int k = -4; k <= 4; ++k) {
                const float angle = turn + .15f * k, dx = std::cos(angle) * 5 * a.s, dy = std::sin(angle) * 5 * a.s;
                std::array<float, steps> v;
                for (int n = 0; n < steps; ++n) v[n] = light.Sample1(x + .5f + dx * (n - steps / 2), y + .5f + dy * (n - steps / 2));
                std::nth_element(v.begin(), v.begin() + 8, v.end());
                darkest = std::min(darkest, v[8]);
            }
            line.v[i] = darkest;
        }
    });
    return line;
}

// How far the closed eye replaces the skin: up to the brow, but only the lashes under the eye.
float LidReach(float below) { return 1.45f - .45f * below; }
float Below(const Opening& eye, float3 p) { return Smooth(eye.center.z - p.z, .1f, .55f); }

struct Cleaned {
    Image open, closed;          // tones of the window
    Image open01, closed01;      // how much of each comes from the cleaning
    Patch grain;
};

Cleaned CleanEye(const Area& a, const Opening& eye, float reach) {
    const size_t count = a.at.Count();
    const auto r = [&](float texels) { return std::max(1, int(std::lround(texels * a.s))); };
    Image light = Channel(a.tone, 0);
    const Image has = Weight(a);
    light = WeightedBlur(light, has, a.s);
    auto below = [&](size_t i) { return Below(eye, a.pos[i]); };

    // Plain skin under the eye gives the usual lightness and the depth of its own pores.
    const Image dips = Close(light, r(8));
    std::vector<float> calm, pore;
    for (size_t i = 0; i < count; ++i) if (a.has[i] && a.d.v[i] > .6f && a.d.v[i] < 1.7f && a.pos[i].z < eye.center.z) { calm.push_back(light.v[i]); pore.push_back(dips.v[i] - light.v[i]); }
    if (calm.size() < 200) throw std::runtime_error("Pas assez de peau autour de l’œil");
    const float usual = float(Median(calm)), thin = std::clamp(1.4f * float(Quantile(pore, .9)), .05f, .16f);

    const Image bumps = Open(light, r(12)), wide = Close(light, r(15));
    Image plain(a.at.w, a.at.h, 1);
    for (size_t i = 0; i < count; ++i) if (a.has[i])
        plain.v[i] = a.d.v[i] > .6f && a.d.v[i] < 1.8f && light.v[i] > usual - .6f && light.v[i] < usual + .6f && wide.v[i] - light.v[i] < 2 * thin;
    Image around = Spread(a.tone, plain);
    around = Blur(around, 9 * a.s);

    // Texels of healthy skin: neither strokes nor their blur, neither glints nor anything of another color.
    Image good(a.at.w, a.at.h, 1);
    for (size_t i = 0; i < count; ++i) if (a.has[i]) {
        const float *t = a.tone.At(i), *n = around.At(i), dark = n[0] - light.v[i];
        const bool gray = dark > .14f && t[1] + t[2] < .72f * (n[1] + n[2]);
        good.v[i] = a.d.v[i] > .12f && wide.v[i] - light.v[i] < thin && light.v[i] - bumps.v[i] < 1.6f * thin && dark < .42f && dark > -.35f && !gray && std::abs(t[1] - n[1]) < .3f;
    }
    good = Extreme(good, r(1), false);
    Image base = Spread(a.tone, good);
    base = Blur(base, 6 * a.s);
    for (size_t i = 0; i < count; ++i) {
        float* t = base.At(i);
        const float* n = around.At(i);
        t[0] = std::clamp(t[0], n[0] - .15f, n[0] + .06f);
        t[1] = std::max(t[1], n[1] - .03f); t[2] = std::max(t[2], n[2] - .05f);
        const float wet = 1 - Smooth(a.d.v[i], .02f, .15f);
        t[0] -= .05f * wet; t[1] += .05f * wet;
    }
    base = Blur(base, 3 * a.s);

    // Grain of the skin just under the eye.
    Cleaned out;
    Image cost(a.at.w, a.at.h, 1, 1);
    for (size_t i = 0; i < count; ++i) if (a.has[i] && a.d.v[i] > .5f && plain.v[i] + (a.d.v[i] < .6f) > 0 && a.pos[i].z < eye.center.z)
        cost.v[i] = std::min(1.f, (wide.v[i] - light.v[i]) / (4 * thin) + .12f * (a.d.v[i] - .5f));
    out.grain = FindPatch(cost, std::min({r(88), a.at.w, a.at.h}));
    const Image flat = WeightedBlur(a.tone, has, 7 * a.s);
    auto grain = [&](size_t i) {
        if (!out.grain.any) return 0.f;
        float sum = 0;
        for (const auto& piece : out.grain.At(int(i % a.at.w), int(i / a.at.w), a.at.w)) sum += piece.weight * (a.tone.At(piece.from)[0] - flat.At(piece.from)[0]);
        return std::clamp(sum, -.12f, .12f);
    };

    // The pink corner beside the nose is skin of the eye itself.
    float3 inner = eye.rim[0];
    for (const float3& p : eye.rim) if (std::abs(p.x) < std::abs(inner.x)) inner = p;
    Image pink(a.at.w, a.at.h, 1);
    for (size_t i = 0; i < count; ++i) if (a.has[i])
        pink.v[i] = (1 - Smooth(Length(a.pos[i] - inner), .22f, .5f)) * Smooth(a.d.v[i], 0, .06f) * Smooth(a.tone.At(i)[1] - around.At(i)[1], .05f, .2f) * Smooth(light.v[i] - around.At(i)[0], -.5f, -.25f);
    pink = Blur(Close(pink, r(4)), 3 * a.s);

    Image dirty(a.at.w, a.at.h, 1);
    for (size_t i = 0; i < count; ++i) dirty.v[i] = a.has[i] && good.v[i] < .5f;
    const Image broad = WeightedBlur(Extreme(dirty, r(5), true), has, 9 * a.s);
    dirty = WeightedBlur(Extreme(dirty, r(3), true), has, 3.5f * a.s);
    // The closed lid is lit as evenly as the skin around it.
    Image even = base;
    for (size_t i = 0; i < count; ++i) even.At(i)[0] = std::max(even.At(i)[0], around.At(i)[0] - .1f);
    even = Blur(even, 7 * a.s);

    const Image line = Crease(a, WeightedBlur(Channel(a.tone, 0), has, 2 * a.s));
    Image fold = Close(line, r(14));
    std::vector<u8> marks(count);
    for (size_t i = 0; i < count; ++i) { fold.v[i] = line.v[i] - fold.v[i]; marks[i] = a.has[i] && fold.v[i] < -.07f && a.d.v[i] > .1f && a.d.v[i] < .95f && below(i) < .5f; }
    {   // The crease is long and stands away from the rim. What is left of the lashes makes shorter lines, closer to it.
        std::vector<int> labels;
        const int n = Components(marks, a.at.w, a.at.h, labels);
        std::vector<float> low(n + 1, 1e9f), high(n + 1, -1e9f), apart(n + 1), size(n + 1);
        for (size_t i = 0; i < count; ++i) if (const int l = labels[i]) { low[l] = std::min(low[l], a.pos[i].x); high[l] = std::max(high[l], a.pos[i].x); apart[l] += a.d.v[i]; ++size[l]; }
        float best = 0;
        for (int l = 1; l <= n; ++l) { size[l] = high[l] - low[l] > .5f ? (high[l] - low[l]) * apart[l] / size[l] : 0; best = std::max(best, size[l]); }
        Image kept(a.at.w, a.at.h, 1);
        for (size_t i = 0; i < count; ++i) kept.v[i] = labels[i] && size[labels[i]] > .55f * best;
        kept = Blur(Extreme(kept, r(4), true), 2 * a.s);
        for (size_t i = 0; i < count; ++i) fold.v[i] *= std::min(1.f, kept.v[i]);
    }
    fold = WeightedBlur(fold, has, 2.5f * a.s);

    out.open = out.closed = a.tone;
    out.open01 = out.closed01 = Image(a.at.w, a.at.h, 1);
    for (size_t i = 0; i < count; ++i) if (a.has[i]) {
        const float d = a.d.v[i], low = below(i);
        const float near01 = 1 - Smooth(d, .1f, .22f), own = 1 - pink.v[i];
        const float open = std::clamp(std::max(1.5f * dirty.v[i], near01), 0.f, 1.f) * own * (1 - Smooth(d, .84f * reach, .99f * reach));
        const float closed = std::clamp(std::max(1.7f * broad.v[i], near01), 0.f, 1.f) * own * (1 - Smooth(d, LidReach(low) - .35f, LidReach(low)));
        float t[3];
        std::copy_n(even.At(i), 3, t);
        const float pores = grain(i) * Smooth(d, .02f, .2f);
        t[0] += pores;
        Mix(out.closed.At(i), t, closed);
        std::copy_n(base.At(i), 3, t);
        const float crease = std::clamp(.85f * fold.v[i], -.5f, 0.f) * (1 - low) * Smooth(d, .12f, .3f);
        t[0] += pores + crease; t[1] -= .3f * crease; t[2] -= .15f * crease;  // skin in the shade of skin is redder
        Mix(out.open.At(i), t, open);
        out.open01.v[i] = open;
        out.closed01.v[i] = closed;
    }
    return out;
}

struct Mouth {
    Image tone, changed;   // tones of the window; share of the lips made again
    std::array<std::array<double, 3>, 2> lips{};  // upper, lower
    double before = 0, after = 0;                 // delta E between the rim and the lip it belongs to
};

Mouth CleanMouth(const Area& a, const Surface& s, const Opening& mouth, const Image& lipMask) {
    const size_t count = a.at.Count();
    const auto r = [&](float texels) { return std::max(1, int(std::lround(texels * a.s))); };
    const Image has = Weight(a), lip = a.at.Crop(lipMask);
    const Image light = WeightedBlur(Channel(a.tone, 0), has, a.s), calm = WeightedBlur(light, has, 4 * a.s);
    const float half = .5f * mouth.size.x;
    float3 ends[2] = {mouth.rim[0], mouth.rim[0]};
    for (const float3& p : mouth.rim) { if (p.x < ends[0].x) ends[0] = p; if (p.x > ends[1].x) ends[1] = p; }

    // 1 on the upper lip, 0 on the lower one. In the fold, the lip facing down is the upper one.
    std::vector<float> upper(count), corner(count, 9);
    for (size_t i = 0; i < count; ++i) if (a.has[i]) {
        const float3 p = a.pos[i];
        upper[i] = Smooth((p.z - mouth.center.z) / .12f - 1.2f * s.Normal(a.at.Full(i)).z, -.8f, .8f);
        corner[i] = std::min(Length(p - ends[0]), Length(p - ends[1]));
    }

    {
        Image side(a.at.w, a.at.h, 1);
        side.v = upper;
        upper = WeightedBlur(side, has, 7 * a.s).v;
    }

    // Each lip has its own color, measured away from the line and the corners. Lips like the skin around: the skin of the rim.
    Mouth out;
    std::array<std::array<float, 3>, 2> own{};
    bool known[2] = {};
    for (int side = 0; side < 2; ++side) {
        std::vector<size_t> list;
        for (const auto [share, least] : {std::pair(.3f, .6f), std::pair(.6f, .6f), std::pair(.6f, -1.f)}) {
            if (least < 0 && !list.empty()) break;
            list.clear();
            for (size_t i = 0; i < count; ++i) if (a.has[i] && lip.v[i] > least && a.d.v[i] > .1f && a.d.v[i] < 1 && std::abs(a.pos[i].x - mouth.center.x) < share * half && (upper[i] > .5f) != bool(side)) list.push_back(i);
            if (list.size() > 100) break;
        }
        float floor = -1e9f;
        for (int pass = 0; pass < 2 && !list.empty(); ++pass) {
            std::array<std::vector<float>, 3> v;
            for (size_t i : list) if (calm.v[i] >= floor) for (int c = 0; c < 3; ++c) v[c].push_back(a.tone.At(i)[c]);
            for (int c = 0; c < 3; ++c) own[side][c] = float(Median(v[c]));
            floor = own[side][0] - .1f;
        }
        known[side] = !list.empty();
    }
    for (int side = 0; side < 2; ++side) if (!known[side]) own[side] = own[!side];
    if (!known[0] && !known[1]) throw std::runtime_error("Lèvres introuvables autour de la bouche");
    Image wanted(a.at.w, a.at.h, 3), sound(a.at.w, a.at.h, 1), spread(a.at.w, a.at.h, 3);
    for (size_t i = 0; i < count; ++i) for (int c = 0; c < 3; ++c) wanted.At(i)[c] = own[0][c] * upper[i] + own[1][c] * (1 - upper[i]);
    for (size_t i = 0; i < count; ++i) if (a.has[i])
        sound.v[i] = lip.v[i] > .6f && a.d.v[i] > .04f && calm.v[i] > wanted.At(i)[0] - .16f && a.tone.At(i)[1] > wanted.At(i)[1] - .12f;
    sound = Extreme(sound, r(2), false);
    for (size_t i = 0; i < count; ++i) {
        const float w = sound.v[i] + .02f * (a.has[i] && std::abs(a.d.v[i]) < .6f);
        for (int c = 0; c < 3; ++c) spread.At(i)[c] = sound.v[i] > .5f ? a.tone.At(i)[c] : wanted.At(i)[c];
        sound.v[i] = std::min(1.f, w);
    }
    const Image healthy = Blur(Spread(spread, sound), 7 * a.s);

    // Skin beside the corners: only its shadow goes. The broad change is added, so that hairs and pores stay.
    Image skin(a.at.w, a.at.h, 1);
    for (size_t i = 0; i < count; ++i) skin.v[i] = a.has[i] && lip.v[i] < .25f && a.d.v[i] > .03f;
    // A beard is dark by its hairs, which are sharp; a shadow is soft. The beard keeps its tone.
    Image sharp(a.at.w, a.at.h, 1), apart(a.at.w, a.at.h, 1);
    const Image fine = WeightedBlur(light, has, 5 * a.s);
    for (size_t i = 0; i < count; ++i) { sharp.v[i] = (light.v[i] - fine.v[i]) * (light.v[i] - fine.v[i]); apart.v[i] = skin.v[i] * Smooth(a.d.v[i], .1f, .25f); }
    sharp = WeightedBlur(sharp, apart, 12 * a.s);
    for (size_t i = 0; i < count; ++i) sharp.v[i] = Smooth(std::sqrt(sharp.v[i]), .055f, .1f) * Smooth(corner[i], .5f, 1.f);
    sharp = WeightedBlur(sharp, has, 8 * a.s);
    // Lightness is read on the light parts: between scattered hairs the skin stays light, in a shadow nothing does.
    auto lights = [&](const Image& tone) {
        Image out = tone;
        const Image top = Close(WeightedBlur(Channel(tone, 0), has, a.s), r(13));
        for (size_t i = 0; i < count; ++i) out.At(i)[0] = top.v[i];
        return out;
    };
    Image share;
    Image broad = WeightedBlur(lights(a.tone), skin, 16 * a.s, &share);
    Image away(a.at.w, a.at.h, 1);
    for (size_t i = 0; i < count; ++i) away.v[i] = skin.v[i] > 0 && corner[i] > 1.7f && corner[i] < 3.2f && share.v[i] > .5f;
    const Image target = Blur(Spread(broad, away), 6 * a.s), soft = Blur(skin, 4 * a.s);
    out.tone = a.tone;
    auto lighten = [&](const Image& now, const Image& wish, auto&& amount) {
        for (size_t i = 0; i < count; ++i) if (a.has[i]) {
            const float *t = wish.At(i), *n = now.At(i);
            const float gap[3] = {std::clamp(t[0] - n[0], 0.f, .8f), std::clamp(t[1] - n[1], -.2f, .2f), std::clamp(t[2] - n[2], -.2f, .2f)};
            const float k = amount(i, gap[0]) * (1 - sharp.v[i]), dark = Smooth(gap[0], .02f, .2f);
            for (int c = 0; c < 3; ++c) out.tone.At(i)[c] += gap[c] * k * (c ? .8f * dark : 1.f);
        }
    };
    lighten(broad, target, [&](size_t i, float) { return .82f * (1 - Smooth(corner[i], .7f, 1.7f)) * soft.v[i]; });
    broad = WeightedBlur(lights(out.tone), skin, 9 * a.s, &share);
    lighten(broad, target, [&](size_t i, float gap) { return .9f * (1 - Smooth(corner[i], .9f, 1.7f)) * Smooth(share.v[i], .1f, .5f) * Smooth(gap, .05f, .25f) * std::max(soft.v[i], 1 - Smooth(lip.v[i], .2f, .6f)); });

    // The lips: the dark line at the contact and near the corners becomes lip again, a little darker inwards.
    const Image wide = Close(light, r(14));
    Image dark(a.at.w, a.at.h, 1), strokes(a.at.w, a.at.h, 1);
    for (size_t i = 0; i < count; ++i) strokes.v[i] = a.has[i] && wide.v[i] - light.v[i] > .2f;
    strokes = WeightedBlur(Extreme(strokes, r(3), true), has, 2.5f * a.s);
    for (size_t i = 0; i < count; ++i) if (a.has[i]) {
        const float d = a.d.v[i], m = lip.v[i] * Smooth(lip.v[i], .2f, .6f);
        float k = Smooth(healthy.At(i)[0] - calm.v[i], .1f, .32f) * (1 - Smooth(d, .5f, 1.f));
        k = std::max(k, 1 - Smooth(d, .05f, .2f));
        k = std::max(k, std::min(1.f, 1.3f * strokes.v[i]) * (1 - Smooth(d, .4f, .8f)));
        dark.v[i] = k * std::max(m, 1 - Smooth(d, .02f, .1f));
    }
    dark = WeightedBlur(dark, has, 3 * a.s);
    const Image smooth = WeightedBlur(a.tone, has, 5 * a.s);
    out.changed = Image(a.at.w, a.at.h, 1);
    for (size_t i = 0; i < count; ++i) if (a.has[i]) {
        const float d = a.d.v[i], in = Smooth(-d, 0, 1), beside = .45f * (1 - Smooth(corner[i], .3f, 1.5f));
        float t[3];
        std::copy_n(healthy.At(i), 3, t);
        Mix(t, target.At(i), beside);
        t[0] -= .45f * in + .08f * (1 - Smooth(corner[i], .2f, 1.4f));
        t[1] += .12f * in;
        t[0] += .7f * std::clamp(a.tone.At(i)[0] - smooth.At(i)[0], -.06f, .1f) * Smooth(d, .02f, .25f);
        const float k = d < 0 ? 1 : dark.v[i];
        Mix(out.tone.At(i), t, k);
        out.changed.v[i] = k;
    }
    // In the corners the lip melts into the skin.
    const Image melted = WeightedBlur(out.tone, has, 15 * a.s);
    for (size_t i = 0; i < count; ++i) if (a.has[i]) {
        const float k = (1 - Smooth(corner[i], .45f, 1.2f)) * (1 - Smooth(std::abs(a.d.v[i]), .3f, .6f));
        Mix(out.tone.At(i), melted.At(i), k);
    }
    // No dark spot is left where both lips meet.
    broad = WeightedBlur(out.tone, has, 9 * a.s);
    Image both = target;
    for (size_t i = 0; i < count; ++i) Mix(both.At(i), healthy.At(i), .8f * lip.v[i]);
    lighten(broad, both, [&](size_t i, float gap) { return .9f * (1 - Smooth(corner[i], .5f, 1.3f)) * Smooth(gap, .1f, .3f) * Smooth(a.d.v[i], -.12f, .03f); });
    std::vector<float> gaps[2];
    for (size_t i = 0; i < count; ++i) if (a.has[i] && a.d.v[i] >= 0 && a.d.v[i] < .06f && std::abs(a.pos[i].x - mouth.center.x) < .75f * half) {
        float lab[3][3], c[3];
        ToColor(a.tone.At(i), c); Lab(c, lab[0]);
        ToColor(out.tone.At(i), c); Lab(c, lab[1]);
        ToColor(wanted.At(i), c); Lab(c, lab[2]);
        for (int k = 0; k < 2; ++k) gaps[k].push_back(std::hypot(lab[k][0] - lab[2][0], lab[k][1] - lab[2][1], lab[k][2] - lab[2][2]));
    }
    if (!gaps[0].empty()) { out.before = Quantile(gaps[0], .9); out.after = Quantile(gaps[1], .9); }
    for (int side = 0; side < 2; ++side) { float c[3]; ToColor(own[side].data(), c); for (int k = 0; k < 3; ++k) out.lips[side][k] = c[k]; }
    return out;
}
}  // namespace

CleanResult CleanOpenings(const Surface& s, const Image& color, const Image& normal, const Image& gloss, const CleanOptions& o) {
    CleanResult out;
    out.color = color; out.normal = normal; out.gloss = gloss;
    out.report["eyes"] = Json::Array();
    std::vector<const Opening*> eyes;
    for (const auto& opening : o.openings) if (opening.name != "mouth") eyes.push_back(&opening);
    struct Lid { Window at; Image color, share; float u, v, size; std::string name; };
    std::vector<Lid> lids;
    // Other maps of a window: the grain of the patch, then what surrounds the changed area.
    auto maps = [&](const Area& a, const Image& changed, const Patch* patch) {
        const size_t count = a.at.Count();
        if (normal) {
            const Image old = a.at.Crop(normal);
            for (size_t i = 0; i < count; ++i) if (a.has[i] && changed.v[i] * o.strength > 0) {
                float n[3] = {.5f, .5f, 1};
                if (patch && patch->any) for (const auto& piece : patch->At(int(i % a.at.w), int(i / a.at.w), a.at.w))
                    for (int c = 0; c < 2; ++c) n[c] += piece.weight * (old.At(piece.from)[c] - .5f);
                float* to = out.normal.At(a.at.Full(i));
                Mix(to, n, changed.v[i] * o.strength);
                const float3 v = Normalize(float3{to[0], to[1], to[2]} * 2 - float3{1, 1, 1});
                to[0] = v.x * .5f + .5f; to[1] = v.y * .5f + .5f; to[2] = v.z * .5f + .5f;
            }
        }
        if (gloss) {
            Image keep(a.at.w, a.at.h, 1);
            for (size_t i = 0; i < count; ++i) keep.v[i] = a.has[i] && a.d.v[i] > 0 && changed.v[i] < .05f;
            const Image fill = Spread(a.at.Crop(gloss), keep);
            for (size_t i = 0; i < count; ++i) if (a.has[i] && changed.v[i] > 0) {
                float* to = out.gloss.At(a.at.Full(i));
                for (int c = 0; c < gloss.c; ++c) if (c != 1) to[c] += (fill.At(i)[c] - to[c]) * changed.v[i] * o.strength;
            }
        }
    };
    for (const Opening* eye : eyes) {
        const Image d = RimDistance(s, *eye, 2.6f);
        const Area a = OpenArea(s, color, d, 2);
        const Cleaned c = CleanEye(a, *eye, o.reach);
        Lid lid{a.at, Image(a.at.w, a.at.h, 3), Image(a.at.w, a.at.h, 1), 0, 0, 0, eye->name};
        double changed = 0, farthest = 0;
        int x0 = a.at.w, y0 = a.at.h, x1 = 0, y1 = 0;
        for (size_t i = 0; i < a.at.Count(); ++i) if (a.has[i]) {
            const size_t f = a.at.Full(i);
            float rgb[3];
            std::copy_n(color.At(f), 3, lid.color.At(i));
            if (c.open01.v[i] > 0) { ToColor(c.open.At(i), rgb); Mix(out.color.At(f), rgb, o.strength); }
            if (c.closed01.v[i] > 0) { ToColor(c.closed.At(i), rgb); Mix(lid.color.At(i), rgb, o.strength); }
            changed += c.open01.v[i] * s.TexelArea(s.tri[f]);
            if (c.open01.v[i] > 0) farthest = std::max(farthest, double(a.d.v[i]));
            const float low = Below(*eye, a.pos[i]);
            lid.share.v[i] = 1 - Smooth(a.d.v[i], LidReach(low) - .35f, LidReach(low));
            if (lid.share.v[i] > 0) { const int x = int(i % a.at.w), y = int(i / a.at.w); x0 = std::min(x0, x); x1 = std::max(x1, x + 1); y0 = std::min(y0, y); y1 = std::max(y1, y + 1); }
        }
        maps(a, c.open01, &c.grain);
        // Square of the texture shown by the closed eye, with a margin.
        lid.size = 1.04f * std::max(x1 - x0, y1 - y0);
        lid.u = a.at.x + .5f * (x0 + x1) - .5f * lid.size;
        lid.v = a.at.y + .5f * (y0 + y1) - .5f * lid.size;
        for (const auto& r : o.lidSquares) if (r.name == eye->name) { lid.u = r.u * s.w; lid.v = r.v * s.h; lid.size = r.size * s.w; }
        Json row = Json::Object();
        row["name"] = eye->name;
        row["changed_cm2"] = changed;
        row["farthest_change_cm"] = farthest;
        row["grain_found"] = c.grain.any;
        out.report["eyes"].Push(row);
        lids.push_back(std::move(lid));
    }
    if (!lids.empty()) {
        // Side by side, in the order of the texture.
        std::ranges::stable_sort(lids, {}, [](const Lid& l) { return l.u; });
        const int side = o.lidSize;
        out.lids = Image(side * int(lids.size()), side, 4);
        out.report["closed_eyes"] = Json::Array();
        for (size_t k = 0; k < lids.size(); ++k) {
            const Lid& lid = lids[k];
            // The whole skin of the square, with the clean lid in it.
            Image whole = out.color, share(s.w, s.h, 1);
            for (size_t i = 0; i < lid.at.Count(); ++i) { const size_t f = lid.at.Full(i); if (s.Has(f)) { std::copy_n(lid.color.At(i), 3, whole.At(f)); share.v[f] = lid.share.v[i]; } }
            const int fine = std::max(1, int(std::ceil(lid.size / side)));
            Rows(side, [&](int y) {
                for (int x = 0; x < side; ++x) {
                    float sum[4] = {}, c[3];
                    for (int v = 0; v < fine; ++v) for (int u = 0; u < fine; ++u) {
                        const float px = lid.u + (x + (u + .5f) / fine) * lid.size / side, py = lid.v + (y + (v + .5f) / fine) * lid.size / side;
                        whole.Sample(px, py, c);
                        for (int q = 0; q < 3; ++q) sum[q] += c[q];
                        sum[3] += share.Sample1(px, py);
                    }
                    float* to = out.lids.At(size_t(y) * out.lids.w + k * side + x);
                    for (int q = 0; q < 4; ++q) to[q] = sum[q] / float(fine * fine);
                }
            });
            Json row = Json::Object();
            row["name"] = lid.name;
            row["column"] = int(k);
            for (float v : {lid.u / s.w, lid.v / s.h, lid.size / s.w, lid.size / s.h}) row["uv_square"].Push(v);  // left, top, width, height
            out.report["closed_eyes"].Push(row);
        }
    }
    for (const auto& opening : o.openings) if (opening.name == "mouth") {
        double contrast = 0;
        const Image lips = LipMask(s, color, opening, &contrast);
        const Image d = RimDistance(s, opening, 3.6f);
        const Area a = OpenArea(s, color, d, 3.4f);
        const Mouth m = CleanMouth(a, s, opening, lips);
        double changed = 0;
        for (size_t i = 0; i < a.at.Count(); ++i) if (a.has[i]) {
            const float *before = a.tone.At(i), *after = m.tone.At(i);
            if (before[0] == after[0] && before[1] == after[1] && before[2] == after[2]) continue;
            float rgb[3];
            ToColor(after, rgb);
            const size_t f = a.at.Full(i);
            Mix(out.color.At(f), rgb, o.strength);
            changed += m.changed.v[i] * s.TexelArea(s.tri[f]);
        }
        maps(a, m.changed, nullptr);
        if (gloss && gloss.c > 1) for (size_t i = 0; i < a.at.Count(); ++i) if (a.has[i]) {  // the inside of the lips shines like the lips
            float& g = out.gloss.At(a.at.Full(i))[1];
            g += (std::max(g, 1 - Smooth(a.d.v[i], 0, .15f)) - g) * o.strength;
        }
        Json row = Json::Object();
        row["changed_cm2"] = changed;
        row["lips_contrast_log"] = contrast;
        row["rim_delta_e_before"] = m.before;
        row["rim_delta_e_after"] = m.after;
        for (int side = 0; side < 2; ++side) for (double v : m.lips[side]) row[side ? "lower_lip_linear" : "upper_lip_linear"].Push(v);
        out.report["mouth"] = row;
    }
    // The cleaned skin goes on beyond the rim of the UVs, as the skin around it does.
    const auto mask = s.Mask();
    const int pad = std::max(8, int(std::lround(16 * s.pxPerCm / 110)));
    Pad(out.color, mask, pad);
    if (normal) Pad(out.normal, mask, pad);
    if (gloss) Pad(out.gloss, mask, pad);
    out.report["openings"] = Describe(o.openings);
    return out;
}

}  // namespace sx::skin

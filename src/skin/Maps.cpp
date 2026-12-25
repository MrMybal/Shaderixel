// Relief and gloss read in the skin color. Everything is compared with the skin around, never with a fixed tone.
#include "skin/Skin.h"

#include <array>
#include <stdexcept>

namespace sx::skin {

namespace {
// The widths of the reference maps, given in texels of a face texture of 4096.
constexpr float kReference = 110;  // texels per cm
float Log(float x) { return std::log(std::max(x, 1e-3f)); }

// Open share of the sky above the skin, on a coarse grid of the texture.
Image Openness(const Surface& s, int step, float reach) {
    const int w = (s.w + step - 1) / step, h = (s.h + step - 1) / step, rays = 48;
    std::vector<float3> sky;
    for (int i = 0; i < rays; ++i) {  // cosine weighted
        const float u = (i + .5f) / rays, a = 2.39996323f * i, r = std::sqrt(u);
        sky.push_back({r * std::cos(a), r * std::sin(a), std::sqrt(1 - u)});
    }
    Image open(w, h, 1), known(w, h, 1);
    Rows(h, [&](int y) {
        for (int x = 0; x < w; ++x) {
            size_t i = 0;
            bool has = false;
            for (int k = 0; k < step * step && !has; ++k) {
                const int u = x * step + k % step, v = y * step + k / step;
                if (u < s.w && v < s.h && s.Has(i = size_t(v) * s.w + u)) has = true;
            }
            if (!has) continue;
            const float3 n = s.Normal(i), p = s.Position(i) + n * .01f;
            const float3 a = Normalize(Cross(n, std::abs(n.z) < .9f ? float3{0, 0, 1} : float3{1, 0, 0})), b = Cross(n, a);
            int hits = 0;
            float3 at, normal;
            for (const float3& d : sky) hits += s.rays.Ray(p, a * d.x + b * d.y + n * d.z, reach, &at, &normal);
            const size_t j = size_t(y) * w + x;
            open.v[j] = 1 - float(hits) / rays;
            known.v[j] = 1;
        }
    });
    return WeightedBlur(open, known, .8f);
}

// Thickness of the fold under the skin, in cm, on the same grid: behind it, or from side to side when it is joined to the head.
Image Thickness(const Surface& s, int step, const Image& where, float reach) {
    const int w = (s.w + step - 1) / step, h = (s.h + step - 1) / step;
    Image depth(w, h, 1, reach), known(w, h, 1);
    Rows(h, [&](int y) {
        for (int x = 0; x < w; ++x) {
            const size_t i = size_t(std::min(s.h - 1, y * step + step / 2)) * s.w + std::min(s.w - 1, x * step + step / 2);
            if (!s.Has(i)) continue;
            known.v[size_t(y) * w + x] = 1;
            if (where.v[i] < .02f) continue;
            const float3 n = s.Normal(i), p = s.Position(i) - n * .01f;
            float3 at, normal;
            auto length = [&](float3 from, float3 d) { float t = reach; return s.rays.Ray(from, d, reach, &at, &normal, &t) ? t : reach; };
            float least = length(p, n * -1.f);
            if (least > .3f) {
                const float3 a = Normalize(Cross(n, std::abs(n.z) < .9f ? float3{0, 0, 1} : float3{1, 0, 0})), b = Cross(n, a), in = p - n * .3f;
                for (int k = 0; k < 6; ++k) {
                    const float angle = .5235988f * k;
                    const float3 d = a * std::cos(angle) + b * std::sin(angle);
                    least = std::min(least, length(in, d) + length(in, d * -1.f));
                }
            }
            depth.v[size_t(y) * w + x] = least;
        }
    });
    return WeightedBlur(depth, known, 1.2f);
}
}  // namespace

// Lips: what tells the skin along the rim of the mouth from the skin further away, whatever the person.
Image LipMask(const Surface& s, const Image& color, const Opening& opening, double* found) {
    const size_t count = s.tri.size();
    const float scale = s.pxPerCm / kReference;
    const auto mask = s.Mask();
    Image inside(s.w, s.h, 1);
    for (size_t i = 0; i < count; ++i) inside.v[i] = mask[i];
    Image lip(s.w, s.h, 1);
    double contrast = 0;
    auto finish = [&] { if (found) *found = contrast; return lip; };
    const Image d = RimDistance(s, opening, 2.5f);
    Image tint(s.w, s.h, 3);
    for (size_t i = 0; i < count; ++i) if (mask[i]) {
        const float* c = color.At(i);
        const float r = Log(c[0]), g = Log(c[1]), b = Log(c[2]);
        tint.At(i)[0] = r - g; tint.At(i)[1] = b - g; tint.At(i)[2] = .3f * (r + g + b);
    }
    tint = WeightedBlur(tint, inside, 6 * scale);
    std::array<std::vector<float>, 3> lips, skin;
    for (size_t i = 0; i < count; ++i) if (mask[i] && d.v[i] < 2.4f) {
        const float3 p = s.Position(i) - opening.center;
        auto* to = d.v[i] > .12f && d.v[i] < .4f && std::abs(p.x) < .25f * opening.size.x ? &lips : d.v[i] > 1.5f && std::abs(p.x) < .5f * opening.size.x ? &skin : nullptr;
        if (to) for (int c = 0; c < 3; ++c) (*to)[c].push_back(tint.At(i)[c]);
    }
    if (lips[0].size() < 100 || skin[0].size() < 100) return finish();
    // Each axis weighs as much as it separates both, compared with how much it varies.
    std::array<double, 3> from{}, axis{};
    double span = 0;
    for (int c = 0; c < 3; ++c) {
        from[c] = Median(skin[c]);
        const double gap = Median(lips[c]) - from[c];
        const double spread = Quantile(skin[c], .84) - Quantile(skin[c], .16) + Quantile(lips[c], .84) - Quantile(lips[c], .16);
        axis[c] = gap / std::max(spread * spread, 1e-4);
        span += axis[c] * gap;
        contrast = std::max(contrast, std::abs(gap));
    }
    if (contrast < .04 || !(span > 0)) return finish();
    const float half = .5f * opening.size.x;
    for (size_t i = 0; i < count; ++i) if (mask[i] && d.v[i] < 2.4f) {
        double t = 0;
        for (int c = 0; c < 3; ++c) t += axis[c] * (tint.At(i)[c] - from[c]);
        // Thinner towards the corners of the mouth.
        const float along = std::clamp(1 - std::abs(s.Position(i).x - opening.center.x) / (half + .35f), 0.f, 1.f), reach = .25f + 1.1f * std::sqrt(along);
        lip.v[i] = std::max(1 - Smooth(d.v[i], .1f, .25f), Smooth(float(t / span), .3f, .75f) * (1 - Smooth(d.v[i], reach, reach + .3f)));
    }
    lip = WeightedBlur(lip, inside, 4 * scale);
    for (float& v : lip.v) v = Smooth(v, .15f, .75f);
    lip = WeightedBlur(lip, inside, 4 * scale);
    return finish();
}

MapsResult DeriveMaps(const Surface& s, const Image& color, const Image& confidence, const MapsOptions& o) {
    MapsResult out;
    const size_t count = s.tri.size();
    const float scale = s.pxPerCm / kReference;  // texels of the reference to texels of this texture
    const auto mask = s.Mask();
    Image inside(s.w, s.h, 1), level(s.w, s.h, 1);
    for (size_t i = 0; i < count; ++i) if (mask[i]) { inside.v[i] = 1; level.v[i] = Log(Luma(color.At(i))); }

    // Normal tone of this skin, and how rough its color is.
    Image reference(s.w, s.h, 1, 1);
    if (!o.reference.empty()) reference = ZoneMask(s, o.reference);
    const Image fine = WeightedBlur(level, inside, std::max(.6f, 1.2f * scale)), broad = WeightedBlur(level, inside, 9 * scale);
    Image raw(s.w, s.h, 1), energy(s.w, s.h, 1);
    for (size_t i = 0; i < count; ++i) { raw.v[i] = (fine.v[i] - broad.v[i]) * inside.v[i]; energy.v[i] = std::abs(raw.v[i]); }
    energy = WeightedBlur(energy, inside, .12f * s.pxPerCm);
    const Image local = WeightedBlur(level, inside, .1f * s.pxPerCm);
    std::vector<float> tones, rough;
    for (float least : {.6f, .0f}) {
        for (size_t i = 0; i < count; i += 7) if (mask[i] && reference.v[i] > .5f && confidence.v[i] > least) { tones.push_back(local.v[i]); rough.push_back(energy.v[i]); }
        if (tones.size() > 200) break;
    }
    if (tones.empty()) throw std::runtime_error("Aucune peau dans la zone de référence");
    const float tone = float(Median(tones)), usual = std::max(float(Median(rough)), .004f);

    // Hairs are no wrinkles. A pore keeps the tint of the skin and even deepens it; a dark hair is gray. Without any
    // color in the fine detail, as after a strong JPEG, a hair is a stroke darker than the pores of this skin.
    Image tint(s.w, s.h, 1), square(s.w, s.h, 1);
    for (size_t i = 0; i < count; ++i) if (mask[i]) { const float* c = color.At(i); tint.v[i] = 2 * Log(c[0]) - Log(c[1]) - Log(c[2]); }
    {
        const Image a = WeightedBlur(tint, inside, std::max(.6f, 1.2f * scale)), b = WeightedBlur(tint, inside, 9 * scale);
        for (size_t i = 0; i < count; ++i) { tint.v[i] = (a.v[i] - b.v[i]) * raw.v[i]; square.v[i] = raw.v[i] * raw.v[i]; }
    }
    tint = WeightedBlur(tint, inside, .11f * s.pxPerCm);
    square = WeightedBlur(square, inside, .11f * s.pxPerCm);
    std::vector<float> pores, tints;
    for (size_t i = 0; i < count; i += 3) if (mask[i] && reference.v[i] > .5f && confidence.v[i] > .6f) {
        pores.push_back(-raw.v[i]);
        tints.push_back(tint.v[i] / std::max(square.v[i], 1e-6f));
    }
    const float pore = std::clamp(pores.size() > 200 ? float(Quantile(pores, .95)) : 2 * usual, .01f, .09f);
    const float own = tints.size() > 200 ? float(Median(tints)) : 0, slope = std::clamp(own, -1.2f, -.95f);
    const bool tinted = own < -.45f;
    Image strokes(s.w, s.h, 1), hair(s.w, s.h, 1);
    if (!tinted) {
        for (size_t i = 0; i < count; ++i) strokes.v[i] = -raw.v[i] > 1.9f * pore;
        strokes = WeightedBlur(strokes, inside, .09f * s.pxPerCm);
    }
    for (size_t i = 0; i < count; ++i) if (mask[i]) {
        const float gray = tinted ? Smooth(tint.v[i] / std::max(square.v[i], 1e-6f), .8f * slope, .58f * slope) * Smooth(std::sqrt(square.v[i]), .025f, .05f)
                                  : Smooth(strokes.v[i], .025f, .1f);
        hair.v[i] = Smooth(confidence.v[i], .02f, .3f) * std::max(gray, Smooth(energy.v[i] / usual, 1.8f, 3.6f) * Smooth(tone - local.v[i], .12f, .4f));
    }
    hair = WeightedBlur(hair, inside, .05f * s.pxPerCm);
    // Edge of a spot, of a lip, of a lash line: a change of color, not of height.
    const Image spot = WeightedBlur(level, inside, 5 * scale), area = WeightedBlur(level, inside, 26 * scale);
    Image change(s.w, s.h, 1);
    for (size_t i = 0; i < count; ++i) if (mask[i]) change.v[i] = Smooth(std::abs(spot.v[i] - area.v[i]), .10f, .24f);
    change = WeightedBlur(change, inside, 4 * scale);

    Image rim(s.w, s.h, 1, 1), apart = rim;
    for (const auto& opening : o.openings) {
        const Image d = RimDistance(s, opening, .5f);
        for (size_t i = 0; i < count; ++i) if (d.v[i] < .5f) {
            rim.v[i] = std::min(rim.v[i], Smooth(d.v[i], .08f, .3f));
            apart.v[i] = std::min(apart.v[i], Smooth(d.v[i], .1f, .5f));
        }
    }

    Image height(s.w, s.h, 1);
    for (size_t i = 0; i < count; ++i) if (mask[i])
        height.v[i] = std::clamp(raw.v[i], -std::min(.14f, 2.5f * pore), .14f) * (.25f + .75f * confidence.v[i]) * (1 - .97f * std::min(1.f, 1.4f * hair.v[i])) * (1 - change.v[i]) * rim.v[i] * o.relief;

    // Slopes along both axes of the texture, over the real size of its texels.
    Pad(height, mask, 3);
    std::vector<float2> size(s.painted.size());
    for (size_t t = 0; t < size.size(); ++t) if (s.painted[t]) {
        const u32* c = &s.mesh.indices[t * 3];
        const float2 a = s.Uv(c[0]), b = s.Uv(c[1]), d = s.Uv(c[2]);
        const float3 e1 = s.mesh.vertices[c[1]].pos - s.mesh.vertices[c[0]].pos, e2 = s.mesh.vertices[c[2]].pos - s.mesh.vertices[c[0]].pos;
        const float x1 = (b.x - a.x) * s.w, y1 = (b.y - a.y) * s.h, x2 = (d.x - a.x) * s.w, y2 = (d.y - a.y) * s.h, det = x1 * y2 - x2 * y1;
        if (std::abs(det) < 1e-9f) continue;
        size[t] = {Length(e1 * y2 - e2 * y1) / std::abs(det), Length(e2 * x1 - e1 * x2) / std::abs(det)};  // cm per texel
    }
    out.normal = Image(s.w, s.h, 3, .5f);
    for (size_t i = 0; i < count; ++i) out.normal.At(i)[2] = 1;
    Rows(s.h, [&](int y) {
        for (int x = 0; x < s.w; ++x) {
            const size_t i = size_t(y) * s.w + x;
            if (!mask[i]) continue;
            auto at = [&](int u, int v) { return height.v[size_t(std::clamp(y + v, 0, s.h - 1)) * s.w + std::clamp(x + u, 0, s.w - 1)]; };
            const float gx = (at(1, -1) + 2 * at(1, 0) + at(1, 1) - at(-1, -1) - 2 * at(-1, 0) - at(-1, 1)) / 8;
            const float gy = (at(-1, 1) + 2 * at(0, 1) + at(1, 1) - at(-1, -1) - 2 * at(0, -1) - at(1, -1)) / 8;
            const float2 cm = size[s.tri[i]];
            const float least = .25f / s.pxPerCm, depth = 9 / kReference;  // cm of height for one unit of log color
            const float3 n = Normalize({-gx * depth / std::max(cm.x, least), -gy * depth / std::max(cm.y, least), 1});
            float* to = out.normal.At(i);
            to[0] = n.x * .5f + .5f; to[1] = n.y * .5f + .5f; to[2] = n.z * .5f + .5f;
        }
    });

    // Hollows are dark AND sheltered by the shape: a mole is only dark.
    const int step = std::max(1, int(std::lround(s.pxPerCm / 16)));
    const Image open = Openness(s, step, 1.6f);
    auto coarse = [&](const Image& m, size_t i) { return m.Sample1((i % s.w + .5f) / step, (i / s.w + .5f) / step); };
    const Image shade = WeightedBlur(level, inside, 14 * scale), around = WeightedBlur(level, inside, .8f * s.pxPerCm);
    Image ears(s.w, s.h, 1), nose = ears, forehead = ears, thin;
    if (s.face) {
        ears = ZoneMask(s, {FaceZone(s, "ears")});
        nose = ZoneMask(s, {FaceZone(s, "nose")});
        forehead = ZoneMask(s, {FaceZone(s, "forehead")});
        thin = Thickness(s, step, ears, 3);
    }
    Image lip(s.w, s.h, 1);
    double contrast = 0;
    for (const auto& opening : o.openings) if (opening.name == "mouth") lip = LipMask(s, color, opening, &contrast);
    const Image sure = WeightedBlur(confidence, inside, .3f * s.pxPerCm);
    out.gloss = Image(s.w, s.h, 4);
    double hollows = 0, lipArea = 0, hairArea = 0, earArea = 0;
    std::vector<float> roughness;
    for (size_t i = 0; i < count; ++i) {
        float* g = out.gloss.At(i);
        g[0] = 1; g[2] = o.roughness;
        if (!mask[i]) continue;
        const float shelter = 1 - coarse(open, i);
        // Nostrils and ear canals, with or without their shadow in the photos. No line along the lids and the lips.
        const float hollow = std::max(apart.v[i] * std::max((1 - std::min(1.f, 2 * hair.v[i])) * Smooth(around.v[i] - shade.v[i], .18f, .8f) * Smooth(shelter, .2f, .45f), Smooth(shelter, .4f, .7f)), ears.v[i] * .4f * shelter);
        g[0] = 1 - hollow;
        g[1] = lip.v[i];
        g[2] = std::clamp(o.roughness - .07f * nose.v[i] - .045f * forehead.v[i] - .1f * lip.v[i] - .05f * std::clamp(height.v[i] / .14f, -1.f, 1.f) + .06f * (1 - sure.v[i]), .05f, 1.f);
        g[3] = thin ? ears.v[i] * (1 - Smooth(coarse(thin, i), .8f, 2.2f)) : 0;
        const double cm2 = s.TexelArea(s.tri[i]);
        hollows += hollow * cm2; lipArea += lip.v[i] * cm2; hairArea += hair.v[i] * cm2; earArea += g[3] * cm2;
        if (i % 7 == 0) roughness.push_back(g[2]);
    }
    // The padding follows the skin beside it, so that no line shows along the seams.
    const int pad = std::max(8, int(std::lround(16 * scale)));
    Pad(out.normal, mask, pad);
    Pad(out.gloss, mask, pad);
    out.report["texels_per_cm"] = s.pxPerCm;
    out.report["skin_tone_log"] = tone;
    out.report["pore_depth_log"] = pore;
    out.report["pore_tint_slope"] = own;
    out.report["hollows_cm2"] = hollows;
    out.report["lips_cm2"] = lipArea;
    out.report["hair_cm2"] = hairArea;
    out.report["thin_ears_cm2"] = earArea;
    out.report["roughness_median"] = Median(roughness);
    out.report["openings"] = Describe(o.openings);
    out.report["lips_contrast_log"] = contrast;
    if (contrast < .04 && std::ranges::any_of(o.openings, [](const Opening& x) { return x.name == "mouth"; })) out.report["lips_warning"] = "Lèvres de la couleur de la joue : canal vert vide";
    return out;
}

Json Describe(const std::vector<Opening>& openings) {
    Json list = Json::Array();
    for (const auto& o : openings) {
        Json row = Json::Object();
        row["name"] = o.name;
        row["found_by"] = o.found;
        for (float v : {o.center.x, o.center.y, o.center.z}) row["center_cm"].Push(v);
        row["width_cm"] = o.size.x;
        row["height_cm"] = o.size.z;
        list.Push(row);
    }
    return list;
}

}  // namespace sx::skin

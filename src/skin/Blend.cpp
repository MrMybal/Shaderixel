// Skin of a face made of several people: the tone of one of them everywhere, the detail of each zone from its donor.
#include "skin/Cloud.h"
#include "skin/Skin.h"

#include <array>
#include <stdexcept>

namespace sx::skin {

namespace {
float Log(float x) { return std::log(std::max(x, 1e-4f)); }

// Tone of the plain skin around each point, in logarithms. Averaged in space over about two centimetres.
class Tone {
public:
    Tone(const Surface& s, const Image& color, const Image& luma, const Image& features, const Image& cheeks, const std::vector<u8>& hair) {
        std::vector<float> values;
        for (size_t i = 0; i < luma.v.size(); i += 7) if (s.Has(i) && luma.v[i] > 0 && !hair[i] && (cheeks ? cheeks.v[i] > .5f : true)) values.push_back(Log(luma.v[i]));
        if (values.size() < 64) throw std::runtime_error("Pas assez de peau nue pour mesurer une teinte");
        const float normal = float(Median(values));
        const auto points = Cloud<4>::Gather(s, .25f, [&](size_t i, Cloud<4>::Value& v) {
            const float gap = Log(luma.v[i]) - normal;
            if (luma.v[i] <= 0 || hair[i] || gap < -.7f || gap > .5f || (features && features.v[i] > .4f)) return false;
            const float w = s.TexelArea(s.tri[i]), *c = color.At(i);
            v = {Log(c[0]) * w, Log(c[1]) * w, Log(c[2]) * w, w};
            return true;
        });
        if (points.pos.empty()) throw std::runtime_error("Pas assez de peau nue pour mesurer une teinte");
        for (float r : {2.f, 5.f, 12.f, 30.f}) { rings.emplace_back(points, r); reach.push_back(r); }
        for (const auto& v : points.value) for (int c = 0; c < 4; ++c) all[c] += v[c];
    }
    float3 At(float3 p) const {
        float3 sum{};
        float done = 0;
        for (size_t k = 0; k < rings.size() && done < .999f; ++k) {
            const auto v = rings[k].At(p);
            if (!(v[3] > 0)) continue;
            const float a = Smooth(v[3] / (reach[k] * reach[k]), .02f, .35f) * (1 - done);
            sum = sum + float3{v[0], v[1], v[2]} * (a / v[3]);
            done += a;
        }
        return sum + float3{float(all[0] / all[3]), float(all[1] / all[3]), float(all[2] / all[3])} * (1 - done);
    }

private:
    std::vector<Cloud<4>> rings;
    std::vector<float> reach;
    std::array<double, 4> all{};
};

struct Person {
    Image fine;              // pores: log luminance against its own blur
    std::vector<u8> hair;    // brows, beard, scalp
    std::vector<u8> spots;   // moles, freckles
    std::unique_ptr<Tone> tone;
};

Person Study(const Surface& s, const Image& color, const Image& core, const Image& cheeks) {
    const float scale = s.pxPerCm / 110;
    const size_t count = s.tri.size();
    Person out;
    Image luma(s.w, s.h, 1), light(s.w, s.h, 1), has(s.w, s.h, 1);
    for (size_t i = 0; i < count; ++i) if (s.Has(i)) { has.v[i] = 1; luma.v[i] = Luma(color.At(i)); light.v[i] = Log(luma.v[i]); }
    // Hairs are sharp, dense, and darken the skin they cover. The rims of the eyes, the nostrils and the lips are too, and belong to their zone.
    const Image soft = WeightedBlur(light, has, std::max(.6f, scale)), wide = WeightedBlur(soft, has, 5 * scale);
    Image sharp(s.w, s.h, 1);
    for (size_t i = 0; i < count; ++i) sharp.v[i] = (soft.v[i] - wide.v[i]) * (soft.v[i] - wide.v[i]);
    sharp = WeightedBlur(sharp, has, 12 * scale);
    const Image mean = WeightedBlur(light, has, 14 * scale);
    std::vector<float> plain;
    for (size_t i = 0; i < count; i += 7) if (s.Has(i) && luma.v[i] > 0 && (!cheeks || cheeks.v[i] > .5f)) plain.push_back(light.v[i]);
    const float normal = plain.empty() ? 0 : float(Median(plain));
    out.hair.resize(count);
    for (size_t i = 0; i < count; ++i) out.hair[i] = s.Has(i) && std::sqrt(sharp.v[i]) > .08f && mean.v[i] < normal - .12f && !(core && core.v[i] > .5f);
    std::vector<int> labels;
    std::vector<float> area(Components(out.hair, s.w, s.h, labels) + 1);
    for (size_t i = 0; i < count; ++i) if (labels[i]) area[labels[i]] += s.TexelArea(s.tri[i]);
    for (size_t i = 0; i < count; ++i) out.hair[i] = out.hair[i] && area[labels[i]] > .4f;
    Image none(s.w, s.h, 1);
    out.spots = Spots(s, luma, has, core ? core : none);
    for (size_t i = 0; i < count; ++i) out.spots[i] = out.spots[i] && !out.hair[i];
    out.tone = std::make_unique<Tone>(s, color, luma, core, cheeks, out.hair);
    const Image base = WeightedBlur(light, has, 3 * scale);
    out.fine = Image(s.w, s.h, 1);
    for (size_t i = 0; i < count; ++i) if (s.Has(i)) out.fine.v[i] = std::clamp(light.v[i] - base.v[i], -.15f, .15f);
    return out;
}

// What cannot be cut in two follows one person: whole brow, whole beard, whole mole.
int Undivided(const Surface& s, const std::vector<u8>& a, const std::vector<u8>& b, float near01, float far01, Image& weight) {
    const size_t count = s.tri.size();
    std::vector<u8> both(count);
    for (size_t i = 0; i < count; ++i) both[i] = a[i] || b[i];
    std::vector<int> labels;
    const int n = Components(both, s.w, s.h, labels);
    std::vector<double> sum(n + 1), size(n + 1);
    for (size_t i = 0; i < count; ++i) if (const int l = labels[i]) { sum[l] += weight.v[i]; ++size[l]; }
    int kept = 0;
    std::vector<u8> cut(n + 1);
    for (int l = 1; l <= n; ++l) { const double m = sum[l] / size[l]; cut[l] = m > 1e-4 && m < 1 - 1e-4; kept += cut[l]; }
    if (!kept) return 0;
    std::vector<u8> to[2] = {std::vector<u8>(count), std::vector<u8>(count)};
    for (size_t i = 0; i < count; ++i) if (const int l = labels[i]; l && cut[l]) to[sum[l] / size[l] >= .5][i] = 1;
    for (int side = 0; side < 2; ++side) {
        const auto d = Distance(to[side], s.w, s.h);
        for (size_t i = 0; i < count; ++i) if (s.Has(i)) weight.v[i] += (float(side) - weight.v[i]) * (1 - Smooth(d[i] / s.pxPerCm, near01, far01));
    }
    return kept;
}
}  // namespace

BlendResult BlendZones(const Surface& s, const std::vector<BlendPerson>& people, const std::vector<BlendDonor>& donors, const BlendOptions& o) {
    const size_t count = s.tri.size();
    for (const auto& p : people) {
        for (const Image* image : {&p.color, &p.normal, &p.gloss}) if (*image && (image->w != s.w || image->h != s.h)) throw std::runtime_error("Toutes les peaux doivent avoir la même taille");
        if (!p.color) throw std::runtime_error("Une peau n’a pas de couleur");
    }
    Image core, cheeks;
    if (s.face) {
        cheeks = ZoneMask(s, {FaceZone(s, "cheeks")});
        core = Image(s.w, s.h, 1);  // eyelids, nostrils and lips, without the skin around them
        const float front = FaceZone(s, "nose").center.y;  // (looks at every vertex: once)
        Parallel(count, 4096, [&](size_t a, size_t b) {
            for (size_t i = a; i < b; ++i) if (s.Has(i)) {
                const float3 p = s.Position(i);
                auto oval = [&](float x, float z, float rx, float rz) { x = (std::abs(p.x) - x) / rx; z = (p.z - z) / rz; return x * x + z * z < 1; };
                core.v[i] = p.y > front - 7 && (oval(3.2f, 0, 1.9f, 1.3f) || oval(0, -3.6f, 2, .95f) || oval(0, -6.9f, 2.9f, 1.1f));
            }
        });
    }
    std::vector<Person> known(people.size());
    std::vector<u8> used(people.size());
    used[0] = used[size_t(o.toneFrom)] = 1;
    for (const auto& d : donors) used[size_t(d.person)] = 1;
    for (size_t k = 0; k < people.size(); ++k) if (used[k]) known[k] = Study(s, people[k].color, core, cheeks);

    BlendResult out;
    out.weights = Image(s.w, s.h, 3);
    out.report["donors"] = Json::Array();
    std::vector<int> pure(count, 0);  // the only person seen there, -1 in a mix
    Image detail(s.w, s.h, 3), fine = known[0].fine, slope(s.w, s.h, 3), gloss = people[0].gloss;
    const bool normals = bool(people[0].normal);
    auto lean = [](const float* n, float* to) { const float z = std::max(.05f, n[2] * 2 - 1); to[0] = (n[0] * 2 - 1) / z; to[1] = (n[1] * 2 - 1) / z; };
    auto own = [&](size_t person, size_t i, float* to) {
        const float3 p = s.Position(i), t = known[person].tone->At(p), w = known[size_t(o.toneFrom)].tone->At(p);
        const float *c = people[person].color.At(i), from[3] = {t.x, t.y, t.z}, wanted[3] = {w.x, w.y, w.z};
        for (int k = 0; k < 3; ++k) {
            to[k] = Log(c[k]) - from[k];
            // Shadows and pigment multiply the skin, a glint adds to it: on a lighter skin it counts for less.
            if (to[k] > 0 && wanted[k] > from[k]) to[k] = std::log(1 + (std::exp(to[k]) - 1) * std::exp(from[k] - wanted[k]));
        }
    };
    Parallel(count, 4096, [&](size_t a, size_t b) {
        for (size_t i = a; i < b; ++i) if (s.Has(i)) { own(0, i, detail.At(i)); if (normals) lean(people[0].normal.At(i), slope.At(i)); }
    });
    std::vector<Image> laid;
    for (size_t k = 0; k < donors.size(); ++k) {
        const auto& d = donors[k];
        const auto& person = people[size_t(d.person)];
        if (normals && !person.normal) throw std::runtime_error("Un donneur n’a pas de relief alors que la base en a un");
        if (gloss && (!person.gloss || person.gloss.c != gloss.c)) throw std::runtime_error("Un donneur n’a pas de brillance alors que la base en a une");
        // The zone, its border widened to fade cm in space so that both sides of a seam agree.
        Image weight(s.w, s.h, 1);
        if (d.zones.empty()) for (size_t i = 0; i < count; ++i) weight.v[i] = s.Has(i) ? d.weight : 0;
        else {
            const Image mask = ZoneMask(s, d.zones);
            const bool painted = std::ranges::all_of(d.zones, [](const Zone& z) { return bool(z.mask); });
            const auto points = Cloud<2>::Gather(s, std::min(.12f, .4f * o.fade), [&](size_t i, Cloud<2>::Value& v) {
                const float w = s.TexelArea(s.tri[i]);
                v = {(painted ? mask.v[i] : Smooth(mask.v[i], .25f, .6f)) * w, w};
                return true;
            });
            const Cloud<2> spread(points, std::max(.05f, .5f * o.fade));
            Parallel(count, 4096, [&](size_t a, size_t b) {
                for (size_t i = a; i < b; ++i) if (s.Has(i)) { const auto v = spread.At(s.Position(i)); weight.v[i] = Smooth(v[0] / std::max(v[1], 1e-12f), .03f, .97f) * d.weight; }
            });
        }
        const int hairs = Undivided(s, known[0].hair, known[size_t(d.person)].hair, .1f, .45f, weight);
        const int spots = Undivided(s, known[0].spots, known[size_t(d.person)].spots, .02f, .08f, weight);
        double area = 0, border = 0;
        for (size_t i = 0; i < count; ++i) if (s.Has(i) && weight.v[i] > 0) {
            const float cm2 = s.TexelArea(s.tri[i]), w = weight.v[i];
            area += w * cm2;
            if (w < 1) border += cm2;
        }
        Parallel(count, 4096, [&](size_t a, size_t b) {
            for (size_t i = a; i < b; ++i) if (s.Has(i) && weight.v[i] > 0) {
                const float w = weight.v[i], deep = 1 / std::sqrt(w * w + (1 - w) * (1 - w)) - 1;  // two different grains mixed are flatter: their depth is given back
                float mine[3];
                own(size_t(d.person), i, mine);
                float& pore = fine.v[i];
                pore += (known[size_t(d.person)].fine.v[i] - pore) * w;
                for (int c = 0; c < 3; ++c) { float& x = detail.At(i)[c]; x += (mine[c] - x) * w + deep * pore; }
                pore *= 1 + deep;
                if (normals) { float n[2], *to = slope.At(i); lean(person.normal.At(i), n); for (int c = 0; c < 2; ++c) to[c] = (to[c] + (n[c] - to[c]) * w) * (1 + deep); }
                if (gloss) for (int c = 0; c < gloss.c; ++c) { float& x = gloss.At(i)[c]; x = w >= 1 ? person.gloss.At(i)[c] : x + (person.gloss.At(i)[c] - x) * w; }
                pure[i] = w >= 1 ? d.person : pure[i] == d.person ? pure[i] : -1;
                if (k < 3) out.weights.At(i)[k] = w;
            }
        });
        laid.push_back(std::move(weight));
        Json row = Json::Object();
        row["area_cm2"] = area;
        row["border_cm2"] = border;
        row["hairs_kept_whole"] = hairs;
        row["spots_kept_whole"] = spots;
        out.report["donors"].Push(row);
    }

    // Untouched when a single person is left.
    size_t alone[2] = {};
    for (size_t i = 0; i < count; ++i) if (s.Has(i)) { ++alone[1]; alone[0] += pure[i] == o.toneFrom; }
    if (alone[0] == alone[1]) {
        const auto& only = people[size_t(o.toneFrom)];
        out.color = only.color; out.normal = only.normal; out.gloss = only.gloss;
        if (!normals) out.normal = {};
        if (!people[0].gloss) out.gloss = {};
        out.report["single_skin"] = true;
        return out;
    }
    out.color = people[0].color; out.normal = people[0].normal; out.gloss = std::move(gloss);
    Parallel(count, 4096, [&](size_t a, size_t b) {
        for (size_t i = a; i < b; ++i) if (s.Has(i)) {
            const int one = pure[i];
            if (one == o.toneFrom) std::copy_n(people[size_t(one)].color.At(i), 3, out.color.At(i));
            else {
                const float3 t = known[size_t(o.toneFrom)].tone->At(s.Position(i));
                const float* d = detail.At(i);
                float* to = out.color.At(i);
                to[0] = std::exp(d[0] + t.x); to[1] = std::exp(d[1] + t.y); to[2] = std::exp(d[2] + t.z);
            }
            if (normals) {
                if (one >= 0) std::copy_n(people[size_t(one)].normal.At(i), 3, out.normal.At(i));
                else { const float3 n = Normalize(float3{slope.At(i)[0], slope.At(i)[1], 1}); float* to = out.normal.At(i); to[0] = n.x * .5f + .5f; to[1] = n.y * .5f + .5f; to[2] = n.z * .5f + .5f; }
            }
        }
    });
    const auto mask = s.Mask();
    const int pad = std::max(8, int(std::lround(16 * s.pxPerCm / 110)));
    for (Image* image : {&out.color, &out.normal, &out.gloss}) if (*image) Pad(*image, mask, pad);

    // A visible border is a change of color that follows the weights: how much of it goes with a weight from 0 to 1.
    std::vector<Image> labs(people.size() + 1);
    Image has(s.w, s.h, 1);
    for (size_t i = 0; i < count; ++i) has.v[i] = s.Has(i);
    auto soft = [&](const Image& color) {
        Image lab(s.w, s.h, 3);
        Parallel(count, 4096, [&](size_t a, size_t b) { for (size_t i = a; i < b; ++i) if (s.Has(i)) Lab(color.At(i), lab.At(i)); });
        return WeightedBlur(lab, has, .1f * s.pxPerCm);
    };
    for (size_t k = 0; k < people.size(); ++k) if (used[k]) labs[k] = soft(people[k].color);
    labs.back() = soft(out.color);
    auto step = [&](const Image& lab, const Image& weight) {
        double along[3] = {}, total = 0;
        for (int y = 1; y + 1 < s.h; ++y) for (int x = 1; x + 1 < s.w; ++x) {
            const size_t i = size_t(y) * s.w + x, up = size_t(s.w);
            if (weight.v[i] <= 0 || weight.v[i] >= 1 || !s.Has(i - 1) || !s.Has(i + 1) || !s.Has(i - up) || !s.Has(i + up)) continue;
            const double u = weight.v[i + 1] - weight.v[i - 1], v = weight.v[i + up] - weight.v[i - up];
            total += u * u + v * v;
            for (int c = 0; c < 3; ++c) along[c] += u * (lab.At(i + 1)[c] - lab.At(i - 1)[c]) + v * (lab.At(i + up)[c] - lab.At(i - up)[c]);
        }
        return total > 0 ? std::sqrt(along[0] * along[0] + along[1] * along[1] + along[2] * along[2]) / total : 0.;
    };
    Json rows = Json::Array();
    for (size_t k = 0; k < donors.size(); ++k) {
        Json row = out.report["donors"].At(k);
        row["border_step_delta_e"] = step(labs.back(), laid[k]);
        row["same_step_in_base"] = step(labs[0], laid[k]);
        row["same_step_in_donor"] = step(labs[size_t(donors[k].person)], laid[k]);
        rows.Push(row);
    }
    out.report["donors"] = rows;
    const auto seams = FindSeams(s);
    double before = 0;
    for (size_t k = 0; k < people.size(); ++k) if (used[k]) before = std::max(before, MeasureSeams(seams, people[k].color).p95);
    out.report["seams_p95_levels"] = MeasureSeams(seams, out.color).p95;
    out.report["seams_of_sources"] = before;
    return out;
}

}  // namespace sx::skin

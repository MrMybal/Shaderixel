// The skin tools on a computed head. One argument runs one part: ctest runs them side by side.
#include "SkinHead.h"

#include <cstring>
#include <functional>

using namespace head;

namespace {
int failures = 0;
void Check(bool ok, const char* label) { if (!ok) { std::fprintf(stderr, "FAIL %s\n", label); ++failures; } }

struct Bench {
    std::filesystem::path folder;
    Surface surface;
    explicit Bench(const char* name, int w = 1024, int h = 1024, bool closed = false) : folder(Prepare(name, closed)), surface(PathUtf8(folder / Utf8Path("tête.obj")), Options(w, h)) {}
    ~Bench() { std::error_code ec; std::filesystem::remove_all(folder, ec); }
    static std::filesystem::path Prepare(const char* name, bool closed) {
        auto folder = std::filesystem::temp_directory_path() / Utf8Path(std::string("shaderixel-peau-") + name);
        std::filesystem::create_directories(folder);
        WriteHead(folder / Utf8Path("tête.obj"), closed);
        return folder;
    }
    static SurfaceOptions Options(int w, int h) { SurfaceOptions o; o.unitToCm = 1; o.zUp = true; o.face = true; o.w = w; o.h = h; return o; }
};

const std::vector<Look3> kEven = {{0, .03, .02, {}, {1, 1, 1}}, {-.55, .02, -.03, {}, {.92f, .97f, 1.05f}}, {-1.25, 0, 0, {}, {1.08f, 1, .94f}}};

void Project() {
    Bench b("projection");
    const Skin skin;
    const auto set = Photograph(b.surface, skin, b.folder / "photos", kEven);
    auto photos = Inputs(set);
    const auto result = ProjectPhotos(b.surface, set, photos, {});
    const auto truth = Truth(b.surface, skin);
    const auto& s = b.surface;
    double error = 0, seen = 0, worst = 0;
    size_t lonely = 0, off = 0;
    for (size_t i = 0; i < s.tri.size(); ++i) {
        if (!s.Has(i) || !(result.confidence.v[i] > .5f)) continue;
        double e = 0;
        for (int c = 0; c < 3; ++c) e += std::abs(result.color.At(i)[c] / truth.At(i)[c] - 1) / 3;
        error += e; ++seen; worst = std::max(worst, e); off += e > .08;
        // No isolated texel in the choice of the photo.
        int alike = 0;
        for (const int d : {-1, 1, -s.w, s.w}) for (int c = 0; c < 3; ++c) alike += std::abs(result.source.At(i + d)[c] - result.source.At(i)[c]) < .5f;
        lonely += alike < 6;
    }
    std::printf("projection: %.0f%% seen, mean error %.2f%%, worst %.1f%%, %zu texels over 8%%, %zu lonely\n",
                100 * seen / s.covered, 100 * error / seen, 100 * worst, off, lonely);
    Check(seen > .35 * s.covered && error / seen < .012 && off < seen * .002, "the photos give the skin back");
    Check(!lonely, "no isolated texel in the source map");
    for (int k = 1; k < 3; ++k) for (int c = 0; c < 3; ++c) {
        const float3 g = kEven[k].gain;
        Check(std::abs(result.report["views"].At(k)["gain"].At(c).Num() * (c == 0 ? g.x : c == 1 ? g.y : g.z) - 1) < .01, "photos matched in color");
    }
    // Same file twice, and a masked area comes from no photo.
    const auto again = ProjectPhotos(b.surface, set, photos, {});
    Check(again.color.v == result.color.v && again.confidence.v == result.confidence.v && again.source.v == result.source.v, "same result twice");
    for (auto& p : photos) p.reject = Image(p.view.w, p.view.h, 1, 1);
    const auto none = ProjectPhotos(b.surface, set, photos, {});
    Check(std::ranges::all_of(none.confidence.v, [](float v) { return v == 0; }), "masked photos paint nothing");
}

void Flatten() {
    // A grey ball lit from one side turns grey again.
    {
        const auto folder = std::filesystem::temp_directory_path() / "shaderixel-peau-boule";
        std::filesystem::create_directories(folder);
        std::ofstream out(folder / "boule.obj");
        constexpr int n = 160;
        for (int j = 0; j <= n; ++j) for (int i = 0; i <= n; ++i) {
            const float a = (float(i) / n - .5f) * 2 * kPi, b = (.5f - float(j) / n) * 3.f;
            const float3 p{std::sin(a) * std::cos(b), std::cos(a) * std::cos(b), std::sin(b)};
            out << "v " << 9 * p.x << ' ' << 9 * p.y << ' ' << 9 * p.z << "\nvt " << float(i) / n << ' ' << 1 - float(j) / n << "\nvn " << p.x << ' ' << p.y << ' ' << p.z << '\n';
        }
        for (int j = 0; j < n; ++j) for (int i = 0; i < n; ++i) {
            const int a = j * (n + 1) + i + 1, b = a + 1, c = a + n + 1, d = c + 1;
            out << "f " << a << '/' << a << '/' << a << ' ' << c << '/' << c << '/' << c << ' ' << b << '/' << b << '/' << b << "\nf "
                << b << '/' << b << '/' << b << ' ' << c << '/' << c << '/' << c << ' ' << d << '/' << d << '/' << d << '\n';
        }
        out.close();
        auto o = Bench::Options(1024, 512);
        o.face = false;
        const Surface ball(PathUtf8(folder / "boule.obj"), o);
        Image lit(1024, 512, 3), seen(1024, 512, 1);
        for (size_t i = 0; i < ball.tri.size(); ++i) if (ball.Has(i)) {
            const float3 d = ball.Normal(i);
            if (d.y < .25f) continue;
            seen.v[i] = 1;
            const float light = .5f * (.62f + .38f * Dot(d, Normalize({.8f, .5f, .33f})));
            std::fill_n(lit.At(i), 3, light);
        }
        const auto flat = FlattenShape(ball, lit, seen, {});
        std::vector<float> values;
        for (size_t i = 0; i < seen.v.size(); ++i) if (seen.v[i] > 0) values.push_back(flat.color.At(i)[1]);
        const double low = Quantile(values, .01), middle = Median(values), high = Quantile(values, .99);
        std::printf("ball: %.2f%% to %+.2f%% around its grey\n", 100 * (low / middle - 1), 100 * (high / middle - 1));
        Check(low > middle * .97 && high < middle * 1.03, "a grey ball lit from the side is grey again within 3%");
        std::error_code ec;
        std::filesystem::remove_all(folder, ec);
    }
    // The same settings on a light and on a very dark skin.
    Bench b("lumiere");
    const auto& s = b.surface;
    double left[2] = {};
    for (int dark = 0; dark < 2; ++dark) {
        Skin skin;
        if (dark) skin.tone = {.085f, .036f, .019f};
        auto looks = kEven;
        for (auto& l : looks) l.light = Normalize({.75f, .5f, .43f}) * .75f;
        const auto set = Photograph(s, skin, b.folder / (dark ? "foncee" : "claire"), looks);
        auto photos = Inputs(set);
        const auto seen = ProjectPhotos(s, set, photos, {});
        LightOptions options;
        for (const char* name : {"eyes", "brows", "nose", "mouth"}) options.features.push_back(FaceZone(s, name));
        options.reference = {FaceZone(s, "cheeks")};
        const auto flat = FlattenShape(s, seen.color, seen.confidence, options);
        const auto truth = Truth(s, skin);
        const double before = flat.report["correlation_before"].Num(), after = flat.report["correlation_after"].Num();
        // Contrast of a mole against the skin around it.
        auto contrast = [&](const Image& image, float3 at) {
            double in = 0, ni = 0, out = 0, no = 0;
            for (size_t i = 0; i < s.tri.size(); ++i) {
                if (!s.Has(i)) continue;
                const float3 p = s.Position(i);
                if (p.y < -4) continue;
                const float r = std::hypot(p.x - at.x, p.z - at.z);
                if (r < .1f) { in += Luma(image.At(i)); ++ni; } else if (r > .7f && r < 1.1f) { out += Luma(image.At(i)); ++no; }
            }
            return 1 - (in / ni) / (out / no);
        };
        double worst = 0;
        for (const float3 m : {float3{-4.4f, 0, -2.6f}, float3{1.2f, 0, 5.f}}) worst = std::max(worst, std::abs(contrast(flat.color, m) / contrast(truth, m) - 1));
        // What is left of the light itself, against the skin the photos were made from.
        std::vector<float> ratio;
        for (size_t i = 0; i < s.tri.size(); ++i) if (s.Has(i) && seen.confidence.v[i] > .95f) ratio.push_back(std::log(Luma(flat.color.At(i)) / Luma(truth.At(i))));
        const double spread = Quantile(ratio, .95) - Quantile(ratio, .05);
        left[dark] = after;
        std::printf("%s skin: correlation %.2f -> %.3f, light left %.3f, mole contrast off by %.1f%%, %.0f%% of the skin used\n",
                    dark ? "dark" : "light", before, after, spread, 100 * worst, 100 * flat.report["skin_used_share"].Num());
        Check(before > .5 && after < .1, "the light no longer follows the shape");
        Check(worst < .1, "moles keep their contrast");
        Check(flat.report["skin_used_share"].Num() > .95, "the thresholds keep the skin whatever its tone");
    }
    Check(std::abs(left[0] - left[1]) < .02, "as good on a dark skin as on a light one");
}

void Fill() {
    Bench b("remplissage");
    const auto& s = b.surface;
    const Skin skin;
    const auto set = Photograph(s, skin, b.folder / "photos", kEven);
    auto photos = Inputs(set);
    const auto seen = ProjectPhotos(s, set, photos, {});
    const auto full = FillUnseen(s, seen.color, seen.confidence, {});
    const auto truth = Truth(s, skin);
    size_t empty = 0;
    double error[3] = {}, area[3] = {}, most = 0;
    for (size_t i = 0; i < s.tri.size(); ++i) {
        if (!s.Has(i)) continue;
        const float *p = full.color.At(i), *o = full.origin.At(i);
        empty += p[0] < .1f || p[1] < .05f || p[2] < .03f;
        const int kind = o[0] > .99f ? 0 : o[1] > .99f ? 1 : o[2] > .99f ? 2 : -1;
        Check(std::abs(o[0] + o[1] + o[2] - 1) < 1e-3f, "the mask tells where every texel comes from");
        if (kind < 0) continue;
        const float3 at = s.Position(i);
        if (at.y > -5 && (std::abs(at.z + 6.9f) < 2 || std::abs(at.z - .1f) < 1.5f)) continue;  // lips and rims have their own tone
        const double e = std::abs(Luma(p) / Luma(truth.At(i)) - 1);
        error[kind] += e; ++area[kind];
        if (kind == 0) most = std::max(most, e);
    }
    const auto seams = FindSeams(s);
    const auto gap = MeasureSeams(seams, full.color), raw = MeasureSeams(seams, truth);
    std::printf("fill: photo %.0f%% mirrored %.0f%% invented %.0f%%, mean error %.1f%% %.1f%% %.1f%%, seams %.1f cm at %.3f levels (worst %.3f), %zu empty\n",
                100 * full.report["photo_share"].Num(), 100 * full.report["mirrored_share"].Num(), 100 * full.report["invented_share"].Num(),
                100 * error[0] / area[0], 100 * error[1] / area[1], 100 * error[2] / area[2], gap.length, gap.p95, gap.worst, empty);
    Check(gap.length > 40 && raw.worst > gap.worst && gap.worst <= 1, "the same color on both sides of a seam");
    Check(!empty, "no empty skin");
    Check(area[1] > 1000 && area[2] > 1000 && error[0] / area[0] < .01 && error[1] / area[1] < .08 && error[2] / area[2] < .1, "the fill has the tone of the skin");
    // The mole of the left cheek stays alone.
    auto dark = [&](float3 at) {
        float low = 9;
        for (size_t i = 0; i < s.tri.size(); ++i) if (s.Has(i)) {
            const float3 p = s.Position(i);
            if (p.y > -4 && std::hypot(p.x - at.x, p.z - at.z) < .25f) low = std::min(low, Luma(full.color.At(i)) / Luma(&skin.tone.x));
        }
        return low;
    };
    Check(dark({-4.4f, 0, -2.6f}) < .65f && dark({4.4f, 0, -2.6f}) > .75f, "moles are not copied to the other side");
    const auto again = FillUnseen(s, seen.color, seen.confidence, {});
    Check(again.color.v == full.color.v && again.origin.v == full.origin.v, "same result twice");
}

void Control() {
    Bench b("controle");
    const auto& s = b.surface;
    const Skin skin;
    const auto set = Photograph(s, skin, b.folder / "photos", kEven);
    auto photos = Inputs(set);
    const auto seen = ProjectPhotos(s, set, photos, {});
    const auto full = FillUnseen(s, seen.color, seen.confidence, {});
    auto review = [&](const Image& color, const char* label, const Image* origin = nullptr) {
        const auto r = Review(s, set, photos, {color, seen.confidence, {}, origin ? *origin : full.origin});
        std::string failed;
        for (size_t i = 0; i < r.report["checks"].Size(); ++i) {
            const auto& c = r.report["checks"].At(i);
            if (!c["ok"].B()) failed += c["name"].S() + " " + c["view"].S() + "=" + std::to_string(c["value"].Num()) + "; ";
        }
        std::printf("review of %s: %s\n", label, failed.empty() ? "all good" : failed.c_str());
        Check(r.sheet.w > 1000 && r.sheet.h > 2000, "a sheet with a row per photo");
        return failed;
    };
    Check(review(full.color, "the skin").empty(), "a faithful skin passes every check");
    Image moved(s.w, s.h, 3);
    for (int y = 0; y < s.h; ++y) for (int x = 0; x < s.w; ++x) std::copy_n(full.color.At(size_t(y) * s.w + std::max(0, x - 2)), 3, moved.At(size_t(y) * s.w + x));
    Check(review(moved, "a skin moved by 2 pixels").find("shift face") != std::string::npos, "an offset of 2 pixels is seen");
    auto painted = [&](auto&& dark) {
        Image out = full.color;
        for (size_t i = 0; i < s.tri.size(); ++i) if (s.Has(i)) {
            const float3 p = s.Position(i);
            if (p.y > -5) for (int c = 0; c < 3; ++c) out.At(i)[c] *= dark(p);
        }
        return out;
    };
    const auto brow = painted([](float3 p) { return p.x > 1.8f && p.x < 4.8f && std::abs(p.z - 3.4f) < .28f ? .35f : 1.f; });
    Check(review(brow, "a skin with a second brow").find("unknown_detail face") != std::string::npos, "a doubled brow is seen");
    const auto mole = painted([](float3 p) { return 1 - .55f * std::exp(-((p.x - 4.4f) * (p.x - 4.4f) + (p.z + 2.6f) * (p.z + 2.6f)) / .045f); });
    Image copied = full.origin;
    for (size_t i = 0; i < s.tri.size(); ++i) if (s.Has(i) && s.Position(i).x > 3.4f) { copied.At(i)[0] = 0; copied.At(i)[1] = 1; }
    Check(review(mole, "a skin with a mole copied to the other side", &copied).find("doubled_spots") != std::string::npos, "a doubled mole is seen");
}

void CheckOpenings(const std::vector<sx::skin::Opening>& found, const char* how, size_t count) {
    Check(found.size() == count, "every opening is found");
    for (const auto& o : found) {
        std::printf("openings: %s by %s at %.2f %.2f %.2f, %.2f x %.2f cm\n", o.name.c_str(), o.found.c_str(), o.center.x, o.center.y, o.center.z, o.size.x, o.size.z);
        const bool mouth = o.name == "mouth";
        const float3 at = mouth ? float3{0, 0, -6.9f} : float3{o.name == "eye_left" ? 3.2f : -3.2f, 0, .1f};
        Check(o.found == how && std::abs(o.center.x - at.x) < .15f && std::abs(o.center.z - at.z) < .15f, "an opening stands where the model opens");
        Check(std::abs(o.size.x - (mouth ? 4.8f : 2.9f)) < .3f, "an opening has the width of the hole");
    }
}

void Maps() {
    Bench b("relief", 2048, 2048);
    const auto& s = b.surface;
    const auto openings = FindOpenings(s, true, true);
    CheckOpenings(openings, "edges", 3);
    {
        Bench closed("ferme", 1024, 1024, true);
        const auto eyes = FindOpenings(closed.surface, true, true);
        CheckOpenings(eyes, "cap", 2);
        for (const auto& o : eyes) Check(o.inside.size() > 500, "the texels of a closing polygon are known");
        // The mouth of this head is not modelled: it can be painted.
        Image mouth(512, 512, 1);
        for (int y = 0; y < 512; ++y) for (int x = 0; x < 512; ++x) {
            const size_t i = size_t(y * 2 + 1) * 1024 + x * 2 + 1;
            if (closed.surface.Has(i)) { const float3 p = closed.surface.Position(i); mouth.v[size_t(y) * 512 + x] = p.y > -5 && std::abs(p.x) < 2.4f && std::abs(p.z + 6.9f) < .2f; }
        }
        CheckOpenings(FindOpenings(closed.surface, false, true, {}, mouth), "painted", 1);
    }
    Skin skin;
    skin.lashes = true;
    for (const float3 tone : {float3{.46f, .25f, .17f}, float3{.075f, .034f, .021f}}) {
        skin.tone = tone;
        skin.tinted = tone.x < .1f;
        const Image color = Truth(s, skin), seen(s.w, s.h, 1, 1);
        MapsOptions options;
        options.reference = {FaceZone(s, "cheeks")};
        options.openings = openings;
        const auto maps = DeriveMaps(s, color, seen, options);
        double cheek = 0, lid = 0, lips = 0, plain = 0, mole = 0, thin = 0, lit = 0, wrong = 0;
        size_t cheeks = 0, lids = 0, lipCount = 0, plains = 0;
        for (size_t i = 0; i < s.tri.size(); ++i) if (s.Has(i)) {
            const float3 p = s.Position(i);
            const float *n = maps.normal.At(i), *g = maps.gloss.At(i);
            thin = std::max(thin, double(g[3]));
            if (p.y < -5) continue;
            const float slope = std::hypot(n[0] - .5f, n[1] - .5f), x = std::abs(p.x);
            const float ex = (x - 3.2f) / 1.45f, ez = (p.z - .1f) / .6f, r = std::sqrt(ex * ex + ez * ez);
            if (x > 4 && x < 6 && p.z > -5 && p.z < -2.8f) { cheek += slope; ++cheeks; plain = std::max(plain, double(g[1])); }
            if (r < 1.7f && p.z > .2f) { lid += slope; ++lids; }
            if (x < 1.5f && std::abs(p.z + 6.9f) > .3f && std::abs(p.z + 6.9f) < .6f) { lips += g[1]; ++lipCount; }
            if ((p.x - 3.6f) * (p.x - 3.6f) + (p.z + 4.2f) * (p.z + 4.2f) < .02f) mole = std::max(mole, 1.0 - g[0]);
            // The normal leans away from the brighter side, on both axes: DirectX.
            if (p.z < -3 && p.z > -5 && x > 4 && x < 5) {
                const int y = int(i / s.w), at = int(i % s.w);
                auto light = [&](int u, int v) { return Luma(color.At(size_t(y + v) * s.w + at + u)); };
                const float gx = light(2, 0) - light(-2, 0), gy = light(0, 2) - light(0, -2);
                lit += -(n[0] - .5f) * gx - (n[1] - .5f) * gy; wrong += (n[0] - .5f) * gx > 0 ? std::abs((n[0] - .5f) * gx) : 0;
                ++plains;
            }
        }
        std::printf("relief: slope %.4f on the cheeks, %.4f under the lashes; lips %.2f, cheek %.2f, mole %.2f, thin %.2f, tint slope %.2f\n",
                    cheek / cheeks, lid / lids, lips / lipCount, plain, mole, thin, maps.report["pore_tint_slope"].Num());
        Check(cheek / cheeks > .004 && lid / lids < .35 * cheek / cheeks, "pores are engraved, lashes are not");
        Check(lit > 0 && wrong < .25 * lit, "the relief follows the light parts, y down");
        Check(lips / lipCount > .85 && plain < .02, "lips alone in the green channel");
        Check(mole < .03 && thin < .1, "a mole is no hole and a plain head has no thin ear");
        Check(skin.tinted == (maps.report["pore_tint_slope"].Num() < -.6), "the tint of the pores is measured");
        const auto again = DeriveMaps(s, color, seen, options);
        Check(again.normal.v == maps.normal.v && again.gloss.v == maps.gloss.v, "same maps twice");
    }
}

void Clean() {
    for (const bool closed : {false, true}) {
        Bench b(closed ? "paupieres" : "cils", 2048, 2048, closed);
        const auto& s = b.surface;
        CleanOptions options;
        options.openings = FindOpenings(s, true, !closed);
        CheckOpenings(options.openings, closed ? "cap" : "edges", closed ? 2 : 3);
        std::vector<Image> away;
        for (const auto& o : options.openings) away.push_back(RimDistance(s, o, 4));
        Skin skin;
        for (const float3 tone : {float3{.46f, .25f, .17f}, float3{.075f, .034f, .021f}}) {
            skin.tone = tone;
            skin.lashes = false;
            const Image bare = Truth(s, skin);
            skin.lashes = true;
            const Image color = Truth(s, skin), seen(s.w, s.h, 1, 1);
            MapsOptions wanted;
            wanted.reference = {FaceZone(s, "cheeks")};
            wanted.openings = options.openings;
            const auto maps = DeriveMaps(s, color, seen, wanted);
            const auto clean = CleanOpenings(s, color, maps.normal, maps.gloss, options);
            size_t touched = 0, lids = 0, rims = 0;
            double before = 0, after = 0, lineBefore = 0, lineAfter = 0;
            for (size_t i = 0; i < s.tri.size(); ++i) if (s.Has(i)) {
                const float3 p = s.Position(i);
                float eye = 4, lip = 4;
                for (size_t k = 0; k < away.size(); ++k) { float& d = options.openings[k].name == "mouth" ? lip : eye; d = std::min(d, away[k].v[i]); }
                auto gap = [&](const Image& image) { return std::abs(std::log(Luma(image.At(i)) / Luma(bare.At(i)))); };
                if (lip > 1.8f && eye > .5f) for (const auto& [now, old] : {std::pair(&clean.color, &color), std::pair(&clean.normal, &maps.normal), std::pair(&clean.gloss, &maps.gloss)})
                    touched += !std::equal(now->At(i), now->At(i) + now->c, old->At(i));
                if (eye > .02f && eye < .35f && std::abs(std::abs(p.x) - 3.2f) < .8f) { before += gap(color); after += gap(clean.color); ++lids; }
                if (lip > .02f && lip < .25f && std::abs(p.x) < 1.6f) { lineBefore += gap(color); lineAfter += gap(clean.color); ++rims; }
            }
            // The closed eyes: skin tone everywhere, no stroke against the skin around it.
            const Image& lid = clean.lids;
            Check(lid.w == 1024 && lid.h == 512 && lid.c == 4, "two closed eyes side by side");
            Image light(lid.w, lid.h, 1), share(lid.w, lid.h, 1);
            for (size_t i = 0; i < light.v.size(); ++i) { light.v[i] = std::log(std::max(1e-5f, Luma(lid.At(i)))); share.v[i] = lid.At(i)[3] > .9f; }
            const Image wide = WeightedBlur(light, share, 12);
            float stroke = 0, darkest = 0;
            double white = 0;
            for (size_t i = 0; i < light.v.size(); ++i) if (share.v[i] > 0) { ++white; stroke = std::max(stroke, wide.v[i] - light.v[i]); darkest = std::max(darkest, std::log(Luma(&tone.x)) - light.v[i]); }
            std::printf("clean %s: lids off by %.3f -> %.3f, lip line %.3f -> %.3f, closed eye worst stroke %.3f, darkest %.3f, alpha %.0f%%, %zu texels changed elsewhere\n",
                        closed ? "cap" : "edges", before / lids, after / lids, rims ? lineBefore / rims : 0, rims ? lineAfter / rims : 0, stroke, darkest, 100 * white / light.v.size(), touched);
            Check(!touched, "nothing changes further than half a centimetre from an open eye, nor away from the mouth");
            Check(before / lids > .2 && after / lids < .06, "the lashes are gone from the lids");
            Check(closed || (lineBefore / rims > .12 && lineAfter / rims < .07), "the line between the lips has the color of the lips");
            Check(stroke < .12f && darkest < .45f && white > .2 * light.v.size(), "no stroke and no dark spot on a closed eye");
            const auto again = CleanOpenings(s, color, maps.normal, maps.gloss, options);
            Check(again.color.v == clean.color.v && again.normal.v == clean.normal.v && again.gloss.v == clean.gloss.v && again.lids.v == clean.lids.v, "same cleaning twice");
            CleanOptions none = options;
            none.strength = 0;
            const auto same = CleanOpenings(s, color, maps.normal, maps.gloss, none);
            size_t moved = 0;
            for (size_t i = 0; i < s.tri.size(); ++i) if (s.Has(i)) for (const auto& [now, old] : {std::pair(&same.color, &color), std::pair(&same.normal, &maps.normal), std::pair(&same.gloss, &maps.gloss)})
                moved += !std::equal(now->At(i), now->At(i) + now->c, old->At(i));
            Check(!moved, "a strength of 0 changes nothing");
        }
    }
}

void Mix() {
    Bench b("melange", 2048, 2048);
    const auto& s = b.surface;
    Skin light, dark;
    dark.tone = {.085f, .036f, .019f};
    dark.side = .8f;
    light.beard = .8f;
    auto person = [&](const Skin& skin) {
        BlendPerson p{Truth(s, skin), Image(s.w, s.h, 3), Image(s.w, s.h, 4)};
        for (size_t i = 0; i < s.tri.size(); ++i) if (s.Has(i)) {  // maps that say whose they are
            const float3 at = s.Position(i), n = Normalize(float3{.1f * std::sin(at.x * 9 + skin.side * 4), .1f * std::sin(at.z * 9), 1});
            const float map[4] = {skin.side ? .2f : .9f, 0, skin.side ? .6f : .4f, 0};
            for (int c = 0; c < 3; ++c) p.normal.At(i)[c] = (&n.x)[c] * .5f + .5f;
            std::copy_n(map, 4, p.gloss.At(i));
        }
        return p;
    };
    const std::vector<BlendPerson> people{person(light), person(dark)};
    auto same = [&](const Image& a, const Image& b) { return a.v == b.v; };
    // Weights 0 and 1 give both skins back, to the bit.
    const auto zero = BlendZones(s, people, {{1, {FaceZone(s, "nose")}, 0}}, {});
    Check(same(zero.color, people[0].color) && same(zero.normal, people[0].normal) && same(zero.gloss, people[0].gloss), "a weight of 0 gives the base back");
    const auto whole = BlendZones(s, people, {{1, {}, 1}}, {1});
    Check(same(whole.color, people[1].color) && same(whole.normal, people[1].normal) && same(whole.gloss, people[1].gloss), "a weight of 1 everywhere, tone included, gives the donor back");
    // The nose of the dark skin on the light one.
    const std::vector<BlendDonor> nose{{1, {FaceZone(s, "nose")}, 1}};
    const auto mix = BlendZones(s, people, nose, {});
    Check(same(BlendZones(s, people, nose, {}).color, mix.color), "same mix twice");
    size_t inside = 0, outside = 0, moved = 0;
    double off = 0, hair = 0, hairs = 0, tone[2] = {};
    for (size_t i = 0; i < s.tri.size(); ++i) if (s.Has(i)) {
        const float3 p = s.Position(i);
        const float w = mix.weights.At(i)[0];
        if (w == 0) { ++outside; moved += !std::equal(mix.color.At(i), mix.color.At(i) + 3, people[0].color.At(i)) || !std::equal(mix.gloss.At(i), mix.gloss.At(i) + 4, people[0].gloss.At(i)); }
        if (w == 1) {
            // Detail of the donor, tone of the base: what the donor would be with the tone of the base.
            ++inside;
            moved += !std::equal(mix.gloss.At(i), mix.gloss.At(i) + 4, people[1].gloss.At(i));
            off += std::abs(std::log(Luma(mix.color.At(i)) / Luma(&light.tone.x)) - std::log(Luma(people[1].color.At(i)) / Luma(&dark.tone.x)));
        }
        if (w > .02f && w < .98f) { tone[0] += std::log(mix.color.At(i)[0] / mix.color.At(i)[2]); ++tone[1]; }
        if (p.y > -5 && std::abs(p.x) < 2 && std::abs(p.z + 5.1f) < .4f) { hair += w; ++hairs; }
    }
    const auto& row = mix.report["donors"].At(0);
    std::printf("mix: %zu texels from the nose, off by %.3f, border step %.2f (base %.2f, donor %.2f), moustache %.3f, tint at the border %.3f for %.3f, seams %.3f\n", inside, off / inside, row["border_step_delta_e"].Num(),
                row["same_step_in_base"].Num(), row["same_step_in_donor"].Num(), hair / hairs, tone[0] / tone[1], std::log(light.tone.x / light.tone.z), mix.report["seams_p95_levels"].Num());
    Check(!moved && outside > inside && inside > 5000, "outside the zone nothing changes, inside the maps are those of the donor");
    Check(off / inside < .06, "the detail of the donor with the tone of the base");
    Check(row["border_step_delta_e"].Num() < 1 + std::max(row["same_step_in_base"].Num(), row["same_step_in_donor"].Num()), "no border");
    Check(std::abs(tone[0] / tone[1] - std::log(light.tone.x / light.tone.z)) < .05, "one tint on the whole face");
    Check(hair / hairs < .02, "the moustache stays whole and follows the base");
    bool refused = false;
    auto lacking = people;
    lacking[1].normal = {};
    try { BlendZones(s, lacking, nose, {}); } catch (const std::exception&) { refused = true; }
    Check(refused, "a donor without relief is refused");
}
}  // namespace

int main(int argc, char** argv) {
    const std::pair<const char*, std::function<void()>> parts[] = {{"project", Project}, {"flatten", Flatten}, {"fill", Fill}, {"review", Control}, {"maps", Maps}, {"clean", Clean}, {"mix", Mix}};
    bool any = false;
    for (const auto& [name, run] : parts) if (argc < 2 || !std::strcmp(argv[1], name)) {
        any = true;
        try { run(); } catch (const std::exception& e) { std::fprintf(stderr, "FAIL %s: %s\n", name, e.what()); ++failures; }
    }
    return failures || !any;
}

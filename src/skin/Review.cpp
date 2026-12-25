// Measures a skin against its photos, and shows both side by side. Changes nothing.
#include "skin/Skin.h"

#include <array>

namespace sx::skin {

namespace {
float Log(float x) { return std::log(std::max(x, 1e-4f)); }

// 5 x 7 letters, one byte per column, from the space to Z.
constexpr u8 kFont[][5] = {
    {0,0,0,0,0},{0,0,95,0,0},{0,7,0,7,0},{20,127,20,127,20},{36,42,127,42,18},{35,19,8,100,98},{54,73,85,34,80},{0,5,3,0,0},
    {0,28,34,65,0},{0,65,34,28,0},{20,8,62,8,20},{8,8,62,8,8},{0,80,48,0,0},{8,8,8,8,8},{0,96,96,0,0},{32,16,8,4,2},
    {62,81,73,69,62},{0,66,127,64,0},{66,97,81,73,70},{33,65,69,75,49},{24,20,18,127,16},{39,69,69,69,57},{60,74,73,73,48},{1,113,9,5,3},
    {54,73,73,73,54},{6,73,73,41,30},{0,54,54,0,0},{0,86,54,0,0},{8,20,34,65,0},{20,20,20,20,20},{0,65,34,20,8},{2,1,81,9,6},
    {50,73,121,65,62},{126,17,17,17,126},{127,73,73,73,54},{62,65,65,65,34},{127,65,65,34,28},{127,73,73,73,65},{127,9,9,9,1},{62,65,73,73,122},
    {127,8,8,8,127},{0,65,127,65,0},{32,64,65,63,1},{127,8,20,34,65},{127,64,64,64,64},{127,2,12,2,127},{127,4,8,16,127},{62,65,65,65,62},
    {127,9,9,9,6},{62,65,81,33,94},{127,9,25,41,70},{70,73,73,73,49},{1,1,127,1,1},{63,64,64,64,63},{31,32,64,32,31},{63,64,56,64,63},
    {99,20,8,20,99},{7,8,112,8,7},{97,81,73,69,67}};
void Label(Image& m, int x, int y, const std::string& text, int zoom, float3 ink) {
    for (char ch : text) {
        ch = char(std::toupper(u8(ch)));
        if (ch < ' ' || ch > 'Z') continue;  // accents of a photo name
        for (int i = 0; i < 5; ++i) for (int j = 0; j < 7; ++j) if (kFont[ch - ' '][i] >> j & 1)
            for (int v = 0; v < zoom; ++v) for (int u = 0; u < zoom; ++u) {
                const int px = x + i * zoom + u, py = y + j * zoom + v;
                if (px >= 0 && py >= 0 && px < m.w && py < m.h) { float* p = m.At(size_t(py) * m.w + px); p[0] = ink.x; p[1] = ink.y; p[2] = ink.z; }
            }
        x += 6 * zoom;
    }
}
std::string Number(double v, int digits) {
    char text[32];
    std::snprintf(text, sizeof text, "%.*f", digits, v);
    return text;
}

// Local offset between two pictures: the best whole step first, then its fraction from the gradients.
struct Offset { double median = 0, x = 0, y = 0; int windows = 0; };
Offset Shift(const Image& a, const Image& b, const Image& mask, int window) {
    struct Vote { float x, y, size; };
    const int reach = 4, step = window * 3 / 4, columns = std::max(0, (a.w - window - 2 * reach) / step), rows = std::max(0, (a.h - window - 2 * reach) / step);
    std::vector<Vote> votes(size_t(columns) * rows, {0, 0, -1});
    Parallel(votes.size(), 1, [&](size_t from, size_t to) {
        for (size_t k = from; k < to; ++k) {
            const int x0 = reach + int(k % columns) * step, y0 = reach + int(k / columns) * step;
            size_t inside = 0;
            for (int y = 0; y < window; y += 2) for (int x = 0; x < window; x += 2) inside += mask.v[size_t(y0 + y) * a.w + x0 + x] > .5f;
            if (inside * 4 < size_t(window) * window * 8 / 10) continue;
            auto score = [&](int dx, int dy) {
                double ab = 0, aa = 0, bb = 0;
                for (int y = 0; y < window; ++y) for (int x = 0; x < window; ++x) {
                    const size_t i = size_t(y0 + y) * a.w + x0 + x, j = size_t(y0 + y + dy) * a.w + x0 + x + dx;
                    if (mask.v[i] < .5f) continue;
                    ab += a.v[i] * b.v[j]; aa += a.v[i] * a.v[i]; bb += b.v[j] * b.v[j];
                }
                return ab / std::sqrt(aa * bb + 1e-12);
            };
            double best = -1;
            int dx = 0, dy = 0;
            for (int v = -reach; v <= reach; ++v) for (int u = -reach; u <= reach; ++u)
                if (const double s = score(u, v); s > best) { best = s; dx = u; dy = v; }
            if (best < .75 || std::abs(dx) == reach || std::abs(dy) == reach) continue;
            double gxx = 0, gxy = 0, gyy = 0, ex = 0, ey = 0, n = 0;
            for (int y = 1; y < window - 1; ++y) for (int x = 1; x < window - 1; ++x) {
                const size_t i = size_t(y0 + y) * a.w + x0 + x, j = size_t(y0 + y + dy) * a.w + x0 + x + dx;
                if (mask.v[i] < .5f) continue;
                const double gx = .5 * (b.v[j + 1] - b.v[j - 1]), gy = .5 * (b.v[j + a.w] - b.v[j - a.w]), e = a.v[i] - b.v[j];
                gxx += gx * gx; gxy += gx * gy; gyy += gy * gy; ex += gx * e; ey += gy * e; ++n;
            }
            const double det = gxx * gyy - gxy * gxy, trace = gxx + gyy;
            if (!(det > .02 * trace * trace) || trace / n < 2e-5) continue;  // plain skin, or a single straight line
            const double fx = std::clamp((gyy * ex - gxy * ey) / det, -1., 1.), fy = std::clamp((gxx * ey - gxy * ex) / det, -1., 1.);
            votes[k] = {float(dx + fx), float(dy + fy), float(std::hypot(dx + fx, dy + fy))};
        }
    });
    std::vector<float> size, x, y;
    for (const auto& v : votes) if (v.size >= 0) { size.push_back(v.size); x.push_back(v.x); y.push_back(v.y); }
    return {Median(size), Median(x), Median(y), int(size.size())};
}

void Heat(float t, float* rgb) {  // black, blue, yellow, white
    constexpr float3 stops[] = {{.01f, .01f, .03f}, {.05f, .12f, .6f}, {.9f, .2f, .05f}, {1, .85f, .1f}, {1, 1, 1}};
    const float x = std::clamp(t, 0.f, 1.f) * 4;
    const int i = std::min(int(x), 3);
    const float3 c = stops[i] * (1 - (x - i)) + stops[i + 1] * (x - i);
    rgb[0] = c.x; rgb[1] = c.y; rgb[2] = c.z;
}
}  // namespace

ReviewResult Review(const Surface& s, const PhotoViews& set, const std::vector<PhotoInput>& photos, const ReviewInput& in) {
    ReviewResult out;
    Json checks = Json::Array(), rows = Json::Array();
    auto check = [&](const char* name, const std::string& view, double value, double limit) {
        Json c = Json::Object();
        c["name"] = name;
        if (!view.empty()) c["view"] = view;
        c["value"] = value;
        c["limit"] = limit;
        c["ok"] = value <= limit;
        checks.Push(c);
        return value <= limit;
    };
    // Only what the photos really gave can be compared with them.
    Image known = in.confidence;
    if (in.origin) for (size_t i = 0; i < known.v.size(); ++i) known.v[i] = in.origin.At(i)[0];
    constexpr int height = 720, head = 34;
    std::vector<Image> strips;
    for (const auto& photo : photos) {
        const auto camera = FaceCamera(set, photo.view);
        const int w = camera.w, h = camera.h;
        const float cm = float(photo.view.pxPerCm);
        const auto look = Look(s, camera, 2 * w, 2 * h);
        // The model with its skin, four rays per pixel, and the pixels worth comparing.
        Image render(w, h, 3), plain(w, h, 3), mask(w, h, 1), body(w, h, 1);
        std::vector<u8> outside(size_t(w) * h);
        Rows(h, [&](int y) {
            for (int x = 0; x < w; ++x) {
                const size_t i = size_t(y) * w + x;
                float sum[3] = {}, bare[3] = {}, sure = 1, facing = 1;
                int hits = 0;
                for (int k = 0; k < 4; ++k) {
                    const size_t j = size_t(2 * y + (k >> 1)) * 2 * w + 2 * x + (k & 1);
                    const u32 t = look.tri[j];
                    if (t == kNoTriangle) continue;
                    ++hits;
                    if (!s.painted[t]) { sure = 0; continue; }
                    const float2 at = s.Texel(t, look.bary[j]);
                    float rgb[3], light[3] = {1, 1, 1};
                    in.color.Sample(at.x, at.y, rgb);
                    if (in.light) in.light.Sample(at.x * in.light.w / s.w, at.y * in.light.h / s.h, light);
                    for (int c = 0; c < 3; ++c) { sum[c] += rgb[c] * light[c]; bare[c] += rgb[c]; }
                    sure = std::min(sure, known.Sample1(at.x, at.y));
                    const float3 p = s.Mix(t, look.bary[j], &MeshVertex::pos);
                    facing = std::min(facing, -Dot(Normalize(p - camera.eye), Normalize(s.Mix(t, look.bary[j], &MeshVertex::normal))));
                }
                outside[i] = hits < 4;
                body.v[i] = hits / 4.f;
                if (hits) for (int c = 0; c < 3; ++c) { render.At(i)[c] = sum[c] / hits; plain.At(i)[c] = bare[c] / hits; }
                mask.v[i] = hits == 4 && sure > .6f && facing > .4f;
                if (photo.reject && photo.reject.v[i] > .5f) mask.v[i] = 0;
            }
        });
        const auto edge = Distance(outside, w, h);
        for (size_t i = 0; i < edge.size(); ++i) if (edge[i] <= 10) mask.v[i] = 0;
        Json row = Json::Object();
        row["name"] = photo.view.name;
        const size_t compared = size_t(std::ranges::count_if(mask.v, [](float v) { return v > 0; }));
        row["pixels"] = u64(compared);
        if (compared < 500) { row["warning"] = "Presque aucune peau à comparer"; rows.Push(row); continue; }

        // One gain per photo and channel. Reflections move from one photo to the next: their broad brightness does not count.
        std::array<float, 3> gain{};
        for (int c = 0; c < 3; ++c) {
            std::vector<float> r;
            for (size_t i = 0; i < mask.v.size(); i += 3) if (mask.v[i] > 0) r.push_back(Log(photo.pixels.At(i)[c]) - Log(render.At(i)[c]));
            gain[c] = float(std::exp(Median(r)));
            row["gain"].Push(gain[c]);
        }
        Image model = render;
        Parallel(mask.v.size(), 1 << 13, [&](size_t a, size_t b) { for (size_t i = a; i < b; ++i) for (int c = 0; c < 3; ++c) model.At(i)[c] *= gain[c]; });
        Image ratio(w, h, 1);
        for (size_t i = 0; i < mask.v.size(); ++i) if (mask.v[i] > 0) ratio.v[i] = Log(Luma(photo.pixels.At(i))) - Log(Luma(model.At(i)));
        ratio = WeightedBlur(ratio, mask, .56f * cm);
        for (size_t i = 0; i < mask.v.size(); ++i) for (int c = 0; c < 3; ++c) model.At(i)[c] *= std::exp(std::clamp(ratio.v[i], -1.5f, 1.5f));
        const Image a = WeightedBlur(photo.pixels, mask, 1.5f), b = WeightedBlur(model, mask, 1.5f);
        Image difference(w, h, 1);
        std::vector<float> values;
        double sum = 0;
        for (size_t i = 0; i < mask.v.size(); ++i) if (mask.v[i] > 0) {
            float p[3], q[3];
            Lab(a.At(i), p); Lab(b.At(i), q);
            difference.v[i] = std::sqrt((p[0] - q[0]) * (p[0] - q[0]) + (p[1] - q[1]) * (p[1] - q[1]) + (p[2] - q[2]) * (p[2] - q[2]));
            sum += difference.v[i];
            values.push_back(difference.v[i]);
        }
        const double mean = sum / double(compared);
        row["delta_e"] = mean;
        row["delta_e_p95"] = Quantile(values, .95);
        bool good = check("color", photo.view.name, mean, 4);

        // Fine detail of both, for an offset and for what stands in one of them only.
        auto detail = [&](const Image& m, float fine, float broad) {
            Image l(w, h, 1);
            for (size_t i = 0; i < l.v.size(); ++i) l.v[i] = Log(Luma(m.At(i)));
            Image f = WeightedBlur(l, mask, fine);
            const Image g = WeightedBlur(l, mask, broad);
            for (size_t i = 0; i < f.v.size(); ++i) f.v[i] = mask.v[i] > 0 ? f.v[i] - g.v[i] : 0;
            return f;
        };
        const auto offset = Shift(detail(photo.pixels, 1.2f, 8), detail(model, 1.2f, 8), mask, std::max(48, int(1.4f * cm)));
        row["shift_px"] = offset.median;
        row["shift"].Push(offset.x);
        row["shift"].Push(offset.y);
        row["shift_windows"] = offset.windows;
        if (offset.windows >= 5) good &= check("shift", photo.view.name, offset.median, .5);

        const Image p = detail(photo.pixels, .04f * cm, .5f * cm), q = detail(model, .04f * cm, .5f * cm);
        const int slack = std::max(2, int(.08f * cm));
        std::vector<u8> extra(mask.v.size()), unknown(mask.v.size());
        for (size_t i = 0; i < unknown.size(); ++i) unknown[i] = !(mask.v[i] > 0);
        const auto rim = Distance(unknown, w, h);
        Rows(h, [&](int y) {
            for (int x = 0; x < w; ++x) {
                const size_t i = size_t(y) * w + x;
                if (rim[i] < .12f * cm || q.v[i] > -.22f) continue;
                float low = 0;
                for (int v = std::max(0, y - slack); v <= std::min(h - 1, y + slack); ++v) for (int u = std::max(0, x - slack); u <= std::min(w - 1, x + slack); ++u)
                    if (mask.v[size_t(v) * w + u] > 0) low = std::min(low, p.v[size_t(v) * w + u]);
                extra[i] = q.v[i] < 2.2f * low - .1f;
            }
        });
        std::vector<int> labels;
        const int found = Components(extra, w, h, labels);
        std::vector<int> size(found + 1), sx(found + 1), sy(found + 1);
        for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) if (const int l = labels[size_t(y) * w + x]) { ++size[l]; sx[l] += x; sy[l] += y; }
        double doubled = 0;
        Json places = Json::Array();
        for (int l = 1; l <= found; ++l) if (size[l] > .03f * cm * cm) {
            doubled += size[l] / (double(cm) * cm);
            Json at = Json::Object();
            at["px"].Push(sx[l] / size[l]); at["px"].Push(sy[l] / size[l]);
            at["cm2"] = size[l] / (double(cm) * cm);
            places.Push(at);
        }
        row["unknown_detail_cm2"] = doubled;
        if (places.Size()) row["unknown_detail"] = places;
        good &= check("unknown_detail", photo.view.name, doubled, .5);
        rows.Push(row);

        // Sheet: same framing for the three pictures.
        int x0 = w, y0 = h, x1 = 0, y1 = 0;
        for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) if (body.v[size_t(y) * w + x] > 0) { x0 = std::min(x0, x); x1 = std::max(x1, x); y0 = std::min(y0, y); y1 = std::max(y1, y); }
        const int border = int(.5f * cm);
        x0 = std::max(0, x0 - border); y0 = std::max(0, y0 - border); x1 = std::min(w, x1 + border); y1 = std::min(h, y1 + border);
        const float zoom = float(height) / (y1 - y0);
        const int width = std::max(1, int((x1 - x0) * zoom));
        Image strip(width * 3 + 16, height + head, 3, .85f);
        for (int k = 0; k < 3; ++k) {
            Image cut(x1 - x0, y1 - y0, 3);
            for (int y = y0; y < y1; ++y) for (int x = x0; x < x1; ++x) {
                const size_t i = size_t(y) * w + x;
                float* to = cut.At(size_t(y - y0) * cut.w + x - x0);
                if (k == 0) std::copy_n(photo.pixels.At(i), 3, to);
                else if (k == 1) for (int c = 0; c < 3; ++c) to[c] = plain.At(i)[c] * body.v[i] + .5f * (1 - body.v[i]);
                else if (mask.v[i] > 0) { Heat(difference.v[i] / 20, to); if (extra[i]) { to[0] = 0; to[1] = 1; to[2] = .2f; } }
                else std::fill_n(to, 3, body.v[i] > 0 ? .06f : .5f);
            }
            cut = Resize(cut, width, height);
            for (int y = 0; y < height; ++y) std::copy_n(cut.At(size_t(y) * width), size_t(width) * 3, strip.At(size_t(y + head) * strip.w + k * (width + 8)));
        }
        const float3 ink = good ? float3{.02f, .02f, .02f} : float3{.6f, .02f, .02f};
        Label(strip, 6, 8, photo.view.name + " : photo", 2, ink);
        Label(strip, width + 14, 8, "modele", 2, ink);
        Label(strip, 2 * width + 22, 8, "ecart " + Number(mean, 1) + "  decalage " + Number(offset.median, 2) + " px", 2, ink);
        strips.push_back(std::move(strip));
    }
    int width = 0, total = 0;
    for (const auto& strip : strips) { width = std::max(width, strip.w); total += strip.h; }
    out.sheet = Image(std::max(width, 16), std::max(total, 16), 3, .85f);
    for (int y = 0; const auto& strip : strips) {
        for (int j = 0; j < strip.h; ++j) std::copy_n(strip.At(size_t(j) * strip.w), size_t(strip.w) * 3, out.sheet.At(size_t(y + j) * out.sheet.w));
        y += strip.h;
    }

    // On the texture itself.
    const size_t count = s.tri.size();
    Image luma(s.w, s.h, 1), inside(s.w, s.h, 1), features(s.w, s.h, 1), cheeks;
    if (s.face) {
        features = ZoneMask(s, {FaceZone(s, "eyes"), FaceZone(s, "brows"), FaceZone(s, "nose"), FaceZone(s, "mouth")});
        cheeks = ZoneMask(s, {FaceZone(s, "cheeks")});
    }
    double area = 0, seen = 0, blank = 0;
    for (size_t i = 0; i < count; ++i) if (s.Has(i)) {
        luma.v[i] = Luma(in.color.At(i));
        inside.v[i] = 1;
        const double cm2 = s.TexelArea(s.tri[i]);
        area += cm2;
        seen += cm2 * (known.v[i] > .5f);
        blank += cm2 * (luma.v[i] <= 0);
    }
    out.report["photo_share"] = seen / area;
    check("empty_skin_share", "", blank / area, 1e-4);
    const auto gap = MeasureSeams(FindSeams(s), in.color);
    out.report["seam_cm"] = gap.length;
    out.report["seam_mean"] = gap.mean;
    out.report["seam_worst"] = gap.worst;
    check("seam", "", gap.p95, 1);
    const Image smooth = WeightedBlur(luma, inside, .09f * s.pxPerCm);
    try {
        const auto skin = MeasureSkin(s, smooth, known, features, cheeks);
        double range = 0;
        const double follows = LightCorrelation(s, smooth, skin.texels, &range);
        out.report["light_range_log"] = range;
        // On a very even skin, a difference nobody sees is enough to follow the shape.
        check("light", "", follows, range < .04 ? 1 : .1);
    } catch (const std::exception& e) { out.report["light_warning"] = e.what(); }
    if (s.face) {
        // A mole on both sides at the same place: one of them is a copy, unless the photos show both.
        const Image ears = ZoneMask(s, {FaceZone(s, "ears")});  // their folds are dark on both sides
        for (size_t i = 0; i < count; ++i) features.v[i] = std::max(features.v[i], ears.v[i]);
        const auto spots = Spots(s, luma, inside, features);
        const Image around = WeightedBlur(luma, inside, .35f * s.pxPerCm);
        std::vector<int> labels;
        const int found = Components(spots, s.w, s.h, labels);
        struct Spot { size_t texels = 0, twins = 0, real = 0; float3 pos, low{1e9f, 1e9f, 1e9f}, high{-1e9f, -1e9f, -1e9f}; float contrast = 0; };
        std::vector<Spot> list(found + 1);
        for (size_t i = 0; i < count; ++i) if (spots[i] && s.Has(i)) {
            auto& spot = list[labels[i]];
            const float3 at = s.Position(i);
            ++spot.texels;
            spot.pos = spot.pos + at;
            spot.low = {std::min(spot.low.x, at.x), std::min(spot.low.y, at.y), std::min(spot.low.z, at.z)};
            spot.high = {std::max(spot.high.x, at.x), std::max(spot.high.y, at.y), std::max(spot.high.z, at.z)};
            spot.contrast = std::max(spot.contrast, Log(around.v[i]) - Log(luma.v[i]));
            const auto twin = Mirror(s, at, s.Normal(i));
            if (!(twin.trust > .5f)) continue;
            const size_t j = std::min(size_t(twin.texel.y), size_t(s.h - 1)) * s.w + std::min(size_t(twin.texel.x), size_t(s.w - 1));
            spot.twins += spots[j];
            spot.real += in.origin && in.origin.At(i)[0] > .9f && in.origin.At(j)[0] > .9f;
        }
        // Hairs of a beard come in crowds, moles do not.
        const float least = .012f * s.pxPerCm * s.pxPerCm;
        for (auto& spot : list) if (spot.texels) spot.pos = spot.pos * (1.f / spot.texels);
        int twins = 0;
        Json places = Json::Array();
        for (const auto& spot : list) {
            if (spot.texels < least || spot.twins * 2 < spot.texels || spot.real * 2 > spot.texels || std::abs(spot.pos.x) < .4f || spot.contrast < .4f) continue;
            // Round, as a mole is: a hair or the edge of a photo is longer than wide.
            const float size = Length(spot.high - spot.low);
            if (spot.texels / (s.pxPerCm * s.pxPerCm) < .2f * size * size) continue;
            int crowd = 0;
            for (const auto& other : list) crowd += other.texels * 3 > least && Length(other.pos - spot.pos) < 1;
            if (crowd > 4) continue;
            ++twins;
            Json at = Json::Array();
            for (float v : {spot.pos.x, spot.pos.y, spot.pos.z}) at.Push(v);
            places.Push(at);
        }
        if (twins > 1) out.report["doubled_spots_cm"] = places;
        check("doubled_spots", "", twins / 2, 0);
    }
    bool ok = true;
    for (size_t i = 0; i < checks.Size(); ++i) ok &= checks.At(i)["ok"].B();
    out.report["views"] = rows;
    out.report["checks"] = checks;
    out.report["ok"] = ok;
    return out;
}

}  // namespace sx::skin

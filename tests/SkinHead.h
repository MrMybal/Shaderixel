#pragma once
// A made-up head for the skin tools: an ellipsoid with a nose, openings for the eyes and the mouth,
// and two UV islands of different scale and direction. No real face, everything is computed.
#include "skin/Skin.h"

#include <cstdio>
#include <fstream>

namespace head {
using namespace sx;
using namespace sx::skin;

constexpr float kPi = 3.14159265f;

inline float3 Shape(float turn, float rise) {
    float3 p{7.5f * std::sin(turn) * std::cos(rise), 9 * std::cos(turn) * std::cos(rise) - 7.6f, 11 * std::sin(rise) - 2.5f};
    if (std::cos(turn) > 0) p.y += 1.9f * std::exp(-(p.x * p.x / 1.3f + (p.z + 3.2f) * (p.z + 3.2f) / 2.2f));
    return p;
}
inline float3 ShapeNormal(float turn, float rise) {
    constexpr float d = 2e-3f;
    const float3 n = Normalize(Cross(Shape(turn + d, rise) - Shape(turn - d, rise), Shape(turn, rise + d) - Shape(turn, rise - d)));
    return Dot(n, Shape(turn, rise) - float3{0, -7.6f, -2.5f}) < 0 ? n * -1.f : n;
}
inline bool Hole(float3 p) {  // eyes and mouth
    if (p.y < -5) return false;
    const float ex = (std::abs(p.x) - 3.2f) / 1.45f, ez = (p.z - .1f) / .6f, mx = p.x / 2.4f, mz = (p.z + 6.9f) / .22f;
    return ex * ex + ez * ez < 1 || mx * mx + mz * mz < 1;
}

// A polygon over the hole left by one opening: triangles between points of its rim, none inside.
inline std::string Cap(const std::vector<std::pair<int, int>>& rim, const std::vector<float3>& points) {
    std::vector<int> loop{rim[0].first};
    for (int at = rim[0].second; at != loop[0] && loop.size() <= rim.size();) {
        loop.push_back(at);
        for (const auto& [a, b] : rim) if (a == at) { at = b; break; }
    }
    auto side = [&](int a, int b, int c) {
        const float3 u = points[b - 1] - points[a - 1], v = points[c - 1] - points[a - 1];
        return u.x * v.z - u.z * v.x;
    };
    float turn = 0;
    for (size_t i = 0; i < loop.size(); ++i) { const float3 a = points[loop[i] - 1], b = points[loop[(i + 1) % loop.size()] - 1]; turn += a.x * b.z - a.z * b.x; }
    std::string faces;
    while (loop.size() > 2) {
        size_t ear = 0;
        float best = 1e9f;
        for (size_t i = 0; i < loop.size(); ++i) {
            const int a = loop[(i + loop.size() - 1) % loop.size()], b = loop[i], c = loop[(i + 1) % loop.size()];
            if (side(a, b, c) * turn < 0) continue;
            bool clear = true;
            for (int p : loop) if (p != a && p != b && p != c) clear &= !(side(a, b, p) * turn >= 0 && side(b, c, p) * turn >= 0 && side(c, a, p) * turn >= 0);
            if (const float d = Length(points[a - 1] - points[c - 1]); clear && d < best) { best = d; ear = i; }
        }
        const int a = loop[(ear + loop.size() - 1) % loop.size()], b = loop[ear], c = loop[(ear + 1) % loop.size()];
        char line[120];
        std::snprintf(line, sizeof line, "f %d/%d/%d %d/%d/%d %d/%d/%d\n", a, a, a, b, b, b, c, c, c);
        faces += line;
        loop.erase(loop.begin() + ear);
    }
    return faces;
}

// Front island upright. Back island turned a quarter and half as dense, from 90 to 270 degrees.
// closed: the lids turn inwards and a polygon closes each eye, as on scanned heads; the mouth is not cut.
inline void WriteHead(const std::filesystem::path& file, bool closed = false) {
    constexpr int nx = 220, nz = 240;
    std::ofstream out(file, std::ios::binary);
    std::string faces;
    char line[160];
    std::vector<float3> points;
    std::vector<std::pair<int, int>> rims[2];
    auto open = [&](int i, int j) {
        const float3 p = Shape(((i + .5f) / nx - .5f) * kPi, (.5f - (j + .5f) / nz) * 2.8f);
        return Hole(p) && !(closed && p.z < -3);
    };
    for (int part = 0; part < 2; ++part) {
        for (int j = 0; j <= nz; ++j) for (int i = 0; i <= nx; ++i) {
            const float a = float(i) / nx, b = float(j) / nz, turn = (a - .5f) * kPi + part * kPi, rise = (.5f - b) * 2.8f;
            float3 p = Shape(turn, rise);
            if (part && (i == 0 || i == nx)) p = Shape(i ? -.5f * kPi : .5f * kPi, rise);  // the same bits on both sides
            const float3 n = ShapeNormal(turn, rise);
            if (closed && !part && i && j && i < nx && j < nz && (open(i, j) || open(i - 1, j) || open(i, j - 1) || open(i - 1, j - 1))) p = p - n * .25f;
            points.push_back(p);
            const float2 uv = part ? float2{.68f + .28f * b, .05f + .3f * a} : float2{.03f + .6f * a, .04f + .92f * b};
            std::snprintf(line, sizeof line, "v %.6f %.6f %.6f\nvt %.7f %.7f\nvn %.5f %.5f %.5f\n", p.x, p.y, p.z, uv.x, 1 - uv.y, n.x, n.y, n.z);
            out << line;
        }
        for (int j = 0; j < nz; ++j) for (int i = 0; i < nx; ++i) {
            const int a = part * (nx + 1) * (nz + 1) + j * (nx + 1) + i + 1, b = a + 1, c = a + nx + 1, d = c + 1;
            if (!part && open(i, j)) {
                if (!closed) continue;
                auto& rim = rims[i > nx / 2];
                if (!open(i, j - 1)) rim.push_back({b, a});
                if (!open(i - 1, j)) rim.push_back({a, c});
                if (!open(i, j + 1)) rim.push_back({c, d});
                if (!open(i + 1, j)) rim.push_back({d, b});
                continue;
            }
            std::snprintf(line, sizeof line, "f %d/%d/%d %d/%d/%d %d/%d/%d\nf %d/%d/%d %d/%d/%d %d/%d/%d\n",
                          a, a, a, c, c, c, b, b, b, b, b, b, c, c, c, d, d, d);
            faces += line;
        }
    }
    for (const auto& rim : rims) if (closed) faces += Cap(rim, points);
    out << faces;
}

struct Look3 { double yaw, pitch, roll; float3 light; float3 gain; };

struct Skin {
    float3 tone{.46f, .25f, .17f};
    bool lashes = false;   // what an open eye and a closed mouth print on the skin
    bool tinted = false;   // pores redder than the skin, as on photos
    float side = 0;        // another person: grain and moles elsewhere
    float beard = 0;       // depth of a moustache
    // Slow change of tone, three moles and a fine grain.
    float3 At(float3 p) const {
        const float slow = 1 + .06f * std::sin(p.x * 1.7f + 1) * std::cos(p.z * 1.3f);  // follows no light
        const float grain = 1 + .035f * std::sin(p.x * 9 + side * 4 + 2 * std::sin(p.z * 5)) * std::sin(p.z * 10 + p.y * 7 + side * 3);
        float dark = 1;
        for (const float3 m : {float3{3.6f, 0, -4.2f}, float3{-4.4f, 0, -2.6f}, float3{1.2f, 0, 5.f}}) {
            const float r2 = (p.x - m.x - side) * (p.x - m.x - side) + (p.z - m.z) * (p.z - m.z);
            if (p.y > -5) dark *= 1 - .55f * std::exp(-r2 / .045f);
        }
        float3 c = tone * (slow * grain * dark);
        if (tinted) c = {c.x * std::pow(grain, -.3f), c.y * std::pow(grain, .1f), c.z * std::pow(grain, .5f)};
        if (p.y > -5) {
            const float ex = (std::abs(p.x) - 3.2f) / 1.45f, ez = (p.z - .1f) / .6f, mx = p.x / 2.4f;
            const float lip = std::exp(-std::pow((mx * mx + (p.z + 6.9f) * (p.z + 6.9f) / .8f) / 1.1f, 4.f));
            c = c * (1 - lip) + float3{c.x * .92f, c.y * .55f, c.z * .62f} * lip;
            if (beard > 0) {
                const float in = Smooth(1.15f - std::abs(p.x) / 2.6f, 0, .3f) * Smooth(1.15f - std::abs(p.z + 5.1f) / .55f, 0, .3f), hair = .5f + .5f * std::sin(p.x * 40 + 6 * std::sin(p.z * 3));
                c = c * (1 - beard * in * (.25f + .75f * hair));
            }
            if (lashes) {
                const float r = std::sqrt(ex * ex + ez * ez), comb = .5f + .5f * std::sin(std::abs(p.x) * 26);
                const float lash = p.z > .1f ? Smooth(1.9f - r, 0, .5f) * (.35f + .65f * comb) : Smooth(1.35f - r, 0, .3f) * .5f * comb;
                const float seam = Smooth(1.25f - mx * mx, 0, .2f) * std::exp(-std::pow((p.z + 6.9f) / .34f, 4.f));
                const float black = std::max(.92f * std::clamp(lash, 0.f, 1.f), .85f * seam);
                c = c * (1 - black) + float3{.02f, .018f, .017f} * black;  // hairs and shadows are gray
            }
        }
        return c;
    }
};

struct Shoot { std::string folder; PhotoViews views; };

inline double Lit(float3 n, float3 light) { return light.x == 0 && light.y == 0 && light.z == 0 ? 1 : .62 + .55 * Dot(n, light); }

// Three photos of the head, on a grey backdrop, written with their camera file.
inline PhotoViews Photograph(const Surface& s, const Skin& skin, const std::filesystem::path& folder, const std::vector<Look3>& looks) {
    std::filesystem::create_directories(folder);
    std::string json = R"({"schema":"meshshade.photo_views.v1","units":"cm","origin":[0,0,0],"pivot":[0,-7,-3],"views":[)";
    const char* names[] = {"face", "trois", "profil"};
    for (size_t k = 0; k < looks.size(); ++k) {
        char row[400];
        std::snprintf(row, sizeof row, R"(%s{"name":"%s","image":"%s.png","size_px":[760,900],"pitch":%.4f,"yaw":%.4f,"roll":%.4f,"px_per_cm":32,"centre_px":[%d,%d],"distance_cm":160})",
                      k ? "," : "", names[k], names[k], looks[k].pitch, looks[k].yaw, looks[k].roll, 372 + int(k) * 8, 455 - int(k) * 6);
        json += row;
    }
    std::ofstream(folder / "vues.json", std::ios::binary) << json << "]}";
    PhotoViews set;
    std::string error;
    if (!LoadPhotoViews(PathUtf8(folder / "vues.json"), set, error)) { std::fprintf(stderr, "%s\n", error.c_str()); return set; }
    for (size_t k = 0; k < looks.size(); ++k) {
        const auto cam = FaceCamera(set, set.views[k]);
        Image photo(cam.w, cam.h, 3, .3f);
        Rows(cam.h, [&](int y) {
            for (int x = 0; x < cam.w; ++x) {
                float sum[3] = {};
                for (int sub = 0; sub < 4; ++sub) {
                    const float px = x + .25f + .5f * (sub & 1), py = y + .25f + .5f * (sub >> 1);
                    const float3 ray = Normalize(cam.forward + cam.right * ((px - cam.center.x) / cam.focal) - cam.up * ((py - cam.center.y) / cam.focal));
                    float3 p, n;
                    float3 c{.3f, .3f, .3f};
                    if (s.rays.Ray(cam.eye, ray, 1e4f, &p, &n)) {
                        const float3 a = skin.At(p) * float(Lit(n, looks[k].light)), g = looks[k].gain;
                        c = {a.x * g.x, a.y * g.y, a.z * g.z};
                    }
                    sum[0] += c.x / 4; sum[1] += c.y / 4; sum[2] += c.z / 4;
                }
                std::copy_n(sum, 3, photo.At(size_t(y) * cam.w + x));
            }
        });
        Write(Utf8Path(set.views[k].image), photo, true, 16);
    }
    return set;
}

inline std::vector<PhotoInput> Inputs(const PhotoViews& set) {
    std::vector<PhotoInput> photos;
    for (const auto& v : set.views) {
        PhotoInput input;
        input.view = v;
        ViewDefaults(input);
        input.pixels = Read(v.image, {});
        photos.push_back(std::move(input));
    }
    return photos;
}

// The skin the photos should give back.
inline Image Truth(const Surface& s, const Skin& skin) {
    Image out(s.w, s.h, 3);
    for (size_t i = 0; i < s.tri.size(); ++i) if (s.Has(i)) {
        const float3 c = skin.At(s.Position(i));
        out.At(i)[0] = c.x; out.At(i)[1] = c.y; out.At(i)[2] = c.z;
    }
    return out;
}
}  // namespace head

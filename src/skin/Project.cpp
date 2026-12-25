// Several aligned photos on one texture: visibility, matching colors, then a blend in two layers.
#include "skin/Skin.h"

#include <array>
#include <stdexcept>

namespace sx::skin {

namespace {
constexpr float3 kPalette[] = {{1,0,0}, {0,1,0}, {0,0,1}, {1,1,0}, {0,1,1}, {1,0,1}, {1,.5f,0}, {.5f,0,1}};

// Nearest depth around each pixel, to stay away from the parts standing in front.
std::vector<float> Nearest(const std::vector<float>& depth, int w, int h, int r) {
    std::vector<float> mid(depth.size()), out(depth.size());
    Rows(h, [&](int y) {
        for (int x = 0; x < w; ++x) {
            float d = 1e30f;
            for (int i = std::max(0, x - r); i <= std::min(w - 1, x + r); ++i) d = std::min(d, depth[size_t(y) * w + i]);
            mid[size_t(y) * w + x] = d;
        }
    });
    Rows(h, [&](int y) {
        for (int x = 0; x < w; ++x) {
            float d = 1e30f;
            for (int j = std::max(0, y - r); j <= std::min(h - 1, y + r); ++j) d = std::min(d, mid[size_t(j) * w + x]);
            out[size_t(y) * w + x] = d;
        }
    });
    return out;
}

float Weight(const PhotoInput& photo, float facing) { return facing * facing * facing * facing * photo.weight; }
}  // namespace

void ViewDefaults(PhotoInput& input) {
    const double yaw = std::abs(input.view.yaw);
    input.weight = yaw < .3 ? 1.6f : yaw < 1.05 ? 1.f : .8f;
    input.minFacing = yaw < .3 ? .42f : .3f;
}

PhotoInput OpenPhoto(const PhotoView& view) {
    PhotoInput input;
    input.view = view;
    ViewDefaults(input);
    input.pixels = Read(view.image, {});
    if (input.pixels.w != view.w || input.pixels.h != view.h)
        throw std::runtime_error("La photo " + view.name + " n’a pas la taille annoncée dans le fichier des vues");
    return input;
}

ProjectResult ProjectPhotos(const Surface& s, const PhotoViews& set, std::vector<PhotoInput>& photos, const ProjectOptions& o) {
    const size_t count = s.tri.size(), views = photos.size();
    if (!views || views > std::size(kPalette)) throw std::runtime_error("De 1 à 8 photos attendues");
    const float side = std::sqrt(float(s.w) * s.h), scale = side / 4096;
    std::vector<PhotoCamera> cameras;
    std::vector<Image> weight(views);
    ProjectResult result;
    Json rows = Json::Array();

    for (size_t k = 0; k < views; ++k) {
        auto& photo = photos[k];
        const auto camera = FaceCamera(set, photo.view);
        cameras.push_back(camera);
        const int w = camera.w, h = camera.h;
        const auto seen = Look(s, camera, w, h);
        // Outside of the silhouette, borders of the image included.
        std::vector<u8> outside(size_t(w) * h);
        size_t inside = 0;
        for (size_t i = 0; i < outside.size(); ++i) inside += !(outside[i] = seen.tri[i] == kNoTriangle);
        if (!inside) throw std::runtime_error("Le modèle sort entièrement de la photo " + photo.view.name +
                                              ". Vérifiez l’origine, l’unité et l’axe vertical du maillage.");
        const auto margin = Distance(outside, w, h);
        const auto nearest = Nearest(seen.depth, w, h, std::max(1, int(o.edge / 2)));
        auto& out = weight[k] = Image(s.w, s.h, 1);
        std::atomic<size_t> hidden{0}, taken{0};
        Parallel(count, 4096, [&](size_t a, size_t b) {
            size_t blocked = 0, kept = 0;
            for (size_t i = a; i < b; ++i) {
                if (!s.Has(i)) continue;
                const float3 p = s.Position(i), ray = p - camera.eye;
                float2 px;
                const float z = camera.Project(p, px), distance = Length(ray), border = o.edge + 2;
                if (z <= 0 || px.x < border || px.y < border || px.x > w - border || px.y > h - border) continue;
                const float facing = -Dot(ray, s.Normal(i)) / distance;
                const float keep = photo.keep ? photo.keep.Sample1(px.x, px.y) : 0;
                if (facing <= (keep > .5f ? std::min(photo.minFacing, .1f) : photo.minFacing)) continue;
                const size_t at = size_t(px.y) * w + size_t(px.x);
                if (margin[at] <= o.edge || (photo.reject && photo.reject.Sample1(px.x, px.y) > .5f)) continue;
                if (nearest[at] < z - 1 || s.rays.Ray(camera.eye, ray * (1 / distance), distance - o.depthTolerance, nullptr, nullptr)) { ++blocked; continue; }
                out.v[i] = Weight(photo, std::min(facing, 1.f));
                ++kept;
            }
            hidden += blocked;
            taken += kept;
        });
        Json row = Json::Object();
        row["name"] = photo.view.name;
        row["texels"] = u64(taken);
        row["hidden"] = u64(hidden);
        row["weight"] = photo.weight;
        row["min_facing"] = photo.minFacing;
        for (float c : {kPalette[k].x, kPalette[k].y, kPalette[k].z}) row["source_color"].Push(c);
        if (!taken) row["warning"] = "Aucune surface retenue";
        rows.Push(row);
    }

    // The first photo of reference has the highest priority. The others follow the skin they share with an adjusted one.
    auto color = [&](size_t k, size_t i, float* rgb) {
        float2 px;
        cameras[k].Project(s.Position(i), px);
        photos[k].pixels.Sample(px.x, px.y, rgb);
    };
    std::vector<std::array<float, 3>> gain(views, {1, 1, 1});
    std::vector<int> reference(views, -1);
    size_t first = 0;
    for (size_t k = 1; k < views; ++k) if (photos[k].weight > photos[first].weight) first = k;
    std::vector<size_t> done{first};
    const size_t stride = std::max<size_t>(1, s.covered / 3000000);
    while (done.size() < views) {
        // Shared skin seen well by both photos: facing above 0.5 in each one.
        size_t best = views, with = 0, most = 0;
        std::vector<size_t> bestTexels;
        for (size_t k = 0; k < views; ++k) {
            if (std::ranges::find(done, k) != done.end()) continue;
            for (size_t j : done) {
                std::vector<size_t> shared;
                for (size_t i = 0; i < count; i += stride)
                    if (weight[k].v[i] > Weight(photos[k], .47f) && weight[j].v[i] > Weight(photos[j], .5f)) shared.push_back(i);
                // The photo of reference is preferred as soon as the overlap is large enough.
                const size_t score = shared.size() * (j == first && shared.size() > 2000 ? 1000 : 1);
                if (best == views || score > most) { best = k; with = j; most = score; bestTexels = std::move(shared); }
            }
        }
        const size_t found = bestTexels.size();
        if (found >= 200) {
            for (int c = 0; c < 3; ++c) {
                std::vector<float> a(found), b(found);
                Parallel(found, 4096, [&](size_t from, size_t to) {
                    float rgb[3];
                    for (size_t n = from; n < to; ++n) {
                        color(with, bestTexels[n], rgb); a[n] = rgb[c] * gain[with][c];
                        color(best, bestTexels[n], rgb); b[n] = rgb[c];
                    }
                });
                gain[best][c] = float(Median(a) / std::max(Median(b), 1e-5));
            }
            reference[best] = int(with);
        }
        done.push_back(best);
    }
    Json report = Json::Object(), views_ = Json::Array();
    for (size_t k = 0; k < views; ++k) {
        Json row = rows.At(k);
        bool normal = true;
        for (float g : gain[k]) { row["gain"].Push(g); normal &= g >= .85f && g <= 1.16f; }
        if (reference[k] >= 0) row["matched_to"] = photos[reference[k]].view.name;
        else if (k != first) row["warning"] = "Pas assez de peau commune avec une autre photo pour accorder les couleurs";
        if (!normal) row["warning"] = "Gain hors de 0,85 à 1,16 : un masque ou un calage est probablement faux";
        views_.Push(row);
    }
    report["views"] = views_;

    // Broad tone: soft mix of every photo. Detail: one photo at a time, the best placed.
    std::vector<Image> soft(views);
    Image total(s.w, s.h, 1);
    for (size_t k = 0; k < views; ++k) {
        soft[k] = Blur(weight[k], side / 170);
        Parallel(count, 1 << 14, [&](size_t a, size_t b) {
            for (size_t i = a; i < b; ++i) total.v[i] += soft[k].v[i] = weight[k].v[i] > 0 ? soft[k].v[i] : 0;
        });
    }
    std::vector<u8> best(count, 255);
    auto choose = [&](const std::vector<Image>& score) {
        Parallel(count, 1 << 14, [&](size_t a, size_t b) {
            for (size_t i = a; i < b; ++i) {
                float top = 0;
                best[i] = 255;
                for (size_t k = 0; k < views; ++k) if (weight[k].v[i] > 0 && score[k].v[i] > top) { top = score[k].v[i]; best[i] = u8(k); }
            }
        });
    };
    auto chosen = [&](size_t k) {
        Image m(s.w, s.h, 1);
        Parallel(count, 1 << 14, [&](size_t a, size_t b) { for (size_t i = a; i < b; ++i) m.v[i] = best[i] == k; });
        return m;
    };
    choose(soft);
    {   // A majority vote removes the isolated texels of the choice.
        std::vector<Image> votes(views);
        for (size_t k = 0; k < views; ++k) votes[k] = Blur(chosen(k), side / 400);
        choose(votes);
    }
    result.color = Image(s.w, s.h, 3);
    result.source = Image(s.w, s.h, 3);
    Image detail(s.w, s.h, 3), share(s.w, s.h, 1);
    for (size_t k = 0; k < views; ++k) {
        Image pixels(s.w, s.h, 3), have(s.w, s.h, 1);
        Parallel(count, 4096, [&](size_t a, size_t b) {
            for (size_t i = a; i < b; ++i) {
                if (!(weight[k].v[i] > 0)) continue;
                color(k, i, pixels.At(i));
                for (int c = 0; c < 3; ++c) pixels.At(i)[c] *= gain[k][c];
                have.v[i] = 1;
            }
        });
        const Image tone = WeightedBlur(pixels, have, side / 200);
        const Image mix = Blur(chosen(k), side / 800);
        Parallel(count, 4096, [&](size_t a, size_t b) {
            for (size_t i = a; i < b; ++i) {
                if (have.v[i] == 0) continue;
                const float m = mix.v[i] + 1e-6f, t = soft[k].v[i] / std::max(total.v[i], 1e-9f);
                for (int c = 0; c < 3; ++c) {
                    result.color.At(i)[c] += tone.At(i)[c] * t;
                    detail.At(i)[c] += pixels.At(i)[c] / std::max(tone.At(i)[c], 1e-4f) * m;
                }
                share.v[i] += m;
                const float3 paint = kPalette[k];
                result.source.At(i)[0] += paint.x * m; result.source.At(i)[1] += paint.y * m; result.source.At(i)[2] += paint.z * m;
            }
        });
        soft[k] = {};
        weight[k].v.shrink_to_fit();
    }
    std::vector<u8> missing(count);
    Image cover(s.w, s.h, 1);
    double seenArea = 0, area = 0;
    for (size_t i = 0; i < count; ++i) {
        if (!s.Has(i)) continue;
        cover.v[i] = 1;
        missing[i] = share.v[i] <= 0;
        const float cm2 = s.TexelArea(s.tri[i]);
        area += cm2;
        if (!missing[i]) seenArea += cm2;
    }
    // Trust fades before the end of a photo. The border of an island is not the end of one.
    const auto gap = Distance(missing, s.w, s.h);
    result.confidence = Image(s.w, s.h, 1);
    Parallel(count, 1 << 14, [&](size_t a, size_t b) {
        for (size_t i = a; i < b; ++i) {
            if (cover.v[i] > 0) result.confidence.v[i] = gap[i] > 12 * scale;
            if (share.v[i] <= 0) continue;
            for (int c = 0; c < 3; ++c) {
                result.color.At(i)[c] *= detail.At(i)[c] / share.v[i];
                result.source.At(i)[c] /= share.v[i];
            }
        }
    });
    result.confidence = WeightedBlur(result.confidence, cover, std::max(.5f, 14 * scale));
    std::vector<u8> filled(count);
    for (size_t i = 0; i < count; ++i) {
        filled[i] = cover.v[i] > 0 && !missing[i];
        if (!filled[i]) result.confidence.v[i] = 0;
    }
    // Padding around the islands only: skin seen by no photo stays black and measurable.
    std::vector<u8> closed = filled;
    for (size_t i = 0; i < count; ++i) closed[i] = filled[i] ? 1 : 0;
    Image padded = result.color;
    Pad(padded, closed, 8);
    for (size_t i = 0; i < count; ++i) if (cover.v[i] == 0) std::copy_n(padded.At(i), 3, result.color.At(i));
    report["seen_cm2"] = seenArea;
    report["surface_cm2"] = area;
    report["seen_share"] = area > 0 ? seenArea / area : 0;
    report["seen_texel_share"] = double(std::ranges::count(filled, u8(1))) / double(s.covered);
    result.report = report;
    return result;
}

}  // namespace sx::skin

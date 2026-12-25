// The light of a photo follows the shape of the face, a spot of the skin does not: the model tells them apart.
#include "skin/Skin.h"

#include <array>
#include <stdexcept>

namespace sx::skin {

namespace {
using Basis = std::array<double, 9>;
Basis Harmonics(float3 n) {
    return {1, n.x, n.y, n.z, double(n.x) * n.y, double(n.y) * n.z, double(n.x) * n.z, double(n.x) * n.x - double(n.y) * n.y, 3. * n.z * n.z - 1};
}

// Weighted least squares with a slight damping: directions the photo never shows stay out of it.
template <size_t N, class Row>
std::array<double, N> Fit(size_t count, Row&& row) {
    constexpr size_t block = 8192;
    using Sums = std::array<double, N * (N + 1)>;
    std::vector<Sums> parts((count + block - 1) / block);
    Parallel(count, block, [&](size_t a, size_t b) {
        auto& s = parts[a / block];
        for (size_t i = a; i < b; ++i) {
            std::array<double, N> x;
            double y, w;
            row(i, x, y, w);
            for (size_t j = 0; j < N; ++j) {
                for (size_t k = 0; k < N; ++k) s[j * (N + 1) + k] += w * x[j] * x[k];
                s[j * (N + 1) + N] += w * x[j] * y;
            }
        }
    });
    Sums m{};
    for (const auto& p : parts) for (size_t i = 0; i < m.size(); ++i) m[i] += p[i];
    const double damping = 1e-4 * m[0];
    for (size_t j = 1; j < N; ++j) m[j * (N + 1) + j] += damping;
    for (size_t j = 0; j < N; ++j) {
        size_t top = j;
        for (size_t k = j + 1; k < N; ++k) if (std::abs(m[k * (N + 1) + j]) > std::abs(m[top * (N + 1) + j])) top = k;
        for (size_t c = 0; c <= N; ++c) std::swap(m[j * (N + 1) + c], m[top * (N + 1) + c]);
        const double pivot = m[j * (N + 1) + j];
        if (std::abs(pivot) < 1e-12) continue;
        for (size_t k = 0; k < N; ++k) if (k != j) {
            const double f = m[k * (N + 1) + j] / pivot;
            for (size_t c = j; c <= N; ++c) m[k * (N + 1) + c] -= f * m[j * (N + 1) + c];
        }
    }
    std::array<double, N> out{};
    for (size_t j = 0; j < N; ++j) if (std::abs(m[j * (N + 1) + j]) >= 1e-12) out[j] = m[j * (N + 1) + N] / m[j * (N + 1) + j];
    return out;
}

float Log(float x) { return std::log(std::max(x, 1e-4f)); }
}  // namespace

SkinSample MeasureSkin(const Surface& s, const Image& luma, const Image& confidence, const Image& features, const Image& reference) {
    SkinSample out;
    const size_t count = luma.v.size();
    auto collect = [&](float level) {
        std::vector<float> v;
        for (size_t i = 0; i < count; ++i)
            if (s.Has(i) && confidence.v[i] > .9f && reference && reference.v[i] > level && s.Normal(i).y > .1f) v.push_back(Log(luma.v[i]));
        return v;
    };
    auto tone = collect(.5f);
    size_t seen = 0;
    if (tone.size() < std::max<size_t>(64, s.covered / 4000)) {  // no cheek in the photos: the usual tone of the visible skin
        tone.clear();
        for (size_t i = 0; i < count; ++i) if (s.Has(i) && confidence.v[i] > .9f && features.v[i] < .3f) tone.push_back(Log(luma.v[i]));
    }
    if (tone.size() < 64) throw std::runtime_error("Pas assez de peau bien vue pour mesurer son ton");
    out.tone = float(Median(tone));
    const size_t step = std::max<size_t>(1, s.covered / 400000);
    size_t kept = 0, n = 0;
    for (size_t i = 0; i < count; ++i) {
        if (!s.Has(i) || confidence.v[i] < .95f || features.v[i] >= .3f) continue;
        ++seen;
        const float d = Log(luma.v[i]) - out.tone;
        if (d < -1.3f || d > .9f) continue;  // hair, a jewel, a burnt reflection
        ++kept;
        if (n++ % step == 0) out.texels.push_back(u32(i));
    }
    out.used = seen ? float(double(kept) / double(seen)) : 0;
    if (out.texels.size() < 64) throw std::runtime_error("Pas assez de peau bien vue pour mesurer la lumière");
    return out;
}

double LightCorrelation(const Surface& s, const Image& luma, const std::vector<u32>& all, double* range) {
    // Without the few texels far from the rest: a loose hair or a burnt spot is no light.
    std::vector<float> level, off;
    for (u32 i : all) level.push_back(Log(luma.v[i]));
    const float middle = float(Median(level));
    for (float v : level) off.push_back(std::abs(v - middle));
    const float limit = std::max(.05f, 5 * float(Median(off)));
    std::vector<u32> texels;
    for (u32 i : all) if (std::abs(Log(luma.v[i]) - middle) <= limit) texels.push_back(i);
    const auto fit = Fit<4>(texels.size(), [&](size_t k, std::array<double, 4>& x, double& y, double& w) {
        const float3 n = s.Normal(texels[k]);
        x = {1, n.x, n.y, n.z};
        y = Log(luma.v[texels[k]]);
        w = 1;
    });
    double my = 0, mp = 0, yy = 0, pp = 0, yp = 0;
    const double n = double(texels.size());
    for (int pass = 0; pass < 2; ++pass) for (u32 i : texels) {
        const float3 d = s.Normal(i);
        const double y = Log(luma.v[i]), p = fit[0] + fit[1] * d.x + fit[2] * d.y + fit[3] * d.z;
        if (!pass) { my += y / n; mp += p / n; continue; }
        yy += (y - my) * (y - my); pp += (p - mp) * (p - mp); yp += (y - my) * (p - mp);
    }
    if (range) *range = 3.3 * std::sqrt(pp / n);  // about 5 % to 95 %
    return yy > 0 && pp > 0 ? std::clamp(yp / std::sqrt(yy * pp), 0., 1.) : 0;
}

LightResult FlattenShape(const Surface& s, const Image& color, const Image& confidence, const LightOptions& o) {
    const size_t count = s.tri.size();
    const float px = s.pxPerCm;  // widths follow the skin, not the size of the texture
    Image luma(s.w, s.h, 1), inside(s.w, s.h, 1);
    Parallel(count, 1 << 14, [&](size_t a, size_t b) {
        for (size_t i = a; i < b; ++i) { luma.v[i] = Luma(color.At(i)); inside.v[i] = s.Has(i) && confidence.v[i] > .02f; }
    });
    const Image features = ZoneMask(s, o.features), cheek = ZoneMask(s, o.reference);
    const Image smooth = WeightedBlur(luma, inside, .09f * px);
    const Image normal = o.reference.empty() ? Image() : cheek;
    const auto lit = MeasureSkin(s, smooth, confidence, features, normal);
    auto skin = lit;

    // Nine numbers of light, found again eight times with less trust in the texels that do not follow: spots and moles.
    std::array<double, 9> light{};
    float tone = 0;
    auto follow = [&](const Image& from, float low, float high, double doubt) {
        std::vector<double> trust(skin.texels.size(), 1);
        std::array<double, 9> found{};
        auto at = [&](size_t i) {
            const auto x = Harmonics(s.Normal(i));
            double v = 0;
            for (int j = 0; j < 9; ++j) v += x[j] * found[j];
            return v;
        };
        for (int turn = 0; turn < 8; ++turn) {
            found = Fit<9>(skin.texels.size(), [&](size_t k, std::array<double, 9>& x, double& y, double& w) {
                x = Harmonics(s.Normal(skin.texels[k]));
                y = Log(from.v[skin.texels[k]]);
                w = trust[k];
            });
            Parallel(trust.size(), 8192, [&](size_t p, size_t q) {
                for (size_t k = p; k < q; ++k) {
                    const double e = (Log(from.v[skin.texels[k]]) - at(skin.texels[k])) / doubt;
                    trust[k] = 1 / (1 + e * e);
                }
            });
        }
        std::vector<float> level;
        for (u32 i : skin.texels) level.push_back(float(at(i)));
        tone = float(Median(level));
        Image out(s.w, s.h, 1);
        Parallel(count, 4096, [&](size_t p, size_t q) {
            for (size_t i = p; i < q; ++i) if (s.Has(i)) out.v[i] = std::clamp(float(at(i)) - tone, low, high);
        });
        light = found;
        return out;
    };
    Image shade = follow(smooth, -.42f, .22f, .12);
    const auto numbers = light;
    const float level = tone;
    Image have(s.w, s.h, 1);
    for (size_t i = 0; i < count; ++i) have.v[i] = s.Has(i);
    shade = WeightedBlur(shade, have, .075f * px);

    // What the nine numbers cannot tell, such as the shadow under the jaw: a very broad mean of the rest.
    Image rest(s.w, s.h, 1), weight(s.w, s.h, 1);
    Parallel(count, 1 << 14, [&](size_t a, size_t b) {
        for (size_t i = a; i < b; ++i) {
            rest.v[i] = Log(luma.v[i]) - shade.v[i] - level;
            weight.v[i] = s.Has(i) && rest.v[i] > -1.6f && rest.v[i] < 1.2f ? confidence.v[i] * (1 - features.v[i]) : 0;
        }
    });
    Image total, broad = WeightedBlur(rest, weight, .56f * px);
    // Second pass without the moles, which would lose some of their contrast.
    Parallel(count, 1 << 14, [&](size_t a, size_t b) {
        for (size_t i = a; i < b; ++i) { const float e = (rest.v[i] - broad.v[i]) / .2f; weight.v[i] /= 1 + e * e; }
    });
    broad = WeightedBlur(rest, weight, .56f * px, &total);
    Parallel(count, 1 << 14, [&](size_t a, size_t b) {
        for (size_t i = a; i < b; ++i) {
            // A slight difference may be the skin itself. A strong one, that broad, is a shadow.
            const float left = std::clamp(broad.v[i], -1.3f, .3f) * std::min(1.f, total.v[i] / .02f);
            shade.v[i] += (.7f + .27f * Smooth(std::abs(left), .08f, .3f)) * left * (1 - .75f * features.v[i]);
        }
    });
    // Whatever still follows the shape goes too, shiny areas included: the limits above may have cut a strong light.
    auto divided = [&](const Image& dark) {
        Image v(s.w, s.h, 1);
        Parallel(count, 1 << 14, [&](size_t a, size_t b) { for (size_t i = a; i < b; ++i) v.v[i] = luma.v[i] * std::exp(-dark.v[i]); });
        return WeightedBlur(v, inside, .09f * px);
    };
    // Measured again: the skin the shadows hid now counts too.
    const Image flat = divided(shade);
    skin = MeasureSkin(s, flat, confidence, features, normal);
    const Image again = follow(flat, -.2f, .2f, .5);
    Parallel(count, 1 << 14, [&](size_t a, size_t b) { for (size_t i = a; i < b; ++i) shade.v[i] += again.v[i]; });
    // Shadows are warmer than lit skin and reflections paler. How much, per unit of light, is the same all over a photo.
    const Image tint = WeightedBlur(color, inside, .09f * px);
    std::array<float, 3> hue{};
    for (int c = 0; c < 3; ++c) {
        std::vector<double> trust(skin.texels.size(), 1);
        std::array<double, 2> line{};
        for (int turn = 0; turn < 8; ++turn) {
            auto value = [&](u32 i) { return double(Log(tint.At(i)[c]) - Log(Luma(tint.At(i)))); };
            line = Fit<2>(skin.texels.size(), [&](size_t k, std::array<double, 2>& x, double& y, double& w) {
                x = {1, shade.v[skin.texels[k]]};
                y = value(skin.texels[k]);
                w = trust[k];
            });
            for (size_t k = 0; k < trust.size(); ++k) {
                const double e = (value(skin.texels[k]) - line[0] - line[1] * shade.v[skin.texels[k]]) / .08;
                trust[k] = 1 / (1 + e * e);
            }
        }
        hue[c] = std::clamp(float(line[1]), -.6f, .6f);
    }
    LightResult out;
    out.color = color;
    out.light = Image(s.w, s.h, 3, 1);
    Parallel(count, 1 << 14, [&](size_t a, size_t b) {
        for (size_t i = a; i < b; ++i) {
            shade.v[i] *= o.strength;
            if (!s.Has(i)) continue;
            const float light = std::exp(shade.v[i]);
            float* rgb = out.color.At(i);
            const float before = Luma(rgb);
            for (int c = 0; c < 3; ++c) rgb[c] *= std::exp(-hue[c] * std::clamp(shade.v[i], -.45f, .35f));
            const float level = before / std::max(Luma(rgb), 1e-6f) / light;
            for (int c = 0; c < 3; ++c) {
                rgb[c] *= level;
                out.light.At(i)[c] = std::exp(hue[c] * std::clamp(shade.v[i], -.45f, .35f)) / level;
            }
        }
    });
    const Image after = divided(shade);
    out.report["correlation_before"] = LightCorrelation(s, smooth, lit.texels);
    out.report["correlation_after"] = LightCorrelation(s, after, skin.texels);
    out.report["skin_used_share"] = lit.used;
    out.report["reference_luminance"] = std::exp(skin.tone);
    for (double v : numbers) out.report["light"].Push(v);
    for (float v : hue) out.report["light_tint"].Push(v);
    std::vector<float> range;
    for (u32 i : skin.texels) range.push_back(shade.v[i]);
    out.report["correction_log"]["p5"] = Quantile(range, .05);
    out.report["correction_log"]["p50"] = Quantile(range, .5);
    out.report["correction_log"]["p95"] = Quantile(range, .95);
    return out;
}

}  // namespace sx::skin

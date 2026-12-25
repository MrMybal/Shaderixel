#include "skin/Skin.h"

#include <stdexcept>

namespace sx::skin {

Zone FaceZone(const Surface& s, const std::string& name) {
    if (!s.face) throw std::runtime_error("La zone " + name + " demande origin, le point entre les deux yeux");
    struct Part { const char* name; float x, z, rx, rz; bool both; };
    static constexpr Part parts[] = {
        {"eyes", 3.2f, .4f, 2.6f, 2.6f, true},   {"brows", 3.4f, 2.1f, 3.f, 1.1f, true}, {"nose", 0, -3.4f, 2.1f, 2.f, false},
        {"mouth", 0, -6.9f, 3.6f, 1.9f, false},  {"cheeks", 5.1f, -3.6f, 1.5f, 1.7f, true}, {"forehead", 0, 4.6f, 3.4f, 1.6f, false},
        {"ears", 0, 0, 0, 0, true}};
    for (const auto& p : parts) if (name == p.name) {
        Zone z{name, {}, {p.x, 0, p.z}, {p.rx, 0, p.rz}, p.both};
        // Only the front of the head: these areas are known from its outline, not from its depth.
        float front = -1e9f, side = 0;
        for (const auto& v : s.mesh.vertices) {
            if (std::abs(v.pos.x) < 3 && std::abs(v.pos.z) < 3) front = std::max(front, v.pos.y);
            if (v.pos.z > -8 && v.pos.z < 3) side = std::max(side, std::abs(v.pos.x));
        }
        z.center.y = front;
        z.radius.y = -7;  // negative: a plain limit behind the center
        if (name == "ears") { z.center = {side - .4f, front - 10.5f, -1.7f}; z.radius = {1.9f, 3.6f, 4.2f}; }
        return z;
    }
    throw std::runtime_error("Zone inconnue : " + name + " (eyes, brows, nose, mouth, cheeks, forehead, ears)");
}

Image ZoneMask(const Surface& s, const std::vector<Zone>& zones) {
    Image out(s.w, s.h, 1);
    Rows(s.h, [&](int y) {
        for (int x = 0; x < s.w; ++x) {
            const size_t i = size_t(y) * s.w + x;
            if (!s.Has(i)) continue;
            float open = 1;
            for (const auto& z : zones) {
                if (z.mask) { open *= 1 - std::clamp(z.mask.Sample1((x + .5f) * z.mask.w / s.w, (y + .5f) * z.mask.h / s.h), 0.f, 1.f); continue; }
                float3 p = s.Position(i);
                if (z.mirrored) p.x = std::abs(p.x);
                const float3 d = p - z.center;
                float r = 0, limit = 1;
                if (z.radius.x > 0) r += d.x * d.x / (z.radius.x * z.radius.x);
                if (z.radius.y > 0) r += d.y * d.y / (z.radius.y * z.radius.y);
                if (z.radius.z > 0) r += d.z * d.z / (z.radius.z * z.radius.z);
                if (z.radius.y < 0) limit = Smooth(d.y, z.radius.y - 1, z.radius.y + 1);
                open *= 1 - limit * std::exp(-r * r);
            }
            out.v[i] = 1 - open;
        }
    });
    return out;
}

}  // namespace sx::skin

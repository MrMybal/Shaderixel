#include "mesh/Decal.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace sx {

MaterialUVs::MaterialUVs(const MeshData& mesh) {
    if (mesh.vertices.empty()) return;
    low = high = mesh.vertices.front().uv;
    for (const auto& v : mesh.vertices) {
        low.x = std::min(low.x, v.uv.x);
        low.y = std::min(low.y, v.uv.y);
        high.x = std::max(high.x, v.uv.x);
        high.y = std::max(high.y, v.uv.y);
    }
    constexpr float epsilon = 1e-6f;
    outside = low.x < -epsilon || low.y < -epsilon || high.x > 1+epsilon || high.y > 1+epsilon;
}

Json MaterialUVs::Describe() const {
    Json j = Json::Object();
    j["min"].Push(low.x); j["min"].Push(low.y);
    j["max"].Push(high.x); j["max"].Push(high.y);
    j["outside01"] = outside;
    j["addressing"] = outside ? "repeat" : "bounded";
    return j;
}

Json PomProperties(const PomSettings& p) {
    Json j = Json::Object();
    j["enabled"] = p.enabled;
    j["scale"] = p.scale;
    j["minSteps"] = p.minSteps;
    j["maxSteps"] = p.maxSteps;
    return j;
}

bool ReadPom(PomSettings& p, const Json& j) {
    if (!j.IsObject()) return false;
    if (j.Has("enabled") && j["enabled"].GetType() != Json::Type::Bool) return false;
    if (j.Has("scale") && j["scale"].GetType() != Json::Type::Number) return false;
    p.enabled = j["enabled"].B(p.enabled);
    p.scale = j["scale"].F(p.scale);
    auto steps = [&](const char* key, int& count) {
        if (!j.Has(key)) return true;
        const double n = j[key].Num();
        if (!(n >= 2 && n <= 64 && n == int(n))) return false;
        count = int(n);
        return true;
    };
    return p.scale >= 0 && p.scale <= .25f && steps("minSteps", p.minSteps) &&
        steps("maxSteps", p.maxSteps) && p.minSteps <= p.maxSteps;
}

DecalFrame DecalAxes(const SurfaceDecal& d) {
    auto n = Normalize(d.normal);
    auto r = Normalize(Cross(n, d.up));
    auto u = Cross(r, n);
    const float a = d.rotation * 0.01745329252f, c = std::cos(a), s = std::sin(a);
    return {r * c - u * s, u * c + r * s, n};
}

Json DecalProperties(const SurfaceDecal& d) {
    Json j = Json::Object();
    auto vec = [](float3 v) {
        Json a = Json::Array();
        a.Push(v.x); a.Push(v.y); a.Push(v.z);
        return a;
    };
    j["id"] = d.id;
    j["name"] = d.name;
    j["mode"] = d.mesh ? "mesh" : "projected";
    j["enabled"] = d.enabled;
    j["center"] = vec(d.center);
    j["normal"] = vec(d.normal);
    j["up"] = vec(d.up);
    j["width"] = d.width; j["height"] = d.height; j["depth"] = d.depth;
    j["rotation"] = d.rotation; j["opacity"] = d.opacity;
    j["roughness"] = d.roughness; j["metallic"] = d.metallic; j["offset"] = d.offset;
    j["pom"] = PomProperties(d.pom);
    return j;
}

bool ReadDecal(SurfaceDecal& d, const Json& j) {
    if (j.Has("pom") && !ReadPom(d.pom, j["pom"])) return false;
    auto vec = [&](const char* key, float3& v) {
        if (!j.Has(key)) return true;
        const auto& a = j[key];
        if (!a.IsArray() || a.Size() != 3) return false;
        for (const auto& x : a.Elements())
            if (x.GetType() != Json::Type::Number || !std::isfinite(x.F()) || std::abs(x.F()) > 1e5f) return false;
        v = {a.At(0).F(), a.At(1).F(), a.At(2).F()};
        return true;
    };
    if (!vec("center", d.center) || !vec("normal", d.normal) || !vec("up", d.up) || Length(d.normal) < 1e-5f) return false;
    d.normal = Normalize(d.normal);
    if (!j.Has("up") && Length(Cross(d.up, d.normal)) < 1e-4f) d.up = {0, 0, 1};
    if (Length(Cross(d.up, d.normal)) < 1e-4f) return false;
    d.up = Normalize(Cross(d.normal, Cross(d.up, d.normal)));
    const std::string mode = j["mode"].S(d.mesh ? "mesh" : "projected");
    if (mode != "mesh" && mode != "projected") return false;
    d.mesh = mode == "mesh";
    d.name = j["name"].S(d.name);
    d.enabled = j["enabled"].B(d.enabled);
    auto scalar = [&](const char* key, float& value, float lo, float hi) {
        if (!j.Has(key)) return true;
        value = j[key].F();
        return j[key].GetType() == Json::Type::Number && value >= lo && value <= hi;
    };
    return scalar("width", d.width, .0001f, 100.f) && scalar("height", d.height, .0001f, 100.f)
        && scalar("depth", d.depth, .0001f, 100.f) && scalar("rotation", d.rotation, -36000.f, 36000.f)
        && scalar("opacity", d.opacity, 0, 1) && scalar("roughness", d.roughness, 0, 1)
        && scalar("metallic", d.metallic, 0, 1) && scalar("offset", d.offset, 0, .1f);
}

// Clip each receiver triangle against six box planes and the facing threshold.
// Interpolate positions and normals at crossings before generating unique UVs.
MeshData ClipDecal(const MeshData& source, const SurfaceDecal& d) {
    MeshData out;
    out.name = "SX_Decal_" + std::to_string(d.id);
    out.srcScale = source.srcScale;
    out.srcCenter = source.srcCenter;
    auto frame = DecalAxes(d);
    const float3 axes[] = {frame.right, frame.up, frame.normal};
    const float half[] = {d.width * .5f, d.height * .5f, d.depth * .5f};
    std::array<MeshVertex, 12> a, b;
    for (size_t tri = 0; tri + 2 < source.indices.size(); tri += 3) {
        const auto* idx = source.indices.data() + tri;
        if (std::max({idx[0], idx[1], idx[2]}) >= source.vertices.size()) continue;
        for (int i = 0; i < 3; ++i) a[i] = source.vertices[idx[i]];
        int count = 3;
        for (int plane = 0; plane < 7 && count >= 3; ++plane) {
            auto dist = [&](const MeshVertex& p) {
                if (plane == 6) return Dot(p.normal, frame.normal) - .001f;
                return half[plane / 2] + (plane % 2 ? 1.f : -1.f) * Dot(p.pos - d.center, axes[plane / 2]);
            };
            int n = 0;
            auto prev = a[count - 1];
            float dp = dist(prev);
            for (int i = 0; i < count; ++i) {
                auto p = a[i];
                float dc = dist(p);
                if ((dp < 0 && dc > 0) || (dp > 0 && dc < 0)) {
                    const float t = dp / (dp - dc);
                    b[n++] = {prev.pos + (p.pos - prev.pos) * t, prev.normal + (p.normal - prev.normal) * t, {}};
                }
                if (dc >= 0) b[n++] = p;
                prev = p; dp = dc;
            }
            count = n;
            std::copy_n(b.begin(), count, a.begin());
        }
        if (count < 3) continue;
        const u32 first = u32(out.vertices.size());
        for (int i = 0; i < count; ++i) {
            auto& p = a[i];
            auto delta = p.pos - d.center;
            p.uv = {std::clamp(.5f + Dot(delta, frame.right) / d.width, 0.f, 1.f),
                    std::clamp(.5f - Dot(delta, frame.up) / d.height, 0.f, 1.f)};
            p.normal = Normalize(p.normal);
            p.pos = p.pos + p.normal * d.offset;
            out.vertices.push_back(p);
        }
        for (int i = 2; i < count; ++i) {
            if (Length(Cross(a[i-1].pos - a[0].pos, a[i].pos - a[0].pos)) < 1e-12f) continue;
            out.indices.insert(out.indices.end(), {first, first + i - 1, first + i});
        }
        if (out.indices.empty() || out.indices.back() < first) out.vertices.resize(first);
    }
    return out;
}

}  // namespace sx

#pragma once
#include "mesh/Mesh.h"
#include "core/Json.h"

namespace sx {

// Placements live in the same normalized object space as MeshData. Source
// lengths/positions are restored at export. Images are immutable across undo.
constexpr unsigned kMaxDecals = 32;
using PngMap = std::shared_ptr<const std::vector<u8>>;
struct PomSettings {
    bool enabled = false;
    float scale = .025f;  // full relief depth as a fraction of UV space
    int minSteps = 8, maxSteps = 48;
    PngMap heightMap;  // linear red, white on top. Material fallback is the live Height channel.
    float4 Params(float tile = -1) const {
        return {enabled ? scale : 0.f, float(minSteps), float(maxSteps), tile};
    }
};
Json PomProperties(const PomSettings& pom);
// Coverage of the actual, possibly packed, UVs sent to the rasterizer and OBJ.
struct MaterialUVs {
    float2 low{}, high{};
    bool outside = false;
    explicit MaterialUVs(const MeshData& mesh);
    Json Describe() const;
};
bool ReadPom(PomSettings& pom, const Json& json);
struct SurfaceDecal {
    u32 id = 0;
    std::string name;
    bool mesh = false, enabled = true;
    float3 center, normal{0, 0, 1}, up{0, 1, 0};
    float width = .5f, height = .5f, depth = .2f, rotation = 0;
    float opacity = 1, roughness = .5f, metallic = 0, offset = .001f;
    // PNGs, straight alpha. Tangent normals are canonical +Y, ORM is linear.
    using Map = PngMap;
    Map image, normalMap, orm, emissive;
    PomSettings pom;
};
struct DecalFrame { float3 right, up, normal; };
DecalFrame DecalAxes(const SurfaceDecal& decal);
Json DecalProperties(const SurfaceDecal& decal);
bool ReadDecal(SurfaceDecal& decal, const Json& args);
MeshData ClipDecal(const MeshData& source, const SurfaceDecal& decal);
}  // namespace sx

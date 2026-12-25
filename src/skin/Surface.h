#pragma once
// The model under a skin texture, in the face frame: centimetres, X to the left of the subject, Y in front, Z up.

#include "mesh/MeshBake.h"
#include "mesh/PhotoView.h"
#include "skin/Image.h"

#include <string>

namespace sx::skin {

struct SurfaceOptions {
    double unitToCm = 0;     // 0: 100 for glTF and FBX, 1 for OBJ
    bool zUp = false;
    double origin[3] = {};
    bool face = false;       // the origin stands between the eyes: zones of the face are known
    std::string material;    // name or index of the slot painted by the texture (empty: every one)
    int tile = 1001;         // UDIM of the texture
    int w = 0, h = 0;
};

constexpr u32 kNoTriangle = ~0u;

class Surface {
public:
    // Throws. Without a size only the geometry is loaded.
    Surface(const std::string& path, const SurfaceOptions& options);
    // A model already open. unitToCm is required.
    Surface(MeshData model, const SurfaceOptions& options);

    void Resize(int w, int h);
    int w = 0, h = 0;
    bool face = false;
    MeshData mesh;                 // vertices in the face frame
    std::vector<u32> tri;          // per texel, kNoTriangle outside the islands
    std::vector<float2> bary;      // weights of the second and third corners
    std::vector<u8> painted;       // per triangle: belongs to the texture
    std::vector<u32> weld;         // per vertex: first vertex at the same position
    MeshRaycaster rays;
    size_t covered = 0;            // texels
    int overlaps = 0;              // texels claimed by more than one triangle
    float pxPerCm = 0;             // median density

    bool Has(size_t i) const { return tri[i] != kNoTriangle; }
    float3 Position(size_t i) const { return Mix(tri[i], bary[i], &MeshVertex::pos); }
    float3 Normal(size_t i) const { return Normalize(Mix(tri[i], bary[i], &MeshVertex::normal)); }
    float3 Mix(u32 t, float2 b, float3 MeshVertex::* field) const {
        const u32* c = &mesh.indices[size_t(t) * 3];
        return mesh.vertices[c[0]].*field * (1 - b.x - b.y) + mesh.vertices[c[1]].*field * b.x + mesh.vertices[c[2]].*field * b.y;
    }
    float2 Uv(u32 vertex) const { return mesh.vertices[vertex].uv; }
    // Surface covered by one texel of a triangle, cm2.
    float TexelArea(u32 t) const { return area[t]; }
    // Texture coordinates (continuous texels) of a point of a triangle.
    float2 Texel(u32 t, float2 b) const {
        const u32* c = &mesh.indices[size_t(t) * 3];
        const float2 p = Uv(c[0]), q = Uv(c[1]), r = Uv(c[2]);
        return {(p.x * (1 - b.x - b.y) + q.x * b.x + r.x * b.y) * w, (p.y * (1 - b.x - b.y) + q.y * b.x + r.y * b.y) * h};
    }
    std::vector<u8> Mask() const;  // 1 inside the islands

private:
    void Prepare(const SurfaceOptions& options, double unitToCm);
    std::vector<float> area;
};

// One image per aligned photo: what the model shows through its camera.
struct ViewMap {
    int w = 0, h = 0;
    std::vector<u32> tri;
    std::vector<float2> bary;
    std::vector<float> depth;  // along the axis, 1e30 where nothing stands
};
ViewMap Look(const Surface& surface, const PhotoCamera& camera, int w, int h);

}  // namespace sx::skin

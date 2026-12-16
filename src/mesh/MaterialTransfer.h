#pragma once
#include "mesh/Mesh.h"
#include <atomic>
#include <map>

namespace sx {
// UV coverage of a source channel, part, material slot, unobstructed rain or a convex edge.
// edgeRadius is a distance in the normalized mesh coordinate system.
std::vector<u8> BakeSelection(const MeshData& mesh, int size, int type, int index, float3 direction, float edgeRadius = 0);

struct TransferMap {
    std::string role;
    int w = 0, h = 0;
    std::vector<u8> rgba;
    // Raw source materials/UDIMs use slot*1000 + zero-based UDIM cell.
    std::map<int,std::shared_ptr<TransferMap>> tiles;
};

// Resolves the triangle, not the sample, so texels on a tile edge never bleed.
int MaterialTile(const MeshData& source,u32 triangle);
struct TransferSettings {
    int size = 1024, padding = 8;
    float front = .05f, back = .05f, minDot = 0;
    bool matchByName = false;
    bool reference = false;
    const MeshData* previous = nullptr; // Same UV corners, before a geometry edit.
    float3 eye{}, target{};
    float fov = .7f;
};
struct TransferResult {
    std::string error;
    int covered = 0, missed = 0, overlaps = 0, outside = 0, degenerate = 0;
    std::vector<u8> diagnostic, density;
    std::vector<float> densityRatio, stretchRatio;
    std::vector<TransferMap> maps;
};
// All three meshes in target space. With no source only inspect UV coverage.
// Source normals and output normals are both DirectX tangent-space.
TransferResult TransferMaterial(const MeshData& target, const MeshData* source, const MeshData* cage,
                                const std::vector<TransferMap>& maps, const TransferSettings& settings,
                                std::atomic<bool>* cancel = nullptr);
}  // namespace sx

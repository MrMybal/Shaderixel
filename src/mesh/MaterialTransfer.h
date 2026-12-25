#pragma once
#include "mesh/Mesh.h"
#include "mesh/PhotoView.h"
#include "core/Json.h"
#include <array>
#include <atomic>
#include <map>
#include <optional>

namespace sx {
// UV coverage of a source channel, part, material slot, unobstructed rain or a convex edge.
// edgeRadius is a distance in the normalized mesh coordinate system.
std::vector<u8> BakeSelection(const MeshData& mesh, int size, int type, int index, float3 direction, float edgeRadius = 0,
                              int height = 0);  // 0: a square of size texels

// How a source set reads its map: glTF factors, then the UV scale and offset of its texture.
struct TransferUse {
    std::array<float,4> gain{1,1,1,1};  // color: linear RGB, ORM: channels, normal: XY strength
    float2 scale{1,1}, offset{0,0};
};

struct TransferMap {
    std::string role;
    int w = 0, h = 0;
    std::vector<u8> rgba;
    std::vector<u16> deep;  // a projected reference of 16 bits per channel, instead of rgba
    // Raw source materials/UDIMs use slot*1000 + zero-based UDIM cell.
    std::map<int,std::shared_ptr<TransferMap>> tiles;
    std::map<int,TransferUse> uses;  // per tile key, optional
};

// Resolves the triangle, not the sample, so texels on a tile edge never bleed.
int MaterialTile(const MeshData& source,u32 triangle);
// Cell of a slot whose texture repeats, past the last UDIM cell (989).
constexpr int kRepeatTile = 999;
// Key of each triangle. The slots listed in repeat read their texture in repeat mode, whatever their UVs.
std::vector<int> MaterialTiles(const MeshData& source,const std::vector<bool>& repeat);

struct SourceSlot {
    std::string name;
    u32 triangles = 0, crossing = 0, outside = 0;  // crossing a tile limit, entirely or partly out of 0-1
    float2 low{}, high{};
    bool invalid = false;  // non finite UVs
};
std::vector<SourceSlot> DescribeSlots(const MeshData& source);
// UVs, maps and factors per material, and which import accepts the model (MaterialInputs.cpp).
Json DescribeSource(const MeshData& source);
struct TransferSettings {
    int size = 1024, padding = 8;
    int height = 0;  // 0: as wide as high
    float front = .05f, back = .05f, minDot = 0;
    bool matchByName = false;
    bool reference = false;
    const MeshData* previous = nullptr; // Same UV corners, before a geometry edit.
    const std::vector<int>* tiles = nullptr;  // from MaterialTiles, default: every triangle inside its UDIM tile
    float3 eye{}, target{};
    float fov = .7f;
    // Aligned photo: replaces eye, target and fov. The reference must have the size of the photo.
    std::optional<PhotoCamera> camera;
};
struct TransferResult {
    std::string error;
    int covered = 0, missed = 0, overlaps = 0, outside = 0, degenerate = 0;
    bool sameGeometry = false;  // the triangles were matched one to one, without rays
    int reduced = 0;  // texels of repeated sets at least twice coarser than their source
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

#pragma once
// Meshes for 3D painting: OBJ loading, procedural primitives, small 3D math.

#include "core/Common.h"
#include "gpu/Device.h"
#include <memory>

namespace sx {

struct float3 {
    float x = 0, y = 0, z = 0;
    float3() = default;
    constexpr float3(float x_, float y_, float z_) : x(x_), y(y_), z(z_) {}
    float3 operator+(float3 o) const { return {x + o.x, y + o.y, z + o.z}; }
    float3 operator-(float3 o) const { return {x - o.x, y - o.y, z - o.z}; }
    float3 operator*(float s) const { return {x * s, y * s, z * s}; }
};
inline float Dot(float3 a, float3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline float3 Cross(float3 a, float3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float Length(float3 a) { return std::sqrt(Dot(a, a)); }
inline float3 Normalize(float3 a) { float l = Length(a); return l > 1e-12f ? a * (1.0f / l) : float3{0, 0, 1}; }

// Row-major 4x4, column-vector convention: clip = M * p.
struct Mat4 {
    float m[4][4] = {};
    static Mat4 Identity();
    static Mat4 LookAtLH(float3 eye, float3 at, float3 up);
    static Mat4 PerspectiveLH(float fovY, float aspect, float zn, float zf);
    static Mat4 OrthoLH(float halfW, float halfH, float zn, float zf);  // zn may be negative
    Mat4 operator*(const Mat4& b) const;
    float4 Transform(float4 v) const;
};

struct MeshVertex {
    float3 pos;
    float3 normal;
    float2 uv;
};
static_assert(sizeof(MeshVertex) == 32, "vertex layout");

// Material of a part of an imported model (render scenes).
struct MeshMaterialInfo {
    std::string name;
    float4 baseColor = {0.8f, 0.8f, 0.8f, 1.0f};
    float roughness = 0.5f, metallic = 0.0f;
    float3 emissive;
    std::string baseColorPath;      // texture file (absolute, or relative to the model)
    std::vector<u8> baseColorData;  // embedded texture (encoded image)
    std::shared_ptr<const std::vector<u8>> normalData, metalRoughData, occlusionData, emissiveData;
    bool packedOcclusion = false;
    // glTF maps read through a scale / offset of the UVs (KHR_texture_transform): only paint3d.reproject can place them.
    struct TiledMap {
        std::shared_ptr<const std::vector<u8>> data;
        float2 scale{1, 1}, offset{0, 0};
    };
    TiledMap tiledBaseColor, tiledNormal, tiledMetalRough;
    bool tiledPackedOcclusion = false;
    float normalScale = 1;
    bool pbrFactors = false;  // baseColor, roughness and metallic multiply the maps (glTF)
};

struct MeshData {
    std::string name;
    std::vector<MeshVertex> vertices;
    // Optional raw glTF data. Missing or partial COLOR_0 must never become opaque white.
    std::vector<float4> color0;
    int colorComponents = 0;
    std::vector<u32> indices;
    std::vector<MeshMaterialInfo> materials;  // imported models: one per part (optional)
    std::vector<u16> triMaterial;             // per triangle, index into materials (empty: one material)
    // Paint 3D: each material's UVs moved into its own tile of the texture (UV rect x0, y0, x1, y1 per material;
    // empty: the UVs as loaded). Exports cut one texture set per material from these tiles.
    std::vector<std::string> partNames;
    std::vector<u32> triPart;  // optional source object index per triangle
    std::vector<float4> uvTiles;
    // UDIM: the model's UV tiles (1001, 1002...) packed into a grid of cells of the texture, cell k at column
    // k % udimCols, row k / udimCols (cells of 1 / udimCols); empty: no UDIM layout. Exports write one texture
    // set per tile (name_BaseColor.1001.png) and the OBJ export puts the UVs back in UDIM space.
    std::vector<u16> udims;
    std::vector<u16> udimMaterials;  // optional material index per packed cell, including repeated UDIM numbers
    int udimCols = 0;
    std::vector<float> udimScale; // optional fraction of each grid cell used at native tile resolution
    float3 boundsMin, boundsMax;
    // NormalizeMesh: original position = pos / srcScale + srcCenter (exports in the file's own units).
    float3 srcCenter;
    float srcScale = 1.0f;
    bool hasUvs = true;  // false: loaded without texture coordinates (unwrap before painting)
    std::vector<std::string> uvSets;       // names of the texture coordinate sets of the file, by number (not saved)
    int uvSet = 0;                         // the one loaded
    std::vector<std::string> importNotes;  // what the file holds and the import leaves out (shown, not saved)
};

bool LoadObj(const std::string& path, MeshData& out, std::string* error);
bool LoadGltf(const std::string& path, MeshData& out, std::string* error, int uvSet = 0);  // .gltf / .glb
bool LoadFbx(const std::string& path, MeshData& out, std::string* error, int uvSet = 0);
// By extension (.obj, .gltf, .glb, .fbx). uvSet: texture coordinate set (0 = first); parts without it keep the first,
// a file without it is an error.
bool LoadMesh(const std::string& path, MeshData& out, std::string* error, int uvSet = 0);
std::string MissingUvSet(const MeshData& m, int uvSet);  // message listing the sets of the file
MeshData MakeSphere(int segments = 64, int rings = 32);
MeshData MakeCube();
MeshData MakePlane();
// Merges vertices with the same position, normal and UV (loaders that write three per triangle).
void WeldVertices(MeshData& m);
// Center on the origin and scale to a unit radius (keeps painting brush sizes predictable).
void NormalizeMesh(MeshData& m);
// Several materials sharing the UV space (each one laid out over 0..1, or tiling): every material's UVs are
// fitted into its own tile of a grid (padding in texels for `resolution`). mode 0: only when the materials'
// UVs overlap or leave 0..1, 1: always (2 materials or more). Returns true when the UVs were moved.
// sourceVertex (optional): for each vertex of the result, the vertex it comes from (paint transfer).
bool TileMaterialUvs(MeshData& m, u32 resolution, int mode, std::vector<u32>* sourceVertex = nullptr);
// UDIM layouts (UVs over several 0..1 tiles, U in 0..10, every triangle inside one tile): the tiles are
// packed into cells of the texture (vertices shared by two tiles split). Returns true when the UVs were moved.
// Character mode accepts either four named local-UV slots or four native
// UDIMs. Cells are always Head / Body / Eyes / Mouth, in that order.
bool PackUdims(MeshData& m, std::vector<u32>* sourceVertex = nullptr, bool character = false);
// UVs of the vertices back in UDIM space (the packed UVs when the mesh has no UDIM layout).
std::vector<float2> UdimUvs(const MeshData& m);
// Cell of the UDIM layout holding a UV of the packed texture (-1: none).
int UdimCellAt(const MeshData& m, float2 uv);
float4 UdimRect(const MeshData& m, int cell);
// Scales packed UVs before any paint is created. A key is a UDIM number or an imported material name.
bool SizeTextureTiles(MeshData& mesh, int defaultSize, const std::string& overrides, int& atlasSize, std::string& error);
// Wavefront OBJ (positions back in the original units when `original`), Y up, UV v flipped like LoadObj reads it.
// udimSpace: UDIM layouts written in the tiles' own UV space (false: the packed UVs of the single texture).
bool SaveObj(const std::string& path, const MeshData& m, bool original, std::string* error = nullptr, bool udimSpace = true);

}  // namespace sx

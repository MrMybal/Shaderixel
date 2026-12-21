#pragma once
// Native document format (.sxl).
//
//   "SXL1" | u32 version | u64 jsonSize | json (UTF-8)
// v3 adds a binary mesh (four u64 counts, then vertex/index/material/part arrays)
// after JSON, and a document scope before each surface header. v1/v2 remain readable.
// Surface headers contain id, width, height, format, raw and packed sizes.
// v4 is v3 with two reserved scopes: PNG maps (kImageScope, id = index in the document's decalImages,
// one row of bytes) and data of the mesh (kMeshScope, id 0 = COLOR_0). Written only when one is present.

#include "doc/Document.h"
#include "core/Json.h"
#include "mesh/Mesh.h"

#include <atomic>
#include <memory>

namespace sx {

struct SurfaceBlob {
    Id id = 0;
    u32 width = 0, height = 0;
    gpu::Format format = gpu::Format::RGBA16F;
    std::vector<u8> data;  // tightly packed rows
    u32 scope = 0;         // 0 = main document; child documents have distinct scopes
    PngMap shared;         // writing: bytes owned by the document, instead of data
    const std::vector<u8>& Bytes() const { return shared ? *shared : data; }
};
inline constexpr u32 kImageScope = 0xFFFFFFFFu, kMeshScope = 0xFFFFFFFEu;

struct SavedMesh {
    std::vector<MeshVertex> vertices;
    std::vector<u32> indices;
    std::vector<u16> triangleMaterials;
    std::vector<u32> triangleParts;
    std::vector<float4> color0;  // empty, or one per vertex
};
Json MeshToJson(const MeshData& m, bool embedGeometry = true);
bool MeshFromJson(const Json& j, MeshData& m, SavedMesh* geometry = nullptr);
bool ReadSxlMesh(const std::string& path, MeshData& mesh, std::string* error);

// Legacy v1/v2 packed the document scope into the blob id. New projects store
// scope separately so nested smart objects can keep their own local surface ids.
inline constexpr Id kSmartChildBlobBit = 0x80000000u;

// Structure of the document (no pixels) and the surfaces it references.
// images: receives the PNG maps, written as blobs of kImageScope. Without it they are base64 text in the JSON.
Json SerializeDocument(const Document& doc, std::vector<PngMap>* images = nullptr);
std::vector<Id> ReferencedSurfaces(const Document& doc);

// Build a document from its JSON; surfaces are created with their saved ids but
// left empty (the caller uploads the pixel blobs).
std::unique_ptr<Document> DeserializeDocument(const Json& j, const std::vector<SurfaceBlob>& blobs, std::string* error, u32 scope = 0,
                                              const std::vector<SurfaceBlob>* images = nullptr);

// Graph JSON (nodes, links, variables, inner function graphs): documents and .sxfn functions.
Json GraphToJson(const Graph& g);
void GraphFromJson(const Json& jg, Graph& g);

bool WriteSxl(const std::string& path, const Json& meta, const std::vector<SurfaceBlob>& surfaces, std::string* error,
              const SavedMesh* mesh = nullptr);
// progress (optional, any thread): 0..1 while the file is read then unpacked.
bool ReadSxl(const std::string& path, Json& meta, std::vector<SurfaceBlob>& surfaces, std::string* error,
             std::atomic<float>* progress = nullptr, SavedMesh* mesh = nullptr);

}  // namespace sx

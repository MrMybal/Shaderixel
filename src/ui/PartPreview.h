#pragma once
// The material of a project shown on another model: its real UVs, size and neighbouring materials, nothing opened or changed.

#include "render/MeshPaint.h"
#include <array>
#include <future>
#include <map>

namespace sx {

enum class PartOthers : int { Source, Neutral, Hidden };

struct PartOptions {
    std::vector<std::string> slots;    // names or indices receiving the material, empty: all
    bool materialUv = true;            // apply the UV scale and offset the model's own material uses
    float period = 0;                  // meters covered by one repeat, 0: the model's UVs decide
    float repeat = 1;                  // multiplies the repeats
    float unit = 0;                    // meters per unit of the file, 0: 1 (glTF; FBX files are read in meters)
    PartOthers others = PartOthers::Source;
    std::string Key() const;
};

struct PartSlot {
    std::string name;
    u32 index = 0, triangles = 0;
    bool tested = false;
    float metersPerRepeat = 0;         // size of one 0-1 UV square on the surface, 0: degenerate UVs
    gpu::BufferPtr indices;
    u32 count = 0;
    float repeatsPerUnit = 0;          // in the normalized scene
};

struct PartModel {
    struct Map { int w = 0, h = 0; std::vector<u16> half; };
    struct Look { Map base, rough, metal, normal, ao, emissive; };  // the model's own maps, factors applied
    std::string path, stamp, error;
    MeshData mesh;                     // normalized
    std::vector<Look> looks;           // per slot, emptied once on the GPU
    std::vector<std::array<gpu::TexturePtr, (int)PbrChannel::Count>> textures;
    gpu::TexturePtr neutral;           // gray of the other slots, on request
    MeshScene scene;
    std::vector<PartSlot> slots;
    float unit = 1;
    PartOthers others = PartOthers::Source;
    std::string built;                 // options of the buffers in `scene`
    // Reduced channels, valid for one content of the project.
    struct Reduced { gpu::TexturePtr texture; const gpu::Texture* source = nullptr; u32 factor = 1; u64 used = 0; };
    std::map<std::string, Reduced> reduced;

    static std::string Stamp(const std::string& path);
    static std::shared_ptr<PartModel> Load(const std::string& path);  // any thread, no GPU
    std::string Build(gpu::CommandContext& ctx, const PartOptions& options);  // error text, empty when ready
    // Places the camera so the part, or only the tested slots, fills the frame.
    void Fit(float aspect, bool testedOnly);
};

struct PartChoice {
    std::string path;
    PartOptions options;
};

struct PartEntry {
    std::string path;
    std::shared_future<std::shared_ptr<PartModel>> loading;
    std::shared_ptr<PartModel> model;
    u64 used = 0;
};

}  // namespace sx

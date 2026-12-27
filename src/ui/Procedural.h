// Procedural surfaces (Paint 3D): a list of effects computed over the texture, whose results feed the channels of a
// material. The recipe is JSON kept on the layers (Projection.cpp), so it is undone, saved and computed again.
//   nodes    [{id, effect | code, params, inputs}] in order, an input names an earlier node
//   height   node (or output description) giving the relief
//   outputs  per channel: a number, a color, or {node, component, low, high, invert}
//   pbr      channels without an output: derived from the height by sx_height_pbr
//   depthMm  real depth of the relief from black to white. The size covered by the texture belongs to the document
//            (ReliefOf), so every material of a project shares one scale.
#pragma once
#include "core/Json.h"
#include "doc/Document.h"
#include "doc/Effects.h"
#include "gpu/Device.h"
#include "render/MeshPaint.h"

#include <array>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace sx {
class Renderer;

// Real size of what the texture covers, and depth of the Height channel from 0 to 1.
struct ReliefSize {
    float widthCm = 0, heightCm = 0, depthMm = 0;
    bool Valid() const { return widthCm > 0 && heightCm > 0 && depthMm > 0; }
    // Slope of the surface for a difference of height of 1 between two neighbouring texels.
    float2 Strength(u32 w, u32 h) const { return {depthMm * w / (widthCm * 10), depthMm * h / (heightCm * 10)}; }
    Json ToJson() const;
};
ReliefSize ReliefOf(const Document& d);
// The strength used where the normals are derived from the Height channel: physical, or the historical 32 per texel.
constexpr float kReliefPerTexel = 32;
float2 ReliefStrength(const Document& d, u32 w, u32 h);

namespace procedural {
constexpr int kMaxNodes = 48;
constexpr u32 kMaxSide = 8192;
constexpr u64 kMaxWork = 24ull * kMaxSide * kMaxSide;      // pixels x nodes: 24 nodes at 8192, 48 up to 5792
constexpr u64 kFrameWork = 268435456ull;                   // pixels x passes computed in one frame

struct Output {
    bool constant = false;
    float4 value{};       // constant: linear color, or a data value
    std::string node;
    int component = 0;    // sx_channel: red, green, blue, alpha, luminance, color
    float low = 0, high = 1;
    bool invert = false;
};
struct Step {
    std::string id;
    EffectInstance fx;
    std::vector<std::string> inputs;  // "" = optional input left free
};
struct Plan {
    std::vector<Step> steps;
    std::array<std::optional<Output>, (size_t)PbrChannel::Count> outputs;
    std::string height;               // step read by `pbr`, "" when every channel has its output
    EffectInstance pbr;
    float depthMm = 0;                // 0: no real size, the historical relief
    std::vector<std::string> warnings;
    u32 Channels() const;             // bits of the channels written
};

// Checks a recipe and prepares its effects. Returns the reason of a refusal.
std::string Resolve(const Json& graph, Plan& plan, bool compile = true);
// Changes asked by an operation: set {node: {parameter: value}}, outputs, height, depthMm, pbr, ao.
std::string Override(Json& graph, const Json& args);
// size: a number (square) or {widthCm, heightCm}.
std::string ReadSize(const Json& size, float& widthCm, float& heightCm);
// Channel of a project (its pixels as they are on the GPU) as a linear 16-bit gray PNG. Returns the reason of a failure.
std::string WriteChannelGray(const std::string& path, const gpu::Readback& pixels);
// Channels a recipe writes, for the layers of its material.
std::vector<PbrChannel> ChannelsOf(const Json& graph);
// Reason why this size is refused, "" when it fits.
std::string Limits(size_t nodes, u32 w, u32 h);
// Parameters of one effect. True when a value changed.
bool DrawControls(Json& node);
// Whole recipe: nodes (added, removed, linked), outputs, depth. True when it changed.
bool DrawRecipe(Json& graph, float dpi);
// Names used by the recipes and the tools: baseColor, roughness, metallic, normal, ao, height, emissive, opacity, user0..3.
const char* ChannelKey(PbrChannel c);
std::optional<PbrChannel> ChannelFromKey(const std::string& key);
int ComponentFromKey(const std::string& key);  // r g b a luma color, -1 = unknown

// Computes a recipe, over several frames when it is large.
class Evaluation {
public:
    enum class State { Running, Done, Failed };
    // keep: nodes whose pixels are wanted too (export of a mask). Nodes that nothing reads are skipped.
    Evaluation(Plan plan, u32 w, u32 h, ReliefSize relief, const std::vector<std::string>& keep = {});
    State Advance(Renderer& renderer, gpu::CommandContext& ctx, Document& doc, u64 budget = kFrameWork);
    // After Done. Null when the recipe does not write this channel.
    gpu::TexturePtr Channel(Renderer& renderer, gpu::CommandContext& ctx, Document& doc, PbrChannel c, gpu::Format format);
    gpu::TexturePtr Node(const std::string& id) const;
    const Plan& Recipe() const { return plan; }
    const std::string& Error() const { return error; }
    u32 Width() const { return w; }
    u32 Height() const { return h; }
    std::string signature;            // settings it was started with (App)
private:
    State Fail(const std::string& why) { error = why; results.clear(); return State::Failed; }
    Plan plan;
    u32 w, h;
    ReliefSize relief;
    gpu::Format format;
    size_t next = 0;
    std::map<std::string, gpu::TexturePtr> results;
    std::map<std::string, int> uses;
    std::string error;
};
}  // namespace procedural
}  // namespace sx

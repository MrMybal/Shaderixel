// Procedural surfaces: recipes, their computation and their editor (see Procedural.h).
#include "ui/Procedural.h"
#include "gpu/ShaderSystem.h"
#include "render/Renderer.h"
#include "ui/Lang.h"

#include <imgui.h>
#include <imgui_stdlib.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

namespace sx {

Json ReliefSize::ToJson() const {
    Json j = Json::Object();
    j["widthCm"] = widthCm;
    j["heightCm"] = heightCm;
    j["depthMm"] = depthMm;
    return j;
}

ReliefSize ReliefOf(const Document& d) {
    const Json& j = d.S().inputs.sources["relief"];
    return {j["widthCm"].F(), j["heightCm"].F(), j["depthMm"].F()};
}

float2 ReliefStrength(const Document& d, u32 w, u32 h) {
    const ReliefSize r = ReliefOf(d);
    return r.Valid() ? r.Strength(w, h) : float2{kReliefPerTexel, kReliefPerTexel};
}

namespace procedural {
namespace {

using C = PbrChannel;
constexpr const char* kChannelKeys[] = {"baseColor", "roughness", "metallic", "normal", "emissive", "ao", "height", "opacity",
                                        "user0", "user1", "user2", "user3"};
static_assert(std::size(kChannelKeys) == (size_t)C::Count);
constexpr const char* kComponentKeys[] = {"r", "g", "b", "a", "luma", "color"};
constexpr int kColorComponent = 5;
const char* const kReliefStep = "##height";
const char* const kOcclusionStep = "##ao";

bool IsColor(C c) { return c == C::BaseColor || c == C::Emissive; }

void Set(EffectInstance& fx, const char* id, float4 value) {
    const auto def = fx.Def();
    if (!def) return;
    for (size_t i = 0; i < def->params.size() && i < fx.params.size(); ++i)
        if (def->params[i].id == id) fx.params[i] = value;
}
bool HasParam(const EffectDef& def, const char* id) {
    return std::ranges::any_of(def.params, [&](const ParamDef& p) { return p.id == id; });
}

bool Optional(const std::string& input) { return input.find("(facultatif)") != std::string::npos; }

std::string Compile(const EffectInstance& fx) {
    const auto def = fx.Def();
    if (!def) return "Effet absent " + fx.effectId;
    auto program = gpu::Shaders().CompileNow(def->name, BuildEffectSource(*def));
    if (program->state.load() != gpu::Program::State::Ready) return "Compilation " + def->name + " " + program->errors;
    return {};
}

std::string Configure(const Json& node, EffectInstance& fx, bool compile) {
    fx.effectId = node["effect"].S();
    fx.customCode = node["code"].S();
    if (fx.effectId.empty() == fx.customCode.empty() || fx.customCode.size() > 32768)
        return "Précisez un effet ou un code Slang/HLSL de 32 Kio maximum";
    // Code without annotations: its inputs are those the node connects, none makes a generator.
    if (!fx.customCode.empty() && fx.customCode.find("//@input") == std::string::npos && fx.customCode.find("//@generator") == std::string::npos) {
        std::string head = node["inputs"].Size() ? "" : "//@generator\n";
        for (size_t i = 0; i < node["inputs"].Size(); ++i) head += "//@input Source " + std::to_string(i + 1) + "\n";
        fx.customCode = head + fx.customCode;
    }
    fx.SyncParams({});
    const auto def = fx.Def();
    if (!def || def->inputs.size() > 4) return "Effet absent ou incompatible " + fx.effectId;
    if (node.Has("params") && !node["params"].IsObject()) return "params attend un objet";
    for (const auto& [key, x] : node["params"].Items()) {
        const auto it = std::ranges::find(def->params, key, &ParamDef::id);
        if (it == def->params.end()) {
            std::string known;
            for (const auto& p : def->params) known += (known.empty() ? "" : ", ") + p.id;
            return "Paramètre inconnu " + key + " (" + known + ")";
        }
        auto& dst = fx.params[it - def->params.begin()];
        const auto type = it->type;
        auto number = [](const Json& j, float lo, float hi) { return j.GetType() == Json::Type::Number && j.Num() >= lo && j.Num() <= hi; };
        if (type == ParamType::Color || type == ParamType::Float2 || type == ParamType::Float3 || type == ParamType::Float4) {
            const size_t n = type == ParamType::Float2 ? 2 : type == ParamType::Float3 ? 3 : 4;
            if (!x.IsArray() || (x.Size() != n && !(type == ParamType::Color && x.Size() == 3))) return "Dimension invalide " + key;
            for (const auto& c : x.Elements())
                if (!number(c, type == ParamType::Color ? 0.f : it->min, type == ParamType::Color ? std::max(1.f, it->max) : it->max))
                    return "Composante hors plage " + key;
            dst = {x.At(0).F(), x.At(1).F(), x.At(2).F(), x.At(3).F(1)};
        } else if (type == ParamType::Bool) {
            if (x.GetType() != Json::Type::Bool) return "Booléen attendu " + key;
            dst.x = x.B() ? 1.f : 0.f;
        } else if (type == ParamType::Enum && x.GetType() == Json::Type::String) {
            const auto item = std::ranges::find(it->enumItems, x.S());
            if (item == it->enumItems.end()) return "Choix inconnu " + key + " " + x.S();
            dst.x = float(item - it->enumItems.begin());
        } else {
            if (type == ParamType::Curve || type == ParamType::Lut ||
                !number(x, it->min, type == ParamType::Enum ? float(it->enumItems.size()) - 1 : it->max) ||
                (type != ParamType::Float && x.Num() != std::floor(x.Num()))) {
                char range[96];
                snprintf(range, sizeof(range), " (de %g à %g)", type == ParamType::Enum ? 0.f : it->min,
                         type == ParamType::Enum ? float(it->enumItems.size()) - 1 : it->max);
                return "Valeur hors plage " + key + range;
            }
            dst.x = x.F();
        }
    }
    return compile ? Compile(fx) : std::string{};
}

bool HexColor(const std::string& text, float4& out) {
    unsigned v = 0;
    if (text.size() != 7 || text[0] != '#' || text.find_first_not_of("0123456789abcdefABCDEF", 1) != std::string::npos) return false;
    v = (unsigned)strtoul(text.c_str() + 1, nullptr, 16);
    out = {SrgbToLinear((v >> 16 & 255) / 255.f), SrgbToLinear((v >> 8 & 255) / 255.f), SrgbToLinear((v & 255) / 255.f), 1};
    return true;
}

// A channel's source: a value, a color, or a node with the component read and its range.
std::string ReadOutput(const Json& j, C channel, Output& out) {
    const bool color = IsColor(channel);
    if (j.GetType() == Json::Type::Number) {
        const float v = j.F();
        if (!(v >= 0 && v <= (channel == C::Emissive ? 64.f : 1.f))) return "valeur attendue de 0 à 1";
        out.constant = true;
        out.value = {v, v, v, 1};
        return {};
    }
    if (j.GetType() == Json::Type::String) {
        if (j.S().rfind('#', 0) != 0) { out.node = j.S(); out.component = color || channel == C::Normal ? kColorComponent : 0; return {}; }
        if (!color || !HexColor(j.S(), out.value)) return "couleur #rrvvbb invalide";
        out.constant = true;
        return {};
    }
    if (j.IsArray()) {
        if ((!color && channel != C::Normal) || j.Size() < 3 || j.Size() > 4) return "couleur linéaire [r, v, b] attendue";
        for (const auto& c : j.Elements()) if (c.GetType() != Json::Type::Number || c.Num() < 0 || c.Num() > 64) return "couleur invalide";
        out.constant = true;
        out.value = {j.At(0).F(), j.At(1).F(), j.At(2).F(), 1};
        return {};
    }
    if (!j.IsObject()) return "valeur, couleur ou objet {node, component, low, high, invert} attendu";
    for (const auto& [key, x] : j.Items())
        if (key != "node" && key != "component" && key != "low" && key != "high" && key != "invert") return "champ inconnu " + key;
    out.node = j["node"].S();
    if (out.node.empty()) return "node manquant";
    out.component = color || channel == C::Normal ? kColorComponent : 0;
    if (j.Has("component") && (out.component = ComponentFromKey(j["component"].S())) < 0) return "component attend r, g, b, a, luma ou color";
    out.low = j["low"].F(0);
    out.high = j["high"].F(1);
    out.invert = j["invert"].B();
    if (!(out.low >= 0 && out.low <= 1 && out.high >= 0 && out.high <= 1)) return "low et high attendent une valeur de 0 à 1";
    return {};
}

EffectInstance ChannelEffect(const Output& o, bool data) {
    EffectInstance fx;
    fx.effectId = "sx_channel";
    fx.SyncParams({});
    Set(fx, "component", {(float)o.component, 0, 0, 0});
    Set(fx, "low", {o.low, 0, 0, 0});
    Set(fx, "high", {o.high, 0, 0, 0});
    Set(fx, "invert", {o.invert ? 1.f : 0.f, 0, 0, 0});
    Set(fx, "data", {data ? 1.f : 0.f, 0, 0, 0});
    return fx;
}

}  // namespace

const char* ChannelKey(PbrChannel c) { return kChannelKeys[(size_t)c]; }

std::optional<PbrChannel> ChannelFromKey(const std::string& key) {
    // One spelling for every operation: baseColor, base_color and BaseColor are the same channel.
    std::string plain;
    for (char c : key) if (c != '_') plain += (char)tolower((unsigned char)c);
    if (plain == "basecolor") return C::BaseColor;
    if (plain == "occlusion") return C::Occlusion;
    for (size_t i = 0; i < std::size(kChannelKeys); ++i) if (plain == kChannelKeys[i]) return (C)i;
    return {};
}

int ComponentFromKey(const std::string& key) {
    for (size_t i = 0; i < std::size(kComponentKeys); ++i) if (key == kComponentKeys[i]) return (int)i;
    return -1;
}

std::string Limits(size_t nodes, u32 w, u32 h) {
    if (!w || !h || w > kMaxSide || h > kMaxSide) return "La résolution maximale d'une matière procédurale est de 8192 px";
    if ((u64)w * h * std::max<size_t>(nodes, 1) > kMaxWork) return "Réduisez la résolution ou le nombre de nœuds";
    return {};
}

u32 Plan::Channels() const {
    u32 bits = 0;
    for (size_t c = 0; c < outputs.size(); ++c) if (outputs[c]) bits |= 1u << c;
    if (!height.empty()) for (C c : {C::BaseColor, C::Normal, C::Metallic, C::Roughness, C::Occlusion, C::Height}) bits |= 1u << (int)c;
    return bits;
}

std::string Override(Json& graph, const Json& args) {
    // {node: {parameter: value}}: changes a few values without sending the recipe again.
    for (const auto& [id, values] : args["set"].Items()) {
        if (!values.IsObject()) return "set attend {nœud: {paramètre: valeur}}";
        bool found = false;
        for (size_t i = 0; i < std::as_const(graph)["nodes"].Size(); ++i) {
            Json& node = graph["nodes"].Item(i);
            if (std::as_const(node)["id"].S() != id) continue;
            found = true;
            for (const auto& [key, x] : values.Items()) node["params"][key] = x;
        }
        if (!found) return "set : nœud inconnu " + id;
    }
    if (args.Has("outputs")) {
        if (!args["outputs"].IsObject()) return "outputs attend un objet";
        for (const auto& [key, x] : args["outputs"].Items()) {
            if (x.IsNull()) graph["outputs"].Erase(key);
            else graph["outputs"][key] = x;
        }
    }
    for (const char* key : {"height", "depthMm"}) if (args.Has(key)) graph[key] = args[key];
    for (const char* key : {"pbr", "ao"}) for (const auto& [k, x] : args[key].Items()) graph[key][k] = x;
    return {};
}

// size: a number (square) or {widthCm, heightCm}.
std::string ReadSize(const Json& j, float& w, float& h) {
    if (j.GetType() == Json::Type::Number) w = h = j.F();
    else if (j.IsObject()) { w = j["widthCm"].F(); h = j["heightCm"].F(w); }
    if (!(w >= .01f && w <= 1e6f && h >= .01f && h <= 1e6f)) return "size attend {widthCm, heightCm} en centimètres";
    return {};
}

std::vector<PbrChannel> ChannelsOf(const Json& graph) {
    std::vector<C> out;
    if (graph.Has("height")) out = {C::BaseColor, C::Normal, C::Metallic, C::Roughness, C::Occlusion, C::Height};
    if (graph["outputs"].Has("height") && graph.Has("depthMm")) for (C c : {C::Normal, C::Occlusion}) if (std::ranges::find(out, c) == out.end()) out.push_back(c);
    for (const auto& [key, j] : graph["outputs"].Items())
        if (const auto c = ChannelFromKey(key); c && std::ranges::find(out, *c) == out.end()) out.push_back(*c);
    return out;
}

std::string Resolve(const Json& graph, Plan& plan, bool compile) {
    plan = {};
    const auto& nodes = graph["nodes"];
    if (!nodes.IsArray() || !nodes.Size() || nodes.Size() > kMaxNodes) return "Le graphe attend de 1 à " + std::to_string(kMaxNodes) + " nœuds";
    auto find = [&](const std::string& id) -> const Step* {
        const auto it = std::ranges::find(plan.steps, id, &Step::id);
        return it == plan.steps.end() ? nullptr : &*it;
    };
    for (const auto& n : nodes.Elements()) {
        Step step;
        step.id = n["id"].S();
        if (step.id.empty() || step.id.size() > 80 || step.id.rfind("##", 0) == 0 || find(step.id)) return "Identifiant vide ou dupliqué " + step.id;
        if (auto e = Configure(n, step.fx, compile); !e.empty()) return step.id + " / " + e;
        const auto def = step.fx.Def();
        if (n.Has("inputs") && !n["inputs"].IsArray()) return "inputs attend une liste " + step.id;
        const auto& in = n["inputs"];
        if (in.Size() > def->inputs.size()) return "Nombre d’entrées incorrect " + step.id;
        for (size_t i = 0; i < def->inputs.size(); ++i) {
            const std::string source = i < in.Size() ? in.At(i).S() : "";
            if (source.empty() && !Optional(def->inputs[i])) return "Nombre d’entrées incorrect " + step.id + " (" + def->inputs[i] + ")";
            if (!source.empty() && !find(source)) return "Entrée absente ou cycle " + step.id + " (" + source + ")";
            step.inputs.push_back(source);
        }
        plan.steps.push_back(std::move(step));
    }
    if (graph.Has("depthMm")) {
        plan.depthMm = graph["depthMm"].F();
        if (graph["depthMm"].GetType() != Json::Type::Number || !(plan.depthMm > 0 && plan.depthMm <= 100000)) return "depthMm attend une profondeur en millimètres";
    }
    const bool physical = plan.depthMm > 0;

    if (graph.Has("outputs") && !graph["outputs"].IsObject()) return "outputs attend un objet";
    for (const auto& [key, j] : graph["outputs"].Items()) {
        const auto c = ChannelFromKey(key);
        if (!c) return "Canal inconnu dans outputs " + key;
        Output out;
        if (auto e = ReadOutput(j, *c, out); !e.empty()) return "outputs." + key + " : " + e;
        if (!out.constant && !find(out.node)) return "outputs." + key + " : nœud introuvable " + out.node;
        plan.outputs[(size_t)*c] = std::move(out);
    }

    // The relief. A plain name is read on its red component; anything else goes through a step of its own.
    Output relief;
    if (graph.Has("height")) {
        if (auto e = ReadOutput(graph["height"], C::Height, relief); !e.empty() || relief.constant) return "Sortie de hauteur : " + (e.empty() ? "nœud attendu" : e);
    } else if (auto& own = plan.outputs[(size_t)C::Height]; own && !own->constant) relief = *own;
    if (!relief.node.empty()) {
        const Step* source = find(relief.node);
        if (!source) return "Sortie de hauteur introuvable";
        const auto def = source->fx.Def();
        if (std::ranges::any_of(def->params, [](const ParamDef& p) { return p.type == ParamType::Color; }) && !HasParam(*def, "data"))
            plan.warnings.push_back("Le relief vient de « " + def->name + " », qui dessine des couleurs : il suivrait la teinte. "
                                    "Prenez un nœud de hauteur (sx_masonry, sx_cells, sx_planks, sx_shingles, sx_noise)");
        plan.height = relief.node;
        if (relief.component != 0 || relief.low != 0 || relief.high != 1 || relief.invert) {
            Step step;
            step.id = kReliefStep;
            step.fx = ChannelEffect(relief, false);
            step.inputs = {relief.node};
            plan.steps.push_back(std::move(step));
            plan.height = kReliefStep;
        }
    }
    if (plan.height.empty() && std::ranges::none_of(plan.outputs, [](const auto& o) { return o.has_value(); })) return "Sortie de hauteur introuvable";

    Json map = Json::Object();
    map["effect"] = "sx_height_pbr";
    if (graph.Has("pbr")) map["params"] = graph["pbr"];
    if (graph["pbr"].Has("channel")) return "Le canal est déterminé par la carte cible";
    if (physical) {
        // With a real size the constants are constants, and the depth is the one in millimetres.
        if (!graph["pbr"].Has("roughnessVariation")) map["params"]["roughnessVariation"] = 0;
        if (!graph["pbr"].Has("metallicFromHeight")) map["params"]["metallicFromHeight"] = false;
        if (graph["pbr"].Has("intensity") || graph["pbr"].Has("heightRange"))
            plan.warnings.push_back("pbr.intensity et pbr.heightRange ne servent plus avec depthMm : la profondeur réelle les remplace");
    } else if (!plan.height.empty()) {
        if (graph["pbr"].Has("roughness") && !graph["pbr"].Has("roughnessVariation") && !plan.outputs[(size_t)C::Roughness])
            plan.warnings.push_back("La rugosité varie avec le relief (+0,42 dans les creux). outputs.roughness ou pbr.roughnessVariation=0 la fixe");
        plan.warnings.push_back("Sans depthMm, le relief n'a pas de taille réelle : donnez size (cm) et depthMm (mm) pour une normale exacte");
    }
    if (auto e = Configure(map, plan.pbr, compile); !e.empty()) return e;
    if (physical && !plan.height.empty() && !plan.outputs[(size_t)C::Occlusion]) {
        Json ao = Json::Object();
        ao["effect"] = "sx_height_ao";
        ao["params"] = Json::Object();
        for (const auto& [key, x] : graph["ao"].Items()) {
            if (key != "radiusMm" && key != "strength") return "ao attend radiusMm et strength";
            ao["params"][key] = x;
        }
        if (!graph["ao"].Has("radiusMm")) ao["params"]["radiusMm"] = std::clamp(plan.depthMm * 4, .5f, 10000.f);
        if (!graph["ao"].Has("strength") && graph["pbr"].Has("cavity")) ao["params"]["strength"] = graph["pbr"]["cavity"].F() / .75f;
        Step step;
        step.id = kOcclusionStep;
        if (auto e = Configure(ao, step.fx, compile); !e.empty()) return "ao / " + e;
        step.inputs = {plan.height};
        plan.steps.push_back(std::move(step));
        Output out;
        out.node = kOcclusionStep;
        plan.outputs[(size_t)C::Occlusion] = out;
    }
    if (compile)
        if (auto e = Compile(ChannelEffect({}, true)); !e.empty()) return e;
    return {};
}

// ------------------------------------------------------------------ computation

Evaluation::Evaluation(Plan p, u32 width, u32 height, ReliefSize size, const std::vector<std::string>& keep)
    : plan(std::move(p)), w(width), h(height), relief(size) {
    for (const auto& id : keep) ++uses[id];
    if (!plan.height.empty()) ++uses[plan.height];
    for (const auto& o : plan.outputs) if (o && !o->constant) ++uses[o->node];
    for (size_t i = plan.steps.size(); i--;) {
        if (!uses.count(plan.steps[i].id)) continue;  // nothing reads it
        for (const auto& in : plan.steps[i].inputs) if (!in.empty()) ++uses[in];
    }
    if (relief.widthCm > 0 && relief.heightCm > 0)
        for (auto& s : plan.steps) Set(s.fx, "tileCm", {relief.widthCm, relief.heightCm, 0, 0});
    if (plan.depthMm > 0) for (auto& s : plan.steps) Set(s.fx, "depthMm", {plan.depthMm, 0, 0, 0});
    // The results are kept in full precision while they fit in half of the free video memory.
    auto left = uses;
    size_t live = 0, peak = 0;
    for (const auto& s : plan.steps) {
        if (!uses.count(s.id)) continue;
        const auto def = s.fx.Def();
        peak = std::max(peak, ++live + (def && def->passes > 1 ? 1 : 0));
        for (const auto& in : s.inputs) if (!in.empty() && --left[in] == 0) --live;
    }
    const u64 budget = gpu::Dev().VideoMemoryBudget(), used = gpu::Dev().VideoMemoryUsage();
    const u64 free = std::max<u64>(1ull << 30, budget > used ? (budget - used) / 2 : 0);
    format = (u64)w * h * 16 * std::max<size_t>(peak, 1) <= free ? gpu::Format::RGBA32F : gpu::Format::RGBA16F;
}

Evaluation::State Evaluation::Advance(Renderer& renderer, gpu::CommandContext& ctx, Document& doc, u64 budget) {
    if (!error.empty()) return State::Failed;
    u64 done = 0;
    while (next < plan.steps.size()) {
        auto& step = plan.steps[next];
        if (!uses.count(step.id)) { ++next; continue; }
        const auto def = step.fx.Def();
        if (!def) return Fail("Effet absent " + step.fx.effectId);
        const u64 cost = (u64)w * h * std::max(1, def->passes);
        if (done && done + cost > budget) return State::Running;
        done += cost;
        std::array<gpu::Texture*, 4> in{};
        for (size_t i = 0; i < step.inputs.size() && i < in.size(); ++i)
            if (!step.inputs[i].empty()) in[i] = results.at(step.inputs[i]).get();
        auto tex = renderer.ApplyEffectTo(doc, ctx, step.fx, in, w, h, format, w, h);
        if (!tex) return Fail("Calcul impossible du nœud " + step.id + " (mémoire vidéo ou compilation)");
        results[step.id] = std::move(tex);
        for (const auto& id : step.inputs) if (!id.empty() && --uses[id] == 0) results.erase(id);
        ++next;
    }
    return State::Done;
}

gpu::TexturePtr Evaluation::Node(const std::string& id) const {
    const auto it = results.find(id);
    return it == results.end() ? nullptr : it->second;
}

gpu::TexturePtr Evaluation::Channel(Renderer& renderer, gpu::CommandContext& ctx, Document& doc, PbrChannel c, gpu::Format to) {
    const bool physical = plan.depthMm > 0;
    // Materials of different depths share the Height channel: each keeps its own millimetres around the middle.
    const float ratio = physical && relief.depthMm > 0 ? std::clamp(plan.depthMm / relief.depthMm, 0.f, 1.f) : 1;
    auto solid = [&](float4 v) {
        auto tex = gpu::Dev().CreateTexture(w, h, to, "Procedural");
        if (tex) renderer.FillTexture(ctx, tex.get(), v);
        return tex;
    };
    auto data = [](float v) { return SrgbToLinear(std::clamp(v, 0.f, 1.f)); };
    if (const auto& o = plan.outputs[(size_t)c]) {
        Output out = *o;
        if (c == C::Height) {
            out.low = .5f + (out.low - .5f) * ratio;
            out.high = .5f + (out.high - .5f) * ratio;
            out.value.x = out.value.y = out.value.z = .5f + (out.value.x - .5f) * ratio;
        }
        if (out.constant)
            return solid(IsColor(c) ? float4{out.value.x, out.value.y, out.value.z, 1} : float4{data(out.value.x), data(out.value.y), data(out.value.z), 1});
        const auto source = Node(out.node);
        return source ? renderer.ApplyEffectTo(doc, ctx, ChannelEffect(out, !IsColor(c)), {source.get()}, w, h, to, w, h) : nullptr;
    }
    if (plan.height.empty() || !(plan.Channels() & (1u << (int)c))) return nullptr;
    // The slope of the Height channel is added by the view and by the exports: nothing to add here.
    if (physical && c == C::Normal) return solid({data(.5f), data(.5f), 1, 1});
    const auto source = Node(plan.height);
    if (!source) return nullptr;
    EffectInstance fx = plan.pbr;
    Set(fx, "channel", {(float)(int)c, 0, 0, 0});
    if (physical) Set(fx, "heightRange", {ratio, 0, 0, 0});
    return renderer.ApplyEffectTo(doc, ctx, fx, {source.get()}, w, h, to, w, h);
}

// ------------------------------------------------------------------ editor

bool DrawControls(Json& node) {
    EffectInstance fx;
    if (!Configure(node, fx, false).empty()) return false;
    const auto def = fx.Def();
    bool changed = false;
    std::string group;
    for (size_t i = 0; i < def->params.size(); ++i) {
        const auto& d = def->params[i];
        // Given by the engine: the channel written, the real size of the texture.
        if (d.id == "tileCm" || d.id == "depthMm" || (fx.effectId == "sx_height_pbr" && d.id == "channel")) continue;
        if (d.group != group) { group = d.group; if (!group.empty()) ImGui::SeparatorText(group.c_str()); }
        ImGui::PushID((int)i);
        const char* label = d.label.c_str();
        auto val = fx.params[i];
        Json value;
        int k = (int)val.x;
        bool b = val.x > 0;
        const float span = d.max - d.min;
        const ImGuiSliderFlags flags = span > 200 ? ImGuiSliderFlags_Logarithmic : ImGuiSliderFlags_None;
        if (d.type == ParamType::Float && ImGui::SliderFloat(label, &val.x, d.min, d.max, span > 20 ? "%.2f" : "%.3f", flags)) value = std::clamp(val.x, d.min, d.max);
        if (d.type == ParamType::Int && ImGui::SliderInt(label, &k, (int)d.min, (int)d.max)) value = std::clamp(k, (int)d.min, (int)d.max);
        if (d.type == ParamType::Bool && ImGui::Checkbox(label, &b)) value = b;
        const int n = d.type == ParamType::Float2 ? 2 : d.type == ParamType::Float3 ? 3 : d.type == ParamType::Float4 ? 4 : 0;
        if (n && ImGui::SliderScalarN(label, ImGuiDataType_Float, &val.x, n, &d.min, &d.max, "%.3f")) {
            value = Json::Array();
            const float parts[] = {val.x, val.y, val.z, val.w};
            for (int c = 0; c < n; ++c) value.Push(std::clamp(parts[c], d.min, d.max));
        }
        if (d.type == ParamType::Color && ImGui::ColorEdit3(label, &val.x, ImGuiColorEditFlags_Float)) {
            value = Json::Array();
            for (float c : {val.x, val.y, val.z, val.w}) value.Push(std::clamp(c, 0.f, 1.f));
        }
        if (d.type == ParamType::Enum && ImGui::BeginCombo(label, k >= 0 && k < (int)d.enumItems.size() ? d.enumItems[k].c_str() : "")) {
            for (int j = 0; j < (int)d.enumItems.size(); ++j)
                if (ImGui::Selectable(d.enumItems[j].c_str(), k == j)) value = j;
            ImGui::EndCombo();
        }
        if (!value.IsNull()) { node["params"][d.id] = value; changed = true; }
        ImGui::PopID();
    }
    return changed;
}

namespace {

bool NodeCombo(const char* label, const Json& nodes, size_t before, std::string& current, bool optional) {
    bool changed = false;
    if (ImGui::BeginCombo(label, current.empty() ? "Aucun" : current.c_str())) {
        if (optional && ImGui::Selectable("Aucun", current.empty())) { current.clear(); changed = true; }
        for (size_t i = 0; i < before; ++i) {
            const auto& id = nodes.At(i)["id"].S();
            if (ImGui::Selectable(id.c_str(), id == current)) { current = id; changed = true; }
        }
        ImGui::EndCombo();
    }
    return changed;
}

std::string Lower(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return s;
}

bool DrawNodes(Json& graph) {
    const Json& recipe = graph;  // read without creating the fields that are absent
    if (!recipe["nodes"].IsArray()) graph["nodes"] = Json::Array();
    Json& nodes = graph["nodes"];
    bool changed = false;
    int remove = -1;
    for (size_t i = 0; i < nodes.Size(); ++i) {
        Json& node = nodes.Item(i);
        const Json& known = node;
        const auto def = Effects().Find(known["effect"].S());
        const std::string id = known["id"].S();
        ImGui::PushID(id.c_str());
        const std::string heading = id + "  ·  " + (def ? std::string(Tr(def->name)) : std::string("Slang / HLSL")) + "###node";
        if (ImGui::TreeNode(heading.c_str())) {
            const std::vector<std::string> inputs = def ? def->inputs : std::vector<std::string>{};
            for (size_t k = 0; k < inputs.size(); ++k) {
                std::string source = known["inputs"].At(k).S();
                ImGui::PushID((int)k);
                if (NodeCombo(inputs[k].c_str(), nodes, i, source, Optional(inputs[k]))) {
                    while (node["inputs"].Size() <= k) node["inputs"].Push("");
                    node["inputs"].Item(k) = source;
                    changed = true;
                }
                ImGui::PopID();
            }
            changed |= DrawControls(node);
            if (def && !def->outputs.empty()) ImGui::TextWrapped("%s", def->outputs.c_str());
            // A node that others read cannot go away under them.
            bool read = recipe["height"].S() == id || recipe["height"]["node"].S() == id;
            for (const auto& n : nodes.Elements()) for (const auto& in : n["inputs"].Elements()) read |= in.S() == id;
            for (const auto& [key, o] : recipe["outputs"].Items()) read |= o.S() == id || o["node"].S() == id;
            ImGui::BeginDisabled(read);
            if (ImGui::SmallButton("Supprimer")) remove = (int)i;
            ImGui::EndDisabled();
            ImGui::TreePop();
        }
        ImGui::PopID();
    }
    if (remove >= 0) {
        Json kept = Json::Array();
        for (size_t i = 0; i < nodes.Size(); ++i) if ((int)i != remove) kept.Push(nodes.At(i));
        nodes = std::move(kept);
        changed = true;
    }
    if (nodes.Size() < kMaxNodes && ImGui::SmallButton("+ Nœud")) ImGui::OpenPopup("##addnode");
    if (ImGui::BeginPopup("##addnode")) {
        static std::string filter;
        ImGui::InputTextWithHint("##filter", "Rechercher...", &filter);
        ImGui::BeginChild("##list", ImVec2(ImGui::GetFontSize() * 22, ImGui::GetFontSize() * 18));
        for (const auto& e : Effects().All()) {
            const bool surface = e->category == "Surfaces PBR";
            if (e->id.empty() || e->blend || (filter.empty() ? !surface : Lower(Tr(e->name) + " " + e->id).find(Lower(filter)) == std::string::npos)) continue;
            if (!ImGui::Selectable((e->name + "##" + e->id).c_str())) continue;
            Json node = Json::Object();
            std::string base = e->id.rfind("sx_", 0) == 0 ? e->id.substr(3) : e->id, id = base;
            auto taken = [&](const std::string& name) { return std::ranges::any_of(nodes.Elements(), [&](const Json& n) { return n["id"].S() == name; }); };
            for (int k = 2; taken(id); ++k) id = base + std::to_string(k);
            node["id"] = id;
            node["effect"] = e->id;
            const std::string last = nodes.Size() ? nodes.At(nodes.Size() - 1)["id"].S() : "";
            for (const auto& in : e->inputs) node["inputs"].Push(Optional(in) ? "" : last);
            if (!last.empty() || e->inputs.empty()) { nodes.Push(node); changed = true; }
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndChild();
        ImGui::EndPopup();
    }
    return changed;
}

bool DrawOutputs(Json& graph) {
    static const char* labels[] = {"Couleur de base", "Rugosité", "Métal", "Normale", "Émissif", "Occlusion (AO)", "Hauteur", "Opacité",
                                   "Utilisateur 1", "Utilisateur 2", "Utilisateur 3", "Utilisateur 4"};
    const Json& recipe = graph;
    const Json nodes = recipe["nodes"];
    bool changed = false;
    for (size_t c = 0; c < std::size(labels); ++c) {
        const char* key = kChannelKeys[c];
        const Json now = recipe["outputs"][key];
        Output out;
        const bool set = recipe["outputs"].Has(key) && ReadOutput(now, (C)c, out).empty();
        ImGui::PushID((int)c);
        // Only these six have a value drawn from the height, the others are simply not written.
        const char* unset = (C)c == C::Emissive || (C)c == C::Opacity || (C)c >= C::User0 ? "Aucune" : "Selon le relief";
        std::string shown = !set ? unset : out.constant ? "Constante" : out.node;
        bool edit = false;
        if (ImGui::BeginCombo(labels[c], shown.c_str())) {
            if (ImGui::Selectable(unset, !set) && set) { graph["outputs"].Erase(key); changed = true; }
            if (ImGui::Selectable("Constante", set && out.constant)) { out = {}; out.constant = true; out.value = {.5f, .5f, .5f, 1}; edit = true; }
            for (const auto& n : nodes.Elements())
                if (ImGui::Selectable(n["id"].S().c_str(), set && !out.constant && out.node == n["id"].S())) {
                    const bool color = IsColor((C)c) || (C)c == C::Normal;
                    if (!set || out.constant) { out = {}; out.component = color ? kColorComponent : 0; }
                    out.node = n["id"].S();
                    edit = true;
                }
            ImGui::EndCombo();
        }
        if (set && !changed) {
            ImGui::Indent();
            if (out.constant) edit |= IsColor((C)c) || (C)c == C::Normal ? ImGui::ColorEdit3("##value", &out.value.x, ImGuiColorEditFlags_Float) : ImGui::SliderFloat("##value", &out.value.x, 0, 1);
            else {
                edit |= ImGui::Combo("Composante", &out.component, "Rouge\0Vert\0Bleu\0Alpha\0Luminance\0Couleur\0");
                if (out.component != kColorComponent) {
                    edit |= ImGui::SliderFloat("Valeur à 0", &out.low, 0, 1);
                    edit |= ImGui::SliderFloat("Valeur à 1", &out.high, 0, 1);
                    edit |= ImGui::Checkbox("Inverser", &out.invert);
                }
            }
            ImGui::Unindent();
        }
        if (edit) {
            Json j;
            if (!out.constant) {
                j = Json::Object();
                j["node"] = out.node;
                j["component"] = kComponentKeys[out.component];
                if (out.low != 0) j["low"] = std::clamp(out.low, 0.f, 1.f);
                if (out.high != 1) j["high"] = std::clamp(out.high, 0.f, 1.f);
                if (out.invert) j["invert"] = true;
            } else if (IsColor((C)c) || (C)c == C::Normal) for (float v : {out.value.x, out.value.y, out.value.z}) j.Push(std::clamp(v, 0.f, 64.f));
            else j = std::clamp(out.value.x, 0.f, 1.f);
            graph["outputs"][key] = j;
            changed = true;
        }
        ImGui::PopID();
    }
    return changed;
}

}  // namespace

bool DrawRecipe(Json& graph, float) {
    bool changed = false;
    bool physical = graph.Has("depthMm");
    if (ImGui::Checkbox("Relief en millimètres", &physical)) {
        if (physical) graph["depthMm"] = 10;
        else graph.Erase("depthMm");
        changed = true;
    }
    if (physical) {
        float depth = graph["depthMm"].F(10);
        if (ImGui::SliderFloat("Profondeur (mm)", &depth, .05f, 500, "%.2f", ImGuiSliderFlags_Logarithmic)) { graph["depthMm"] = std::clamp(depth, .01f, 100000.f); changed = true; }
    }
    if (ImGui::TreeNodeEx("Nœuds", ImGuiTreeNodeFlags_DefaultOpen)) { changed |= DrawNodes(graph); ImGui::TreePop(); }
    const Json& recipe = graph;
    if (recipe.Has("height") || !recipe["outputs"].Has("height")) {
        std::string source = recipe["height"].IsObject() ? recipe["height"]["node"].S() : recipe["height"].S();
        if (NodeCombo("Relief", recipe["nodes"], recipe["nodes"].Size(), source, false)) { graph["height"] = source; changed = true; }
    }
    if (ImGui::TreeNode("Canaux")) { changed |= DrawOutputs(graph); ImGui::TreePop(); }
    if (ImGui::TreeNode("Canaux tirés du relief")) {
        Json map = Json::Object();
        map["effect"] = "sx_height_pbr";
        map["params"] = recipe["pbr"].IsObject() ? recipe["pbr"] : Json::Object();
        if (DrawControls(map)) { graph["pbr"] = map["params"]; changed = true; }
        ImGui::TreePop();
    }
    return changed;
}

}  // namespace procedural
}  // namespace sx

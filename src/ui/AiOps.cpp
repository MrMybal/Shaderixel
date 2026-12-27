// Document operations used by the assistant, MCP, CLI and plugins.
#include "ui/App.h"
#include "ui/AiSchema.h"
#include "ui/EffectExport.h"
#include "doc/GraphTypes.h"
#include "doc/HlslImport.h"
#include "io/ImageWrite.h"
#include "doc/EffectGraph.h"
#include "gpu/ShaderSystem.h"

#include <stb_image.h>
#include <stb_image_write.h>

#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

namespace sx {

Json DocumentationRuntimeCatalog();  // live node definitions shared with the manual

namespace {
using ai::Schema;
using ai::T;
const char* kBlendKeys[] = {"normal", "multiply", "screen", "overlay", "linear_dodge", "subtract", "darken", "lighten", "difference",
                            "color_dodge", "color_burn", "hard_light", "soft_light", "dissolve", "linear_burn", "vivid_light",
                            "linear_light", "pin_light", "hard_mix", "exclusion", "divide", "hue", "saturation", "color",
                            "luminosity", "darker_color", "lighter_color", "erase"};
constexpr const char* kKindKeys[] = {"pixel", "fill", "adjustment", "group", "text", "shape", "smart"};
constexpr const char* kNodeKinds[] = {"output", "surface", "effect", "blend", "split", "tool", "function", "subinput",
                                     "suboutput", "value", "math", "varget", "varset", "event", "action", "reroute"};
constexpr const char* kParamTypes[] = {"float", "int", "bool", "color", "float2", "enum", "curve", "lut", "float3", "float4"};
constexpr const char* kAddableNodes[] = {"surface", "effect", "blend", "split", "tool", "value", "math",
                                        "varget", "varset", "event", "action", "reroute"};

Json AddableNodeSchema() {
    Json field = T("string");
    for (const char* kind : kAddableNodes) field["enum"].Push(kind);
    return field;
}

template<size_t N, typename Kind>
const char* KindName(const char* const (&names)[N], Kind kind) {
    return size_t(kind) < N ? names[size_t(kind)] : "unknown";
}

int BlendFromKey(const std::string& k) {
    for (int i = 0; i < (int)BlendMode::Count; ++i) if (k == kBlendKeys[i]) return i;
    if (k == "add") return (int)BlendMode::LinearDodge;
    return -1;
}

Json Arr(std::initializer_list<float> v) {
    Json a = Json::Array();
    for (float x : v) a.Push(x);
    return a;
}

// The document reader tolerates incomplete data. Reject malformed automation
// arguments before an edit is opened instead of silently substituting zeros.
bool ReadGraphValue(const Json& j, Value& v) {
    v = ValueFromJson(j);
    if (!PinIsValue(v.type)) return false;
    auto number = [](const Json& x) {
        return (x.GetType() == Json::Type::Number || x.GetType() == Json::Type::Bool) && std::isfinite(x.F());
    };
    auto valid = [&](const Json& x) {
        if (PinIsText(v.type)) return x.GetType() == Json::Type::String;
        const size_t count = v.type == PinType::Vec2 ? 2 : v.type == PinType::Color ? 3 : 1;
        if (!x.IsArray()) return !v.array && count == 1 && number(x);
        return x.Size() >= (v.array ? 4 : count) && x.Size() <= 4 && std::ranges::all_of(x.Elements(), number);
    };
    if (v.array) return j["items"].IsArray() && std::ranges::all_of(j["items"].Elements(), valid);
    return valid(j[PinIsText(v.type) ? "s" : "f"]);
}

Json ParamValueJson(const ParamDef& p, const float4& v) {
    switch (p.type) {
        case ParamType::Color: return Arr({LinearToSrgb(v.x), LinearToSrgb(v.y), LinearToSrgb(v.z), v.w});
        case ParamType::Float2: return Arr({v.x, v.y});
        case ParamType::Float3: return Arr({v.x, v.y, v.z});
        case ParamType::Float4: return Arr({v.x, v.y, v.z, v.w});
        case ParamType::Bool: return Json(v.x > 0.5f);
        case ParamType::Curve: return Json("curve");
        case ParamType::Lut: return Json("lut");
        default: return Json(v.x);
    }
}

bool ApplyParamValue(const ParamDef& p, const Json& j, float4& v) {
    switch (p.type) {
        case ParamType::Color: {
            if (!j.IsArray() || j.Size() < 3) return false;
            v = {SrgbToLinear(j.At(0).F()), SrgbToLinear(j.At(1).F()), SrgbToLinear(j.At(2).F()), j.Size() > 3 ? j.At(3).F(1) : 1.0f};
            return true;
        }
        case ParamType::Float2:
        case ParamType::Float3:
        case ParamType::Float4:
            if (!j.IsArray() || j.Size() < 2) return false;
            for (size_t k = 0; k < j.Size() && k < 4; ++k) v[(int)k] = j.At(k).F();
            return true;
        case ParamType::Enum:
            if (j.GetType() == Json::Type::String) {
                for (size_t i = 0; i < p.enumItems.size(); ++i) if (p.enumItems[i] == j.S()) { v.x = (float)i; return true; }
                return false;
            }
            v.x = j.F();
            return true;
        case ParamType::Curve:
        case ParamType::Lut: return false;
        default: v.x = j.F(); return true;
    }
}

Json EffectJson(const EffectInstance& fx, const std::vector<float4>& values) {
    Json o = Json::Object();
    auto def = fx.Def();
    o["effect"] = fx.effectId.empty() ? (fx.graph.empty() ? "custom" : "graph") : fx.effectId;
    if (def) o["name"] = def->name;
    o["enabled"] = fx.enabled;
    Json params = Json::Object();
    if (def)
        for (size_t i = 0; i < def->params.size(); ++i) params[def->params[i].id] = ParamValueJson(def->params[i], i < values.size() ? values[i] : def->params[i].def);
    o["params"] = params;
    return o;
}

Json EffectJson(const EffectInstance& fx) { return EffectJson(fx, fx.params); }

std::string ApplyParams(EffectInstance& fx, const Json& params) {
    auto def = fx.Def();
    if (!def || !params.IsObject()) return "";
    if (fx.params.size() < def->params.size()) fx.params.resize(def->params.size());
    std::string unknown;
    for (auto& [k, v] : params.Items()) {
        bool found = false;
        for (size_t i = 0; i < def->params.size(); ++i)
            if (def->params[i].id == k || def->params[i].label == k) {
                found = ApplyParamValue(def->params[i], v, fx.params[i]);
                break;
            }
        if (!found) unknown += (unknown.empty() ? "" : ", ") + k;
    }
    return unknown;
}

Json LayerJson(const Layer& l) {
    Json o = Json::Object();
    o["id"] = l.id;
    o["name"] = l.name;
    o["kind"] = KindName(kKindKeys, l.kind);
    o["visible"] = l.visible;
    o["opacity"] = l.opacity;
    o["blend"] = l.kind == LayerKind::Group && l.passThrough ? "pass_through" : kBlendKeys[(int)l.blend];
    if (l.parent) o["parent"] = l.parent;
    if (l.clipped) o["clipped"] = true;
    if (l.locked) o["locked"] = true;
    if (l.mask) o["mask"] = true;
    if (l.kind == LayerKind::Fill || l.kind == LayerKind::Adjustment) o["effect"] = EffectJson(l.effect);
    if (!l.filters.empty()) {
        Json f = Json::Array();
        for (auto& x : l.filters) f.Push(EffectJson(x));
        o["filters"] = f;
    }
    if (l.kind == LayerKind::Text) {
        Json t = Json::Object();
        t["content"] = l.text.content;
        t["size"] = l.text.size;
        t["color"] = Arr({l.text.color.x, l.text.color.y, l.text.color.z, l.text.color.w});
        t["x"] = l.text.pos.x;
        t["y"] = l.text.pos.y;
        t["align"] = l.text.align;
        t["font"] = l.text.font;
        o["text"] = t;
    }
    if (l.kind == LayerKind::Shape) {
        Json s = Json::Object();
        s["type"] = l.shape.type;
        s["rect"] = Arr({l.shape.rect.x, l.shape.rect.y, l.shape.rect.z, l.shape.rect.w});
        o["shape"] = s;
    }
    return o;
}

Json ColorT(const char* desc) {
    Json j = Json::Object();
    j["type"] = "array";
    j["items"] = T("number");
    j["description"] = std::string(desc) + " [r, g, b, a] en sRGB 0..1";
    return j;
}

float4 ColorFrom(const Json& j, float4 def) {
    if (!j.IsArray() || j.Size() < 3) return def;
    return {j.At(0).F(), j.At(1).F(), j.At(2).F(), j.Size() > 3 ? j.At(3).F(1) : 1.0f};
}
}  // namespace

void App::RegisterAiOps() {
    auto need = [this](AiResult& err) -> DocView* {
        DocView* v = Active();
        if (!v) err = AiResult::Fail("NoDocument", "Aucun document ouvert dans Shaderixel");
        return v;
    };

    bridge.Register({"shaderixel.document_info", "Décrit le document actif : taille, mode, calques (ids, types, modes de fusion, effets et paramètres).",
                     Schema({}), false, {}, [this, need](const Json&, const std::string&) {
                         AiResult e;
                         DocView* v = need(e);
                         if (!v) return e;
                         Document& d = *v->doc;
                         Json j = Json::Object();
                         j["name"] = d.Name();
                         j["document"] = v->uid;
                         j["width"] = d.Width();
                         j["height"] = d.Height();
                         j["mode"] = d.Mode() == DocMode::Layers ? "layers" : "nodes";
                         j["precision"] = d.GetPrecision() == Precision::Float32 ? "float32" : "half16";
                         j["activeLayer"] = d.S().activeLayer;
                         j["hasSelection"] = d.S().selection != 0;
                         Json layers = Json::Array();
                         for (int i = (int)d.S().layers.size() - 1; i >= 0; --i) layers.Push(LayerJson(d.S().layers[i]));
                         j["layers"] = layers;  // top first
                         j["blendModes"] = [] { Json a = Json::Array(); for (auto* k : kBlendKeys) a.Push(k); return a; }();
                         return AiResult::Ok(j);
                     }});

    bridge.Register({"shaderixel.effects_list", "Liste les effets disponibles. Filtrez par catégorie ou par identifiant/nom, avec offset et limit si nécessaire.",
                     Schema({{"category", T("string")}, {"query", T("string")}, {"offset", T("integer")}, {"limit", T("integer")}}),
                     false, {}, [](const Json& args, const std::string&) {
                         Json arr = Json::Array();
                         const auto category = args["category"].S();
                         const auto query = args["query"].S();
                         const auto offset = std::clamp(args["offset"].Num(), 0.0, static_cast<double>(Effects().All().size()));
                         const auto limit = std::clamp(args["limit"].Num(), 0.0, static_cast<double>(Effects().All().size()));
                         unsigned total = 0;
                         for (auto& e : Effects().All()) {
                             if ((!category.empty() && e->category != category) ||
                                 (!query.empty() && e->id.find(query) == std::string::npos && e->name.find(query) == std::string::npos)) continue;
                             if (total++ < offset || (limit > 0 && arr.Size() >= limit)) continue;
                             Json o = Json::Object();
                             o["id"] = e->id;
                             o["name"] = e->name;
                             o["category"] = e->category;
                             o["generator"] = e->inputs.empty();
                             if (!e->outputs.empty()) o["outputs"] = e->outputs;
                             Json ps = Json::Array();
                             for (auto& p : e->params) {
                                 Json q = Json::Object();
                                 q["id"] = p.id;
                                 q["label"] = p.label;
                                 q["type"] = KindName(kParamTypes, p.type);
                                 q["default"] = ParamValueJson(p, p.def);
                                 if (p.type == ParamType::Float || p.type == ParamType::Int) { q["min"] = p.min; q["max"] = p.max; }
                                 if (!p.enumItems.empty()) { Json it = Json::Array(); for (auto& s : p.enumItems) it.Push(s); q["items"] = it; }
                                 ps.Push(q);
                             }
                             o["params"] = ps;
                             arr.Push(o);
                         }
                         Json j = Json::Object();
                         j["effects"] = arr;
                         if (args.Has("offset") || args.Has("limit") || !category.empty() || !query.empty()) {
                             unsigned next = static_cast<unsigned>(offset) + static_cast<unsigned>(arr.Size());
                             j["total"] = total;
                             if (next < total) j["nextOffset"] = next;
                         }
                         return AiResult::Ok(j);
                     }});

    bridge.Register({"shaderixel.render", "Rend l’image composite en PNG. Depuis le chat, le CLI et MCP, le résultat est une ressource privée à lire par morceaux.",
                     Schema({{"file", T("string", "nom du fichier (défaut render.png)")}}), false, {},
                     [this, need](const Json& p, const std::string& workspace) {
                         AiResult e;
                         DocView* current = need(e);
                         if (!current) return e;
                         return WhenMaterialsReady(*current, [this, p, workspace](DocView& view) -> AiResult {
                         // While an effect still compiles the image would lack it: wait for the complete one.
                         auto render = [this](DocView& v) -> gpu::ReadbackPtr {
                             gpu::Texture* img = v.renderer.EvaluateComplete(*v.doc, *ctx);
                             return img && !v.renderer.AnyPending() ? v.renderer.ExportRGBA8(*ctx, img) : nullptr;
                         };
                         auto started = std::make_shared<gpu::ReadbackPtr>(render(view));
                         std::string name = p["file"].S("render.png");
                         if (name.find_first_of("/\\:") != std::string::npos) name = "render.png";
                         std::string dir = workspace.empty() ? PathUtf8(fs::temp_directory_path()) : workspace;
                         std::string path = PathUtf8((Utf8Path(dir) / Utf8Path(name)));
                         AiResult r;
                         r.done = false;
                         auto writing = std::make_shared<std::future<std::string>>();
                         const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(60);
                         r.poll = [this, uid = view.uid, render, started, limit, path, writing](AiResult& out) {
                             if (!*started) {
                                 DocView* v = nullptr;
                                 for (auto& d : docs) if (d->uid == uid) v = d.get();
                                 if (!v) { out = AiResult::Fail("NoDocument", "Le document a été fermé pendant le rendu"); return true; }
                                 *started = render(*v);
                                 if (!*started && std::chrono::steady_clock::now() > limit) {
                                     out = AiResult::Fail("NotReady", "Un effet ne finit pas de se compiler, réessayez");
                                     return true;
                                 }
                                 return false;
                             }
                             const gpu::ReadbackPtr rb = *started;
                             if (!rb->ready) return false;
                             if (!writing->valid())
                                 *writing = std::async(std::launch::async, [rb, path] { return WritePngFile(path, rb->data, rb->width, rb->height); });
                             if (writing->wait_for(std::chrono::seconds(0)) != std::future_status::ready) return false;
                             if (!writing->get().empty()) {
                                 out.errorCode = "WriteFailed";
                                 out.errorMessage = "écriture impossible : " + path;
                                 return true;
                             }
                             Json j = Json::Object();
                             j["file"] = path;
                             j["width"] = rb->width;
                             j["height"] = rb->height;
                             out.result = j;
                             return true;
                         };
                         return r;
                         });
                     }});

    bridge.Register({"shaderixel.document_new", "Crée un nouveau document.",
                     Schema({{"width", T("integer")}, {"height", T("integer")}, {"name", T("string")},
                             {"mode", T("string", "layers (défaut) ou nodes")}, {"background", T("string", "white, transparent ou black")}},
                            {"width", "height"}),
                     true, {}, [this](const Json& p, const std::string&) {
                         int w = std::clamp(p["width"].I(1024), 1, 16384), h = std::clamp(p["height"].I(1024), 1, 16384);
                         std::string bgs = p["background"].S("white");
                         NewDocument((u32)w, (u32)h, Precision::Half16, p["mode"].S("") == "nodes" ? DocMode::Nodes : DocMode::Layers,
                                     bgs == "transparent" ? 1 : bgs == "black" ? 2 : 0, p["name"].S("Document IA"));
                         Json j = Json::Object();
                         j["width"] = w;
                         j["height"] = h;
                         if (DocView* v = Active()) j["document"] = v->uid;
                         return AiResult::Ok(j);
                     }});

    bridge.Register({"shaderixel.layer_add",
                     "Ajoute un calque au-dessus du calque actif. kind: pixel, fill (générateur), adjustment (réglage), text, shape, group. "
                     "effect = id d'effet (voir effects_list), params = {id: valeur}.",
                     Schema({{"kind", T("string")}, {"name", T("string")}, {"effect", T("string")}, {"params", T("object")},
                             {"blend", T("string")}, {"opacity", T("number")},
                             {"text", T("object", "{content, size, color[r,g,b,a], x, y, align(0-2), font}")},
                             {"shape", T("object", "{type(0 rect,1 ellipse,2 line,3 polygon,4 star), rect[x0,y0,x1,y1], fill[...], stroke[...], strokeWidth, radius, sides}")}},
                            {"kind"}),
                     true, {}, [this, need](const Json& p, const std::string&) {
                         AiResult e;
                         DocView* v = need(e);
                         if (!v) return e;
                         Document& d = *v->doc;
                         if (d.Mode() != DocMode::Layers) return AiResult::Fail("Unsupported", "Document en mode nodal");
                         std::string kind = p["kind"].S("pixel");
                         Edit edit(d, v->history, "IA : ajouter un calque");
                         Id id = 0;
                         std::string unknown;
                         if (kind == "pixel") id = d.AddPixelLayer(p["name"].S("Calque IA")).id;
                         else if (kind == "group") {
                             Layer& l = d.AddPixelLayer("tmp");
                             Id pid = l.id;
                             Layer& g = d.GroupLayer(pid);
                             id = g.id;
                             d.RemoveLayer(pid);
                             if (Layer* gl = d.FindLayer(id)) gl->name = p["name"].S("Groupe IA");
                         } else if (kind == "fill" || kind == "adjustment") {
                             std::string eff = p["effect"].S("");
                             if (!Effects().Find(eff)) return AiResult::Fail("InvalidParameters", "effet inconnu : " + eff);
                             Layer& l = d.AddEffectLayer(kind == "fill" ? LayerKind::Fill : LayerKind::Adjustment, eff);
                             unknown = ApplyParams(l.effect, p["params"]);
                             if (p.Has("name")) l.name = p["name"].S();
                             id = l.id;
                         } else if (kind == "text") {
                             const Json& t = p["text"];
                             TextStyle s;
                             s.content = t["content"].S("Texte");
                             s.size = t["size"].F(72);
                             s.color = ColorFrom(t["color"], {0, 0, 0, 1});
                             s.pos = {t["x"].F(d.Width() * 0.1f), t["y"].F(d.Height() * 0.1f)};
                             s.align = t["align"].I(0);
                             s.font = t["font"].S("");
                             id = d.AddTextLayer(s).id;
                         } else if (kind == "shape") {
                             const Json& t = p["shape"];
                             ShapeStyle s;
                             s.type = t["type"].I(0);
                             s.rect = {d.Width() * 0.25f, d.Height() * 0.25f, d.Width() * 0.75f, d.Height() * 0.75f};
                             if (t["rect"].IsArray() && t["rect"].Size() == 4) s.rect = {t["rect"].At(0).F(), t["rect"].At(1).F(), t["rect"].At(2).F(), t["rect"].At(3).F()};
                             s.fill = ColorFrom(t["fill"], s.fill);
                             s.strokeOn = t.Has("stroke");
                             s.stroke = ColorFrom(t["stroke"], s.stroke);
                             s.strokeWidth = t["strokeWidth"].F(s.strokeWidth);
                             s.radius = t["radius"].F(s.radius);
                             s.sides = t["sides"].I(s.sides);
                             id = d.AddShapeLayer(s).id;
                         } else {
                             return AiResult::Fail("InvalidParameters", "kind inconnu : " + kind);
                         }
                         if (Layer* l = d.FindLayer(id)) {
                             if (p.Has("blend")) { int b = BlendFromKey(p["blend"].S("")); if (b >= 0) l->blend = (BlendMode)b; }
                             if (p.Has("opacity")) l->opacity = std::clamp(p["opacity"].F(1), 0.0f, 1.0f);
                             if (p.Has("name") && kind != "group") l->name = p["name"].S();
                         }
                         d.SyncGraph();
                         edit.Commit();
                         Json j = Json::Object();
                         j["id"] = id;
                         if (!unknown.empty()) j["warning"] = "paramètres inconnus : " + unknown;
                         return AiResult::Ok(j);
                     }});

    bridge.Register({"shaderixel.layer_update",
                     "Modifie un calque : name, visible, opacity, blend, clipped, params (de l'effet), text, shape, move (+1 monter / -1 descendre).",
                     Schema({{"id", T("integer")}, {"name", T("string")}, {"visible", T("boolean")}, {"opacity", T("number")},
                             {"blend", T("string")}, {"clipped", T("boolean")}, {"params", T("object")}, {"text", T("object")},
                             {"shape", T("object")}, {"move", T("integer")}},
                            {"id"}),
                     true, {}, [this, need](const Json& p, const std::string&) {
                         AiResult e;
                         DocView* v = need(e);
                         if (!v) return e;
                         Document& d = *v->doc;
                         Layer* l = d.FindLayer(p["id"].U());
                         if (!l) return AiResult::Fail("InvalidParameters", "calque introuvable");
                         Edit edit(d, v->history, "IA : modifier le calque");
                         std::string unknown;
                         if (p.Has("name")) l->name = p["name"].S();
                         if (p.Has("visible")) l->visible = p["visible"].B();
                         if (p.Has("opacity")) l->opacity = std::clamp(p["opacity"].F(1), 0.0f, 1.0f);
                         if (p.Has("clipped")) l->clipped = p["clipped"].B();
                         if (p.Has("blend")) {
                             std::string b = p["blend"].S("");
                             if (b == "pass_through" && l->kind == LayerKind::Group) l->passThrough = true;
                             else if (int bi = BlendFromKey(b); bi >= 0) { l->blend = (BlendMode)bi; l->passThrough = false; }
                         }
                         if (p.Has("params")) unknown = ApplyParams(l->effect, p["params"]);
                         if (p.Has("text") && l->kind == LayerKind::Text) {
                             const Json& t = p["text"];
                             if (t.Has("content")) l->text.content = t["content"].S();
                             if (t.Has("size")) l->text.size = t["size"].F();
                             if (t.Has("color")) l->text.color = ColorFrom(t["color"], l->text.color);
                             if (t.Has("x")) l->text.pos.x = t["x"].F();
                             if (t.Has("y")) l->text.pos.y = t["y"].F();
                             if (t.Has("align")) l->text.align = t["align"].I();
                             if (t.Has("font")) l->text.font = t["font"].S();
                         }
                         if (p.Has("shape") && l->kind == LayerKind::Shape) {
                             const Json& t = p["shape"];
                             if (t["rect"].IsArray() && t["rect"].Size() == 4) l->shape.rect = {t["rect"].At(0).F(), t["rect"].At(1).F(), t["rect"].At(2).F(), t["rect"].At(3).F()};
                             if (t.Has("fill")) l->shape.fill = ColorFrom(t["fill"], l->shape.fill);
                             if (t.Has("stroke")) { l->shape.stroke = ColorFrom(t["stroke"], l->shape.stroke); l->shape.strokeOn = true; }
                             if (t.Has("strokeWidth")) l->shape.strokeWidth = t["strokeWidth"].F();
                             if (t.Has("type")) l->shape.type = t["type"].I();
                         }
                         Id lid = l->id;
                         if (p.Has("move")) d.MoveLayerSibling(lid, p["move"].I() > 0 ? 1 : -1);
                         d.SyncGraph();
                         edit.Commit();
                         Json j = Json::Object();
                         j["id"] = lid;
                         if (!unknown.empty()) j["warning"] = "paramètres inconnus : " + unknown;
                         return AiResult::Ok(j);
                     }});

    bridge.Register({"shaderixel.layer_delete", "Supprime un calque (et son contenu s'il s'agit d'un groupe).", Schema({{"id", T("integer")}}, {"id"}), true, {},
                     [this, need](const Json& p, const std::string&) {
                         AiResult e;
                         DocView* v = need(e);
                         if (!v) return e;
                         Document& d = *v->doc;
                         if (!d.FindLayer(p["id"].U())) return AiResult::Fail("InvalidParameters", "calque introuvable");
                         Edit edit(d, v->history, "IA : supprimer le calque");
                         d.RemoveLayer(p["id"].U());
                         edit.Commit();
                         return AiResult::Ok(Json::Object());
                     }});

    bridge.Register({"shaderixel.filter_add", "Ajoute un filtre non destructif (effet ou style de calque) à un calque.",
                     Schema({{"layer", T("integer")}, {"effect", T("string")}, {"params", T("object")}}, {"layer", "effect"}), true, {},
                     [this, need](const Json& p, const std::string&) {
                         AiResult e;
                         DocView* v = need(e);
                         if (!v) return e;
                         Document& d = *v->doc;
                         Layer* l = d.FindLayer(p["layer"].U());
                         if (!l) return AiResult::Fail("InvalidParameters", "calque introuvable");
                         auto def = Effects().Find(p["effect"].S(""));
                         if (!def) return AiResult::Fail("InvalidParameters", "effet inconnu");
                         Edit edit(d, v->history, "IA : filtre");
                         EffectInstance fx;
                         fx.effectId = def->id;
                         fx.params = def->DefaultParams();
                         std::string unknown = ApplyParams(fx, p["params"]);
                         if ((int)l->filters.size() >= kMaxLayerFilters) return AiResult::Fail("InvalidArgument", "Ce calque a déjà le maximum de filtres");
                         l->filters.push_back(fx);
                         d.SyncGraph();
                         edit.Commit();
                         Json j = Json::Object();
                         j["index"] = (int)l->filters.size() - 1;
                         if (!unknown.empty()) j["warning"] = "paramètres inconnus : " + unknown;
                         return AiResult::Ok(j);
                     }});

    bridge.Register({"shaderixel.effect_set_code",
                     "Remplace l'effet d'un calque de réglage/remplissage par du code HLSL/Slang personnalisé "
                     "(format : //@name, //@param id type défaut min max \"Label\", puis float4 Effect(EffectContext ctx)).",
                     Schema({{"layer", T("integer")}, {"code", T("string")}}, {"layer", "code"}), true, {},
                     [this, need](const Json& p, const std::string&) {
                         AiResult e;
                         DocView* v = need(e);
                         if (!v) return e;
                         Document& d = *v->doc;
                         Layer* l = d.FindLayer(p["layer"].U());
                         if (!l || (l->kind != LayerKind::Fill && l->kind != LayerKind::Adjustment)) return AiResult::Fail("InvalidParameters", "calque de réglage ou de remplissage requis");
                         Edit edit(d, v->history, "IA : code d'effet");
                         auto old = l->effect.Def();
                         l->effect.customCode = p["code"].S("");
                         l->effect.graph.clear();
                         l->effect.effectId.clear();
                         l->effect.SyncParams(old);
                         d.SyncGraph();
                         edit.Commit();
                         auto def = l->effect.Def();
                         Json j = Json::Object();
                         j["name"] = def ? def->name : "";
                         if (def && !def->error.empty()) j["metadataError"] = def->error;
                         j["note"] = "La compilation GPU est asynchrone : relisez document_info / shaderixel.shader_errors.";
                         return AiResult::Ok(j);
                     }});

    bridge.Register({"shaderixel.shader_errors", "Erreurs de compilation des shaders (effets personnalisés compris).", Schema({}), false, {},
                     [](const Json&, const std::string&) {
                         Json arr = Json::Array();
                         for (auto& f : gpu::Shaders().FailedPrograms()) {
                             Json o = Json::Object();
                             o["name"] = f->name;
                             o["errors"] = f->errors;
                             arr.Push(o);
                         }
                         Json j = Json::Object();
                         j["failed"] = arr;
                         return AiResult::Ok(j);
                     }});

    bridge.Register({"shaderixel.image_import", "Importe une image (PNG, JPG, PSD, HDR...) comme nouveau calque.",
                     Schema({{"path", T("string")}}, {"path"}), true, {"path"}, [this, need](const Json& p, const std::string&) {
                         AiResult e;
                         DocView* v = need(e);
                         std::string path = p["path"].S("");
                         if (!fs::exists(Utf8Path(path))) return AiResult::Fail("InvalidParameters", "fichier introuvable");
                         OpenImage(path, v != nullptr);
                         Json j = Json::Object();
                         if (DocView* nv = Active()) j["activeLayer"] = nv->doc->S().activeLayer;
                         return AiResult::Ok(j);
                     }});

    bridge.Register({"shaderixel.select", "Sélection : shape = rect, ellipse, all, none ; rect [x0,y0,x1,y1] ; mode replace/add/subtract/intersect ; feather (px).",
                     Schema({{"shape", T("string")}, {"rect", T("array")}, {"mode", T("string")}, {"feather", T("number")}}, {"shape"}), true, {},
                     [this, need](const Json& p, const std::string&) {
                         AiResult e;
                         DocView* v = need(e);
                         if (!v) return e;
                         Document& d = *v->doc;
                         std::string s = p["shape"].S("rect");
                         std::string m = p["mode"].S("replace");
                         SelMode mode = m == "add" ? SelMode::Add : m == "subtract" ? SelMode::Subtract : m == "intersect" ? SelMode::Intersect : SelMode::Replace;
                         if (s == "none") { v->renderer.Deselect(d, v->history); return AiResult::Ok(Json::Object()); }
                         float4 r = {0, 0, (float)d.Width(), (float)d.Height()};
                         if (p["rect"].IsArray() && p["rect"].Size() == 4) r = {p["rect"].At(0).F(), p["rect"].At(1).F(), p["rect"].At(2).F(), p["rect"].At(3).F()};
                         SelShape shape = s == "ellipse" ? SelShape::Ellipse : s == "all" ? SelShape::All : SelShape::Rect;
                         v->renderer.SelectShape(d, *ctx, v->history, shape, r, mode, true, p["feather"].F(0), "IA : sélection");
                         return AiResult::Ok(Json::Object());
                     }});

    bridge.Register({"shaderixel.fill", "Remplit la sélection (ou tout le calque) du calque de pixels actif ou désigné avec une couleur.",
                     Schema({{"color", ColorT("couleur")}, {"layer", T("integer")}, {"opacity", T("number")}}, {"color"}), true, {},
                     [this, need](const Json& p, const std::string&) {
                         AiResult e;
                         DocView* v = need(e);
                         if (!v) return e;
                         Document& d = *v->doc;
                         if (p.Has("layer")) { d.S().activeLayer = p["layer"].U(); d.S().editMask = false; }
                         Id target = d.PaintTarget();
                         if (!target) return AiResult::Fail("InvalidParameters", "le calque actif n'est pas un calque de pixels");
                         v->renderer.FillSelection(d, *ctx, &v->history, target, 0, LinearColor(ColorFrom(p["color"], {0, 0, 0, 1})), p["opacity"].F(1), "IA : remplir");
                         return AiResult::Ok(Json::Object());
                     }});

    bridge.Register({"shaderixel.paint_stroke", "Peint un trait au pinceau sur le calque de pixels actif (ou `layer`). points = [[x, y, pression?], ...].",
                     Schema({{"points", T("array")}, {"layer", T("integer")}, {"size", T("number")}, {"hardness", T("number")},
                             {"color", ColorT("couleur")}, {"opacity", T("number")}, {"erase", T("boolean")}},
                            {"points"}),
                     true, {}, [this, need](const Json& p, const std::string&) {
                         AiResult e;
                         DocView* v = need(e);
                         if (!v) return e;
                         Document& d = *v->doc;
                         if (p.Has("layer")) { d.S().activeLayer = p["layer"].U(); d.S().editMask = false; }
                         Id target = d.PaintTarget();
                         if (!target) return AiResult::Fail("InvalidParameters", "le calque actif n'est pas un calque de pixels");
                         BrushSettings b = brush;
                         b.size = p["size"].F(20);
                         b.hardness = p["hardness"].F(0.8f);
                         b.opacity = p["opacity"].F(1);
                         std::vector<Dab> dabs;
                         const auto& pts = p["points"].Elements();
                         for (size_t i = 0; i < pts.size(); ++i) {
                             if (!pts[i].IsArray() || pts[i].Size() < 2) continue;
                             float2 a{pts[i].At(0).F(), pts[i].At(1).F()};
                             float pa = pts[i].Size() > 2 ? pts[i].At(2).F(1) : 1.0f;
                             if (i + 1 < pts.size() && pts[i + 1].IsArray() && pts[i + 1].Size() >= 2) {
                                 float2 c{pts[i + 1].At(0).F(), pts[i + 1].At(1).F()};
                                 float pc = pts[i + 1].Size() > 2 ? pts[i + 1].At(2).F(1) : 1.0f;
                                 const float len = Length(c - a), step = std::max(1.0f, b.size * 0.1f);
                                 // (counted: adding the step to a far larger distance would never end)
                                 if (!(len < 1e6f)) return AiResult::Fail("InvalidParameters", "point hors limites");
                                 const int count = (int)std::ceil(len / step);
                                 for (int n = 0; n < count; ++n) {
                                     const float k = n * step / std::max(len, 1e-4f);
                                     float pr = pa + (pc - pa) * k;
                                     dabs.push_back({a.x + (c.x - a.x) * k, a.y + (c.y - a.y) * k, b.size * 0.5f * pr, 1.0f});
                                 }
                             } else {
                                 dabs.push_back({a.x, a.y, b.size * 0.5f * pa, 1.0f});
                             }
                         }
                         if (dabs.empty()) return AiResult::Fail("InvalidParameters", "aucun point");
                         if (!v->renderer.BeginStroke(d, *ctx, target)) return AiResult::Fail("NotReady", "pinceau indisponible, réessayez");
                         v->renderer.StrokeDabs(d, *ctx, dabs, b, LinearColor(ColorFrom(p["color"], fg)), p["erase"].B(false));
                         v->renderer.EndStroke(d, *ctx, v->history, "IA : pinceau");
                         Json j = Json::Object();
                         j["dabs"] = (int)dabs.size();
                         return AiResult::Ok(j);
                     }});

    bridge.Register({"shaderixel.undo", "Annule la dernière opération.", Schema({}), true, {}, [this](const Json&, const std::string&) {
                         Undo();
                         return AiResult::Ok(Json::Object());
                     }});
    bridge.Register({"shaderixel.redo", "Rétablit la dernière opération annulée.", Schema({}), true, {}, [this](const Json&, const std::string&) {
                         Redo();
                         return AiResult::Ok(Json::Object());
                     }});

    bridge.Register({"shaderixel.history_group",
                     "Regroupe les modifications suivantes en une seule étape d'annulation : action = begin, puis les opérations, puis end. Un groupe oublié se referme après deux minutes sans appel.",
                     Schema({{"action", T("string")}}, {"action"}), true, {}, [this, need](const Json& p, const std::string&) {
                         AiResult e;
                         DocView* v = need(e);
                         if (!v) return e;
                         const std::string a = p["action"].S("");
                         Json j = Json::Object();
                         if (a == "begin") v->history.BeginExternalGroup();
                         else if (a == "end") {
                             if (!v->history.EndExternalGroup()) j["warning"] = "Aucun groupe ouvert (déjà fermé, ou refermé après deux minutes sans appel)";
                         } else return AiResult::Fail("InvalidParameters", "action : begin ou end");
                         return AiResult::Ok(j);
                     }});

    bridge.Register({"shaderixel.document_save", "Enregistre le document (.sxl, .sx3d) ou exporte une image (.png, .jpg) au chemin donné. "
                     "compact laisse de côté les pixels des matières procédurales non repeintes : le fichier garde leur recette, recalculée à l’ouverture.",
                     Schema({{"path", T("string")}, {"overwrite", T("boolean", "Confirme le remplacement d’un fichier existant")}, {"compact", T("boolean")}}, {"path"}), true, {}, [this, need](const Json& p, const std::string&) {
                         AiResult e;
                         DocView* v = need(e);
                         if (!v) return e;
                         std::string path = p["path"].S("");
                         std::string ext = PathUtf8(Utf8Path(path).extension());
                         for (auto& c : ext) c = (char)tolower((unsigned char)c);
                         auto completion = std::make_shared<std::optional<std::string>>();
                         const auto noteResult = [completion](std::string error) { *completion = std::move(error); };
                         if (ext == ".sx3d" && v->doc->kind != 1)
                             return AiResult::Fail("InvalidParameters", "Le format SX3D nécessite un projet Paint 3D");
                         if (ext == ".sxl" || ext == ".sx3d") SaveDocument(*v, path, false, noteResult, p["compact"].B());
                         else if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".tif" || ext == ".tiff" || ext == ".tga" || ext == ".bmp")
                             ExportImage(path, v, noteResult);
                         else return AiResult::Fail("InvalidParameters", "extension non supportée");
                         AiResult result;
                         result.done = false;
                         result.poll = [completion, path](AiResult& out) {
                             if (!*completion) return false;
                             if (!completion->value().empty()) {
                                 out.errorCode = "WriteFailed";
                                 out.errorMessage = completion->value();
                             } else {
                                 out.result["path"] = path;
                                 out.result["note"] = "Fichier enregistré";
                             }
                             return true;
                         };
                         return result;
                     }});

    // ------------------------------------------------------------------ node graph (node mode)

    auto nodeJson = [](const Graph& graph, const Node& n) {
        Json o = Json::Object();
        o["id"] = n.id;
        o["kind"] = KindName(kNodeKinds, n.kind);
        o["name"] = n.name;
        o["pos"] = Arr({n.pos.x, n.pos.y});
        if (!n.op.empty()) o["op"] = n.op;
        if (n.kind == NodeKind::Tool) o["op"] = n.tool;
        if (n.kind == NodeKind::Value) o["value"] = ValueToJson(n.value);
        if (n.kind == NodeKind::VarGet || n.kind == NodeKind::VarSet)
            if (const auto* var = graph.Var(n.op)) o["value"] = ValueToJson(var->value);
        std::vector<PinDesc> ins, outs;
        NodeSignature(n, &ins, &outs);
        const auto def = n.kind == NodeKind::Effect ? n.fx.Def() : nullptr;
        auto describe = [&](const std::vector<PinDesc>& pins, bool input) {
            Json result = Json::Array();
            for (size_t i = 0; i < pins.size(); ++i) {
                Json pin = Json::Object();
                pin["index"] = int(i);
                pin["name"] = pins[i].name;
                pin["type"] = PinTypeLabel(pins[i].type);
                pin["array"] = pins[i].array;
                if (input) {
                    if (def && i >= def->inputs.size()) {
                        const auto param = n.paramPins[i - def->inputs.size()];
                        pin["param"] = def->params[param].id;
                    }
                    const Id from = i < n.inputs.size() ? n.inputs[i] : 0;
                    pin["from"] = from;
                    const u8 channel = InputChannel(n, i);
                    if (const Node* src = from ? graph.Find(from) : nullptr)
                        pin["output"] = NodeOutputPortOf(*src, channel);
                    if (LinkChannel(channel)) pin["channel"] = int(LinkChannel(channel));
                    for (const auto& extra : n.execLinks) {
                        if (extra.pin != int(i)) continue;
                        Json link = Json::Object();
                        link["from"] = extra.src;
                        link["output"] = LinkPort(extra.channel);
                        pin["additionalLinks"].Push(link);
                    }
                    if (PinIsValue(pins[i].type)) pin["value"] = ValueToJson(NodePinDefault(n, int(i)));
                }
                result.Push(std::move(pin));
            }
            return result;
        };
        o["inputs"] = describe(ins, true);
        o["outputs"] = describe(outs, false);
        if (n.bypass) o["bypass"] = true;
        if (n.kind == NodeKind::Effect) o["effect"] = EffectJson(n.fx);
        if (n.kind == NodeKind::Blend) {
            o["blend"] = kBlendKeys[(int)n.blend];
            o["opacity"] = n.opacity;
        }
        return o;
    };
    auto needNodes = [this, need](AiResult& err) -> DocView* {
        DocView* v = need(err);
        if (v && v->doc->Mode() != DocMode::Nodes) {
            err = AiResult::Fail("WrongMode", "Document en mode calques : le graphe est généré depuis les calques (créez un document en mode nodal)");
            return nullptr;
        }
        return v;
    };

    bridge.Register({"shaderixel.graph_catalog",
                     "Catalogue des nœuds, calculs, actions et opérations de shader. Filtre par famille et identifiant. "
                     "En famille nodes, creatable indique si node_add accepte kind. Les broches sont ordonnées à partir de zéro.",
                     Schema({{"family", ai::Enum({"nodes", "math", "execution", "shader"})}, {"id", T("string")}}, {"family"}),
                     false, {}, [](const Json& p, const std::string&) {
                         static const auto catalog = DocumentationRuntimeCatalog();
                         auto family = p["family"].S();
                         if (!catalog.Has(family)) return AiResult::Fail("InvalidParameters", "Famille inconnue");
                         Json j = Json::Object();
                         j["family"] = family;
                         j["items"] = Json::Array();
                         for (const auto& item : catalog[family].Elements()) {
                             if (p.Has("id") && _stricmp(p["id"].S().c_str(), item["id"].S().c_str())) continue;
                             if (family == "nodes") {
                                 auto node = item;
                                 const auto id = item["id"].S();
                                 for (const char* kind : kNodeKinds)
                                     if (!_stricmp(id.c_str(), kind)) node["kind"] = kind;
                                 node["creatable"] = std::ranges::any_of(kAddableNodes, [&](const char* k) { return !_stricmp(id.c_str(), k); });
                                 j["items"].Push(std::move(node));
                             } else j["items"].Push(item);
                         }
                         return AiResult::Ok(j);
                     }});

    bridge.Register({"shaderixel.graph_info",
                     "Graphe du document en mode nodal : nœuds (id, type, nom, entrées reliées, effet et paramètres) et nœud de sortie.",
                     Schema({}), false, {}, [this, need, nodeJson](const Json&, const std::string&) {
                         AiResult e;
                         DocView* v = need(e);
                         if (!v) return e;
                         Document& d = *v->doc;
                         Json j = Json::Object();
                         j["mode"] = d.Mode() == DocMode::Layers ? "layers" : "nodes";
                         j["output"] = d.S().graph.output;
                         j["activeNode"] = d.S().activeNode;
                         Json nodes = Json::Array();
                         for (auto& n : d.S().graph.nodes) nodes.Push(nodeJson(d.S().graph, n));
                         j["nodes"] = nodes;
                         if (d.Mode() == DocMode::Layers) j["note"] = "graphe généré depuis les calques (lecture seule)";
                         return AiResult::Ok(j);
                     }});

    bridge.Register({"shaderixel.node_add",
                     "Ajoute un nœud en mode nodal. Pour effect, renseignez effect (id) ou code (HLSL). "
                     "Pour math et action, utilisez op de graph_catalog (math ou execution). Event et action ne lancent rien à la création. "
                     "Pour varget/varset, op nomme la variable, value initialise une nouvelle variable. Pour tool, op vaut bake, upscale ou comfyui.",
                     Schema({{"kind", AddableNodeSchema()},
                             {"effect", T("string")}, {"code", T("string")}, {"pos", T("array")}, {"params", T("object")},
                             {"name", T("string")}, {"op", T("string")}, {"value", T("object", "Ex. {type:'Float', f:0.5} ou {type:'Vec2', f:[1,2]}")}},
                            {"kind"}),
                     true, {}, [this, needNodes, nodeJson](const Json& p, const std::string&) {
                         AiResult e;
                         DocView* v = needNodes(e);
                         if (!v) return e;
                         Document& d = *v->doc;
                         std::string kind = p["kind"].S("");
                         float2 pos = {p["pos"].At(0).F(0), p["pos"].At(1).F(0)};
                         const auto op = p["op"].S();
                         if (kind == "math" && !FindMathOp(op)) return AiResult::Fail("InvalidParameters", "Calcul inconnu (graph_catalog, family=math)");
                         if (kind == "action" && !FindExecAction(op)) return AiResult::Fail("InvalidParameters", "Action inconnue (graph_catalog, family=execution)");
                         if (kind == "tool" && op != "bake" && op != "upscale" && op != "comfyui")
                             return AiResult::Fail("InvalidParameters", "Outil inconnu");
                         const bool variable = kind == "varget" || kind == "varset";
                         if (variable && op.empty()) return AiResult::Fail("InvalidParameters", "Nom de variable requis dans op");
                         const bool createVar = variable && !d.S().graph.Var(op);
                         if (variable && !createVar && p.Has("value"))
                             return AiResult::Fail("InvalidParameters", "Variable existante, utilisez node_update pour modifier sa valeur");
                         Value value;
                         if ((kind == "value" || createVar) && !ReadGraphValue(p["value"], value))
                             return AiResult::Fail("InvalidParameters", "Valeur typée invalide");
                         Edit edit(d, v->history, "IA : nœud");
                         Node* n = nullptr;
                         std::string warn;
                         if (kind == "effect") {
                             std::string code = p["code"].S("");
                             std::string id = p["effect"].S("");
                             if (code.empty() && !Effects().Find(id)) return AiResult::Fail("InvalidParameters", "effet inconnu (voir shaderixel.effects_list)");
                             n = &d.AddEffectNode(code.empty() ? id : "", code, pos);
                             warn = ApplyParams(n->fx, p["params"]);
                         } else if (kind == "surface") {
                             n = &d.AddNode(NodeKind::Surface, pos);
                         } else if (kind == "blend") {
                             n = &d.AddNode(NodeKind::Blend, pos);
                         } else if (kind == "split" || kind == "reroute") {
                             n = &d.AddNode(kind == "split" ? NodeKind::Split : NodeKind::Reroute, pos);
                         } else if (kind == "math") {
                             n = &AddTypedNode(d, NodeKind::Math, op, PinType::Float, false, pos);
                         } else if (kind == "tool") {
                             n = &d.AddToolNode(op, pos);
                         } else if (kind == "action" || kind == "event") {
                             n = &AddTypedNode(d, kind == "event" ? NodeKind::Event : NodeKind::Action, op, PinType::Exec, false, pos);
                         } else if (variable) {
                             n = &AddTypedNode(d, kind == "varget" ? NodeKind::VarGet : NodeKind::VarSet, op, value.type, value.array, pos);
                             if (createVar) d.S().graph.Var(op)->value = std::move(value);
                         } else if (kind == "value") {
                             n = &AddTypedNode(d, NodeKind::Value, "", value.type, value.array, pos);
                             n->value = std::move(value);
                         } else {
                             return AiResult::Fail("InvalidParameters", "Type de nœud inconnu");
                         }
                         if (!p["name"].S("").empty()) n->name = p["name"].S("");
                         Json j = nodeJson(d.S().graph, *n);
                         edit.Commit();
                         if (!warn.empty()) j["warning"] = "paramètres inconnus : " + warn;
                         return AiResult::Ok(j);
                     }});

    bridge.Register({"shaderixel.node_link",
                     "Relie la sortie `output` du nœud `from` à l'entrée `input` du nœud `to`. Indices à partir de zéro, from = 0 débranche. "
                     "Le nœud de sortie a une entrée (index 0).",
                     Schema({{"from", T("integer")}, {"to", T("integer")}, {"input", T("integer")}, {"output", ai::Range("integer", 0, 31)}}, {"from", "to"}), true, {},
                     [this, needNodes](const Json& p, const std::string&) {
                         AiResult e;
                         DocView* v = needNodes(e);
                         if (!v) return e;
                         Document& d = *v->doc;
                         Id from = p["from"].U(), to = p["to"].U();
                         int input = p["input"].I(0);
                         const Node* dst = d.S().graph.Find(to);
                         if (!dst) return AiResult::Fail("InvalidParameters", "nœud `to` introuvable");
                         if (input < 0 || input >= NodeInputCount(*dst)) return AiResult::Fail("InvalidParameters", "entrée hors limites");
                         const int output = p["output"].I();
                         const Node* src = from ? d.S().graph.Find(from) : nullptr;
                         if (from && (!src || output < 0 || output > 31 || output >= NodeOutputCount(*src)))
                             return AiResult::Fail("InvalidParameters", "source ou sortie introuvable");
                         Edit edit(d, v->history, "IA : liaison");
                         if (from == 0) d.Unlink(to, input);
                         else if (!d.Link(from, to, input, NodeOutputChannel(*src, output)))
                             return AiResult::Fail("InvalidParameters", "liaison impossible (broches incompatibles ou cycle)");
                         edit.Commit();
                         return AiResult::Ok(Json::Object());
                     }});

    bridge.Register({"shaderixel.node_update",
                     "Modifie un nœud, une variable partagée ou une entrée non reliée. Pour rendre un paramètre d'effet connectable, "
                     "indiquez paramPin (id du paramètre) puis lisez inputs. visible=false masque la broche débranchée.",
                     Schema({{"id", T("integer")}, {"name", T("string")}, {"params", T("object")}, {"blend", T("string")}, {"opacity", T("number")},
                             {"bypass", T("boolean")}, {"pos", T("array")}, {"input", T("integer", "Entrée non reliée à modifier avec value")},
                             {"value", T("object", "Valeur typée pour value, varget, varset ou une entrée non reliée, voir graph_info")},
                             {"paramPin", T("string")}, {"visible", T("boolean")}},
                            {"id"}),
                     true, {}, [this, needNodes, nodeJson](const Json& p, const std::string&) {
                         AiResult e;
                         DocView* v = needNodes(e);
                         if (!v) return e;
                         Document& d = *v->doc;
                         Node* n = d.S().graph.Find(p["id"].U());
                         if (!n) return AiResult::Fail("InvalidParameters", "nœud introuvable");
                         Value value;
                         auto* variable = (n->kind == NodeKind::VarGet || n->kind == NodeKind::VarSet) ? d.S().graph.Var(n->op) : nullptr;
                         int parameter = -1;
                         const bool visible = p["visible"].B(true);
                         if (p.Has("paramPin") || p.Has("visible")) {
                             if (n->kind != NodeKind::Effect || !p.Has("paramPin") || p.Has("input") || p.Has("value"))
                                 return AiResult::Fail("InvalidParameters", "Précisez paramPin sur un effet, sans input ni value");
                             AlignParamPins(*n);
                             auto def = n->fx.Def();
                             if (def) for (int k = 0; k < int(def->params.size()); ++k) {
                                 const auto& pd = def->params[k];
                                 if (pd.id == p["paramPin"].S() && pd.type != ParamType::Curve && pd.type != ParamType::Lut) parameter = k;
                             }
                             if (parameter < 0) return AiResult::Fail("InvalidParameters", "Paramètre absent ou non connectable");
                             if (!visible) {
                                 const auto it = std::find(n->paramPins.begin(), n->paramPins.end(), parameter);
                                 const auto slot = def->inputs.size() + (it - n->paramPins.begin());
                                 if (it != n->paramPins.end() && slot < n->inputs.size() && n->inputs[slot])
                                     return AiResult::Fail("InvalidParameters", "Débranchez la broche avant de la masquer");
                             }
                         }
                         const int pin = p["input"].I(-1);
                         if (p.Has("input") || p.Has("value")) {
                             if (!ReadGraphValue(p["value"], value)) return AiResult::Fail("InvalidParameters", "Valeur typée invalide");
                             if (p.Has("input")) {
                                 if (pin < 0 || pin >= NodeInputCount(*n) || (pin < int(n->inputs.size()) && n->inputs[pin]))
                                     return AiResult::Fail("InvalidParameters", "Entrée absente ou déjà reliée");
                                 auto desc = NodeInputPin(*n, pin);
                                 if (desc.type != value.type || desc.array != value.array)
                                     return AiResult::Fail("InvalidParameters", "Type incompatible avec cette entrée");
                             } else if ((!variable && n->kind != NodeKind::Value) || n->value.type != value.type || n->value.array != value.array) {
                                 return AiResult::Fail("InvalidParameters", "Valeur ou variable de même type attendue");
                             }
                         }
                         if (p.Has("blend") && BlendFromKey(p["blend"].S()) < 0)
                             return AiResult::Fail("InvalidParameters", "mode de fusion inconnu");
                         Edit edit(d, v->history, "IA : nœud");
                         std::string warn;
                         if (parameter >= 0) SetEffectParamPin(*n, parameter, visible);
                         if (p.Has("input")) NodeSetPinValue(*n, pin, value);
                         else if (p.Has("value") && variable) variable->value = std::move(value);
                         else if (p.Has("value")) n->value = std::move(value);
                         if (p.Has("name")) n->name = p["name"].S(n->name);
                         if (p.Has("params") && n->kind == NodeKind::Effect) warn = ApplyParams(n->fx, p["params"]);
                         if (p.Has("blend")) n->blend = (BlendMode)BlendFromKey(p["blend"].S());
                         if (p.Has("opacity")) n->opacity = std::clamp(p["opacity"].F(1), 0.0f, 1.0f);
                         if (p.Has("bypass")) n->bypass = p["bypass"].B(false);
                         if (p.Has("pos")) n->pos = {p["pos"].At(0).F(n->pos.x), p["pos"].At(1).F(n->pos.y)};
                         Json j = nodeJson(d.S().graph, *n);
                         edit.Commit();
                         if (!warn.empty()) j["warning"] = "paramètres inconnus : " + warn;
                         return AiResult::Ok(j);
                     }});

    bridge.Register({"shaderixel.node_delete", "Supprime un nœud (sauf la sortie).", Schema({{"id", T("integer")}}, {"id"}), true, {},
                     [this, needNodes](const Json& p, const std::string&) {
                         AiResult e;
                         DocView* v = needNodes(e);
                         if (!v) return e;
                         Document& d = *v->doc;
                         Id id = p["id"].U();
                         if (!d.S().graph.Find(id)) return AiResult::Fail("InvalidParameters", "nœud introuvable");
                         if (id == d.S().graph.output) return AiResult::Fail("InvalidParameters", "le nœud de sortie ne peut pas être supprimé");
                         Edit edit(d, v->history, "IA : supprimer le nœud");
                         d.RemoveNode(id);
                         edit.Commit();
                         return AiResult::Ok(Json::Object());
                     }});

    // ------------------------------------------------------------------ visual effect graphs

    bridge.Register({"shaderixel.effect_graph_ops",
                     "Opérations disponibles pour les graphes d'effets visuels (op, libellé, catégorie, entrées avec défaut, sorties).",
                     Schema({}), false, {}, [](const Json&, const std::string&) {
                         Json a = Json::Array();
                         for (const EGOpDef& op : EffectGraphOps()) {
                             Json o = Json::Object();
                             o["op"] = op.op;
                             o["label"] = op.label;
                             o["category"] = op.category;
                             Json in = Json::Array();
                             for (auto& pin : op.inputs) {
                                 Json q = Json::Object();
                                 q["name"] = pin.name;
                                 q["default"] = pin.defValue;
                                 in.Push(q);
                             }
                             o["inputs"] = in;
                             Json out = Json::Array();
                             for (auto* name : op.outputs) out.Push(name);
                             o["outputs"] = out;
                             if (op.hasValue) o["hasValue"] = true;
                             a.Push(o);
                         }
                         Json j = Json::Object();
                         j["ops"] = a;
                         j["example"] = EffectGraph::Default().ToJson();
                         return AiResult::Ok(j);
                     }});

    // The same target rules apply to inspection, replacement and export.
    auto effectTarget = [](Document& d, const Json& p, std::string& err) -> EffectInstance* {
        if (p.Has("layer") == p.Has("node")) { err = "Indiquez soit layer, soit node"; return nullptr; }
        if (p.Has("filter")) {
            Layer* layer = p.Has("layer") ? d.FindLayer(p["layer"].U()) : nullptr;
            int index = p["filter"].I(-1);
            if (!layer || index < 0 || index >= int(layer->filters.size())) { err = "Filtre de calque introuvable"; return nullptr; }
            return &layer->filters[index];
        }
        if (p.Has("layer")) {
            Layer* l = d.FindLayer(p["layer"].U());
            if (!l || (l->kind != LayerKind::Adjustment && l->kind != LayerKind::Fill)) { err = "calque de réglage/remplissage introuvable"; return nullptr; }
            return &l->effect;
        }
        Node* n = d.S().graph.Find(p["node"].U());
        if (!n || n->kind != NodeKind::Effect) { err = "nœud d'effet introuvable (paramètre `layer` ou `node`)"; return nullptr; }
        if (d.Mode() == DocMode::Layers) { err = "en mode calques, désignez le calque (`layer`)"; return nullptr; }
        return &n->fx;
    };

    // Both inline graphs and library effects can be inspected and exported.
    auto readGraph = [effectTarget](Document& d, const Json& p, EffectGraph& g, std::string& err) -> EffectInstance* {
        auto* fx = effectTarget(d, p, err);
        if (!fx) return nullptr;
        auto def = fx->Def();
        const auto& text = fx->graph.empty() && def ? def->graph : fx->graph;
        if (text.empty() || !EffectGraph::Deserialize(text, g) || g.kind != EGKind::Effect) {
            err = "Graphe d'effet visuel introuvable";
            return nullptr;
        }
        return fx;
    };

    bridge.Register({"shaderixel.effect_graph_unreal",
                     "Génère en mémoire un script Python Unreal et le HLSL d'un effet. Désignez node ou layer (filter facultatif). "
                     "Les profils skin_sss_wrinkles et skin_stylized utilisent les textures T_Head_* et ne nécessitent aucun graphe. Le script est renvoyé sans écriture ni exécution.",
                     Schema({{"node", T("integer")}, {"layer", T("integer")}, {"filter", T("integer", "Index du filtre à partir de zéro")},
                             {"mode", ai::Enum({"translucent", "base", "coating", "skin_sss_wrinkles", "skin_stylized"})},
                             {"subsurfaceProfile", T("string","Asset Unreal pour le profil peau")},
                             {"parent", T("string", "Nom du matériau Unreal")}, {"folder", T("string", "Dossier Unreal, défaut /Game/Shaderixel")},
                             {"instance", T("string", "Nom obligatoire en PBR")}, {"instanceOnly", T("boolean", "Transférer uniquement les valeurs")},
                             {"textures", T("array", "Chemins Unreal des entrées 0 à 3 dans l'ordre. Chaîne vide pour le défaut.")},
                             {"detailNormal", T("string", "Chemin Unreal de la normale DirectX")},
                             {"paletteNode", T("integer", "Mode coating, effet suivant avec Paint/Alloy/Oxide. Automatique si unique, 0 pour ignorer.")}},
                            {"mode", "parent"}),
                     false, {}, [need, readGraph](const Json& p, const std::string&) {
                         const bool skin=p["mode"].S()=="skin_sss_wrinkles" || p["mode"].S()=="skin_stylized";
                         if (skin) {
                             EGUnrealOptions opt;
                             opt.mode=p["mode"].S()=="skin_sss_wrinkles" ? EGUnrealMode::SkinSSSWrinkles : EGUnrealMode::SkinStylized;
                             opt.instanceName=p["instance"].S();
                             opt.instanceOnly=p["instanceOnly"].B();
                             opt.subsurfaceProfile=p["subsurfaceProfile"].S();
                             auto folder=p["folder"].S("/Game/Shaderixel");
                             auto ex=ExportEffectGraphToUnreal({},p["parent"].S(),folder,opt);
                             if (!ex.error.empty()) return AiResult::Fail("InvalidParameters",ex.error);
                             Json j=Json::Object();
                             j["python"]=ex.python; j["mode"]=p["mode"]; j["inputs"]=Json::Array(); j["paletteNode"]=0;
                             j["parent"]=folder+"/"+p["parent"].S(); j["instance"]=folder+"/"+opt.instanceName;
                             return AiResult::Ok(j);
                         }
                         AiResult e;
                         DocView* v = need(e);
                         if (!v) return e;
                         Document& doc = *v->doc;
                         EffectGraph graph;
                         std::string err;
                         auto* fx = readGraph(doc, p, graph, err);
                         if (!fx) return AiResult::Fail("InvalidParameters", err);
                         EGUnrealOptions opt;
                         ReadUnrealValues(opt, doc, v->renderer, *fx, p["node"].U());
                         const auto mode = p["mode"].S();
                         if (mode == "base") opt.mode = EGUnrealMode::BaseColor;
                         else if (mode == "coating") opt.mode = EGUnrealMode::Coating;
                         else if (mode != "translucent") return AiResult::Fail("InvalidParameters", "Mode Unreal inconnu");
                         opt.instanceName = p["instance"].S();
                         opt.instanceOnly = p["instanceOnly"].B();
                         opt.detailNormal = p["detailNormal"].S();
                         if (mode == "translucent" && (!opt.instanceName.empty() || !opt.detailNormal.empty()))
                             return AiResult::Fail("InvalidParameters", "Instance et normale réservées aux modes PBR");
                         const auto& textures = p["textures"];
                         if (opt.instanceOnly && (textures.Size() || !opt.detailNormal.empty()))
                             return AiResult::Fail("InvalidParameters", "Le transfert des valeurs ne remplace pas les textures");
                         if (p.Has("textures") && (!textures.IsArray() || textures.Size() > 4))
                             return AiResult::Fail("InvalidParameters", "Quatre textures au maximum");
                         for (size_t i = 0; i < textures.Size(); ++i) {
                             if (textures.At(i).GetType() != Json::Type::String)
                                 return AiResult::Fail("InvalidParameters", "Chemin Unreal attendu pour chaque texture");
                             opt.textures[i] = textures.At(i).S();
                         }
                         Id paletteId = 0;
                         if (mode == "coating" && (!p.Has("paletteNode") || p["paletteNode"].U())) {
                             auto palettes = CoatingPalettes(doc, v->renderer, p["node"].U());
                             for (const auto& pal : palettes) {
                                 if (p.Has("paletteNode") ? pal.node != p["paletteNode"].U() : palettes.size() != 1) continue;
                                 paletteId = pal.node;
                                 opt.palette = pal.colors;
                             }
                             if (!paletteId && (p.Has("paletteNode") || palettes.size() > 1))
                                 return AiResult::Fail("InvalidParameters", "Choisissez un paletteNode relié au graphe ou 0 pour ignorer");
                         } else if (mode != "coating" && p.Has("paletteNode")) {
                             return AiResult::Fail("InvalidParameters", "Palette réservée au mode coating");
                         }
                         const auto folder = p["folder"].S("/Game/Shaderixel");
                         auto ex = ExportEffectGraphToUnreal(graph, p["parent"].S(), folder, opt);
                         if (!ex.error.empty()) return AiResult::Fail("InvalidParameters", ex.error);
                         Json j = Json::Object();
                         j["python"] = std::move(ex.python);
                         if (!opt.instanceOnly) j["hlsl"] = std::move(ex.customCode);
                         j["mode"] = mode;
                         j["parent"] = folder + "/" + p["parent"].S();
                         if (!opt.instanceName.empty()) j["instance"] = folder + "/" + opt.instanceName;
                         j["paletteNode"] = paletteId;
                         j["inputs"] = Json::Array();
                         for (int input : ex.usedInputs) j["inputs"].Push(input);
                         return AiResult::Ok(std::move(j));
                     }});

    bridge.Register({"shaderixel.effect_graph_get",
                     "Graphe d'effet visuel d'un calque (`layer`) ou d'un nœud (`node`) : JSON du graphe, HLSL généré, erreurs.",
                     Schema({{"layer", T("integer")}, {"node", T("integer")}, {"filter", T("integer", "Index du filtre à partir de zéro")}}),
                     false, {}, [need, readGraph](const Json& p, const std::string&) {
                         AiResult e;
                         DocView* v = need(e);
                         if (!v) return e;
                         std::string err;
                         EffectGraph g;
                         auto* fx = readGraph(*v->doc, p, g, err);
                         if (!fx) return AiResult::Fail("InvalidParameters", err);
                         EGCompileResult cr = CompileEffectGraph(g);
                         Json j = Json::Object();
                         j["graph"] = g.ToJson();
                         const auto values = EffectValues(*v->doc, v->renderer, *fx, p["node"].U());
                         j["params"] = EffectJson(*fx, values)["params"];
                         j["palettes"] = Json::Array();
                         for (const auto& pal : CoatingPalettes(*v->doc, v->renderer, p["node"].U())) {
                             Json entry = Json::Object();
                             entry["node"] = pal.node;
                             entry["name"] = pal.name;
                             j["palettes"].Push(entry);
                         }
                         j["hlsl"] = cr.code;
                         if (!cr.error.empty()) j["error"] = cr.error;
                         return AiResult::Ok(j);
                     }});

    bridge.Register({"shaderixel.effect_graph_set",
                     "Remplace l'effet d'un calque (`layer`), d'un filtre (`layer` et `filter`) ou d'un nœud (`node`) par un graphe visuel "
                     "(`graph`, même format que effect_graph_get / l'exemple de effect_graph_ops). Renvoie le HLSL généré ou l'erreur.",
                     Schema({{"layer", T("integer")}, {"filter", T("integer", "Index du filtre à partir de zéro")},
                             {"node", T("integer")}, {"graph", T("object")}}, {"graph"}), true, {},
                     [this, need, effectTarget](const Json& p, const std::string&) {
                         AiResult e;
                         DocView* v = need(e);
                         if (!v) return e;
                         Document& d = *v->doc;
                         EffectGraph g;
                         if (!EffectGraph::FromJson(p["graph"], g)) return AiResult::Fail("InvalidParameters", "graphe invalide");
                         EGCompileResult cr = CompileEffectGraph(g);
                         if (!cr.error.empty()) {
                             AiResult r = AiResult::Fail("CompileError", cr.error);
                             return r;
                         }
                         std::string err;
                         if (!effectTarget(d, p, err)) return AiResult::Fail("InvalidParameters", err);
                         Edit edit(d, v->history, "IA : graphe d'effet");
                         EffectInstance* fx = effectTarget(d, p, err);
                         auto old = fx->Def();
                         fx->effectId.clear();
                         fx->customCode.clear();
                         fx->graph = g.Serialize();
                         fx->SyncParams(old);
                         if (Node* n = p.Has("node") ? d.S().graph.Find(p["node"].U()) : nullptr) {
                             n->name = g.name;
                             n->inputs.resize(NodeInputCount(*n), 0);
                         }
                         d.SyncGraph();
                         edit.Commit();
                         Json j = Json::Object();
                         size_t at = cr.code.find("float4 Effect(");
                         j["hlsl"] = at == std::string::npos ? cr.code : cr.code.substr(at);  // body only (helpers omitted)
                         return AiResult::Ok(j);
                     }});

    bridge.Register({"shaderixel.effect_from_hlsl",
                     "Crée un effet depuis du HLSL (annoté //@in //@out ou une fonction) : un nœud HLSL avec ses entrées / sorties dans un graphe. "
                     "target = \"document\" (calque de réglage, de remplissage ou fusion du calque actif) ou \"library\" (bibliothèque, éléments de base protégés). "
                     "Le shader est compilé : en cas d'erreur, le message du compilateur est renvoyé et rien n'est créé. Voir le skill shaderixel-hlsl-effect.",
                     Schema({{"code", T("string")}, {"target", T("string")}, {"lock", T("boolean")}, {"replace", T("boolean")}}, {"code"}), true, {},
                     [this, need](const Json& p, const std::string&) {
                         std::string code = p["code"].S(""), err;
                         EffectGraph g;
                         if (!GraphFromHlsl(code, g, &err)) return AiResult::Fail("ParseError", err);
                         EGCompileResult cr = CompileEffectGraph(g);
                         auto def = ParseEffect("", cr.code);
                         auto prog = gpu::Shaders().CompileNow("IA " + g.name, BuildEffectSource(*def));
                         if (prog->state.load() != gpu::Program::State::Ready) return AiResult::Fail("CompileError", prog->errors);
                         Json j = Json::Object();
                         Json ins = Json::Array(), outs = Json::Array(), params = Json::Array();
                         for (auto& n : g.nodes)
                             if (n.op == "custom") {
                                 for (auto& pin : n.pins) {
                                     Json o = Json::Object();
                                     o["name"] = pin.name;
                                     o["type"] = PinTypeName(pin.type);
                                     if (!pin.category.empty()) o["category"] = pin.category;
                                     ins.Push(o);
                                 }
                                 for (auto& pin : n.outs) {
                                     Json o = Json::Object();
                                     o["name"] = pin.name;
                                     o["type"] = PinTypeName(pin.type);
                                     outs.Push(o);
                                 }
                             }
                         for (auto& pd : def->params) params.Push(Json(pd.id + " (" + pd.label + ")"));
                         j["name"] = g.name;
                         j["inputs"] = ins;
                         j["outputs"] = outs;
                         j["parameters"] = params;
                         if (p["target"].S("document") == "library") {
                             LibKind k = g.kind == EGKind::Blend ? LibKind::Blend : LibKind::Effect;
                             if (!SaveToLibrary(k, g.name, g.category, "//@graph " + g.ToJson().Dump(0) + "\n" + cr.code, p["lock"].B(false), p["replace"].B(false), &err))
                                 return AiResult::Fail("LibraryError", err);
                             j["saved"] = PathUtf8(Utf8Path(LibraryPath(k, g.name)).filename());
                             return AiResult::Ok(j);
                         }
                         AiResult e;
                         DocView* v = need(e);
                         if (!v) return e;
                         if (!CreateEffectFromHlsl(*v, code, &err)) return AiResult::Fail("InvalidParameters", err);
                         j["created"] = v->doc->Mode() == DocMode::Layers ? (g.kind == EGKind::Blend ? "fusion du calque actif" : "calque") : "nœud";
                         return AiResult::Ok(j);
                     }});

    // ------------------------------------------------------------------ paths

    bridge.Register({"shaderixel.path_from_selection",
                     "Crée un tracé (panneau Tracés) qui suit le contour de la sélection ; tolerance en pixels (2 par défaut).",
                     Schema({{"tolerance", T("number")}}), true, {}, [this, need](const Json& p, const std::string&) {
                         AiResult e;
                         DocView* v = need(e);
                         if (!v) return e;
                         if (!v->doc->Selection()) return AiResult::Fail("InvalidParameters", "aucune sélection");
                         selToPath.tolerance = std::clamp(p["tolerance"].F(2.0f), 0.25f, 50.0f);
                         MakePathFromSelection(*v);
                         // Finished when the readback is traced (a few frames).
                         AiResult r;
                         r.done = false;
                         size_t before = v->doc->S().paths.size();
                         r.poll = [this, v, before](AiResult& out) {
                             if (selToPath.mask) return false;
                             bool alive = false;
                             for (auto& d : docs) alive |= d.get() == v;
                             if (!alive || v->doc->S().paths.size() <= before) {
                                 out = AiResult::Fail("Failed", "aucun contour trouvé");
                                 return true;
                             }
                             const VectorPath& path = v->doc->S().paths.back();
                             size_t anchors = 0;
                             for (auto& sp : path.subpaths) anchors += sp.pts.size();
                             Json j = Json::Object();
                             j["id"] = path.id;
                             j["name"] = path.name;
                             j["subpaths"] = (int)path.subpaths.size();
                             j["anchors"] = (int)anchors;
                             out = AiResult::Ok(j);
                             return true;
                         };
                         return r;
                     }});
}

}  // namespace sx

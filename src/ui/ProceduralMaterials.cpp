// Procedural materials of a Paint 3D project: their layers, the real size of the relief and their operations.
// The recipes themselves are in Procedural.cpp.
#include "ui/App.h"
#include "ui/AiSchema.h"
#include "ui/Procedural.h"
#include "ui/Theme.h"
#include "ui/SurfaceRecipes.h"
#include "render/MeshPaint.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace sx {

bool App::ProceduralPending(const DocView& v) const {
    return std::ranges::any_of(proceduralJobs, [&](const auto& job) { return job.first.first == v.uid; });
}

bool App::GenerateProcedural(DocView& v, const Json& graph, Id material, const std::string& signature) {
    using namespace procedural;
    Document& d = *v.doc;
    const std::pair<u32, Id> key{v.uid, material};
    auto fail = [&](const std::string& why) {
        proceduralError = why;
        Status("Matière procédurale : " + why);
        proceduralJobs.erase(key);
        return true;
    };
    // The layers of a material carry the same recipe: only their name and number differ in the signature.
    const auto recipe = signature.substr(std::min(signature.find('{'), signature.size()));
    auto& job = proceduralJobs[key];
    if (!job || job->signature != recipe || job->Width() != d.Width() || job->Height() != d.Height()) {
        Plan plan;
        if (auto why = Resolve(graph, plan); !why.empty()) return fail(why);
        if (auto why = Limits(plan.steps.size(), d.Width(), d.Height()); !why.empty()) return fail(why);
        proceduralError.clear();
        job = std::make_shared<Evaluation>(std::move(plan), d.Width(), d.Height(), ReliefOf(d));
        job->signature = recipe;
    }
    const auto running = job;
    const auto state = running->Advance(v.renderer, *ctx, d);
    if (state == Evaluation::State::Failed) return fail(running->Error());
    if (state == Evaluation::State::Running) return false;
    for (int c = 0; c < (int)PbrChannel::Count; ++c) {
        if (!(running->Recipe().Channels() & (1u << c))) continue;
        Layer* l = MaterialChannelLayer(d, material, (PbrChannel)c);
        Surface* sf = l ? d.GetSurface(l->surface) : nullptr;
        if (!sf || !sf->tex) continue;
        auto tex = running->Channel(v.renderer, *ctx, d, (PbrChannel)c, sf->tex->GetFormat());
        if (!tex) return fail("canal " + std::string(PbrChannelName((PbrChannel)c)) + " non calculé");
        d.CancelPendingClear(l->surface);
        ctx->CopyTexture(sf->tex.get(), tex.get());
        d.TouchSurface(l->surface);
    }
    proceduralJobs.erase(key);
    return true;
}

// Every procedural material keeps its millimetres in the one Height channel of the project: its range covers the deepest.
void App::FitRelief(Document& d) {
    float deepest = 0;
    for (const auto& l : d.S().layers) {
        Json p;
        if (!l.projection.empty() && l.projection.find("\"depthMm\"") != std::string::npos && Json::Parse(l.projection, p))
            deepest = std::max(deepest, std::as_const(p)["procedural"]["depthMm"].F());
    }
    if (deepest <= 0) return;
    Json relief = std::as_const(d.S().inputs.sources)["relief"];
    if (!relief.IsObject()) relief = Json::Object();
    const Json& known = relief;
    if (known["widthCm"].F() <= 0 || known["heightCm"].F() <= 0) {
        relief["widthCm"] = 200;
        relief["heightCm"] = 200.0 * d.Height() / std::max(1u, d.Width());
    }
    relief["depthMm"] = known["fixed"].B() ? std::max(known["depthMm"].F(), deepest) : deepest;
    d.S().inputs.sources["relief"] = relief;
}

void App::SetReliefSize(DocView& v, float widthCm, float heightCm, std::optional<float> depthMm) {
    Document& d = *v.doc;
    Edit e(d, v.history, "Taille réelle de la matière");
    Json relief = std::as_const(d.S().inputs.sources)["relief"];
    if (!relief.IsObject()) relief = Json::Object();
    relief["widthCm"] = widthCm;
    relief["heightCm"] = heightCm;
    if (depthMm) { relief["depthMm"] = *depthMm; relief["fixed"] = true; }
    d.S().inputs.sources["relief"] = relief;
    FitRelief(d);
    e.Commit();
}

void App::DrawProceduralEditor(DocView& v, Id material, Json& settings) {
    ImGui::SeparatorText("Surface procédurale");
    Json& graph = settings["procedural"];
    bool changed = false;
    if (std::as_const(graph).Has("depthMm")) {
        const ReliefSize r = ReliefOf(*v.doc);
        float size[2] = {r.widthCm, r.heightCm};
        ImGui::InputFloat2("Taille couverte (cm)", size, "%.1f");
        if (ImGui::IsItemDeactivatedAfterEdit() && size[0] >= .1f && size[1] >= .1f && size[0] <= 1e6f && size[1] <= 1e6f)
            SetReliefSize(v, size[0], size[1], {});
        ui::HelpTooltip("Largeur et hauteur réelles couvertes par la texture entière.\nElles donnent aux motifs, à la normale et à l'occlusion leur vraie échelle.");
    }
    changed |= procedural::DrawRecipe(graph, dpi);
    if (!proceduralError.empty()) ImGui::TextWrapped("%s", proceduralError.c_str());
    if (changed) ApplyProjection(v, material, settings, procedural::ChannelsOf(graph));
}

void App::RegisterProcedural() {
    using namespace ai;
    bridge.Register({"shaderixel.paint3d_procedural",
        "Crée, relit ou modifie une matière procédurale. nodes : [{id, effect ou code, params, inputs}] dans l'ordre (surface.nodes les décrit). "
        "height désigne le nœud du relief. outputs relie chaque canal (baseColor, roughness, metallic, normal, ao, height, emissive, opacity, user0 à user3) "
        "à une valeur, une couleur (linéaire [r,v,b] ou #rrvvbb) ou {node, component r|g|b|a|luma|color, low, high, invert}. "
        "size (cm) et depthMm (mm) donnent au relief sa vraie échelle : la normale et l'occlusion en sont déduites, ne réglez alors ni intensity ni heightRange. "
        "recipe part d'une recette (surface.recipes) et set change quelques paramètres {nœud: {paramètre: valeur}}. "
        "pbr complète les canaux sans sortie. Sans argument, génère un exemple.",
        Schema({{"name", T("string")}, {"nodes", T("array")}, {"height", T("string")}, {"outputs", T("object")}, {"pbr", T("object")}, {"ao", T("object")},
                {"size", SurfaceSize()}, {"depthMm", Range("number", .001, 100000)}, {"recipe", T("string")}, {"set", T("object")},
                {"material", Range("integer", 1, 1073741823)}}),
        true, {}, [this](const Json& p, const std::string&) {
            auto* current = Active();
            if (!current || !current->mesh || current->doc->kind != 1 || current->doc->Mode() != DocMode::Layers) return AiResult::Fail("NoMesh", "Projet Paint 3D requis");
            Id id = p["material"].U();
            Json config = Json::Object(), reply = Json::Object();
            float w = 0, h = 0;
            if (id) {
                auto* layer = AnyMaterialLayer(*current->doc, id);
                if (!layer || !Json::Parse(layer->projection, config) || !std::as_const(config)["procedural"].IsObject())
                    return AiResult::Fail("InvalidParameters", "Matériau procédural introuvable");
                if (p.Items().size() == 1) {
                    reply["material"] = id;
                    reply["graph"] = config["procedural"];
                    reply["relief"] = ReliefOf(*current->doc).ToJson();
                    return AiResult::Ok(reply);
                }
            } else if (p.Has("recipe")) {
                const Json recipe = SurfaceRecipe(p["recipe"].S());
                if (!recipe.IsObject()) return AiResult::Fail("InvalidParameters", "Recette inconnue " + p["recipe"].S() + ", voir surface.recipes");
                config["procedural"] = recipe["graph"];
                // Its real size, unless the project already has one.
                if (!ReliefOf(*current->doc).Valid()) procedural::ReadSize(recipe["size"], w, h);
            } else if (!p.Has("nodes")) {
                Json::Parse(R"({"procedural":{"nodes":[{"id":"panels","effect":"sx_industrial"},{"id":"grain","effect":"sx_ridged"},{"id":"wear","effect":"sx_slope_blur","inputs":["panels","grain"],"params":{"radius":2}}],"height":"wear","pbr":{}}})", config);
            }
            auto& graph = config["procedural"];
            if (p.Has("nodes")) {
                graph["nodes"] = p["nodes"];
                // Without a height, the last node: unless the outputs say where it comes from.
                if (!p.Has("height") && p["nodes"].Size() && !(p["outputs"].Has("height"))) graph["height"] = p["nodes"].At(p["nodes"].Size() - 1)["id"];
            }
            if (auto e = procedural::Override(graph, p); !e.empty()) return AiResult::Fail("InvalidParameters", e);
            if (p.Has("size")) {
                if (auto e = procedural::ReadSize(p["size"], w, h); !e.empty()) return AiResult::Fail("InvalidParameters", e);
                if (!std::as_const(graph).Has("depthMm")) return AiResult::Fail("InvalidParameters", "Donnez aussi depthMm, la profondeur du relief en millimètres");
            }
            procedural::Plan plan;
            if (auto e = procedural::Resolve(graph, plan); !e.empty()) return AiResult::Fail("InvalidParameters", e);
            if (auto e = procedural::Limits(plan.steps.size(), current->doc->Width(), current->doc->Height()); !e.empty()) return AiResult::Fail("InvalidParameters", e);
            for (const auto& note : plan.warnings) reply["warnings"].Push(note);
            const auto name = p["name"].S("Surface procédurale");
            auto apply = [this, id, config, reply, name, w, h](DocView& v) mutable -> AiResult {
                Document& d = *v.doc;
                v.history.BeginGroup();
                if (!id) id = AddProjectedMaterial(v, "", name);
                if (!id) { v.history.EndGroup(); return AiResult::Fail("InvalidParameters", "Matière impossible à créer dans ce document"); }
                if (w > 0) {
                    Edit e(d, v.history, "Taille réelle de la matière");
                    d.S().inputs.sources["relief"]["widthCm"] = w;
                    d.S().inputs.sources["relief"]["heightCm"] = h;
                    e.Commit();
                }
                ApplyProjection(v, id, config, procedural::ChannelsOf(config["procedural"]));
                v.history.EndGroup();
                reply["material"] = id;
                reply["graph"] = config["procedural"];
                if (std::as_const(config)["procedural"].Has("depthMm")) reply["relief"] = ReliefOf(d).ToJson();
                proceduralError.clear();
                // Computed over several frames when it is large: the answer comes with the pixels.
                return WhenReady(v, [this](DocView& view) { RefreshProcedural(view); return !ProceduralPending(view); }, [this, reply](DocView&) {
                    return proceduralError.empty() ? AiResult::Ok(reply) : AiResult::Fail("RenderError", proceduralError);
                }, 600);
            };
            return WhenReady(*current, [this](DocView& v) { return v.mesh && v.renderer.MeshPrepare(*v.doc, *ctx, *v.mesh); }, apply);
        }});

    bridge.Register({"shaderixel.paint3d_relief",
        "Lit ou règle la taille réelle de la texture (cm) et la profondeur du canal Hauteur (mm, du noir au blanc). La vue et les exports en tirent la pente exacte des normales, "
        "avec la hauteur gardée sur toute sa plage. Sans argument, lecture. pomScale est la profondeur en UV pour paint3d.pom et Unreal.",
        Schema({{"widthCm", Range("number", .01, 1e6)}, {"heightCm", Range("number", .01, 1e6)}, {"depthMm", Range("number", .001, 100000)},
                {"pom", T("boolean", "Active aussi le parallax avec l'échelle exacte")},
                {"clear", T("boolean", "Revient à la force de relief historique, sans taille réelle")}}),
        true, {}, [this](const Json& p, const std::string&) {
            auto* v = Active();
            if (!v || !v->mesh || v->doc->kind != 1) return AiResult::Fail("NoMesh", "Projet Paint 3D requis");
            Document& d = *v->doc;
            if (p["clear"].B()) {
                Edit e(d, v->history, "Relief sans taille réelle");
                d.S().inputs.sources.Erase("relief");
                e.Commit();
            } else if (p.Has("widthCm") || p.Has("heightCm") || p.Has("depthMm")) {
                const ReliefSize now = ReliefOf(d);
                const float w = p["widthCm"].F(now.widthCm > 0 ? now.widthCm : p["heightCm"].F(200) * d.Width() / std::max(1u, d.Height()));
                const float h = p["heightCm"].F(p.Has("widthCm") || now.heightCm <= 0 ? w * d.Height() / std::max(1u, d.Width()) : now.heightCm);
                if (now.depthMm <= 0 && !p.Has("depthMm")) return AiResult::Fail("InvalidParameters", "Indiquez depthMm, la profondeur en millimètres");
                SetReliefSize(*v, w, h, p.Has("depthMm") ? std::optional<float>(p["depthMm"].F()) : std::nullopt);
            }
            const ReliefSize now = ReliefOf(d);
            Json r = now.ToJson();
            r["physical"] = now.Valid();
            if (now.Valid()) {
                const float scale = now.depthMm / (10 * now.widthCm);
                r["pomScale"] = scale;
                r["texelMm"] = 10 * now.widthCm / d.Width();
                if (p["pom"].B()) {
                    Json args = Json::Object();
                    args["enabled"] = true;
                    args["scale"] = std::min(scale, .2f);
                    const auto set = bridge.Invoke("paint3d.pom", args, {}, true);
                    if (!set.errorCode.empty()) return set;
                    r["pom"] = set.result;
                }
            }
            return AiResult::Ok(r);
        }});
}

// Once per frame while a recipe is being computed for an operation.
void App::RefreshProcedural(DocView& v) {
    if (proceduralFrame == frameCounter && proceduralFrameUid == v.uid) return;
    proceduralFrame = frameCounter;
    proceduralFrameUid = v.uid;
    v.renderer.Prepare(*v.doc, *ctx);
    UpdateProjections(v);
}

}  // namespace sx

// Projected materials (Paint 3D, Substance-like triplanar fill): an image (file or
// a pattern of the library) projected on the model along the three axes, written
// into the material's channel layers (color; roughness, height, metal from the
// image's luminance or constant). The material keeps a shared mask, so smart masks
// and painting still decide where it shows. Settings live on the layers (JSON) and
// the layers are regenerated when they change (undo included).
#include "ui/App.h"
#include "gpu/ShaderSystem.h"
#include <set>
#include "ui/AiSchema.h"
#include <filesystem>
#include "ui/Theme.h"
#include "render/MeshPaint.h"

#include <imgui_stdlib.h>
#include <stb_image.h>
#include <cstdio>
#include <functional>
#include <cwctype>

namespace sx {

namespace {

const PbrChannel kProjChannels[] = {PbrChannel::BaseColor, PbrChannel::Roughness, PbrChannel::Metallic, PbrChannel::Height};

Json DefaultProjection(const std::string& source) {
    Json p = Json::Object();
    p["source"] = source;
    p["scale"] = 1.5f;
    p["rotation"] = 0.0f;
    p["sharpness"] = 6.0f;
    p["offsetX"] = 0.0f;
    p["offsetY"] = 0.0f;
    p["roughFromImage"] = true;
    p["roughLo"] = 0.35f;
    p["roughHi"] = 0.85f;
    p["rough"] = 0.6f;
    p["roughInvert"] = true;  // dark grooves rough, light polished
    p["heightFromImage"] = true;
    p["heightLo"] = 0.45f;
    p["heightHi"] = 0.55f;
    p["contrast"] = 1.0f;
    p["metal"] = 0.0f;
    return p;
}

}  // namespace

gpu::Texture* App::ProjectionImage(const std::string& source, bool fresh) {
    const bool pattern = source.rfind("pattern:", 0) == 0;
    const bool known = projImages.count(source) != 0;
    auto& entry = projImages[source];
    const double now = ImGui::GetTime();
    if (known && ((!fresh && now - entry.checked < 1) || (pattern && entry.texture))) return entry.texture.get();
    entry.checked = now;
    std::filesystem::file_time_type time{};
    u64 size = 0;
    if (!pattern) {
        std::error_code ec;
        const auto file = Utf8Path(source);
        time = std::filesystem::last_write_time(file, ec);
        size = ec ? 0 : (u64)std::filesystem::file_size(file, ec);
        if (ec) { time = {}; size = 0; }
        // Demos put textures here without a file.
        if (known && ((time == entry.time && size == entry.size) || !size)) return entry.texture.get();
    }
    gpu::TexturePtr tex;
    if (pattern) {
        // A pattern of the library (Motifs panel).
        const std::string name = source.substr(8);
        if (!patternsScanned) ScanPatterns();
        for (auto& p : patterns)
            if (p.name == name && LoadPattern(p)) {
                tex = gpu::Dev().CreateTexture((u32)p.w, (u32)p.h, gpu::Format::RGBA8, "ProjectionImage");
                if (tex) ctx->Upload(tex.get(), p.rgba.data(), (u32)p.w * 4);
            }
    } else {
        int w = 0, h = 0, c = 0;
        FILE* f = nullptr;
        stbi_uc* px = nullptr;
        if (_wfopen_s(&f, Widen(source).c_str(), L"rb") == 0 && f) {
            px = stbi_load_from_file(f, &w, &h, &c, 4);
            fclose(f);
        }
        if (px) {
            tex = gpu::Dev().CreateTexture((u32)w, (u32)h, gpu::Format::RGBA8, "ProjectionImage");
            if (tex) ctx->Upload(tex.get(), px, (u32)w * 4);
            stbi_image_free(px);
        }
    }
    // A file being written can fail to decode: the previous image stays, and the next check tries again.
    if (!tex && entry.texture) return entry.texture.get();
    if (known && tex)  // read again: what was projected with it is projected again (procedural recipes use no image)
        std::erase_if(projectionDone, [](const auto& done) { return done.second.find("\"procedural\"") == std::string::npos; });
    entry.time = tex ? time : std::filesystem::file_time_type{};
    entry.size = tex ? size : 0;
    entry.texture = std::move(tex);
    return entry.texture.get();
}

Id App::AddProjectedMaterial(DocView& v, const std::string& source, const std::string& name) {
    Document& d = *v.doc;
    if (d.Mode() != DocMode::Layers) return 0;
    v.history.BeginGroup();
    const u32 previous = d.pbrChannels;
    const std::string scope = d.ActiveLayer() ? d.LayerTextureSet(*d.ActiveLayer()) : "";
    const u32 available = scope.empty() ? ~0u : d.TextureSetChannels(scope);
    bool needsGroups = false;
    for (PbrChannel c : kProjChannels) {
        const u32 bit = 1u << (int)c;
        if (!(available & bit)) continue;
        if (scope.empty()) d.pbrChannels |= bit;
        if (!FindChannelGroup(d, c)) needsGroups = true;
    }
    if (previous != d.pbrChannels) {
        const u32 next = d.pbrChannels;
        v.history.PushCustom("Canaux de projection", [&d, previous, next](bool undo) { d.pbrChannels = undo ? previous : next; });
    }
    if (needsGroups) CreatePbrChannels(v, true, scope.empty() ? 0u : available);
    Edit e(d, v.history, "Matériau projeté");
    const Id material = d.NewId();
    const Id mask = d.CreateSurface({1, 1, 1, 1});  // everywhere until masked
    const std::string text = DefaultProjection(source).Dump(0);
    for (PbrChannel c : kProjChannels) {
        if (!(available & (1u << (int)c))) continue;
        Id g = NewLayerParent3D(d, c, material);
        if (!g) continue;
        Layer p;
        p.id = d.NewId();
        p.kind = LayerKind::Pixel;
        p.name = name;
        p.parent = g;
        p.material = material;
        p.mask = mask;
        p.surface = d.CreateSurface({0, 0, 0, 0});
        p.projection = text;
        auto& L = d.S().layers;
        int gi = d.LayerIndex(g);
        L.insert(L.begin() + gi, p);
    }
    if (Layer* l = AnyMaterialLayer(d, material)) d.S().activeLayer = l->id;
    d.S().editMask = true;
    d.SyncGraph();
    e.Commit();
    v.history.EndGroup();
    materialSel = material;
    Status("Matériau projeté « " + name + " » : réglez l'échelle et la rotation (Calques 3D) ; son masque se peint ou se génère");
    return material;
}

namespace {
using Recipe=std::vector<std::pair<std::string,EffectInstance>>;
std::string Configure(const Json& node,EffectInstance& fx,bool compile) {
    fx.effectId=node["effect"].S();
    fx.customCode=node["code"].S();
    if (fx.effectId.empty()==fx.customCode.empty() || fx.customCode.size()>32768)
        return "Précisez un effet ou un code Slang/HLSL de 32 Kio maximum";
    fx.SyncParams({});
    auto def=fx.Def();
    if (!def || def->inputs.size()>4) return "Effet absent ou incompatible "+fx.effectId;
    if (node.Has("params")&&!node["params"].IsObject()) return "params attend un objet";
    for (auto& [k,x]:node["params"].Items()) {
        auto it=std::ranges::find(def->params,k,&ParamDef::id);
        if (it==def->params.end()) return "Paramètre inconnu "+k;
        auto& dst=fx.params[it-def->params.begin()];
        auto type=it->type;
        auto number=[](const Json& j,float lo,float hi){
            return j.GetType()==Json::Type::Number && j.Num()>=lo && j.Num()<=hi;
        };
        if (type==ParamType::Color || type==ParamType::Float2 || type==ParamType::Float3 || type==ParamType::Float4) {
            int n=type==ParamType::Float2?2:type==ParamType::Float3?3:4;
            if (!x.IsArray() || (x.Size()!=n && !(type==ParamType::Color && x.Size()==3))) return "Dimension invalide "+k;
            for (auto& c:x.Elements()) if (!number(c,it->min,it->max)) return "Composante hors plage "+k;
            dst={x.At(0).F(),x.At(1).F(),x.At(2).F(),x.At(3).F(1)};
        } else if (type==ParamType::Bool) {
            if (x.GetType()!=Json::Type::Bool) return "Booléen attendu "+k;
            dst.x=x.B()?1.f:0.f;
        } else {
            if (type==ParamType::Curve || type==ParamType::Lut ||
                !number(x,it->min,type==ParamType::Enum?float(it->enumItems.size())-1:it->max) ||
                (type!=ParamType::Float && x.Num()!=std::floor(x.Num()))) return "Valeur hors plage "+k;
            dst.x=x.F();
        }
    }
    if (compile) {
        auto prog=gpu::Shaders().CompileNow(def->name,BuildEffectSource(*def));
        if (prog->state.load()!=gpu::Program::State::Ready) return "Compilation "+def->name+" "+prog->errors;
    }
    return {};
}

std::string ResolveRecipe(const Json& graph,Recipe& steps,EffectInstance& output) {
    const auto& nodes=graph["nodes"];
    if (!nodes.IsArray() || !nodes.Size() || nodes.Size()>16) return "Le graphe attend de 1 à 16 nœuds";
    std::set<std::string> seen;
    for (const auto& n:nodes.Elements()) {
        auto id=n["id"].S();
        if (id.empty() || id.size()>80 || seen.count(id)) return "Identifiant vide ou dupliqué "+id;
        auto& fx=steps.emplace_back(id,EffectInstance{}).second;
        if (auto e=Configure(n,fx,true);!e.empty()) return id+" / "+e;
        if ((n.Has("inputs")&&!n["inputs"].IsArray()) || fx.Def()->inputs.size()!=n["inputs"].Size())
            return "Nombre d’entrées incorrect "+id;
        for (auto& ref:n["inputs"].Elements()) if (!seen.count(ref.S())) return "Entrée absente ou cycle "+id;
        seen.insert(id);
    }
    if (!seen.count(graph["height"].S())) return "Sortie de hauteur introuvable";
    Json map=Json::Object();
    map["effect"]="sx_height_pbr";
    if (graph.Has("pbr")) map["params"]=graph["pbr"];
    if (graph["pbr"].Has("channel")) return "Le canal est déterminé par la carte cible";
    return Configure(map,output,true);
}

bool DrawRecipeControls(Json& node) {
    EffectInstance fx;
    if (!Configure(node,fx,false).empty()) return false;
    auto def=fx.Def();
    bool changed=false;
    ImGui::PushID(node["id"].S().c_str());
    if (ImGui::TreeNode(def->name.c_str())) {
        for (size_t i=0;i<def->params.size();++i) {
            auto& d=def->params[i];
            if (d.id=="channel" && fx.effectId=="sx_height_pbr") continue;
            const char* label=d.label.c_str();
            auto val=fx.params[i];
            Json value;
            int k=int(val.x);
            bool b=val.x>0;
            if (d.type==ParamType::Float && ImGui::SliderFloat(label,&val.x,d.min,d.max)) value=val.x;
            if (d.type==ParamType::Int && ImGui::SliderInt(label,&k,int(d.min),int(d.max))) value=k;
            if (d.type==ParamType::Bool && ImGui::Checkbox(label,&b)) value=b;
            if (d.type==ParamType::Color && ImGui::ColorEdit3(label,&val.x)) {
                value=Json::Array();
                for (auto c:{val.x,val.y,val.z,val.w}) value.Push(c);
            }
            if (d.type==ParamType::Enum && ImGui::BeginCombo(label,k>=0 && k<(int)d.enumItems.size()?d.enumItems[k].c_str():"")) {
                for (int j=0;j<(int)d.enumItems.size();++j)
                    if (ImGui::Selectable(d.enumItems[j].c_str(),k==j)) value=j;
                ImGui::EndCombo();
            }
            if (!value.IsNull()) { node["params"][d.id]=value; changed=true; }
        }
        ImGui::TreePop();
    }
    ImGui::PopID();
    return changed;
}
}

bool App::GenerateProcedural(DocView& v,const Json& graph,Id material) {
    Recipe steps;
    EffectInstance output;
    if (auto err=ResolveRecipe(graph,steps,output);!err.empty()) { Status(err); return false; }
    auto& d=*v.doc;
    auto* ref=MaterialChannelLayer(d,material,PbrChannel::BaseColor);
    auto* size=ref?d.GetSurface(ref->surface):nullptr;
    if (!size || !size->tex) return false;
    std::map<std::string,gpu::TexturePtr> results;
    std::map<std::string,size_t> uses;
    ++uses[graph["height"].S()];
    for (auto& n:graph["nodes"].Elements())
        for (auto& input:n["inputs"].Elements()) ++uses[input.S()];
    size_t index=0;
    for (auto& [name,fx]:steps) {
        auto& n=graph["nodes"].At(index++);
        std::array<gpu::Texture*,4> inputs{size->tex.get()};
        size_t i=0;
        for (auto& src:n["inputs"].Elements()) inputs[i++]=results.at(src.S()).get();
        auto tex=v.renderer.ApplyEffectInputs(d,*ctx,fx,inputs);
        if (!tex) return false;
        if (uses[name]) results.emplace(name,std::move(tex));
        for (auto& src:n["inputs"].Elements()) if (--uses[src.S()]==0) results.erase(src.S());
    }
    auto height=results.at(graph["height"].S());
    results.clear();
    using C=PbrChannel;
    for (auto c:{C::BaseColor,C::Normal,C::Metallic,C::Roughness,C::Occlusion,C::Height}) {
        auto* l=MaterialChannelLayer(d,material,c);
        if (!l) continue;
        auto* sf=d.GetSurface(l->surface);
        if (!sf || !sf->tex || output.params.empty()) return false;
        output.params[0].x=float((int)c);
        auto tex=v.renderer.ApplyEffectInputs(d,*ctx,output,{height.get()});
        if (!tex) return false;
        d.CancelPendingClear(l->surface);
        ctx->CopyTexture(sf->tex.get(),tex.get());
        d.TouchSurface(l->surface);
    }
    return true;
}

void App::RegisterStudioMaterials() {
    using namespace ai;
    bridge.Register({"shaderixel.paint3d_procedural",
        "Crée, relit ou modifie une pile procédurale UV. nodes contient des objets {id,effect ou code,params,inputs} ordonnés. height désigne la sortie. pbr règle low, high, roughness, metallic, intensity, heightRange, cavity et wrap. Sans nodes ni material, génère un exemple.",
        Schema({{"name",T("string")},{"nodes",T("array")},{"height",T("string")},{"pbr",T("object")},
            {"material",Range("integer",1,1073741823)}}),true,{},[this](const Json& p,const std::string&) {
            auto* v=Active();
            if (!v || !v->mesh || v->doc->kind!=1 || v->doc->Mode()!=DocMode::Layers) return AiResult::Fail("NoMesh","Projet Paint 3D requis");
            auto& d=*v->doc;
            Id id=p["material"].U();
            Json config,reply=Json::Object();
            if (id) {
                auto* layer=AnyMaterialLayer(d,id);
                if (!layer || !Json::Parse(layer->projection,config) || !config["procedural"].IsObject())
                    return AiResult::Fail("InvalidParameters","Matériau procédural introuvable");
                if (!p.Has("nodes") && !p.Has("pbr") && !p.Has("height")) {
                    reply["material"]=id; reply["graph"]=config["procedural"]; return AiResult::Ok(reply);
                }
            } else {
                Json::Parse(R"({"procedural":{"nodes":[{"id":"panels","effect":"sx_industrial"},{"id":"grain","effect":"sx_ridged"},{"id":"wear","effect":"sx_slope_blur","inputs":["panels","grain"],"params":{"radius":2}}],"height":"wear","pbr":{}}})",config);
            }
            auto& graph=config["procedural"];
            if (p.Has("nodes")) {
                graph["nodes"]=p["nodes"];
                if (!p.Has("height") && p["nodes"].Size()) graph["height"]=p["nodes"].At(p["nodes"].Size()-1)["id"];
            }
            if (p.Has("height")) graph["height"]=p["height"];
            for (auto& [k,x]:p["pbr"].Items()) graph["pbr"][k]=x;
            Recipe steps;
            EffectInstance output;
            if (d.Width()>4096 || uint64_t(d.Width())*d.Height()*graph["nodes"].Size()>134217728ull)
                return AiResult::Fail("InvalidParameters","Réduisez la résolution ou le nombre de nœuds");
            if (auto e=ResolveRecipe(graph,steps,output);!e.empty()) return AiResult::Fail("InvalidParameters",e);
            if (!v->renderer.MeshPrepare(d,*ctx,*v->mesh)) return AiResult::Fail("NotReady","Maillage en préparation");
            using C=PbrChannel;
            v->history.BeginGroup();
            if (!id) id=AddProjectedMaterial(*v,"",p["name"].S("Surface procédurale"));
            ApplyProjection(*v,id,config,{C::BaseColor,C::Normal,C::Metallic,C::Roughness,C::Occlusion,C::Height});
            v->history.EndGroup();
            v->renderer.Prepare(d,*ctx);
            UpdateProjections(*v);
            reply["material"]=id; reply["graph"]=graph;
            return AiResult::Ok(reply);
        }});
}

void App::UpdateProjections(DocView& v) {
    std::map<Id,bool> generated;
    if (!v.mesh || v.doc->kind != 1 || !v.mesh->posMap) return;
    MeshScene& s = *v.mesh;
    Document& d = *v.doc;
    if (!projImages.empty()) {  // files saved again by another program (once a second each)
        std::vector<std::string> sources;
        for (const auto& [source, image] : projImages) sources.push_back(source);
        for (const auto& source : sources) ProjectionImage(source);
    }
    for (auto& l : d.S().layers) {
        if (l.projection.empty() || !l.surface || l.kind != LayerKind::Pixel) continue;
        // Surface ids are reused (after an undo, in other documents): the key mixes in the document and the
        // signature names the document and the surface's texture, so a new surface under an old id is projected again.
        Surface* sf = d.GetSurface(l.surface);
        if (!sf || !sf->tex) continue;
        const Id key = (Id)(l.surface ^ (Id)(std::hash<const void*>{}(&d) * 2654435761ull));
        char who[64];
        snprintf(who, sizeof(who), "%p|%p|", (const void*)&d, (const void*)sf->tex.get());
        const Layer* root = &l;
        size_t depth = 0;
        while (root->parent && depth++ < d.S().layers.size()) {
            root = d.FindLayer(root->parent);
            if (!root) break;
        }
        int channel = 0;
        while (root && channel < (int)PbrChannel::Count && root->name != PbrChannelName((PbrChannel)channel)) ++channel;
        if (!root || channel == (int)PbrChannel::Count) continue;
        const PbrChannel ch = (PbrChannel)channel;
        const std::string sig = who + std::to_string(channel) + l.projection + "|" + std::to_string(s.revision) + "|" + std::to_string(s.posMap->Width());
        auto it = projectionDone.find(key);
        if (it != projectionDone.end() && it->second == sig) continue;
        Json p;
        if (!Json::Parse(l.projection, p)) continue;
        if (p.Has("procedural")) {
            if (!generated.count(l.material)) generated[l.material]=GenerateProcedural(v,p["procedural"],l.material);
            // Recorded even when it failed: the same recipe would fail again on every frame.
            projectionDone[key]=sig;
            continue;
        }
        const std::string separate = p["sources"][PbrChannelSuffix(ch)].S();
        const std::string source = separate.empty() ? p["source"].S() : separate;
        gpu::Texture* img = ProjectionImage(source);
        if (!img) {
            projectionDone[key] = sig;
            Status("Matériau projeté : image introuvable " + source);
            continue;
        }
        Renderer::MeshProjectParams q;
        q.scale = p["scale"].F(1.5f);
        const float ax=p["rotateX"].F()*.017453293f, ay=p["rotateY"].F()*.017453293f, az=p["rotateZ"].F()*.017453293f;
        const float a=cosf(ax), b=sinf(ax), c=cosf(ay), e=sinf(ay), f=cosf(az), g=sinf(az);
        q.frame[0]={c*f,b*e*f-a*g,a*e*f+b*g,0};
        q.frame[1]={c*g,b*e*g+a*f,a*e*g-b*f,0};
        q.frame[2]={-e,b*c,a*c,0};
        if (p["periodCm"].F()>0) {
            float units=p["unitToCm"].F(1), scale=std::max(1e-10f,s.data.srcScale);
            q.scale=units/(scale*p["periodCm"].F());
            float3 center=s.data.srcCenter*scale;
            bool world=p["space"].S()=="world";
            const float translation[]={p["xCm"].F(),p["yCm"].F(),p["zCm"].F()};
            for (int j=0;j<3;++j) {
                auto& row=q.frame[j];
                row.w=translation[j]*scale/units+(world ? Dot(center,{row.x,row.y,row.z}) : 0.f);
            }
        }
        q.rotation = p["rotation"].F(0) * 0.0174533f;
        q.sharpness = p["sharpness"].F(6);
        q.offsetX = p["offsetX"].F(0);
        q.offsetY = p["offsetY"].F(0);
        q.contrast = p["contrast"].F(1);
        if (ch == PbrChannel::Normal && !separate.empty()) {
            q.mode = 2;
        } else if (!separate.empty() || ch == PbrChannel::BaseColor) {
            q.mode = 0;
        } else if (ch == PbrChannel::Roughness) {
            q.mode = 1;
            const bool img2 = p["roughFromImage"].B(true);
            q.lo = img2 ? p["roughLo"].F(0.35f) : p["rough"].F(0.6f);
            q.hi = img2 ? p["roughHi"].F(0.85f) : q.lo;
            q.invert = p["roughInvert"].B(true);
        } else if (ch == PbrChannel::Height) {
            q.mode = 1;
            const bool img2 = p["heightFromImage"].B(true);
            q.lo = img2 ? p["heightLo"].F(0.45f) : 0.5f;
            q.hi = img2 ? p["heightHi"].F(0.55f) : 0.5f;
        } else {
            q.mode = 1;
            q.lo = q.hi = p["metal"].F(0);
        }
        if (v.renderer.MeshProject(d, *ctx, s, l.surface, img, q)) projectionDone[key] = sig;
    }
}

void App::RegisterProjections() {
    using namespace ai;
    bridge.Register({"shaderixel.paint3d_projection",
        "Crée ou règle une projection triplanaire. Pour une période physique, renseigner periodCm et unitToCm (centimètres par unité du fichier). Rotation XYZ en degrés, translation en cm. Les cartes restent liées sur disque.",
        Schema({{"material",Range("integer",1,1073741823)},{"name",T("string")},{"baseColor",T("string")},
            {"normal",T("string","PNG DirectX")},{"roughness",T("string")},{"metallic",T("string")},{"height",T("string")},{"ao",T("string")},
            {"scale",Range("number",.0001,10000)},{"rotation",Range("number",-360,360)},{"sharpness",Range("number",1,32)},
            {"periodCm",Range("number",.001,10000000)},{"unitToCm",Range("number",.00001,100000)},
            {"space",Enum({"local","world"})},{"offsetX",Range("number",-1000,1000)},{"offsetY",Range("number",-1000,1000)},
            {"rotateX",Range("number",-360,360)},{"rotateY",Range("number",-360,360)},{"rotateZ",Range("number",-360,360)},
            {"xCm",Range("number",-1e7,1e7)},{"yCm",Range("number",-1e7,1e7)},{"zCm",Range("number",-1e7,1e7)}}),
        true,{"baseColor","normal","roughness","metallic","height","ao"},[this](const Json& p,const std::string&) {
            auto* v=Active();
            if (!v || !v->mesh || v->doc->kind!=1 || v->doc->Mode()!=DocMode::Layers) return AiResult::Fail("NoMesh","Projet Paint 3D requis");
            Id id=p["material"].U();
            auto* layer=id?AnyMaterialLayer(*v->doc,id):nullptr;
            Json config=DefaultProjection(p["baseColor"].S());
            auto fail=[](std::string reason){return AiResult::Fail("InvalidParameters",reason);};
            if (id && (!layer || !Json::Parse(layer->projection,config))) return fail("Projection inconnue");
            if (config.Has("procedural")) return fail("Utilisez paint3d.procedural pour ce matériau");
            if (!id && !p.Has("baseColor")) return fail("Image baseColor requise");
            if (p.Has("scale") && p.Has("periodCm")) return fail("Choisissez scale ou periodCm");
            if (p.Has("scale")) config.Erase("periodCm");
            for (auto k:{"scale","rotation","sharpness","offsetX","offsetY","periodCm","unitToCm","space","rotateX","rotateY","rotateZ","xCm","yCm","zCm"})
                if (p.Has(k)) config[k]=p[k];
            if (config.Has("periodCm")&&!config.Has("unitToCm")) return fail("Indiquez unitToCm");
            if (!config.Has("periodCm") && (config["space"].S()=="world" || p.Has("xCm") || p.Has("yCm") || p.Has("zCm")))
                return fail("Les coordonnées monde nécessitent periodCm et unitToCm");
            using C=PbrChannel;
            std::vector<C> channels;
            for (auto [key,c]:std::initializer_list<std::pair<const char*,C>>{{"baseColor",C::BaseColor},{"normal",C::Normal},
                     {"roughness",C::Roughness},{"metallic",C::Metallic},{"height",C::Height},{"ao",C::Occlusion}}) {
                if (!p.Has(key)) continue;
                auto file=p[key].S();
                if (!Utf8Path(file).is_absolute() || !std::filesystem::is_regular_file(Utf8Path(file)) || !ProjectionImage(file, true))
                    return fail(std::string("Image illisible pour ")+key);
                if (c==C::BaseColor) { config["source"]=file; config["sources"].Erase(PbrChannelSuffix(c)); }
                else config["sources"][PbrChannelSuffix(c)]=file;
                channels.push_back(c);
            }
            if (!v->renderer.MeshPrepare(*v->doc,*ctx,*v->mesh)) return AiResult::Fail("NotReady","Maillage en préparation");
            v->history.BeginGroup();
            if (!id) id=AddProjectedMaterial(*v,p["baseColor"].S(),p["name"].S("Triplanaire"));
            ApplyProjection(*v,id,config,channels);
            v->history.EndGroup();
            v->renderer.Prepare(*v->doc,*ctx);
            UpdateProjections(*v);
            Json reply=Json::Object();
            reply["material"]=id; reply["projection"]=config;
            return AiResult::Ok(reply);
        }});
}

void App::DrawProjectionEditor(DocView& v, Id material) {
    Document& d = *v.doc;
    Layer* any = nullptr;
    for (auto& l : d.S().layers)
        if (l.material == material && !l.projection.empty()) { any = &l; break; }
    if (!any) return;
    Json p;
    if (!Json::Parse(any->projection, p)) return;
    const Json& cp = p;
    bool changed = false;
    if (cp.Has("procedural")) {
        ImGui::SeparatorText("Surface procédurale");
        Json nodes=Json::Array();
        for (auto node:cp["procedural"]["nodes"].Elements()) {
            changed|=DrawRecipeControls(node);
            nodes.Push(node);
        }
        Json dst=Json::Object();
        dst["id"]="##pbrOutput"; dst["effect"]="sx_height_pbr"; dst["params"]=cp["procedural"]["pbr"];
        changed|=DrawRecipeControls(dst);
        if (changed) {
            p["procedural"]["nodes"]=nodes;
            p["procedural"]["pbr"]=dst["params"];
            ApplyProjection(v,material,p,{});
        }
        return;
    }
    ImGui::SeparatorText("Projection (triplanaire)");
    std::string src = cp["source"].S();
    const std::string shown = src.rfind("pattern:", 0) == 0 ? "Motif : " + src.substr(8) : PathUtf8(Utf8Path(src).filename());
    ImGui::TextDisabled("%s", shown.c_str());
    if (ImGui::SmallButton("Image...")) {
        std::string f = platform::OpenFileDialog(hwnd, L"Images\0*.png;*.jpg;*.jpeg;*.tga;*.bmp\0");
        if (!f.empty()) { projImages.erase(f); p["source"] = f; changed = true; }
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Motif...")) ImGui::OpenPopup("##projpattern");
    if (ImGui::BeginPopup("##projpattern")) {
        if (!patternsScanned) ScanPatterns();
        for (auto& pt : patterns)
            if (ImGui::Selectable(pt.name.c_str())) { p["source"] = "pattern:" + pt.name; changed = true; }
        if (patterns.empty()) ImGui::TextDisabled("Aucun motif (panneau Motifs)");
        ImGui::EndPopup();
    }
    // Add optional channels only when a map is assigned. A layer is created inside
    // the matching folder in that channel, preserving the material stack.
    std::vector<PbrChannel> addedChannels;
    if (ImGui::TreeNode("Images par canal")) {
        for (int i = 0; i < (int)PbrChannel::Count; ++i) {
            const auto channel = (PbrChannel)i;
            ImGui::PushID(i);
            ImGui::TextUnformatted(PbrChannelName(channel));
            ImGui::SameLine();
            auto file = cp["sources"][PbrChannelSuffix(channel)].S();
            auto label = file.empty() ? std::string("Choisir...") : PathUtf8(Utf8Path(file).filename());
            if (ImGui::SmallButton(label.c_str())) {
                auto chosen = platform::OpenFileDialog(hwnd, L"Images\0*.png;*.jpg;*.jpeg;*.tga;*.bmp\0");
                if (!chosen.empty()) {
                    projImages.erase(chosen);
                    p["sources"][PbrChannelSuffix(channel)] = chosen;
                    addedChannels.push_back(channel);
                    changed = true;
                }
            }
            ImGui::PopID();
        }
        if (ImGui::SmallButton("Importer un jeu PBR...")) {
            auto file = platform::OpenFileDialog(hwnd, L"Choisir une carte du jeu\0*.png;*.jpg;*.jpeg;*.tga;*.bmp\0");
            if (!file.empty()) {
                // A common asset stem followed by its channel name, e.g. Wood_BaseColor.png.
                auto identify = [](std::string name, std::string& stem) {
                    for (char& c : name) if (c >= 'A' && c <= 'Z') c += 'a'-'A';
                    const auto split = name.find_last_of("_-. ");
                    stem = split == std::string::npos ? "" : name.substr(0,split);
                    const auto suffix = name.substr(split == std::string::npos ? 0 : split+1);
                    for (int i=0; i<(int)PbrChannel::Count; ++i) {
                        std::string canonical = PbrChannelSuffix((PbrChannel)i);
                        for (char& c : canonical) if (c >= 'A' && c <= 'Z') c += 'a'-'A';
                        if (canonical == suffix) return i;
                    }
                    if (suffix=="albedo" || suffix=="diffuse" || suffix=="basecolor") return (int)PbrChannel::BaseColor;
                    if (suffix=="metalness") return (int)PbrChannel::Metallic;
                    if (suffix=="displacement") return (int)PbrChannel::Height;
                    if (suffix=="emission") return (int)PbrChannel::Emissive;
                    if (suffix=="normaldx") return (int)PbrChannel::Normal;
                    return -1;
                };
                const auto selected = Utf8Path(file);
                std::string stem;
                if (identify(PathUtf8(selected.stem()), stem)<0) {
                    Status("Utilisez un nom comme Bois_BaseColor.png, Bois_Roughness.png ou Bois_Normal.png");
                } else {
                    std::error_code ec;
                    std::vector<std::filesystem::path> matches;
                    for (std::filesystem::directory_iterator it(selected.parent_path(), ec), end; it!=end && !ec; it.increment(ec)) {
                        const auto path = it->path();
                        auto ext = path.extension().wstring();
                        for (auto& c : ext) c = std::towlower(c);
                        if (ext==L".png" || ext==L".jpg" || ext==L".jpeg" || ext==L".tga" || ext==L".bmp") matches.push_back(path);
                    }
                    std::sort(matches.begin(),matches.end());
                    matches.push_back(selected);
                    for (const auto& path : matches) {
                        std::string base;
                        const int c = identify(PathUtf8(path.stem()), base);
                        if (c<0 || base!=stem) continue;
                        const auto channel = (PbrChannel)c;
                        const auto source = PathUtf8(path);
                        p["sources"][PbrChannelSuffix(channel)] = source;
                        projImages.erase(source);
                        if (std::find(addedChannels.begin(),addedChannels.end(),channel)==addedChannels.end()) addedChannels.push_back(channel);
                    }
                    changed = !addedChannels.empty();
                }
            }
        }
        ImGui::TreePop();
    }
    auto slider = [&](const char* label, const char* key, float def, float lo, float hi, const char* fmt, ImGuiSliderFlags fl = 0) {
        float x = cp[key].F(def);
        ImGui::SetNextItemWidth(-110 * dpi);
        if (ImGui::SliderFloat(label, &x, lo, hi, fmt, fl)) { p[key] = x; changed = true; }
    };
    bool metric=cp.Has("periodCm");
    if (ImGui::Checkbox("Échelle physique",&metric)) {
        if (metric) { p["periodCm"]=100; p["unitToCm"]=100; }
        else { p.Erase("periodCm"); p["space"]="local"; }
        changed=true;
    }
    if (!metric) slider("Échelle", "scale", 1.5f, 0.1f, 40, "%.2f", ImGuiSliderFlags_Logarithmic);
    else {
        slider("Période (cm)", "periodCm", 100, .01f, 10000, "%.2f", ImGuiSliderFlags_Logarithmic);
        slider("cm par unité", "unitToCm", 100, .001f, 1000, "%.3f", ImGuiSliderFlags_Logarithmic);
        bool world=cp["space"].S()=="world";
        if (ImGui::Checkbox("Repère monde",&world)) { p["space"]=world?"world":"local"; changed=true; }
        slider("Position X (cm)","xCm",0,-100,100,"%.2f");
        slider("Position Y (cm)","yCm",0,-100,100,"%.2f");
        slider("Position Z (cm)","zCm",0,-100,100,"%.2f");
    }
    slider("Rotation", "rotation", 0, -180, 180, "%.0f°");
    slider("Netteté des raccords", "sharpness", 6, 1, 32, "%.1f");
    slider("Rotation X", "rotateX", 0, -180, 180, "%.1f");
    slider("Rotation Y", "rotateY", 0, -180, 180, "%.1f");
    slider("Rotation Z", "rotateZ", 0, -180, 180, "%.1f");
    slider("Décalage X", "offsetX", 0, 0, 1, "%.2f");
    slider("Décalage Y", "offsetY", 0, 0, 1, "%.2f");
    bool rImg = cp["roughFromImage"].B(true);
    if (ImGui::Checkbox("Rugosité depuis l'image", &rImg)) { p["roughFromImage"] = rImg; changed = true; }
    if (rImg) {
        slider("Rugosité min", "roughLo", 0.35f, 0, 1, "%.2f");
        slider("Rugosité max", "roughHi", 0.85f, 0, 1, "%.2f");
        bool inv = cp["roughInvert"].B(true);
        if (ImGui::Checkbox("Clair = lisse", &inv)) { p["roughInvert"] = inv; changed = true; }
    } else {
        slider("Rugosité", "rough", 0.6f, 0, 1, "%.2f");
    }
    bool hImg = cp["heightFromImage"].B(true);
    if (ImGui::Checkbox("Relief depuis l'image", &hImg)) { p["heightFromImage"] = hImg; changed = true; }
    if (hImg) {
        slider("Creux", "heightLo", 0.45f, 0, 0.5f, "%.2f");
        slider("Bosses", "heightHi", 0.55f, 0.5f, 1, "%.2f");
    }
    slider("Contraste", "contrast", 1, 0.2f, 4, "%.2f");
    slider("Métal", "metal", 0, 0, 1, "%.2f");
    if (changed) ApplyProjection(v,material,cp,addedChannels);
}

void App::ApplyProjection(DocView& v, Id material, const Json& cp, const std::vector<PbrChannel>& addedChannels) {
    auto& d=*v.doc;
    if (auto* any=AnyMaterialLayer(d,material)) {
        const std::string text = cp.Dump(0);
        const Id mask = any->mask, edits = any->maskEdit;
        const std::string name = any->name, generator = any->generator;
        const std::string scope = d.LayerTextureSet(*any);
        v.history.BeginGroup();
        const u32 previous = d.pbrChannels;
        u32 requested = d.TextureSetChannels(scope);
        for (auto c : addedChannels) requested |= 1u << (int)c;
        if (scope.empty()) d.pbrChannels = requested;
        else if (requested != d.TextureSetChannels(scope)) SetTextureSetChannels(v,scope,requested);
        if (previous != d.pbrChannels) {
            const u32 next = d.pbrChannels;
            v.history.PushCustom("Canaux de projection", [&d,previous,next](bool undo){ d.pbrChannels = undo ? previous : next; });
        }
        for (auto c : addedChannels) if (!FindChannelGroup(d,c)) { CreatePbrChannels(v,true,requested); break; }
        Edit e(d, v.history, "Projection du matériau");
        for (auto c : addedChannels) {
            if (MaterialChannelLayer(d, material, c)) continue;
            Layer layer;
            layer.id = d.NewId();
            layer.material = material;
            layer.kind = LayerKind::Pixel;
            layer.name = name;
            layer.mask = mask;
            layer.maskEdit = edits;
            layer.generator = generator;
            layer.projection = text;
            layer.parent = NewLayerParent3D(d, c, material);
            layer.surface = d.CreateSurface({0, 0, 0, 0});
            auto& layers = d.S().layers;
            layers.insert(layers.begin() + d.LayerIndex(layer.parent), layer);
            d.SyncGraph();
        }
        for (auto& l : d.S().layers)
            if (l.material == material && !l.projection.empty()) l.projection = text;
        e.Commit();
        v.history.EndGroup();
    }
}

}  // namespace sx

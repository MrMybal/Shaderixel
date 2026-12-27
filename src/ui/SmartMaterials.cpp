// Smart masks and smart materials (Paint 3D, Substance-like): mesh maps baked
// on the CPU (AO, convexity, concavity, thickness), masks generated on the GPU
// from them (edge wear, cavity dirt, dust, gradients, noise), and multi-layer
// materials whose masks follow the shape of the model.
#include "ui/App.h"
#include "ui/SurfaceRecipes.h"
#include "ui/Procedural.h"
#include "ui/Theme.h"
#include "ui/Lang.h"
#include "render/MeshPaint.h"
#include "mesh/MeshBake.h"
#include "mesh/SurfaceAnalysis.h"
#include "mesh/SurfaceStudio.h"
#include "mesh/MaterialTransfer.h"

#include <imgui_internal.h>
#include <imgui_stdlib.h>
#include <stb_image.h>
#include <stb_image_write.h>
#include <filesystem>
#include <span>
#include <fstream>
#include <sstream>
#include <utility>

namespace sx {

const form::Analysis& MeshScene::Forms() {
    if (!forms || formsRevision!=revision) {
        forms=std::make_shared<form::Analysis>(form::Analyze(data));
        formsRevision=revision;
    }
    return *forms;
}

namespace {

const char* kGenTypes = "Aucun (masque peint)\0Usure des arêtes\0Saleté des creux\0Poussière (dessus)\0Dégradé\0Occlusion\0Bruit\0Parties fines\0Plein\0Suit un calque\0Coulures\0Couleur de sommet\0Pièce\0Slot de matériau\0Dépôt sous abri\0Rouille\0Corrosion\0Courbure signée\0Ruissellement exposé\0Abrasion en cm\0Écoulement sur le maillage\0Humidité résiduelle\0Polissage par contact\0Écaillage multicouche\0Soudures détectées\0Joints\0Assemblages\0Panneaux ajustés\0Vis et évents\0Pores\0Écailles orientées\0Veines\0Tissu\0Fibres orientées\0Mousse\0Lichens\0Champignons\0Rôle de pièce\0Usure fonctionnelle\0Trappes\0Joints de trappe\0Évents profonds\0Vascularisation\0Racines\0Nervures\0Colonies de mousse\0Colonies de lichen\0Colonies fongiques\0Membrane biomécanique\0Tendons\0Carapace biomécanique\0";
// Types that read the baked mesh maps.
bool NeedsMaps(int type) { return type == 0 || type == 1 || type == 4 || type == 6 || type == 11 || type == 12 || (type >= 18 && type <= 20) || type==25 || type==26 || (type>=37 && type<=39); }

}  // namespace

bool CyclicAnchor(Document& doc, Id target, Id source) {
    std::set<Id> visited{target};
    while (source) {
        if (!visited.insert(source).second) return true;
        const Layer* layer = nullptr;
        for (const auto& l : doc.S().layers)
            if (l.material == source && !l.generator.empty()) { layer = &l; break; }
        Json g;
        if (!layer || !Json::Parse(layer->generator, g) || g["type"].I() != 8) break;
        source = (Id)g["source"].I();
    }
    return false;
}

namespace {
float3 DirOf(int k) {
    static const float3 d[] = {{0, 1, 0}, {0, -1, 0}, {1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}};
    return d[std::clamp(k, 0, 5)];
}

Renderer::MeshGenParams GenFromJson(const Json& g) {
    Renderer::MeshGenParams p;
    p.type = g["type"].I(0);
    p.invert = g["invert"].B();
    p.amount = g["amount"].F(0.5f);
    p.contrast = g["contrast"].F(4);
    p.noise = g["noise"].F(0.3f);
    p.noiseScale = g["scale"].F(6);
    p.detailScale = g["detailScale"].F(35);
    p.detailMix = g["detailMix"].F(0);
    p.streakLength = g["streakLength"].F(6);
    p.seed = g["seed"].F(0);
    { float3 dd = DirOf(g["dir"].I(0)); p.dir = {dd.x, dd.y, dd.z, 0}; }
    if (p.type>=37 && p.type<=39) {
        p.dir.w=g["moisture"].F(.65f);
        p.streakLength=g["growth"].F(.8f);
    }
    if (p.type==40) p.dir.w=float(studio::Lookup(g["role"].S("handle")));
    if (p.type==41) p.dir.w=g["wearClass"].F(1);
    p.anchorMode = g["anchor"].I(0);
    p.anchorRadius = g["radius"].F(8);
    return p;
}

Json Gen(int type, float amount, float contrast, float noise, float scale, bool invert = false, int dir = 0) {
    Json g = Json::Object();
    g["type"] = type;
    g["amount"] = amount;
    g["contrast"] = contrast;
    g["noise"] = noise;
    g["scale"] = scale;
    g["invert"] = invert;
    g["dir"] = dir;
    return g;
}

Json Lay(const char* name, float3 color, float rough, float metal, const Json& mask, float height = -1) {
    Json l = Json::Object();
    l["name"] = name;
    Json c = Json::Array();
    c.Push(color.x); c.Push(color.y); c.Push(color.z);
    l["color"] = c;
    l["rough"] = rough;
    l["metal"] = metal;
    if (height >= 0) l["height"] = height;
    l["mask"] = mask;
    return l;
}

Json Smart(const char* name, const char* desc, std::initializer_list<Json> layers) {
    Json s = Json::Object();
    s["name"] = name;
    s["description"] = desc;
    Json a = Json::Array();
    for (auto& l : layers) a.Push(l);
    s["layers"] = a;
    return s;
}

// Corrections painted over the smart mask of a material: their own surface, kept when the mask is
// generated again, shared by the layers of the material. Created in the same history step as the
// smart mask setting, so undo / redo always bring back the same surface.
void EnsureMaskEdit(Document& d, Id material) {
    Id e = 0;
    bool missing = false;
    for (auto& x : d.S().layers)
        if (x.material == material) {
            if (x.maskEdit) e = x.maskEdit;
            else missing = true;
        }
    if (!missing) return;
    if (!e) e = d.CreateSurface({0, 0, 0, 0});
    for (auto& x : d.S().layers) if (x.material == material && !x.maskEdit) x.maskEdit = e;
}

}  // namespace

// ------------------------------------------------------------------ mesh maps

void App::StartMeshMapsBake(DocView& v) {
    if (!v.mesh || mapsBake.running) return;
    auto& B = mapsBake;
    B.view = &v;
    B.progress = std::make_shared<std::atomic<float>>(0.0f);
    B.cancel = std::make_shared<std::atomic<bool>>(false);
    B.revision = v.mesh->revision;
    B.running = true;
    MeshMapsOptions o;
    o.size = std::min<int>(mapsResolution, (int)v.doc->Width());
    MeshData mesh = v.mesh->data;  // copy: the job runs on another thread
    auto progress = B.progress;
    auto cancel = B.cancel;
    B.job = std::async(std::launch::async, [mesh = std::move(mesh), o, progress, cancel] { return BakeMeshMaps(mesh, o, progress.get(), cancel.get()); });
    Status("Cuisson des cartes du maillage (occlusion, courbure, épaisseur)...");
}

void App::PollMeshMapsBake() {
    auto& B = mapsBake;
    if (!B.running || B.job.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    MeshMaps r;
    try { r = B.job.get(); }
    catch (const std::exception& e) { r = {}; r.error = e.what(); }
    B.running = false;
    bool alive = false;
    for (auto& d : docs) alive |= d.get() == B.view;
    if (!alive || !B.view->mesh) return;
    if (!r.ok) {
        B.view->mesh->mapsFailed = B.revision;
        Status("Cartes du maillage : " + r.error);
        return;
    }
    MeshScene& s = *B.view->mesh;
    s.maps = gpu::Dev().CreateTexture((u32)r.size, (u32)r.size, gpu::Format::RGBA32F, "MeshMaps");
    if (!s.maps) return;
    ctx->Upload(s.maps.get(), r.rgba.data(), (u32)r.size * 16);
    s.mapsForRevision = B.revision;
    ++s.mapsRev;
    Status("Cartes du maillage cuites (" + std::to_string(r.size) + " px) : les masques intelligents sont à jour");
}

bool App::MeshMapsPending(DocView& v) {
    if (!v.mesh || v.doc->kind != 1 || v.mesh->maps || v.mesh->mapsFailed == v.mesh->revision) return false;
    for (const auto& j : meshMapJobs) if (j.view == &v && NeedsMaps(j.type)) return true;
    for (const auto& l : std::as_const(*v.doc).S().layers) {
        Json g;
        if (l.material && l.mask && !l.generator.empty() && Json::Parse(l.generator, g) && NeedsMaps(GenFromJson(g).type)) return true;
    }
    return false;
}

bool App::RefreshMaterials(DocView& v, bool wait) {
    if (!v.mesh || v.doc->kind != 1) return true;
    Document& d = *v.doc;
    const bool clean = !d.dirty;
    v.renderer.Prepare(d, *ctx);
    MeshPrepare3D(v);
    UpdateProjections(v);
    UpdateSmartMasks(v, wait);
    if (clean) d.dirty = false;  // derived pixels: the document says the same thing
    v.materialsFrame = frameCounter;
    return !MeshMapsPending(v) && !ProceduralPending(v);
}

void App::WhenMaterialsReady(DocView& v, const std::string& tag, std::function<void(DocView&)> run) {
    std::erase_if(waitingExports, [&](const auto& w) { return w.uid == v.uid && w.tag == tag; });
    if (RefreshMaterials(v, true)) { run(v); return; }
    waitingExports.push_back({v.uid, tag, std::move(run)});
    Status("Cuisson des cartes du maillage : l'export suivra");
}

AiResult App::WhenMaterialsReady(DocView& v, std::function<AiResult(DocView&)> run) {
    if (RefreshMaterials(v, true)) return run(v);
    AiResult waiting;
    waiting.done = false;
    auto started = std::make_shared<std::function<bool(AiResult&)>>();
    waiting.poll = [this, uid = v.uid, run = std::move(run), started](AiResult& out) {
        if (*started) return (*started)(out);
        DocView* view = nullptr;
        for (auto& d : docs) if (d->uid == uid) view = d.get();
        if (!view) { out = AiResult::Fail("NoDocument", "Le document a été fermé pendant la cuisson"); return true; }
        if (!RefreshMaterials(*view, true)) return false;
        AiResult r = run(*view);
        if (r.done || !r.poll) { out = std::move(r); return true; }
        *started = std::move(r.poll);
        return false;
    };
    return waiting;
}

void App::UpdateSmartMasks(DocView& v, bool wait) {
    if (!v.mesh || v.doc->kind != 1) return;
    wait |= Automated();
    MeshScene& s = *v.mesh;
    if (!s.posMap) return;
    if (s.maps && s.mapsForRevision != s.revision) s.maps.reset();  // the geometry or the UVs changed
    Document& d = *v.doc;
    // Mesh map layers waiting for their pixels.
    for (size_t i = 0; i < meshMapJobs.size();) {
        const MeshMapJob j = meshMapJobs[i];
        if (j.view != &v) { ++i; continue; }
        if (!d.GetSurface(j.surface)) { meshMapJobs.erase(meshMapJobs.begin() + i); continue; }
        if (NeedsMaps(j.type) && !s.maps) {
            if (!mapsBake.running && s.mapsFailed != s.revision) StartMeshMapsBake(v);
            ++i;
            continue;
        }
        Renderer::MeshGenParams p;
        p.type = j.type;
        p.invert = j.invert;
        p.raw = true;
        p.noiseScale = 6;
        { float3 dd = DirOf(j.dir); p.dir = {dd.x, dd.y, dd.z, 0}; }
        v.renderer.MeshGenerate(d, *ctx, s, j.surface, p);
        Log("[meshmap] type %d generated", j.type);
        meshMapJobs.erase(meshMapJobs.begin() + i);
    }
    // A mask computed from the shape by the CPU (null: not ready yet, the previous mask stays).
    auto store = [&](const std::string& key, u32 size, u32 height, const std::vector<u8>& pixels) {
        gpu::TexturePtr tex;
        if (pixels.size() == size_t(size) * height * 4 && (tex = gpu::Dev().CreateTexture(size, height, gpu::Format::RGBA8, "Shape mask")))
            ctx->Upload(tex.get(), pixels.data(), size * 4);
        else Log("Shape mask unavailable (%s)", key.c_str());
        if (s.maskOrder.size() >= 8) {
            s.maskSources.erase(s.maskOrder.front());
            s.maskOrder.erase(s.maskOrder.begin());
        }
        s.maskSources[key] = std::move(tex);
        std::erase(s.maskOrder, key);
        s.maskOrder.push_back(key);
    };
    auto shapeMask = [&](const std::string& key, u32 size, u32 height, std::function<std::vector<u8>(const MeshData&)> compute) -> gpu::Texture* {
        if (auto it = s.maskSources.find(key); it != s.maskSources.end()) {
            std::erase(s.maskOrder, key);
            s.maskOrder.push_back(key);
            return it->second.get();
        }
        auto& job = s.maskBake;
        if (job.pixels.valid() && ((wait && job.key == key) || job.pixels.wait_for(std::chrono::seconds(0)) == std::future_status::ready)) {
            std::vector<u8> pixels;
            try { pixels = job.pixels.get(); } catch (const std::exception& e) { Log("Shape mask: %s", e.what()); }
            store(job.key, job.size, job.height, pixels);
        }
        if (!s.maskSources.count(key)) {
            if (wait) store(key, size, height, compute(s.data));
            else {
                if (job.pixels.valid()) return nullptr;  // another one first: the last settings are used when it ends
                if (!s.snapshot || s.snapshotRevision != s.revision) {
                    s.snapshot = std::make_shared<const MeshData>(s.data);
                    s.snapshotRevision = s.revision;
                }
                job.key = key;
                job.size = size;
                job.height = height;
                job.pixels = std::async(std::launch::async, [mesh = s.snapshot, compute = std::move(compute)] { return compute(*mesh); });
                return nullptr;
            }
        }
        return s.maskSources.at(key).get();
    };
    std::set<Id> seen;
    for (auto& l : d.S().layers) {
        if (!l.material || l.generator.empty() || !l.mask || seen.count(l.material)) continue;
        seen.insert(l.material);
        Json g;
        if (!Json::Parse(l.generator, g)) continue;
        Renderer::MeshGenParams p = GenFromJson(g);
        // Smart masks set before the correction surface existed (older documents, scripts): created
        // here, outside history (the smart mask editor and smart materials create it with the setting).
        if (!l.maskEdit) EnsureMaskEdit(d, l.material);
        if (NeedsMaps(p.type) && !s.maps) {
            if (!mapsBake.running && s.mapsFailed != s.revision) StartMeshMapsBake(v);
            continue;
        }
        std::string sig = l.generator + "|" + std::to_string(s.mapsRev) + "|" + std::to_string(s.revision) + "|" + std::to_string(s.posMap->Width());
        if (p.type == 8) {
            // Follows another 3D layer: regenerated when its pixels change.
            const Id src = (Id)g["source"].I(0);
            Surface* ss = nullptr;
            if (!src || CyclicAnchor(d, l.material, src)) continue;
            const int channel = g["channel"].I(-1);
            if (channel >= 0 && channel < (int)PbrChannel::Count) {
                Layer* ref = MaterialChannelLayer(d, src, (PbrChannel)channel);
                if (ref && ref->surface) ss = d.GetSurface(ref->surface);
                p.sourceValue = true;
            } else {
                if (IsPaintLayer3D(d, src)) {
                    Layer* bc = MaterialChannelLayer(d, src, PbrChannel::BaseColor);
                    if (!bc) bc = AnyMaterialLayer(d, src);
                    if (bc && bc->surface) ss = d.GetSurface(bc->surface);
                    p.sourceAlpha = true;
                } else if (Layer* a = AnyMaterialLayer(d, src); a && a->mask) {
                    ss = d.GetSurface(a->mask);
                }
            }
            if (!ss) continue;
            p.source = ss->tex.get();
            sig += "|" + std::to_string((uintptr_t)p.source);
            sig += "|" + std::to_string(src) + ":" + std::to_string(ss->version);
        }
        if (Surface* es = l.maskEdit ? d.GetSurface(l.maskEdit) : nullptr) {
            p.edits = es->tex.get();
            sig += "|e" + std::to_string(es->version);
        }
        // smartMaskDone is keyed by surface id, which other documents reuse: the document and the
        // mask texture are part of the signature so another document's entry never matches.
        if (Surface* ms = d.GetSurface(l.mask)) {
            char who[64];
            snprintf(who, sizeof(who), "|d%p|t%p", (const void*)&d, (const void*)ms->tex.get());
            sig += who;
        }
        auto it = smartMaskDone.find(l.mask);
        if (it != smartMaskDone.end() && it->second == sig) continue;
        if (p.type>=27 && p.type<=53) {
            const u32 size=s.posMap->Width(), height=s.posMap->Height();
            int group=p.type<=29?27:p.type<=31?30:p.type<=39?32:p.type<=41?40:
                p.type<=44?42:p.type<=47?p.type:p.type<=50?48:32;
            std::string key="forms/"+std::to_string(s.revision)+"/"+std::to_string(size)+"x"+std::to_string(height)+"/"+std::to_string(group);
            if (group==40) key+="/"+std::to_string(g["threshold"].F())+"/"+g["fingerprint"].S()+"/"+std::to_string(g["planes"].B())+"/"+std::to_string(std::hash<std::string>{}(g["assignments"].Dump(0)));
            if (group==48) for (auto k:{"moisture","light","temperature","years","seed"}) key+="/"+g[k].Dump(0);
            if (group==30 || (group>=42 && group<=47)) key+="/"+std::to_string(p.noiseScale)+"/"+std::to_string(p.seed);
            if (std::max(size,height)>16384) { Status("Masques morphologiques limités à 16384 px"); continue; }
            s.Forms();
            p.source=shapeMask(key,size,height,[forms=s.forms,size,height,group,text=g.Dump(0),scale=p.noiseScale,seed=g["seed"].U()](const MeshData& mesh) {
                Json config;
                Json::Parse(text,config);
                return group>=40?studio::Bake(mesh,*forms,size,group,config,height):form::Bake(mesh,*forms,size,group,scale,seed,height);
            });
            if (!p.source) continue;
        }
        if ((p.type>=14 && p.type<=17) || (p.type>=21 && p.type<=24)) {
            const u32 size=s.posMap->Width(), height=s.posMap->Height();
            const int index=g["index"].I();
            const float3 dir=DirOf(g["dir"].I());
            const bool rain=p.type==17 || p.type==21;
            const float radius=p.type==22 ? std::clamp(g["widthCm"].F(1)*s.data.srcScale/
                std::max(g["unitToCm"].F(100),1e-5f),1e-8f,.25f) : 0;
            const auto key=std::to_string(s.revision)+"/"+std::to_string(size)+"x"+std::to_string(height)+"/"+
                std::to_string(rain?17:p.type)+"/"+std::to_string(rain || p.type>=23 ?g["dir"].I():index)+"/"+std::to_string(std::hash<float>{}(radius));
            if (std::max(size,height)>16384) { Status("Masque de sélection limité à 16384 px"); continue; }
            p.source=shapeMask(key,size,height,[=,type=p.type](const MeshData& mesh) { return BakeSelection(mesh,size,type,index,dir,radius,height); });
            if (!p.source) continue;
        }
        if (v.renderer.MeshGenerate(d, *ctx, s, l.mask, p)) smartMaskDone[l.mask] = sig;
    }
}

void App::DrawSmartMaskEditor(DocView& v, Id material) {
    Document& d = *v.doc;
    Layer* any = AnyMaterialLayer(d, material);
    if (!any) return;
    Json g;
    if (!any->generator.empty()) Json::Parse(any->generator, g);
    if (!g.IsObject()) g = Json::Object();
    const Json& cg = g;
    ImGui::SeparatorText("Masque intelligent");
    int sel = any->generator.empty() ? 0 : cg["type"].I(0) + 1;
    if (sel>=14) sel-=4;
    bool changed = false;
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::Combo("##gentype", &sel, kGenTypes)) {
        if (sel == 0) g = Json::Object();
        else {
            const int t = sel>=10 ? sel+3 : sel-1;
            // Sensible starting values per kind.
            static const float amounts[] = {0.25f, 0.4f, 0.35f, 0.5f, 0.5f, 0.5f, 0.3f, 1.0f, 0.5f};
            if (!g.Has("amount") || cg["type"].I(-1) != t) g = Gen(t, t>=13 ? .5f : amounts[t], 5, t == 5 || t>=14 ? 0.0f : 0.3f, 6);
            g["type"] = t;
            if (t==14) g["contrast"]=1;
            if (t>=27) {
                g["contrast"]=1.6;
                g["scale"]=t==32?83:t==33?15:t==35||t==36?42:6;
            }
        }
        changed = true;
    }
    ui::HelpTooltip("Le masque du matériau est calculé à partir de la forme du modèle.\nPeindre le masque reste possible : il est recalculé quand un réglage change.");
    if (sel > 0) {
        const int t = sel>=10 ? sel+3 : sel-1;
        auto slider = [&](const char* label, const char* key, float def, float lo, float hi, const char* fmt) {
            float x = cg[key].F(def);
            ImGui::SetNextItemWidth(-90 * dpi);
            if (ImGui::SliderFloat(label, &x, lo, hi, fmt)) { g[key] = x; changed = true; }
        };
        slider("Couverture", "amount", 0.5f, 0, 1, "%.2f");
        slider("Contraste", "contrast", 4, 0.5f, 20, "%.1f");
        slider("Bruit", "noise", 0.3f, 0, 1, "%.2f");
        slider("Échelle", "scale", 6, 0.5f, t>=32?160.f:40.f, "%.1f");
        if (t>=37 && t<=39) {
            slider("Humidité","moisture",.65f,0,1,"%.2f");
            slider("Croissance","growth",.8f,0,1,"%.2f");
        }
        slider("Graine", "seed", 0, 0, 65535, "%.0f");
        slider("Microdétail", "detailMix", 0, 0, 1, "%.2f");
        if (cg["detailMix"].F()>0) slider("Fréquence", "detailScale", 35, .1f, 500, "%.1f");
        if (t==40 && ImGui::BeginCombo("Rôle",cg["role"].S("handle").c_str())) {
            for (auto& role:studio::roles) if (ImGui::Selectable(role.name)) {g["role"]=role.name;changed=true;}
            ImGui::EndCombo();
        }
        if (t==41) {
            int k=cg["wearClass"].I(1)-1;
            if (ImGui::Combo("Fonction",&k,"Prise en main\0Glissement\0Graisse\0Chaleur\0Exposition\0")) {g["wearClass"]=k+1;changed=true;}
        }
        if (t>=48 && t<=50) {
            slider("Âge (ans)","years",12,0,120,"%.1f");
            slider("Température","temperature",18,-40,70,"%.1f");
            slider("Humidité","moisture",.7f,0,1,"%.2f");
            slider("Lumière","light",.65f,0,1,"%.2f");
        }
        if (t==22) {
            slider("Largeur (cm)","widthCm",1,.001f,100,"%.3f");
            slider("cm par unité source","unitToCm",100,.001f,1000,"%.3f");
        }
        if (t==13 || t==21 || t==23) slider("Longueur", "streakLength", 6, 1, 100, "%.1f");
        if (t == 8) {
            // Layer followed: another 3D layer (paint or material with a mask).
            const Id src = (Id)cg["source"].I(0);
            std::string cur = "(choisir)";
            if (Layer* a = src ? AnyMaterialLayer(d, src) : nullptr) cur = a->name;
            ImGui::SetNextItemWidth(-90 * dpi);
            if (ImGui::BeginCombo("Calque suivi", cur.c_str())) {
                for (Id m : MaterialIds(d)) {
                    if (CyclicAnchor(d, material, m)) continue;
                    Layer* a = AnyMaterialLayer(d, m);
                    if (!a || (!IsPaintLayer3D(d, m) && !a->mask)) continue;
                    if (ImGui::Selectable(a->name.c_str(), m == src)) { g["source"] = (int)m; g["channel"] = -1; changed = true; }
                }
                ImGui::EndCombo();
            }
            ui::HelpTooltip("Le masque suit ce que contient ce calque (sa peinture ou son masque) : il se met à jour quand on y peint.");
            int channel = cg["channel"].I(-1);
            const char* selected = channel >= 0 && channel < (int)PbrChannel::Count ? PbrChannelName((PbrChannel)channel) : "Couverture";
            if (ImGui::BeginCombo("Entrée du générateur", selected)) {
                if (ImGui::Selectable("Couverture", channel < 0)) { g["channel"] = -1; changed = true; }
                for (int c = 0; c < (int)PbrChannel::Count; ++c) {
                    auto* layer = MaterialChannelLayer(d, src, (PbrChannel)c);
                    if (layer && layer->surface && ImGui::Selectable(PbrChannelName((PbrChannel)c), channel == c)) {
                        g["channel"] = c;
                        changed = true;
                    }
                }
                ImGui::EndCombo();
            }
            int mode = cg["anchor"].I(0);
            ImGui::SetNextItemWidth(-90 * dpi);
            if (ImGui::Combo("Placement", &mode, "Dessus\0Bord\0Autour\0Ailleurs\0")) { g["anchor"] = mode; changed = true; }
            ui::HelpTooltip("Dessus : sur la peinture du calque suivi.  Bord : une bande à sa limite (usure, écaillage).\nAutour : un halo juste à côté (rouille autour d'une rayure).  Ailleurs : partout sauf dessus.");
            slider("Rayon", "radius", 8, 0, 64, "%.0f px");
        }
        if (t>=14 && t<=16) {
            const auto& mesh=v.mesh->data;
            int count=t==14 ? mesh.colorComponents : t==15 ? (int)mesh.partNames.size() : (int)mesh.materials.size();
            int idx=cg["index"].I();
            if (count<1) ImGui::TextDisabled("Source absente du maillage");
            else {
                if (ImGui::SliderInt("Indice",&idx,0,count-1)) { g["index"]=idx; changed=true; }
                if (idx>=0 && idx<count) ImGui::TextUnformatted(t==14 ? std::string(1,"RGBA"[idx]).c_str() : t==15 ?
                    mesh.partNames[idx].c_str() : mesh.materials[idx].name.c_str());
            }
        }
        if (t == 2 || t == 3 || t == 13 || t==17 || t==21 || t==23 || t==24 || (t>=37 && t<=39)) {
            int dir = cg["dir"].I(0);
            ImGui::SetNextItemWidth(-90 * dpi);
            if (ImGui::Combo("Direction", &dir, "Haut (+Y)\0Bas (-Y)\0+X\0-X\0+Z\0-Z\0")) { g["dir"] = dir; changed = true; }
        }
        bool inv = cg["invert"].B();
        if (ImGui::Checkbox("Inverser", &inv)) { g["invert"] = inv; changed = true; }
        if (NeedsMaps(t)) {
            ImGui::SameLine();
            if (mapsBake.running && mapsBake.view == &v) {
                ImGui::TextDisabled("cuisson %.0f %%", mapsBake.progress->load() * 100);
            } else if (v.mesh && v.mesh->maps) {
                if (ImGui::SmallButton("Recuire les cartes")) StartMeshMapsBake(v);
                ui::HelpTooltip("Occlusion, courbure et épaisseur du modèle, recalculées (après un changement d'UV).");
            } else {
                ImGui::TextDisabled("cartes du maillage à cuire...");
            }
        }
    }
    if (changed) {
        const std::string text = sel == 0 ? "" : cg.Dump(0);
        Edit e(d, v.history, "Masque intelligent");
        for (auto& l : d.S().layers) if (l.material == material) l.generator = text;
        if (!text.empty()) EnsureMaskEdit(d, material);
        e.Commit();
    }
}

// ------------------------------------------------------------------ smart materials

const std::vector<Json>& App::SmartMaterials() {
    auto& list = smartList;
    if (smartListLoaded) return list;
    smartListLoaded = true;
    list.clear();
    // Mask types: 0 edge wear, 1 cavity dirt, 2 dust, 3 gradient, 4 occlusion, 5 noise, 6 thin parts, 7 full, 8 follows a layer.
    const Json full = Gen(7, 1, 4, 0, 6);
    auto adaptive=[&](const char* id,Json stack) {
        stack["preset"]=id; stack["family"]="morphology";
        if (std::string_view(id)=="layered_skin") stack["finish"]=surface::LayeredSkin();
        list.push_back(std::move(stack));
    };
    adaptive("adaptive_panels",Smart("Maintenance industrielle","Panneaux ajustés aux faces, fixations, joints et cordons détectés.",{
        Lay("Tôle émaillée",{.108f,.172f,.204f},.39f,.48f,full,.5f),
        Lay("Rainures des panneaux",{.014f,.024f,.03f},.59f,.42f,Gen(30,.58f,2,0,4),.39f),
        Lay("Vis et évents",{.04f,.055f,.066f},.27f,.85f,Gen(31,.52f,1.8f,0,4),.54f),
        Lay("Interfaces mécaniques",{.38f,.25f,.082f},.42f,.83f,Gen(29,.58f,2,0,6),.54f),
        Lay("Joints",{.01f,.014f,.02f},.73f,0,Gen(28,.42f,2,0,8),.43f),
        Lay("Cordons détectés",{.37f,.32f,.27f},.36f,.91f,Gen(27,.59f,1.3f,.04f,6),.6f)}));
    adaptive("layered_skin",Smart("Peau multicouche","Derme vascularisé, tissu et pores suivant les courbures.",{
        Lay("Derme",{.48f,.215f,.139f},.49f,0,full,.5f),
        Lay("Capillaires",{.30f,.139f,.128f},.51f,0,Gen(34,.48f,1,0,4),.501f),
        Lay("Tissu cutané",{.565f,.269f,.168f},.45f,0,Gen(35,.49f,1,.05f,32),.505f),
        Lay("Pores",{.35f,.159f,.101f},.59f,0,Gen(32,.51f,1.3f,.04f,94),.494f)}));
    adaptive("dermal_scales",Smart("Écailles orientées","Plaques orientées par la courbure et stries fines.",{
        Lay("Interstices",{.009f,.025f,.03f},.61f,0,full,.46f),
        Lay("Écailles",{.085f,.32f,.24f},.31f,.09f,Gen(33,.55f,1.6f,0,15),.53f),
        Lay("Stries",{.18f,.41f,.275f},.43f,.05f,Gen(36,.28f,1.3f,.08f,66),.525f)}));
    adaptive("fibrous_tissue",Smart("Tissu fibreux","Faisceaux suivant la courbure, trame transversale et veines.",{
        Lay("Matrice",{.135f,.022f,.036f},.48f,0,full,.5f),
        Lay("Trame",{.38f,.074f,.067f},.43f,0,Gen(35,.48f,1,.1f,18),.52f),
        Lay("Faisceaux",{.61f,.22f,.13f},.37f,0,Gen(36,.38f,1.5f,.05f,52),.54f),
        Lay("Veines",{.15f,.019f,.04f},.39f,0,Gen(34,.53f,1.1f,0,4),.535f)}));
    adaptive("living_rock",Smart("Roche colonisée","Mousse, lichen et fructifications en relief selon exposition et humidité.",{
        Lay("Substrat",{.094f,.074f,.068f},.83f,0,full,.5f),
        Lay("Mousse",{.055f,.128f,.026f},.91f,0,Gen(37,.46f,3,.12f,7),.55f),
        Lay("Lichen",{.316f,.32f,.115f},.8f,0,Gen(38,.38f,2.4f,.12f,9),.53f),
        Lay("Champignons",{.59f,.225f,.073f},.46f,0,Gen(39,.54f,2,0,6),.61f)}));
    auto follow = [](int rel, int mode, float radius, float amount, float noise) {
        Json g = Gen(8, amount, 4, noise, 14);
        g["follow"] = rel;
        g["anchor"] = mode;
        g["radius"] = radius;
        return g;
    };
    list.push_back(Smart("Acier de radoub", "Émail, acier poli, oxydation des creux et dépôts exposés.",
        {Lay("Acier poli",{.43f,.46f,.48f},.27f,1,full),
         Lay("Émail bleu",{.09f,.19f,.22f},.4f,0,Gen(0,.27f,7,.37f,15,true)),
         Lay("Piqûres",{.16f,.052f,.02f},.84f,.14f,Gen(19,.35f,8,.08f,20),.39f),
         Lay("Oxyde",{.58f,.21f,.048f},.93f,0,Gen(18,.45f,5,.05f,7),.56f),
         Lay("Dépôts",{.5f,.47f,.4f},.95f,0,Gen(17,.42f,2,.15f,8))}));
    list.push_back(Smart("Cuivre de toiture", "Patine, ruissellement et polissage du cuivre.",
        {Lay("Cuivre",{.93f,.57f,.36f},.28f,1,full),
         Lay("Vert-de-gris",{.11f,.43f,.38f},.82f,.1f,Gen(19,.57f,4,.09f,10)),
         Lay("Pluie",{.32f,.63f,.56f},.63f,0,Gen(21,.68f,6,.06f,12)),
         Lay("Arêtes",{.87f,.52f,.29f},.21f,1,Gen(0,.19f,6,.31f,16))}));
    list.push_back(Smart("Métal peint usé", "Peinture écaillée sur les arêtes, métal apparent, saleté dans les creux.",
                         {Lay("Métal", {0.56f, 0.57f, 0.58f}, 0.45f, 1, full), Lay("Peinture", {0.62f, 0.09f, 0.07f}, 0.38f, 0, Gen(0, 0.22f, 7, 0.45f, 9, true)),
                          Lay("Saleté", {0.17f, 0.13f, 0.09f}, 0.95f, 0, Gen(1, 0.35f, 3, 0.35f, 7))}));
    list.push_back(Smart("Acier peint écaillé", "Peinture bleue écaillée sur les arêtes, rouille qui s'insinue au bord des éclats, saleté dans les creux.",
                         {Lay("Acier", {0.55f, 0.56f, 0.57f}, 0.4f, 1, full), Lay("Peinture", {0.08f, 0.2f, 0.42f}, 0.42f, 0, Gen(0, 0.25f, 8, 0.5f, 10, true)),
                          Lay("Rouille au bord des éclats", {0.4f, 0.17f, 0.05f}, 0.85f, 0.1f, follow(-1, 1, 6, 0.55f, 0.35f), 0.5f),
                          Lay("Saleté", {0.15f, 0.12f, 0.08f}, 0.95f, 0, Gen(1, 0.3f, 3, 0.35f, 7))}));
    list.push_back(Smart("Cuir patiné", "Cuir brun, assombri et lustré dans les creux, éclairci et mat sur les arêtes usées.",
                         {Lay("Cuir", {0.24f, 0.12f, 0.06f}, 0.6f, 0, Gen(7, 1, 4, 0, 6)), Lay("Patine des creux", {0.1f, 0.05f, 0.025f}, 0.4f, 0, Gen(1, 0.45f, 2, 0.4f, 9), 0.45f),
                          Lay("Usure claire", {0.42f, 0.27f, 0.15f}, 0.8f, 0, Gen(0, 0.3f, 3, 0.5f, 12))}));
    list.push_back(Smart("Béton taché", "Béton gris, coulures sombres vers le bas, mousse claire sur le dessus, salissures dans les creux.",
                         {Lay("Béton", {0.42f, 0.41f, 0.39f}, 0.92f, 0, Gen(7, 1, 4, 0, 6), 0.5f), Lay("Coulures", {0.2f, 0.19f, 0.17f}, 0.85f, 0, Gen(3, 0.4f, 2, 0.6f, 4, false, 1)),
                          Lay("Dépôt clair", {0.6f, 0.6f, 0.55f}, 0.95f, 0, Gen(2, 0.25f, 4, 0.5f, 8)), Lay("Saleté", {0.13f, 0.12f, 0.1f}, 0.95f, 0, Gen(1, 0.35f, 3, 0.3f, 7))}));
    list.push_back(Smart("Céramique ébréchée", "Émail blanc brillant, éclats sur les arêtes qui montrent la terre cuite, bordés d'une fine ligne sombre.",
                         {Lay("Terre cuite", {0.55f, 0.3f, 0.18f}, 0.85f, 0, Gen(7, 1, 4, 0, 6), 0.45f), Lay("Émail", {0.85f, 0.85f, 0.82f}, 0.08f, 0, Gen(0, 0.15f, 12, 0.55f, 14, true), 0.55f),
                          Lay("Bord des éclats", {0.16f, 0.12f, 0.1f}, 0.5f, 0, follow(-1, 1, 3, 0.6f, 0.2f))}));
    list.push_back(Smart("Jouet en plastique peint", "Plastique rouge brillant, peinture jaune écaillée sur les arêtes, poussière dans les creux.",
                         {Lay("Plastique", {0.7f, 0.06f, 0.05f}, 0.25f, 0, Gen(7, 1, 4, 0, 6)), Lay("Peinture jaune", {0.85f, 0.65f, 0.05f}, 0.35f, 0, Gen(0, 0.35f, 10, 0.5f, 8, true)),
                          Lay("Plastique apparent", {0.75f, 0.72f, 0.68f}, 0.5f, 0, follow(-1, 1, 4, 0.5f, 0.2f)),
                          Lay("Poussière", {0.45f, 0.42f, 0.38f}, 1.0f, 0, Gen(1, 0.3f, 3, 0.4f, 8))}));
    list.push_back(Smart("Fer forgé noirci", "Fer presque noir, arêtes polies brillantes par l'usage, rouille autour des parties polies.",
                         {Lay("Fer noirci", {0.06f, 0.06f, 0.065f}, 0.7f, 0.8f, Gen(7, 1, 4, 0, 6)), Lay("Arêtes polies", {0.6f, 0.6f, 0.6f}, 0.25f, 1, Gen(0, 0.2f, 6, 0.3f, 10)),
                          Lay("Rouille", {0.36f, 0.15f, 0.05f}, 0.9f, 0, follow(-1, 2, 18, 0.65f, 0.5f), 0.55f)}));
    list.push_back(Smart("Fer rouillé", "Fer brut, rouille dans les creux et par plaques.",
                         {Lay("Fer", {0.5f, 0.5f, 0.52f}, 0.55f, 1, full), Lay("Rouille des creux", {0.42f, 0.19f, 0.07f}, 0.9f, 0.1f, Gen(1, 0.5f, 3, 0.5f, 6), 0.55f),
                          Lay("Plaques de rouille", {0.5f, 0.24f, 0.09f}, 0.85f, 0.15f, Gen(5, 0.3f, 4, 0, 3), 0.53f)}));
    list.push_back(Smart("Plastique sale", "Plastique, saleté dans les creux et poussière sur le dessus.",
                         {Lay("Plastique", {0.86f, 0.86f, 0.84f}, 0.42f, 0, full), Lay("Saleté", {0.2f, 0.16f, 0.12f}, 0.9f, 0, Gen(1, 0.4f, 3, 0.3f, 8)),
                          Lay("Poussière", {0.62f, 0.6f, 0.56f}, 0.95f, 0, Gen(2, 0.3f, 4, 0.4f, 14))}));
    list.push_back(Smart("Bois verni usé", "Bois verni brillant, vernis parti sur les arêtes.",
                         {Lay("Bois verni", {0.42f, 0.25f, 0.12f}, 0.3f, 0, full), Lay("Bois à nu", {0.55f, 0.38f, 0.22f}, 0.8f, 0, Gen(0, 0.25f, 5, 0.4f, 10))}));
    list.push_back(Smart("Cuivre oxydé", "Cuivre, vert-de-gris dans les creux et par endroits.",
                         {Lay("Cuivre", {0.95f, 0.64f, 0.54f}, 0.3f, 1, full), Lay("Vert-de-gris", {0.3f, 0.58f, 0.48f}, 0.9f, 0, Gen(1, 0.55f, 3, 0.45f, 6))}));
    list.push_back(Smart("Chrome poussiéreux", "Chrome poli, poussière sur les surfaces tournées vers le haut.",
                         {Lay("Chrome", {0.92f, 0.92f, 0.94f}, 0.06f, 1, full), Lay("Poussière", {0.55f, 0.53f, 0.5f}, 0.95f, 0, Gen(2, 0.35f, 3, 0.5f, 16))}));
    list.push_back(Smart("Caoutchouc usé", "Caoutchouc noir, arêtes éclaircies par l'usure.",
                         {Lay("Caoutchouc", {0.05f, 0.05f, 0.05f}, 0.9f, 0, full), Lay("Usure", {0.22f, 0.22f, 0.22f}, 0.75f, 0, Gen(0, 0.18f, 4, 0.3f, 12))}));
    list.push_back(Smart("Pierre moussue", "Pierre, mousse en bas et dans les creux.",
                         {Lay("Pierre", {0.45f, 0.44f, 0.42f}, 0.9f, 0, full), Lay("Mousse (bas)", {0.2f, 0.33f, 0.1f}, 0.95f, 0, Gen(3, 0.3f, 3, 0.5f, 5, false, 1)),
                          Lay("Mousse (creux)", {0.18f, 0.3f, 0.09f}, 0.95f, 0, Gen(1, 0.3f, 3, 0.5f, 8))}));
    list.push_back(Smart("Peinture militaire", "Vert olive mat, métal sur les arêtes, boue en bas.",
                         {Lay("Métal", {0.45f, 0.45f, 0.46f}, 0.5f, 1, full), Lay("Peinture olive", {0.29f, 0.32f, 0.18f}, 0.65f, 0, Gen(0, 0.12f, 6, 0.4f, 10, true)),
                          Lay("Boue", {0.25f, 0.19f, 0.12f}, 0.95f, 0, Gen(3, 0.35f, 2.5f, 0.55f, 5, false, 1))}));
    list.push_back(Smart("Or patiné", "Or, creux assombris par la patine.",
                         {Lay("Or", {1.0f, 0.78f, 0.34f}, 0.22f, 1, full), Lay("Patine", {0.3f, 0.22f, 0.1f}, 0.7f, 0.6f, Gen(4, 0.45f, 3, 0.25f, 8))}));
    for (const auto& recipe:surface::library) list.push_back(surface::Definition(recipe,42));
    // Library: next to the exe (package), the repository's library/smartmaterials (development builds)
    // and the user's %LOCALAPPDATA%\Shaderixel\SmartMaterials; same JSON format as Smart() above.
    const std::vector<std::string> dirs = SmartMaterialDirs();
    std::set<std::string> names;
    for (auto& j : list) names.insert(j["name"].S());
    for (const std::string& dir : dirs) {
        std::error_code ec;
        for (auto& e : std::filesystem::directory_iterator(Utf8Path(dir), ec)) {
            if (e.path().extension() != ".json") continue;
            std::ifstream f(e.path(), std::ios::binary);
            std::stringstream ss;
            ss << f.rdbuf();
            Json j;
            if (Json::Parse(ss.str(), j) && j.Has("layers") && names.insert(j["name"].S()).second) {
                j["external"]=true;
                list.push_back(j);
            }
        }
    }
    return list;
}

std::vector<std::string> App::SmartMaterialDirs() {
    // Library: next to the exe (package), the repository's library/smartmaterials (development builds), the user's folder.
    std::vector<std::string> dirs = {ExeDir() + "/smartmaterials", ExeDir() + "/../../library/smartmaterials"};
    dirs.push_back(SmartMaterialUserDir());
    return dirs;
}

std::string App::SmartMaterialUserDir() {
    // The user's library (SX_SMARTUSERDIR: another folder, for tests).
    if (const char* t = getenv("SX_SMARTUSERDIR"); t && *t) return t;
    return UserDataDirectory("SmartMaterials");
}

gpu::Texture* App::SmartMaterialThumb(DocView&, const std::string& name) {
    // Preview on a sphere: thumbs/<name>.png in a library folder (made by --demo smartthumbs), loaded once.
    if (auto it = smartThumbs.find(name); it != smartThumbs.end()) return it->second.get();
    gpu::TexturePtr tex;
    for (const std::string& dir : SmartMaterialDirs()) {
        FILE* f = nullptr;
        if (_wfopen_s(&f, Utf8Path(dir + "/thumbs/" + name + ".png").c_str(), L"rb") != 0 || !f) continue;
        int w = 0, h = 0, comp = 0;
        stbi_uc* px = stbi_load_from_file(f, &w, &h, &comp, 4);
        fclose(f);
        if (px) {
            // Display values as they are (the UI shows sRGB textures directly).
            tex = gpu::Dev().CreateTexture((u32)w, (u32)h, gpu::Format::RGBA8, "SmartThumb");
            if (tex) ctx->Upload(tex.get(), px, (u32)w * 4);
            stbi_image_free(px);
        }
        break;
    }
    smartThumbs[name] = tex;  // missing: remembered too (name only)
    return tex.get();
}

void App::SaveViewCrop(const gpu::Readback& rb, ImVec4 rect, const std::string& path) {
    // Square around the center of a captured view (screen rect), box-filtered to 192 px.
    const float sc = (float)rb.width / std::max(ImGui::GetIO().DisplaySize.x, 1.0f);
    const float cx = (rect.x + rect.z) * 0.5f * sc, cy = (rect.y + rect.w) * 0.5f * sc;
    const float side = std::min(rect.z - rect.x, rect.w - rect.y) * 0.78f * sc;
    const int T = 192;
    std::vector<u8> px((size_t)T * T * 4);
    for (int y = 0; y < T; ++y)
        for (int x = 0; x < T; ++x) {
            float acc[3] = {};
            for (int sy = 0; sy < 3; ++sy)
                for (int sx = 0; sx < 3; ++sx) {
                    const int X = std::clamp((int)(cx - side * 0.5f + (x + (sx + 0.5f) / 3) * side / T), 0, (int)rb.width - 1);
                    const int Y = std::clamp((int)(cy - side * 0.5f + (y + (sy + 0.5f) / 3) * side / T), 0, (int)rb.height - 1);
                    const u8* p = &rb.data[((size_t)Y * rb.width + X) * 4];
                    for (int c = 0; c < 3; ++c) acc[c] += p[c];
                }
            u8* o = &px[((size_t)y * T + x) * 4];
            for (int c = 0; c < 3; ++c) o[c] = (u8)(acc[c] / 9 + 0.5f);
            o[3] = 255;
        }
    std::error_code ec;
    std::filesystem::create_directories(Utf8Path(path).parent_path(), ec);
    stbi_write_png(path.c_str(), T, T, 4, px.data(), T * 4);
}

bool App::SaveSmartMaterial(DocView& v, const std::string& name, const std::string& desc) {
    // The 3D layers of the project (fill materials, bottom to top) as a smart material of the user's library.
    Document& d = *v.doc;
    if (name.empty()) { Status("Matériau intelligent : donnez-lui un nom"); return false; }
    const std::string dir = SmartMaterialUserDir();
    if (dir.empty()) return false;
    std::vector<Id> mats = MaterialIds(d);
    std::reverse(mats.begin(), mats.end());  // bottom first, like the JSON
    std::vector<Id> saved;
    int skippedPaint = 0, paintedMasks = 0;
    for (Id m : mats) if (!IsPaintLayer3D(d, m) && !IsFolder3D(d, m)) saved.push_back(m);
    Json layers = Json::Array();
    for (Id m : saved) {
        Layer* any = AnyMaterialLayer(d, m);
        if (!any) continue;
        Json l = Json::Object();
        l["name"] = any->name;
        Json projection;
        if (Json::Parse(any->projection,projection) && projection["procedural"].IsObject())
            l["procedural"]=projection["procedural"];
        auto val = [&](PbrChannel c, float4& out) {
            Layer* cl = MaterialChannelLayer(d, m, c);
            if (!cl || cl->effect.params.empty()) return false;
            out = cl->effect.params[0];
            return true;
        };
        float4 p;
        if (val(PbrChannel::BaseColor, p)) {
            Json c = Json::Array();
            c.Push(LinearToSrgb(p.x));
            c.Push(LinearToSrgb(p.y));
            c.Push(LinearToSrgb(p.z));
            l["color"] = c;
        }
        if (val(PbrChannel::Roughness, p)) l["rough"] = LinearToSrgb(p.x);
        if (val(PbrChannel::Metallic, p)) l["metal"] = LinearToSrgb(p.x);
        if (val(PbrChannel::Height, p)) l["height"] = LinearToSrgb(p.x);
        Json g;
        if (!any->generator.empty() && Json::Parse(any->generator, g) && g.IsObject()) {
            if (g["type"].I(0) == 8) {
                // Follows another layer: kept when that layer is saved too (relative index), else full.
                const Id src = (Id)g["source"].I(0);
                const auto it = std::find(saved.begin(), saved.end(), src);
                const auto me = std::find(saved.begin(), saved.end(), m);
                if (it != saved.end() && it < me) g["follow"] = (int)(it - me);
                else g = Gen(7, 1, 4, 0, 6);
                Json clean = Json::Object();
                for (const char* k : {"type", "amount", "contrast", "noise", "scale", "seed", "invert", "dir", "anchor", "radius", "follow", "channel"})
                    if (g.Has(k)) clean[k] = g[k];
                g = clean;
            }
        } else {
            g = Gen(7, 1, 4, 0, 6);  // no smart mask: full (a painted mask cannot be carried to another model)
            ++paintedMasks;
        }
        l["mask"] = g;
        layers.Push(l);
    }
    for (Id m : mats) skippedPaint += IsPaintLayer3D(d, m) ? 1 : 0;
    if (layers.Size() == 0) { Status("Matériau intelligent : aucun calque de matériau à enregistrer"); return false; }
    Json sm = Json::Object();
    sm["name"] = name;
    sm["description"] = desc;
    sm["layers"] = layers;
    std::error_code ec;
    std::filesystem::create_directories(Utf8Path(dir), ec);
    std::ofstream output(Utf8Path(dir + "/" + name + ".json"), std::ios::binary);
    output << sm.Dump(1);
    output.close();
    if (!output) { Status("Échec de l’écriture de la bibliothèque"); return false; }
    // Preview: the 3D view as it is now (captured at the end of this frame).
    if (ImGuiWindow* w = ImGui::FindWindowByName("Vue 3D")) {
        smartSave.rect = ImVec4(w->InnerRect.Min.x, w->InnerRect.Min.y, w->InnerRect.Max.x, w->InnerRect.Max.y);
        smartSave.path = dir + "/thumbs/" + name + ".png";
        smartSave.name = name;
        smartSave.rb = gpu::Dev().CaptureNextFrame();
    }
    smartListLoaded = false;  // reloaded with the new one
    std::string msg = "Matériau intelligent « " + name + " » enregistré (" + std::to_string(layers.Size()) + " couches)";
    if (skippedPaint) msg += ", " + std::to_string(skippedPaint) + " calque(s) de peinture ignoré(s)";
    if (paintedMasks) msg += ", " + std::to_string(paintedMasks) + " masque(s) sans réglage intelligent enregistré(s) pleins";
    Status(msg);
    return true;
}

void App::PollSmartMaterialSave() {
    if (!smartSave.rb || !smartSave.rb->ready) return;
    SaveViewCrop(*smartSave.rb, smartSave.rect, smartSave.path);
    smartThumbs.erase(smartSave.name);
    smartSave.rb.reset();
}

bool App::DrawSmartMaterialGrid(DocView& v) {
    // Grid of the smart materials with their preview; a click applies one. True when one was applied.
    const auto& list = SmartMaterials();
    const float cell = 96 * dpi;
    const int cols = 4;
    bool applied = false;
    if (ImGui::BeginTable("##smartgrid", cols, ImGuiTableFlags_SizingFixedSame)) {
        for (size_t i = 0; i < list.size(); ++i) {
            const Json& sm = list[i];
            const std::string name = sm["name"].S("");
            ImGui::TableNextColumn();
            ImGui::PushID((int)i);
            ImGui::BeginGroup();
            const ImVec2 p = ImGui::GetCursorScreenPos();
            if (ImGui::InvisibleButton("##sm", ImVec2(cell, cell))) {
                ApplySmartMaterial(v, sm);
                applied = true;
            }
            const bool hot = ImGui::IsItemHovered();
            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->AddRectFilled(p, ImVec2(p.x + cell, p.y + cell), IM_COL32(22, 22, 26, 255), 6);
            if (gpu::Texture* t = SmartMaterialThumb(v, name))
                dl->AddImageRounded((ImTextureID)gpu::Dev().UiTextureId(t), p, ImVec2(p.x + cell, p.y + cell), ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, 6);
            else
                dl->AddText(ImVec2(p.x + 8, p.y + cell * 0.45f), cyui::palette().textDim, "(aperçu)");
            dl->AddRect(p, ImVec2(p.x + cell, p.y + cell), hot ? cyui::palette().accent : cyui::palette().line, 6, 0, hot ? 2.0f : 1.0f);
            if (hot) BigPreviewTooltip(SmartMaterialThumb(v, name), name, sm["description"].S(""), false);
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + cell);
            ImGui::TextUnformatted(name.c_str());
            ImGui::PopTextWrapPos();
            ImGui::EndGroup();
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ImGui::Separator();
    ImGui::TextDisabled("Enregistrer les calques 3D actuels comme matériau intelligent :");
    ImGui::SetNextItemWidth(200 * dpi);
    ImGui::InputTextWithHint("##smname", "nom", &smartSaveName);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(160 * dpi);
    ImGui::InputTextWithHint("##smdesc", "description", &smartSaveDesc);
    ImGui::SameLine();
    ImGui::BeginDisabled(smartSaveName.empty());
    if (ImGui::Button("Enregistrer") && SaveSmartMaterial(v, smartSaveName, smartSaveDesc)) applied = true;
    ImGui::EndDisabled();
    ui::HelpTooltip("Les calques de matériau (valeurs et masques intelligents) vont dans votre bibliothèque\n(%LOCALAPPDATA%\\Shaderixel\\SmartMaterials), avec l'aperçu de la vue 3D.\nLes calques de peinture et les masques peints ne sont pas transportables.");
    return applied;
}

void App::ApplySmartMaterial(DocView& v, const Json& def) {
    v.history.BeginGroup();
    Id last = 0;
    std::vector<Id> made;
    for (const Json& l : def["layers"].Elements()) {
        float3 col;
        const Json& c = l["color"];
        const bool hasC = c.Size() >= 3;
        if (hasC) col = {c.At(0).F(), c.At(1).F(), c.At(2).F()};
        float r = l["rough"].F(0.5f), m = l["metal"].F(0), h = l["height"].F(0.5f);
        const Json& mask = l["mask"];
        const bool full = mask["type"].I(7) == 7 && mask["noise"].F(0) <= 0;
        Id mat=0;
        if (l.Has("characterEffect")) {
            auto effect = Effects().Find(l["characterEffect"].S());
            if (!v.mesh || !effect || effect->category!="Characters") continue;
            auto& doc = *v.doc;
            const auto& mesh = v.mesh->data;
            const bool atlas = mesh.udims==std::vector<u16>{1001,1002,1003,1004}
                            && mesh.udimCols==2 && mesh.udimScale.empty();
            Edit change(doc,v.history,"Matériau de personnage");
            mat = doc.NewId();
            const auto sharedMask = doc.CreateSurface({1,1,1,1});
            using C = PbrChannel;
            const std::pair<C,int> channels[] = {{C::BaseColor,0},{C::Normal,1},{C::Roughness,2},
                {C::Occlusion,3},{C::Height,4},{C::User0,5},{C::Metallic,7}};
            for (auto [channel,index] : channels) {
                if (!FindChannelGroup(doc,channel)) continue;
                auto* layer = AddMaterialChannel(doc,mat,channel,l["name"].S(),sharedMask,{},1);
                if (!layer) continue;
                auto& fx = layer->effect;
                fx.effectId = effect->id;
                fx.params = effect->DefaultParams();
                for (size_t i=0; i<effect->params.size(); ++i) {
                    const auto& key = effect->params[i].id;
                    auto& value = fx.params[i];
                    if (key=="map_index") value.x = float(index);
                    else if (key=="zone") {
                        if (atlas) value.x = 4;
                    } else if (def["dna"].Has(key)) {
                        const auto& p = def["dna"][key];
                        if (p.IsArray()) value = {p.At(0).F(),p.At(1).F(),p.At(2).F(),1};
                        else value.x = p.F();
                    }
                }
            }
            doc.SyncGraph();
            change.Commit();
        } else if (l["procedural"].IsObject()) {
            Json config=Json::Object();
            config["procedural"]=l["procedural"];
            mat=AddProjectedMaterial(v,"",l["name"].S("Surface procédurale"));
            float w=0,h=0;
            if (mat && def["size"].IsObject() && !ReliefOf(*v.doc).Valid() && procedural::ReadSize(def["size"],w,h).empty()) SetReliefSize(v,w,h,{});
            if (mat) ApplyProjection(v,mat,config,procedural::ChannelsOf(l["procedural"]));
        } else mat = AddMaterialLayerValues(v, l["name"].S("Couche"), hasC ? &col : nullptr, l.Has("rough") ? &r : nullptr, l.Has("metal") ? &m : nullptr,
                                        l.Has("height") ? &h : nullptr, full);
        if (!mat) continue;
        made.push_back(mat);
        if (!full) {
            Json mk = mask;
            if (mk["type"].I(0) == 8 && mk.Has("follow")) {
                // Follows an earlier layer of this smart material (-1: the one just below).
                const int k = (int)made.size() - 1 + mk["follow"].I(-1);
                mk["source"] = k >= 0 && k + 1 < (int)made.size() ? (int)made[k] : 0;
            }
            const std::string text = mk.Dump(0);
            Edit e(*v.doc, v.history, "Masque intelligent");
            for (auto& x : v.doc->S().layers) if (x.material == mat) x.generator = text;
            EnsureMaskEdit(*v.doc, mat);
            e.Commit();
        }
        last = mat;
    }
    if (last && def["finish"].IsObject()) {
        Edit finish(*v.doc, v.history, "Finition de surface");
        v.doc->S().inputs.sources["finish"]=def["finish"];
        finish.Commit();
    }
    if (last && def["studio"].IsObject()) {
        Edit settings(*v.doc,v.history,"Paramètres de production");
        auto& state=v.doc->S();
        state.inputs.sources["studio"]=def["studio"];
        if (def["studio"]["semantics"].IsObject()) state.inputs.sources["semantics"]=def["studio"]["semantics"];
        if (def["studio"].Has("pomScale")) {
            state.pom={};state.pom.enabled=true;state.pom.scale=def["studio"]["pomScale"].F();
            state.pom.minSteps=12;state.pom.maxSteps=56;
        }
        settings.Commit();
    }
    v.history.EndGroup();
    if (last) SelectMaterial(*v.doc, last);
    Status("Matériau intelligent « " + def["name"].S() + " » : " + std::to_string(def["layers"].Size()) + " couches");
}

// ------------------------------------------------------------------ mesh operators

namespace {
struct MeshOp { int type; const char* name; const char* help; int dir; bool mask; };
const MeshOp kMeshMaps[] = {
    {9, "Normale (monde)", "La direction de la surface en couleur (X rouge, Y vert, Z bleu) : repérer les faces, base d'effets directionnels.", 0, false},
    {10, "Position", "La position de chaque point dans la boîte du modèle en couleur : dégradés, masques par zone.", 0, false},
    {4, "Occlusion ambiante", "Les zones peu exposées à la lumière ambiante sont sombres (creux, coins, dessous).", 0, false},
    {11, "Courbure", "Gris moyen sur le plat, clair sur les arêtes bombées, sombre dans les creux.", 0, false},
    {12, "Détection des bords", "Les arêtes et les plis du modèle en blanc, le reste en noir.", 0, false},
    {1, "Creux", "Les creux et zones occluses en blanc (saleté, crasse).", 0, false},
    {6, "Épaisseur", "Les parties fines en sombre, les parties épaisses en clair.", 0, false},
    {3, "Dégradé haut / bas", "Un dégradé du bas (noir) vers le haut (blanc) du modèle.", 0, false},
    {5, "Bruit 3D", "Un bruit continu à travers les coutures UV.", 0, false},
};
const MeshOp kMeshMasks[] = {
    {0, "Usure des arêtes", "Matériau du pinceau sur les arêtes bombées (peinture écaillée, métal usé).", 0, true},
    {1, "Saleté des creux", "Matériau du pinceau dans les creux et zones occluses.", 0, true},
    {2, "Poussière (dessus)", "Matériau du pinceau sur les faces tournées vers le haut.", 0, true},
    {4, "Occlusion", "Matériau du pinceau dans les zones peu éclairées.", 0, true},
    {6, "Parties fines", "Matériau du pinceau sur les parties fines du modèle.", 0, true},
    {3, "Dégradé", "Matériau du pinceau du bas vers le haut du modèle.", 0, true},
    {5, "Bruit", "Matériau du pinceau en taches de bruit 3D.", 0, true},
};
const MeshOp* FindOp(int type, bool mask) {
    for (const MeshOp& o : mask ? std::span<const MeshOp>(kMeshMasks) : std::span<const MeshOp>(kMeshMaps))
        if (o.type == type) return &o;
    return nullptr;
}
}  // namespace

void App::AddMeshMapLayer(DocView& v, int type, bool asMask) {
    if (!v.mesh) return;
    Document& d = *v.doc;
    const MeshOp* op = FindOp(type, asMask);
    const std::string name = Tr(op ? op->name : "Carte du maillage");
    if (asMask) {
        // A material (the brush's values) masked by the smart mask of this kind.
        const float3 col{fg.x, fg.y, fg.z};
        const float rough = brush3D.rough, metal = brush3D.metal;
        Id m = AddMaterialLayerValues(v, name, brush3D.use[(int)PbrChannel::BaseColor] ? &col : nullptr,
                                      brush3D.use[(int)PbrChannel::Roughness] ? &rough : nullptr,
                                      brush3D.use[(int)PbrChannel::Metallic] ? &metal : nullptr, nullptr, false);
        if (!m) return;
        static const float amounts[] = {0.25f, 0.4f, 0.35f, 0.5f, 0.5f, 0.5f, 0.3f, 1.0f, 0.5f};
        const Json g = Gen(type, amounts[std::clamp(type, 0, 8)], 5, type == 5 ? 0.0f : 0.3f, 6);
        Edit e(d, v.history, "Masque intelligent");
        for (auto& l : d.S().layers) if (l.material == m) l.generator = g.Dump(0);
        EnsureMaskEdit(d, m);
        e.Commit();
        Status(Tr("Matériau masqué ajouté : ") + name);
        return;
    }
    // A paint layer whose color is the map (the other channels left empty): painted over, hidden, blended like any layer.
    const Id m = AddPaintLayer3D(v, name);
    Layer* bc = MaterialChannelLayer(d, m, PbrChannel::BaseColor);
    if (!bc || !bc->surface) return;
    meshMapJobs.push_back({&v, bc->surface, type, false, 0});
    if (NeedsMaps(type) && !(v.mesh->maps && v.mesh->mapsForRevision == v.mesh->revision))
        Status(Tr("Cuisson des cartes du maillage, le calque se remplit ensuite : ") + name);
    else Status(Tr("Calque ajouté : ") + name);
}

bool App::DrawMeshOperatorMenu(DocView& v) {
    bool done = false;
    auto list = [&](std::span<const MeshOp> ops, bool mask) {
        for (const MeshOp& o : ops) {
            ImGui::PushID(o.type + (mask ? 100 : 0));
            if (ImGui::Selectable(TrC(o.name), false, 0, ImVec2(ImGui::GetFontSize() * 16, 0))) {
                AddMeshMapLayer(v, o.type, mask);
                done = true;
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", TrC(o.help));
            ImGui::PopID();
        }
    };
    ImGui::SeparatorText("Carte du maillage (nouveau calque)");
    list(kMeshMaps, false);
    ImGui::SeparatorText("Matériau du pinceau masqué par");
    list(kMeshMasks, true);
    ImGui::TextDisabled("Occlusion, courbure et épaisseur sont cuites une fois\n(quelques secondes), puis réutilisées.");
    return done;
}

}  // namespace sx

// Paint 3D project -> Unreal: the model (OBJ, original units), the textures
// (BaseColor, Normal, ORM, Emissive) and a material description (.sxmat.json)
// that the Shaderixel Link plugin reads to import everything at once: textures
// with the right settings, a material instance and the static mesh with it.
// The settings travel with the project (.sx3d meta "unreal").
#include "ui/App.h"
#include "ui/Procedural.h"
#include "ui/IceInspection.h"
#include "ui/DecalPackage.h"
#include "ui/Filter.h"
#include "ui/Theme.h"

#include <imgui_stdlib.h>
#include <filesystem>
#include <fstream>
#include <utility>

namespace sx {

namespace {
std::string AssetSafe(std::string s) {
    for (auto& c : s)
        if (!std::isalnum((unsigned char)c) && c != '_' && c != '-') c = '_';
    return s.empty() ? std::string("Shaderixel") : s;
}
}  // namespace

Json App::UnrealSettings(Document& d) {
    Json u;
    if (d.unrealSettings.empty() || !Json::Parse(d.unrealSettings, u) || !u.IsObject()) u = Json::Object();
    const Json& c = u;
    std::string stem = d.path.empty() ? d.Name() : PathUtf8(Utf8Path(d.path).stem());
    if (auto p = stem.find(" (3D)"); p != std::string::npos) stem.erase(p);
    if (!c.Has("name")) u["name"] = AssetSafe(stem);
    if (!c.Has("contentFolder")) u["contentFolder"] = std::string("/Game/Shaderixel/") + c["name"].S();
    if (!c.Has("importScale")) u["importScale"] = 100.0f;
    if (!c.Has("twoSided")) u["twoSided"] = false;
    if (!c.Has("emissiveStrength")) u["emissiveStrength"] = 1.0f;
    return u;
}

std::string App::ExportForUnreal(DocView& v, const std::string& folder, bool materialOnly, const std::string& published) {
    Document& d = *v.doc;
    if (!v.mesh || d.kind != 1) { Status("Export Unreal : ouvrez un projet Paint 3D"); return ""; }
    Json u = UnrealSettings(d);
    const std::string name = AssetSafe(u["name"].S());
    std::error_code ec;
    std::filesystem::create_directories(Utf8Path(folder), ec);
    std::string err;
    const std::string obj = name + ".obj";
    // One texture set (the whole texture) with the UVs as packed in it: material tiles and UDIM cells included, the
    // mesh and the textures listed below always match.
    if (!materialOnly && !SaveObj(folder + "/" + obj, v.mesh->data, true, &err, false)) { Status("Export Unreal : " + err); return ""; }
    const bool emissive = (d.pbrChannels & (1u << (int)PbrChannel::Emissive)) != 0;
    // The description read by the plugin.
    Json m = Json::Object();
    m["format"] = "shaderixel-material";
    m["version"] = 2;
    m["name"] = name;
    m["contentFolder"] = u["contentFolder"].S();
    m["source"] = d.path;
    if (!d.path.empty()) {  // still finds the project once both are moved together
        const auto from = std::filesystem::absolute(Utf8Path(published.empty() ? folder : published), ec);
        const auto relative = Utf8Path(d.path).lexically_relative(from);
        if (!relative.empty() && !relative.is_absolute()) {
            auto text = PathUtf8(relative);
            std::ranges::replace(text, char(92), char(47));
            m["sourceRelative"] = text;
        }
    }
    Json mesh = Json::Object();
    mesh["file"] = obj;
    mesh["asset"] = "SM_" + name;
    mesh["axes"] = "obj-y-up";            // Unreal X = -Z, Y = X, Z = Y
    mesh["importScale"] = u["importScale"].F(100);  // file units -> centimeters
    if (!materialOnly) m["mesh"] = mesh;
    m["materialOnly"] = materialOnly;
    const MaterialUVs uv(v.mesh->data);
    m["uv"] = uv.Describe();
    m["uv"]["space"] = "texture-top-left";
    m["uv"]["packedUdim"] = !v.mesh->data.udims.empty();
    const auto& pom = d.S().pom;
    const auto& inputs = d.S().inputs;
    const Json& ice = inputs.ice;
    const bool scattering = ice["enabled"].B();
    if (scattering && (!inputs.masks || pom.enabled || !u["parent"].S().empty() ||
                       (d.pbrChannels & (1u << int(PbrChannel::Opacity))))) {
        Status("Glace opaque : masques requis, sans POM, découpe ni parent personnalisé.");
        return "";
    }
    Json mat = Json::Object();
    mat["asset"] = "MI_" + name;
    mat["parent"] = u["parent"].S(); // empty selects the plugin parent on import
    const Json& f=inputs.sources["finish"];
    const bool detail=u["detail"].B() || f["microRelief"].F()>0 || u.Has("variation") || u.Has("detailScale") || u.Has("variationSeed");
    const bool extended=(f.IsObject() || detail) && u["parent"].S().empty();
    const bool subsurface=scattering || (extended && f["scatter"].F()>0);
    std::string standard = scattering ? "M_ShaderixelIce" : !pom.enabled ? "M_ShaderixelPBR2" :
                           uv.outside ? "M_ShaderixelPBR_POM_Tiled" : "M_ShaderixelPBR_POM_HQ";
    if (extended) {
        standard = scattering ? "M_ShaderixelSurface1_Mask" : subsurface ? "M_ShaderixelSurface1_SSS" : "M_ShaderixelSurface1_Coat";
        if (pom.enabled) standard+=uv.outside?"_Tiled":"_POM";
        if (detail) standard.replace(standard.find("Surface1"),8,"Surface2");
        mat["surfaceVersion"]=detail?2:1;
        mat["shadingModel"]=subsurface?"Subsurface":"ClearCoat";
    }
    mat["defaultParent"] = std::string("/Game/Shaderixel/") + standard + "." + standard;
    mat["expectedParent"] = u["parent"].S().empty() ? mat["defaultParent"].S() : u["parent"].S();
    mat["normalConvention"] = "DirectX";
    m["warnings"] = Json::Array();
    if (inputs.material || inputs.masks) {
        m["sourceMaps"] = inputs.sources;
        m["bakedCorrections"] = Json::Array();
        for (const auto& mask : inputs.corrections) m["bakedCorrections"].Push(mask);
        m["heightUsage"] = pom.enabled ? "POM" : "disabled";
    }
    if (inputs.profile.IsObject()) {
        m["maskProfile"] = inputs.profile;
        if (inputs.profile.Has("warning")) m["warnings"].Push(inputs.profile["warning"]);
    }
    if (pom.enabled && uv.outside)
        m["warnings"].Push("UV hors de [0,1]. Le parent POM doit accepter les textures répétées.");
    if (pom.enabled && !u["parent"].S().empty())
        m["warnings"].Push("Parent personnalisé. Vérifiez Height, POMScale et le mode d’adressage des UV dans Unreal.");
    mat["twoSided"] = u["twoSided"].B();
    Json scalars = Json::Object();
    scalars["EmissiveStrength"] = u["emissiveStrength"].F(1);
    if (scattering) {
        mat["shadingModel"] = "Subsurface";
        mat["vectors"]["TransmissionTint"] = ice["TransmissionTint"];
        for (auto k : {"ScatterStrength","DepthCm","Scale"}) scalars[k] = ice[k];
        scalars["SpanCm"] = inputs.profile["spanCm"];
        m["ice"] = ice;
        m["effectiveDiffusion"]=iceqa::Effective(inputs)["unreal"];
        if (iceqa::UseFinish(inputs)) m["warnings"].Push("La finition fournit la profondeur, la force et la teinte. La glace fournit l’épaisseur.");
        m["warnings"].Push("Diffusion raster approximative. Scale correspond à une échelle uniforme. Les mips autorisés ne mesurent pas la résidence GPU.");
    }
    Json report=Json::Object();
    for (auto k:{"baked","dynamic","ignored","unverified"}) report[k]=Json::Array();
    report["baked"].Push("PBR channels");
    if (!inputs.corrections.empty()) report["baked"].Push("PBR masks");
    if (std::ranges::any_of(d.S().layers,[](const auto& layer){return !layer.generator.empty();})) report["baked"].Push("smart masks");
    bool procedural=false, triplanar=false;
    for (auto& layer:d.S().layers) if (!layer.projection.empty()) {
        Json projection;
        if (Json::Parse(layer.projection,projection) && projection.Has("procedural")) procedural=true;
        else triplanar=true;
    }
    if (triplanar) report["baked"].Push("triplanar");
    if (procedural) report["baked"].Push("procedural PBR channels");
    if (f["preset"].S()=="layered_skin") {
        mat["skinProfile"]=f;
        report["ignored"].Push("Layered skin diffusion and pigmentation require a custom shader. Standard parent uses single-profile SSS.");
    }
    if (f["transmission"].F()>0) report["ignored"].Push("refraction and volume absorption on opaque parent");
    if (pom.enabled && f["depthOffset"].B(true)) report["ignored"].Push("viewport POM depth buffer offset");
    if (extended) {
        scalars["FilmNm"]=f["filmNm"].F(420);
        scalars["Iridescence"]=f["iridescence"].F();
        scalars["Frost"]=f["frost"].F();
        if (subsurface) {
            if (iceqa::UseFinish(inputs)) {
                scalars["ScatterStrength"]=f["scatter"];
                scalars["DepthCm"]=f["depthCm"].F(1);
                if (f.Has("tint")) mat["vectors"]["TransmissionTint"]=f["tint"];
            }
            if (!scattering) scalars["ThicknessCm"]=f["thicknessCm"].F(1);
            if (f["coat"].F()) report["ignored"].Push("coat on Subsurface");
            if (f["anisotropy"].F()) report["ignored"].Push("anisotropy on Subsurface");
        } else {
            scalars["Coat"]=f["coat"].F();
            scalars["CoatRoughness"]=f["coatRoughness"].F(.14f);
            scalars["Anisotropy"]=f["anisotropy"].F();
        }
        if (detail) {
            scalars["MicroRelief"]=f["microRelief"].F();
            scalars["DetailScale"]=u["detailScale"].F(192);
            scalars["Variation"]=u["variation"].F();
            scalars["VariationSeed"]=u["variationSeed"].I();
            report["unverified"].Push("UV microdetail differs from object-space preview");
        }
        if (pom.enabled) scalars["POMSelfShadow"]=f["selfShadow"].F();
        else if (f["selfShadow"].F()) report["ignored"].Push("POM disabled");
    } else if (f.IsObject()) report["ignored"].Push("finish on custom parent");
    if (f.IsObject()) m["finish"]=f;
    mat["scalars"] = scalars;
    m["material"] = mat;
    Json texs = Json::Array();
    auto add = [&](const char* role, bool srgb, const char* compression, const char* param) {
        Json t = Json::Object();
        t["role"] = role;
        t["file"] = "T_" + name + "_" + role + ".png";
        t["asset"] = "T_" + name + "_" + role;
        t["parameter"] = param;
        t["srgb"] = srgb;
        t["compression"] = compression;
        if (scattering) t["mipBias"] = ice["mipBias"];
        if (u.Has("mipBias")) t["mipBias"]=u["mipBias"].I();
        if (u.Has("maxSize")) t["maxSize"]=u["maxSize"].I();
        if (std::string(role)=="BaseColor" && u.Has("colorCompression")) t["compression"]=u["colorCompression"];
        if (u["shareTextures"].B()) t["shared"]=true;
        if (std::string(role) == "ORM") {
            Json ch = Json::Object();
            ch["R"] = "AmbientOcclusion";
            ch["G"] = "Roughness";
            ch["B"] = "Metallic";
            t["channels"] = ch;
        }
        texs.Push(t);
    };
    add("BaseColor", true, scattering ? "BC7" : "Default", "BaseColor");
    if (scattering) {
        add("IceMask", false, "Masks", "IceMask");
        if (!decalio::Write(Utf8Path(folder + "/T_" + name + "_IceMask.png"), inputs.masks->data(), inputs.masks->size())) {
            Status("Écriture du masque de glace impossible");
            return "";
        }
    }
    if (inputs.optics) {
        const auto file="T_"+name+"_Optics.png";
        if (!decalio::Write(Utf8Path(folder+"/"+file),inputs.optics->data(),inputs.optics->size())) {
            Status("Écriture des corrections optiques impossible");return "";
        }
        m["opticalAdjustments"]["file"]=file;
        m["opticalAdjustments"]["encoding"]="RGB coat/transmission/scatter, linear (byte - 128) / 127";
        report["ignored"].Push("Local optical corrections supplied separately for custom parents");
    }
    gpu::Texture* opacity = d.pbrChannels & (1u << int(PbrChannel::Opacity)) ? ChannelTexture(v, PbrChannel::Opacity) : nullptr;
    if (opacity) {
        m["opacity"]["file"] = "T_" + name + "_Opacity.png";
        m["opacity"]["encoding"] = "R, linear, 1 = opaque";
        report["ignored"].Push("Opacity supplied separately: the standard parents are opaque. Connect it in a masked or translucent parent.");
    }
    add("Normal", false, "Normalmap", "Normal");
    add("ORM", false, "Masks", "ORM");
    if (emissive) add("Emissive", true, "Default", "Emissive");
    if (pom.enabled) {
        add("Height", false, "Masks", "Height");
        m["pom"] = PomProperties(pom);
        auto& params = m["material"]["scalars"];
        params["POMScale"] = pom.scale;
        params["POMMinSteps"] = pom.minSteps;
        params["POMMaxSteps"] = pom.maxSteps;
    }
    // The standard parents read Height for the parallax only: without it the map is still delivered, for a parent of the
    // project (displacement, blending by height).
    gpu::Texture* spareHeight = !pom.enabled && (d.pbrChannels & (1u << int(PbrChannel::Height))) ? ChannelTexture(v, PbrChannel::Height) : nullptr;
    if (spareHeight) {
        m["height"]["file"] = "T_" + name + "_Height.png";
        m["height"]["encoding"] = "gray 16 bits, linear, 1 = top";
        if (const auto relief = ReliefOf(d); relief.Valid()) {
            m["height"]["depthMm"] = relief.depthMm;
            m["height"]["pomScale"] = relief.depthMm / (relief.widthCm * 10);
        }
        report["ignored"].Push("Height supplied separately: POM is off in this project. Turn it on, or connect the map in a parent of your own.");
    }
    if (const Json& roles = inputs.sources["vertexColors"]; roles.IsObject()) {
        m["vertexColors"] = roles;
        report["ignored"].Push("Vertex colors are not carried by the OBJ model: import the glTF of paint3d.export_gltf to use them.");
    }
    m["textures"] = texs;
    auto& dynamic=report[u["parent"].S().empty()?"dynamic":"unverified"];
    for (const auto& map:texs.Elements()) dynamic.Push(map["parameter"]);
    const Json& material=m["material"];
    for (auto key:{"scalars","vectors"}) for (auto& [k,value]:material[key].Items()) dynamic.Push(k);
    report["sourceSize"]=d.Width();
    if (u.Has("maxSize")) report["maxSize"]=u["maxSize"];
    report["shared"]=u["shareTextures"].B();
    m["delivery"]=report;
    for (auto& entry:report["ignored"].Elements()) m["warnings"].Push(entry.S());
    if (!materialOnly && std::ranges::any_of(d.S().decals, [](const auto& decal) { return decal.enabled; })) {
        std::string subdir = name + "_Decals";
        for (int i = 2; std::filesystem::exists(Utf8Path(folder + "/" + subdir), ec); ++i)
            subdir = name + "_Decals_" + std::to_string(i);
        const auto pack = ExportDecals(v, PathUtf8(std::filesystem::absolute(Utf8Path(folder + "/" + subdir))));
        if (!pack.errorCode.empty()) { Status(pack.errorMessage); return ""; }
        m["decalManifest"] = subdir + "/Decals.sxdecals.json";
    }
    const std::string desc = folder + "/" + name + ".sxmat.json";
    std::ofstream out(Utf8Path(desc), std::ios::binary);
    out << m.Dump(1);
    out.close();
    if (!out) { Status("Export Unreal impossible : " + desc); return ""; }
    if (pom.enabled) {
        auto path = folder + "/T_" + name + "_Height.png";
        if (pom.heightMap) {
            if (!decalio::Write(Utf8Path(path), pom.heightMap->data(), pom.heightMap->size())) {
                Status("Écriture impossible : " + path); return "";
            }
        } else {
            auto* height = ChannelTexture(v, PbrChannel::Height);
            auto rb = height ? v.renderer.ExportRGBA8(*ctx, height) : nullptr;
            if (!rb) { Status("Canal Hauteur indisponible"); return ""; }
            exports.push_back({path, rb, {}});
        }
    }
    if (spareHeight) {
        PendingExport job;
        job.path = folder + "/T_" + name + "_Height.png";
        job.rb = ctx->ReadbackTexture(spareHeight);
        job.gray = true;
        exports.push_back(std::move(job));
    }
    if (opacity) {
        auto rb = v.renderer.ExportRGBA8(*ctx, opacity);
        if (!rb) { Status("Canal Opacité indisponible"); return ""; }
        exports.push_back({folder + "/T_" + name + "_Opacity.png", rb, {}});
    }
    // Queue GPU work only after synchronous validation and writes succeeded.
    const int keep = d.exportTemplate;
    d.exportTemplate = 1;
    exportWholeTexture = true;
    ExportProjectTextures(v, folder + "/T_" + name + ".png");
    exportWholeTexture = false;
    d.exportTemplate = keep;
    // Kept with the project.
    d.unrealSettings = u.Dump(0);
    Status("Export Unreal : " + desc + (materialOnly ? " (matériau seul)" : " (modèle, textures, matériau)"));
    return desc;
}

void App::DrawUnrealExportDialog() {
    if (!unrealDialog) return;
    DocView* v = Active();
    if (!v || v->doc->kind != 1) { unrealDialog = false; return; }
    Document& d = *v->doc;
    ImGui::SetNextWindowSize(ImVec2(520 * dpi, 0), ImGuiCond_Appearing);
    if (!ImGui::Begin("Exporter pour Unreal", &unrealDialog, ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_AlwaysAutoResize)) { ImGui::End(); return; }
    ui::FilterBox("Filtrer (Ctrl+F)...", 320.0f * dpi);
    Json u = UnrealSettings(d);
    bool changed = false;
    ImGui::TextWrapped("Le modèle, ses textures (couleur, normale, ORM, émissif) et la description du matériau, "
                       "importés d'un coup dans Unreal par le plugin Shaderixel Link : textures réglées (sRGB, compression), "
                       "instance de matériau et maillage statique avec ce matériau.");
    ImGui::Separator();
    ImGui::PushItemWidth(300 * dpi);
    std::string name = u["name"].S();
    if (ImGui::InputText("Nom", &name)) { u["name"] = name; changed = true; }
    ui::HelpTooltip("Les assets s'appelleront SM_<nom>, MI_<nom>, T_<nom>_BaseColor...");
    std::string folder = u["contentFolder"].S();
    if (ImGui::InputText("Dossier Unreal", &folder)) { u["contentFolder"] = folder; changed = true; }
    ui::HelpTooltip("Dossier du Content Browser proposé à l'import (le plugin peut en choisir un autre).");
    float scale = u["importScale"].F(100);
    if (ImGui::DragFloat("Échelle d'import", &scale, 0.5f, 0.001f, 10000, "x %.3g")) { u["importScale"] = scale; changed = true; }
    ui::HelpTooltip("Unités du fichier d'origine vers les centimètres d'Unreal : 100 pour un modèle en mètres, 1 en centimètres.");
    float em = u["emissiveStrength"].F(1);
    if (ImGui::DragFloat("Intensité émissive", &em, 0.05f, 0, 100, "%.2f")) { u["emissiveStrength"] = em; changed = true; }
    bool share=u["shareTextures"].B();
    if (ImGui::Checkbox("Mutualiser les textures identiques",&share)) { u["shareTextures"]=share; changed=true; }
    int bias=u["mipBias"].I(std::as_const(d.S().inputs).ice["mipBias"].I());
    if (ImGui::SliderInt("Décalage des mips",&bias,0,6)) { u["mipBias"]=bias; changed=true; }
    bool two = u["twoSided"].B();
    if (ImGui::Checkbox("Double face", &two)) { u["twoSided"] = two; changed = true; }
    std::string parent = u["parent"].S();
    const char* defaultParent = !d.S().pom.enabled ? "M_ShaderixelPBR2" :
        v->mesh->repeatMaterialUV ? "M_ShaderixelPBR_POM_Tiled" : "M_ShaderixelPBR_POM_HQ";
    if (ImGui::InputTextWithHint("Matériau parent", defaultParent, &parent)) { u["parent"] = parent; changed = true; }
    ui::HelpTooltip("Chemin d'un matériau de votre projet (ex. /Game/Materials/M_Master) ayant les paramètres\nBaseColor, Normal, ORM, Emissive (textures) et EmissiveStrength ; vide : celui du plugin.");
    ImGui::PopItemWidth();
    bool materialOnly = u["materialOnly"].B();
    if (ImGui::Checkbox("Matériau seul (sans modèle ni décalques)", &materialOnly)) { u["materialOnly"] = materialOnly; changed = true; }
    if (d.S().pom.enabled && v->mesh->repeatMaterialUV) ImGui::TextDisabled("UV hors de [0,1] (POM répété)");
    if (changed) {
        d.unrealSettings = u.Dump(0);
        d.dirty = true;
    }
    ImGui::Separator();
    if (ImGui::Button("Exporter...", ImVec2(140 * dpi, 0))) {
        std::string f = platform::SaveFileDialog(hwnd, L"Description de matériau Shaderixel (*.sxmat.json)\0*.sxmat.json\0", L"sxmat.json");
        if (!f.empty()) {
            WhenMaterialsReady(*v, "unreal", [this, folder = PathUtf8(Utf8Path(f).parent_path()), materialOnly](DocView& view) {
                ExportForUnreal(view, folder, materialOnly);
            });
            unrealDialog = false;
        }
    }
    ImGui::SameLine();
    ImGui::TextDisabled("Réglages enregistrés avec le projet (.sx3d)");
    ImGui::TextWrapped("Dans Unreal : Outils > Importer un modèle Shaderixel... (le .sxmat.json, ou directement le .sx3d). "
                       "Un .sxmat.json posé à côté d'un FBX / OBJ de même nom est aussi appliqué à l'import normal du modèle.");
    ImGui::End();
}

}  // namespace sx

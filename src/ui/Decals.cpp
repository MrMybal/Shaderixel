#include "ui/App.h"
#include "ui/AiSchema.h"
#include "ui/DecalPackage.h"
#include "render/MeshPaint.h"
#include "mesh/SurfaceAnalysis.h"
#include "mesh/SurfaceStudio.h"
#include "ui/Lang.h"

#include <imgui_stdlib.h>
#include <stb_image.h>
#include <stb_image_write.h>

#include <filesystem>
#include <fstream>

namespace sx {
namespace {
using namespace ai;
using Bytes = std::vector<u8>;
namespace fs = std::filesystem;
// Each cell contains a full tile and a vertical column of smaller mips.
// Resample at texel centres and filter before decimation. Clamping within
// each mip avoids colour leaking across the shared atlas.
Bytes Resample(const Bytes& src, int w, int h, int tw, int th) {
    Bytes out(size_t(tw) * th * 4);
    for (int y = 0; y < th; ++y) {
        float fy = std::clamp((y + .5f) * h / th - .5f, 0.f, float(h - 1));
        int iy = int(fy);
        float ty = fy - iy;
        auto* a = src.data() + iy * w * 4;
        auto* b = src.data() + std::min(h - 1, iy + 1) * w * 4;
        for (int x = 0; x < tw; ++x) {
            float fx = std::clamp((x + .5f) * w / tw - .5f, 0.f, float(w - 1));
            int ix = int(fx), nx = std::min(ix + 1, w - 1);
            float tx = fx - ix;
            for (int c = 0; c < 4; ++c) {
                auto p = ix * 4 + c, q = nx * 4 + c;
                float u = a[p] + (a[q] - a[p]) * tx, v = b[p] + (b[q] - b[p]) * tx;
                out[(y * tw + x) * 4 + c] = u8(u + (v - u) * ty + .5f);
            }
        }
    }
    return out;
}

void FillTile(Bytes& atlas, int stride, int left, int top, int extent, Bytes pixels, int w, int h) {
    while (w > 2 * extent || h > 2 * extent) {
        int nw = w > 2 * extent ? w / 2 : w, nh = h > 2 * extent ? h / 2 : h;
        pixels = Resample(pixels, w, h, nw, nh);
        w = nw; h = nh;
    }
    if (w != extent || h != extent) pixels = Resample(pixels, w, h, extent, extent);
    for (int dim = extent; dim; dim /= 2) {
        const int x = left + (dim == extent ? 0 : extent);
        const int y = top + (dim == extent ? 0 : extent - dim * 2);
        for (int row = 0; row < dim; ++row)
            std::memcpy(atlas.data() + ((row + y) * stride + x) * 4, pixels.data() + row * dim * 4, dim * 4);
        if (dim > 1) pixels = Resample(pixels, dim, dim, dim / 2, dim / 2);
    }
}

bool Decode(const Bytes& file, Bytes& pixels, int& w, int& h) {
    int channels;
    if (file.empty() || file.size() > 32u*1024*1024 ||
        !stbi_info_from_memory(file.data(), int(file.size()), &w, &h, &channels) ||
        w < 1 || h < 1 || w > 4096 || h > 4096) return false;
    auto* data = stbi_load_from_memory(file.data(), int(file.size()), &w, &h, &channels, 4);
    if (!data) return false;
    pixels.assign(data, data + size_t(w) * h * 4);
    stbi_image_free(data);
    return true;
}

bool ReadBytes(const fs::path& path, Bytes& file, size_t limit) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in || in.tellg() <= 0 || size_t(in.tellg()) > limit) return false;
    file.resize(size_t(in.tellg()));
    return bool(in.seekg(0).read(reinterpret_cast<char*>(file.data()), file.size()));
}

bool LoadMap(const fs::path& path, SurfaceDecal::Map& dst, const std::vector<SurfaceDecal>& list,
             int& w, int& h, bool flipGreen = false) {
    Bytes file, rgba;
    if (!ReadBytes(path, file, 32u*1024*1024) || !Decode(file, rgba, w, h)) return false;
    if (flipGreen) for (size_t i = 1; i < rgba.size(); i += 4) rgba[i] = 255 - rgba[i];
    auto png = std::make_shared<Bytes>();
    auto append = [](void* target, void* data, int n) {
        auto& bytes = *static_cast<Bytes*>(target);
        auto* src = static_cast<u8*>(data);
        bytes.insert(bytes.end(), src, src + n);
    };
    if (!stbi_write_png_to_func(append, png.get(), w, h, 4, rgba.data(), w * 4) || png->size() > 32u*1024*1024) return false;
    for (const auto& other : list)
        for (const auto& map : {other.image, other.normalMap, other.orm, other.emissive, other.pom.heightMap})
            if (map && *map == *png) { dst = map; return true; }
    dst = std::move(png);
    return true;
}

bool SetHeight(PomSettings& p, const std::string& path, const std::vector<SurfaceDecal>& list) {
    if (path.empty()) { p.heightMap.reset(); return true; }
    int w, h;
    return Utf8Path(path).is_absolute() && LoadMap(Utf8Path(path), p.heightMap, list, w, h);
}

Json PomSchema() {
    auto schema = Schema({{"enabled", T("boolean")}, {"scale", Range("number", 0, .25)},
        {"minSteps", Range("integer", 2, 64)}, {"maxSteps", Range("integer", 2, 64)}});
    schema["additionalProperties"] = false;
    return schema;
}

bool SetImage(SurfaceDecal& decal, const std::string& path, const std::vector<SurfaceDecal>& list, bool aspect) {
    auto source = Utf8Path(path);
    auto stem = source.stem();
    int w = 0, h = 0;
    decal.normalMap.reset(); decal.orm.reset(); decal.emissive.reset(); decal.pom = {};
    if (source.extension() == ".json") {
        Bytes file;
        Json preset;
        if (!ReadBytes(source, file, 1024*1024) ||
            !Json::Parse(std::string(file.begin(), file.end()), preset) ||
            (preset["format"].S() != "MeshShade.Decal.1" && preset["format"].S() != "Shaderixel.Decal.1")) return false;
        const bool native = preset["format"].S() == "Shaderixel.Decal.1";
        const auto& maps = preset["maps"];
        if (!maps.IsObject() || !maps.Has("base_color") ||
            (maps.Has("directx_normal") && maps["directx_normal"].GetType() != Json::Type::Bool)) return false;
        decal.opacity = 1;
        if (preset.Has("opacity")) {
            if (preset["opacity"].GetType() != Json::Type::Number || !(preset["opacity"].Num() >= 0 && preset["opacity"].Num() <= 1)) return false;
            decal.opacity = preset["opacity"].F();
        }
        auto load = [&](const char* key, SurfaceDecal::Map& dest, bool flip = false) {
            if (!maps.Has(key)) return true;
            const auto& name = maps[key].S();
            if (name.empty() || name.find('\0') != std::string::npos) return false;
            const auto filePath = (source.parent_path() / Utf8Path(name)).lexically_normal();
            if (!filePath.is_absolute() || filePath.root_name().generic_string().starts_with("//")) return false;
            return LoadMap(filePath, dest, list, w, h, flip);
        };
        // Load base last to get its aspect ratio even when the data maps differ in size.
        if (!load("normal", decal.normalMap, maps["directx_normal"].B()) || !load("orm", decal.orm) ||
            !load("emissive", decal.emissive) || !load("base_color", decal.image)) return false;
        if (native && (!ReadPom(decal.pom, preset["pom"]) || !load("height", decal.pom.heightMap) ||
            (decal.pom.enabled && !decal.pom.heightMap))) return false;
        if (stem.extension() == ".decal" || stem.extension() == ".sxdecal") stem = stem.stem();
    } else if (!LoadMap(source, decal.image, list, w, h)) return false;
    if (aspect) decal.width = std::clamp(decal.height * w / h, .0001f, 100.f);
    if (decal.name.empty()) decal.name = PathUtf8(stem);
    return true;
}

Json Describe(const SurfaceDecal& d) {
    auto result = DecalProperties(d);
    result["maps"].Push("base_color");
    if (d.normalMap) result["maps"].Push("normal");
    if (d.orm) result["maps"].Push("orm");
    if (d.emissive) result["maps"].Push("emissive");
    if (d.pom.heightMap) result["maps"].Push("height");
    return result;
}

SurfaceDecal* FindDecal(Document& doc, Id id) {
    for (auto& d : doc.S().decals) if (d.id == id) return &d;
    return nullptr;
}

Json Fields() {
    return Schema({{"name", T("string")}, {"mode", Enum({"projected","mesh"})}, {"enabled", T("boolean")},
        {"path", T("string", "Image RGBA, .decal.json ou .sxdecal.json, chemin absolu, 4096×4096 par carte")},
        {"heightMap", T("string", "Hauteur POM linéaire, blanc en haut, chemin absolu")}, {"pom", PomSchema()},
        {"center", T("array", "[x,y,z] dans le repère normalisé du modèle")},
        {"normal", T("array", "Normale sortante [x,y,z]")}, {"up", T("array", "Haut de l’image [x,y,z]")},
        {"width", Range("number", .0001, 100)}, {"height", Range("number", .0001, 100)}, {"depth", Range("number", .0001, 100)},
        {"rotation", T("number", "Degrés horaires")}, {"opacity", Range("number", 0, 1)}, {"roughness", Range("number", 0, 1)},
        {"metallic", Range("number", 0, 1)}, {"offset", Range("number", 0, .1)}});
}
}  // namespace

void App::RegisterDecalApi() {
    using namespace ai;
    auto active = [this]() -> DocView* {
        auto* view = Active();
        return view && view->doc->kind == 1 && view->mesh ? view : nullptr;
    };
    auto pomSchema = PomSchema();
    pomSchema["properties"]["heightMap"] = T("string", "Carte de hauteur linéaire. Chemin absolu ou chaîne vide pour le canal Hauteur.");
    bridge.Register({"shaderixel.paint3d_pom", "Règle le parallax occlusion mapping du matériau Paint 3D. scale est la profondeur en UV. Lecture via paint3d.info.",
        pomSchema, true, {"heightMap"}, [this, active](const Json& p, const std::string&) {
            auto* view = active();
            if (!view) return AiResult::Fail("WrongMode", "Projet Paint 3D requis");
            auto& doc = *view->doc;
            auto next = doc.S().pom;
            if (!ReadPom(next, p)) return AiResult::Fail("InvalidParameters", "POM invalide, 2 ≤ minSteps ≤ maxSteps ≤ 64");
            const Json& ice = doc.S().inputs.ice;
            if (next.enabled && ice["enabled"].B())
                return AiResult::Fail("InvalidParameters", "Désactivez d’abord la glace opaque");
            if (p.Has("heightMap") && !SetHeight(next, p["heightMap"].S(), doc.S().decals))
                return AiResult::Fail("FileError", "Carte de hauteur illisible");
            if (next.enabled && !next.heightMap && !ChannelTexture(*view, PbrChannel::Height))
                return AiResult::Fail("InvalidParameters", "Activez le canal Hauteur ou choisissez une carte");
            Edit edit(doc, view->history, "Relief POM");
            doc.S().pom = next;
            if (p.Has("heightMap")) doc.S().inputs.sources.Erase("height");
            edit.Commit();
            auto result = PomProperties(next);
            result["source"] = next.heightMap ? "image" : "channel";
            return AiResult::Ok(result);
        }});
    bridge.Register({"shaderixel.decal_list", "Décalques 3D indépendants de la peinture, du fond au premier plan. Position source = center / srcScale + srcCenter.",
        Schema({}), false, {}, [active](const Json&, const std::string&) {
            auto* view = active();
            if (!view) return AiResult::Fail("WrongMode", "Projet Paint 3D requis");
            Json r = Json::Object();
            r["items"] = Json::Array();
            for (const auto& d : view->doc->S().decals) r["items"].Push(Describe(d));
            const auto& mesh = view->mesh->data;
            r["srcScale"] = mesh.srcScale;
            for (float v : {mesh.srcCenter.x, mesh.srcCenter.y, mesh.srcCenter.z}) r["srcCenter"].Push(v);
            r["limit"] = kMaxDecals;
            return AiResult::Ok(std::move(r));
        }, Schema({{"items", T("array")}, {"limit", T("integer")}, {"srcScale", T("number")}, {"srcCenter", T("array")}}, {"items"})});
    for (bool create : {false, true}) {
        auto schema = Fields();
        if (create) schema["required"].Push("path");
        else {
            schema["properties"]["id"] = T("integer");
            schema["properties"]["index"] = Range("integer", 0, kMaxDecals - 1);
            schema["required"].Push("id");
        }
        schema["additionalProperties"] = false;
        bridge.Register({create ? "shaderixel.decal_add" : "shaderixel.decal_update",
            create ? "Ajoute un décalque projected ou mesh. Dimensions totales en unités normalisées. Image intégrée au projet."
                   : "Modifie un décalque par id. index déplace dans la pile (à partir de zéro). Le modèle original reste intact.",
            schema, true, {"path", "heightMap"}, [this, active, create](const Json& args, const std::string&) {
                auto* view = active();
                if (!view) return AiResult::Fail("WrongMode", "Projet Paint 3D requis");
                auto& doc = *view->doc;
                auto& list = doc.S().decals;
                auto* existing = create ? nullptr : FindDecal(doc, args["id"].U());
                if (create && list.size() >= kMaxDecals) return AiResult::Fail("Limit", "Pile de décalques pleine");
                if (!create && (!existing || (args.Has("index") && args["index"].U() >= list.size())))
                    return AiResult::Fail("InvalidParameters", "Décalque ou indice inconnu");
                SurfaceDecal d = existing ? *existing : SurfaceDecal{};
                if (!ReadDecal(d, args)) return AiResult::Fail("InvalidParameters", "Dimensions, orientation ou paramètres invalides");
                if (args.Has("path")) {
                    const auto path = args["path"].S();
                    if (!Utf8Path(path).is_absolute() || !SetImage(d, path, list, create && !args.Has("width")))
                        return AiResult::Fail("FileError", "Image ou préréglage MeshShade invalide (4096×4096, 32 Mo par carte)");
                    if (args.Has("opacity")) d.opacity = args["opacity"].F();
                }
                if (args.Has("heightMap") && !SetHeight(d.pom, args["heightMap"].S(), list))
                    return AiResult::Fail("FileError", "Carte de hauteur illisible");
                if ((args.Has("pom") && !ReadPom(d.pom, args["pom"])) || (d.pom.enabled && !d.pom.heightMap))
                    return AiResult::Fail("InvalidParameters", "Hauteur POM requise et 2 ≤ minSteps ≤ maxSteps ≤ 64");
                Edit edit(doc, view->history, create ? "Ajouter un décalque" : "Régler le décalque");
                if (existing) {
                    const size_t index = args["index"].U(u32(existing - list.data()));
                    list.erase(list.begin() + (existing - list.data()));
                    list.insert(list.begin() + index, d);
                } else {
                    d.id = doc.NewId();
                    list.push_back(d);
                }
                decalSelected = d.id;
                edit.Commit();
                return AiResult::Ok(Describe(d));
            }, Schema({{"id", T("integer")}, {"mode", T("string")}, {"name", T("string")}}, {"id", "mode", "name"})});
    }
    bridge.Register({"shaderixel.decal_scatter",
        "Place des décalques sur des zones planes contiguës, en évitant les bords, trous et autres décalques. Dimensions normalisées. Les faces proches de la vue sont prioritaires. facing filtre par normale. dryRun prévisualise sans poser.",
        Schema({{"path",T("string")},{"mode",Enum({"mesh","projected"})},{"count",Range("integer",1,32)},
                {"sign",Enum({"serial","warning","arrow","code"})},{"text",T("string")},{"seed",Range("integer",0,65535)},
                {"part",Range("integer",0,2147483647)},{"facing",Enum({"view","+X","-X","+Y","-Y","+Z","-Z"})},
                {"minDot",Range("number",0,1)},{"margin",Range("number",0,.5)},{"width",Range("number",.0001,10)},
                {"height",Range("number",.0001,10)},{"depth",Range("number",.0001,2)},{"dryRun",T("boolean")}}),
        true,{"path"},[this,active](const Json& p,const std::string&) {
            auto* view=active();
            if (!view) return AiResult::Fail("WrongMode","Projet Paint 3D requis");
            auto& doc=*view->doc;
            auto& list=doc.S().decals;
            if (list.size()>=kMaxDecals) return AiResult::Fail("Limit","Pile de décalques pleine");
            auto& m=view->mesh->data;
            if (p.Has("part") && p["part"].U()>=m.partNames.size()) return AiResult::Fail("InvalidParameters","Pièce absente");
            if (p.Has("minDot") && !p.Has("facing")) return AiResult::Fail("InvalidParameters","facing requis pour minDot");
            auto& scene=*view->mesh;
            const float cp=std::cos(scene.pitch);
            float3 facing{cp*std::sin(scene.yaw),std::sin(scene.pitch),-cp*std::cos(scene.yaw)};
            if (p.Has("facing") && p["facing"].S()!="view") {
                auto k=p["facing"].S();
                float s=k[0]=='-'?-1.f:1.f;
                facing={k[1]=='X'?s:0,k[1]=='Y'?s:0,k[1]=='Z'?s:0};
            }
            SurfaceDecal d;
            d.mesh=p["mode"].S("mesh")=="mesh";
            d.height=p["height"].F(.15f);
            if (p.Has("path")==p.Has("sign")) return AiResult::Fail("InvalidParameters","Choisissez path ou sign");
            auto sign=p["sign"].S();
            auto generate=[&](u32 index) {
                u32 seed=p["seed"].U(42)+index;
                auto label=p["text"].S();
                if (label.empty()) label=sign=="warning"?"CAUTION":sign=="arrow"?"ACCESS":sign=="serial"?"SX":"ID";
                if (sign=="serial" || sign=="code") label+="-"+std::to_string(100000+seed%900000);
                if (label.size()>24 || label.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789- !")!=std::string::npos) return false;
                auto b=studio::Sign(sign,label,seed);
                auto png=std::make_shared<Bytes>();
                auto append=[](void* context,void* data,int bytes) {
                    auto& target=*static_cast<Bytes*>(context);
                    target.insert(target.end(),static_cast<u8*>(data),static_cast<u8*>(data)+bytes);
                };
                if (!stbi_write_png_to_func(append,png.get(),b.w,b.h,4,b.rgba.data(),b.w*4)) return false;
                d.image=png;d.name=label;
                return true;
            };
            if (!sign.empty()) {
                if (!generate(0)) return AiResult::Fail("InvalidParameters","Marquage ASCII en capitales, 24 caractères avec suffixe maximum");
                d.width=d.height*3;
            } else if (!Utf8Path(p["path"].S()).is_absolute() || !SetImage(d,p["path"].S(),list,true))
                return AiResult::Fail("FileError","Image ou préréglage illisible");
            if (p.Has("width")) {
                if (!p.Has("height")) d.height*=p["width"].F()/d.width;
                d.width=p["width"].F();
            }
            d.depth=p["depth"].F(std::clamp(std::min(d.width,d.height)*.12f,.004f,.02f));
            std::vector<form::Site> taken;
            for (auto& old:list) taken.push_back({old.center,old.normal,old.up,.5f*std::hypot(old.width,old.height),~0u});
            const auto& sources=doc.S().inputs.sources;
            const auto& studioSettings=sources["studio"];
            const float pitch=sign.empty()?0.f:studioSettings["hatchPitch"].F();
            auto fit=[&](){return form::Place(m,view->mesh->Forms(),d.width,d.height,p["margin"].F(.015f),
                std::min(p["count"].I(4),int(kMaxDecals-list.size())),p["part"].I(-1),facing,p.Has("facing")?p["minDot"].F(.75f):-1.f,taken,scene.target+facing*scene.distance,!p.Has("facing") || p["facing"].S()=="view",pitch,studioSettings["seed"].U());};
            auto sites=fit();
            if (!sign.empty() && !p.Has("width") && !p.Has("height")) {
                for (int i=0;i<5 && sites.size()<p["count"].U(4);++i) {
                    auto previous=d;
                    d.height*=.72f;d.width*=.72f;
                    auto smaller=fit();
                    if (sites.empty() || smaller.size()>sites.size()) sites=std::move(smaller);
                    else {d=previous;break;}
                }
            }
            Json r=Json::Object();
            r["dryRun"]=p["dryRun"].B(); r["count"]=u32(sites.size()); r["items"]=Json::Array();
            auto place=[&](bool commit) {
                u32 index=0;
                for (auto& site:sites) {
                    if (index && (sign=="serial" || sign=="code")) generate(index);
                    ++index;
                    d.center=site.pos; d.normal=site.normal; d.up=site.up;
                    if (commit) {
                        d.id=doc.NewId();
                        list.push_back(d);
                        decalSelected=d.id;
                    }
                    Json desc=Describe(d); desc["patch"]=site.patch;
                    r["items"].Push(desc);
                }
            };
            if (p["dryRun"].B()) place(false);
            else if (!sites.empty()) {
                Edit edit(doc,view->history,"Placement géométrique des décalques");
                place(true);
                edit.Commit();
            }
            return AiResult::Ok(r);
        }});
    bridge.Register({"shaderixel.decal_delete", "Retire un décalque de la pile. Annulable.",
        Schema({{"id", T("integer")}}, {"id"}), true, {}, [active](const Json& args, const std::string&) {
            auto* v = active();
            if (!v) return AiResult::Fail("WrongMode", "Projet Paint 3D requis");
            if (!FindDecal(*v->doc, args["id"].U())) return AiResult::Fail("InvalidParameters", "Décalque absent");
            Edit e(*v->doc, v->history, "Retirer le décalque");
            std::erase_if(v->doc->S().decals, [&](const auto& d) { return d.id == args["id"].U(); });
            e.Commit();
            return AiResult::Ok(Json::Object());
        }});
    auto publish = Schema({{"folder", T("string", "Nouveau dossier absolu")},
        {"normal", T("string", "Carte normale tangentielle, chemin absolu")},
        {"directx_normal", T("boolean", "La normale fournie est en -Y")},
        {"orm", T("string", "Occlusion, rugosité, métal, chemin absolu")},
        {"emissive", T("string", "Émission sRGB, chemin absolu")},
        {"heightMap", T("string", "Hauteur linéaire pour le préréglage Shaderixel")}, {"pom", PomSchema()},
        {"opacity", Range("number", 0, 1)}}, {"folder"});
    publish["additionalProperties"] = false;
    bridge.Register({"shaderixel.decal_publish",
        "Publie le composite RGBA du document actif en MeshShade.Decal.1 avec ses PNG. Les cartes optionnelles sont copiées et la normale convertie en +Y.",
        publish, true, {"folder", "normal", "orm", "emissive", "heightMap"}, [this](const Json& p, const std::string&) {
            auto* view = Active();
            if (!view) return AiResult::Fail("NoDocument", "Document absent");
            if (view->doc->Width() > 4096 || view->doc->Height() > 4096 ||
                (p["directx_normal"].B() && !p.Has("normal")))
                return AiResult::Fail("InvalidParameters", "Composite limité à 4096×4096. directx_normal nécessite une normale.");
            auto pack = std::make_shared<decalio::Package>(Utf8Path(p["folder"].S()));
            if (!pack->Begin()) return AiResult::Fail("WriteFailed", "Choisissez un nouveau dossier absolu");
            Json maps = Json::Object();
            maps["base_color"] = "Decal_RGBA.png";
            for (const auto* key : {"normal", "orm", "emissive"}) {
                if (!p.Has(key)) continue;
                auto input = Utf8Path(p[key].S());
                SurfaceDecal::Map map;
                int w, h;
                if (!input.is_absolute() || !LoadMap(input, map, {}, w, h, std::string_view(key) == "normal" && p["directx_normal"].B()))
                    return AiResult::Fail("FileError", std::string("Carte illisible : ") + key);
                const auto name = std::string("Decal_") + key + ".png";
                if (!decalio::Write(pack->scratch / name, map->data(), map->size())) return AiResult::Fail("WriteFailed", name);
                maps[key] = name;
            }
            const auto file = "Decal.decal.json";
            if (!decalio::WriteJson(pack->scratch / file, decalio::Preset(maps, p["opacity"].F(1))))
                return AiResult::Fail("WriteFailed", file);
            PomSettings pom;
            if ((p.Has("pom") && !ReadPom(pom, p["pom"])) || (pom.enabled && p["heightMap"].S().empty()))
                return AiResult::Fail("InvalidParameters", "POM invalide ou carte absente");
            if (p.Has("heightMap")) {
                if (p["heightMap"].S().empty() || !SetHeight(pom, p["heightMap"].S(), {}))
                    return AiResult::Fail("FileError", "Carte de hauteur illisible");
                maps["height"] = "Decal_height.png";
                if (!decalio::Write(pack->scratch / "Decal_height.png", pom.heightMap->data(), pom.heightMap->size()) ||
                    !decalio::WriteJson(pack->scratch / "Decal.sxdecal.json", decalio::NativePreset(maps, p["opacity"].F(1), pom)))
                    return AiResult::Fail("WriteFailed", "Decal.sxdecal.json");
            }
            auto completed = std::make_shared<std::optional<AiResult>>();
            const auto png = pack->scratch / maps["base_color"].S();
            ExportImage(PathUtf8(png), view, [this, pack, completed, file, png, native = bool(pom.heightMap)](std::string error) {
                std::error_code ec;
                if (error.empty() && (fs::file_size(png, ec) > 32u*1024*1024 || ec)) error = "PNG absent ou supérieur à 32 Mo";
                if (error.empty() && !pack->Publish()) error = "Publication impossible";
                Json output = Json::Object();
                output["path"] = PathUtf8(pack->dest / file);
                if (native) output["native"] = PathUtf8(pack->dest / "Decal.sxdecal.json");
                *completed = error.empty() ? AiResult::Ok(output) : AiResult::Fail("WriteFailed", error);
                Status(error.empty() ? output["path"].S() : error);
            });
            AiResult result;
            result.done = false;
            result.poll = [completed](AiResult& out) {
                if (!*completed) return false;
                out.result = completed->value().result;
                out.errorCode = completed->value().errorCode;
                out.errorMessage = completed->value().errorMessage;
                return true;
            };
            return result;
        }, Schema({{"path", T("string")}, {"native", T("string")}}, {"path"}), true});
    bridge.Register({"shaderixel.paint3d_export_unreal",
        "Exporte le paquet Unreal dans un dossier absolu absent ou vide. Refuse tout écrasement. "
        "onConflict=newRevision choisit un dossier voisin libre (_2, _3...). Retourne les chemins réellement publiés.",
        Schema({{"folder", T("string", "Dossier absolu absent ou vide, hors racine")},
                {"onConflict", Enum({"fail", "newRevision"})},
                {"detail",T("boolean")},{"detailScale",Range("number",1,2048)},{"variation",Range("number",0,1)},{"variationSeed",Range("integer",0,65535)},
                {"shareTextures",T("boolean")},{"mipBias",Range("integer",0,6)},{"maxSize",Range("integer",64,8192)},
                {"colorCompression",Enum({"Default","BC7"})},{"materialOnly", T("boolean", "Textures et instance seules, sans OBJ ni décalques")}}, {"folder"}), true, {"folder"},
        [this, active](const Json& p, const std::string&) {
            auto* current = active();
            if (!current) return AiResult::Fail("WrongMode", "Projet Paint 3D requis");
            return WhenMaterialsReady(*current, [this, p](DocView& view) -> AiResult {
            auto* v = &view;
            auto pack = std::make_shared<decalio::Package>(Utf8Path(p["folder"].S()));
            if (!pack->Begin(true, p["onConflict"].S() == "newRevision")) return AiResult::Fail(pack->code, pack->message);
            auto settings=UnrealSettings(*v->doc);
            if (p.Has("maxSize") && (p["maxSize"].U() & (p["maxSize"].U()-1)))
                return AiResult::Fail("InvalidParameters","maxSize doit être une puissance de deux");
            for (auto key:{"mipBias","maxSize","colorCompression","shareTextures","detail","detailScale","variation","variationSeed"}) if (p.Has(key)) settings[key]=p[key];
            std::string file;
            {
                struct Restore { Document& d; std::string text; ~Restore(){ d.unrealSettings=std::move(text); } } restore{*v->doc,v->doc->unrealSettings};
                v->doc->unrealSettings=settings.Dump(0);
                file = ExportForUnreal(*v, PathUtf8(pack->scratch), p["materialOnly"].B(), PathUtf8(pack->dest));
            }
            if (file.empty()) return AiResult::Fail("WriteFailed", statusMsg);
            AiResult result;
            result.done = false;
            result.poll = [this, pack, file](AiResult& out) {
                auto pending = [&](const auto& job) { return Utf8Path(job.path).parent_path() == pack->scratch; };
                if (std::ranges::any_of(exports, pending) || std::ranges::any_of(packJobs, pending)) return false;
                Bytes text;
                Json manifest;
                auto fail = [&](const std::string& path) {
                    out.errorCode = "WriteFailed";
                    out.errorMessage = path;
                    return true;
                };
                if (!ReadBytes(Utf8Path(file), text, 1024*1024) ||
                    !Json::Parse(std::string(text.begin(), text.end()), manifest)) return fail(file);
                for (const auto& map : manifest["textures"].Elements()) {
                    const auto path = pack->scratch / Utf8Path(map["file"].S());
                    std::ifstream png(path, std::ios::binary);
                    char end[8];
                    if (!png.seekg(-8, std::ios::end).read(end, 8) || std::memcmp(end, "IEND\xae\x42\x60\x82", 8))
                        return fail(PathUtf8(path.filename()));
                }
                if (!pack->Publish()) {
                    out.errorCode = pack->code;
                    out.errorMessage = pack->message;
                    return true;
                }
                out.result["folder"] = PathUtf8(pack->dest);
                out.result["materialOnly"] = manifest["materialOnly"];
                out.result["expectedParent"] = manifest["material"]["expectedParent"];
                out.result["normalConvention"] = manifest["material"]["normalConvention"];
                out.result["uv"] = manifest["uv"];
                out.result["warnings"] = manifest["warnings"];
                out.result["delivery"] = manifest["delivery"];
                out.result["manifest"] = PathUtf8(pack->dest / Utf8Path(file).filename());
                if (manifest.Has("decalManifest"))
                    out.result["decals"] = PathUtf8(pack->dest / Utf8Path(manifest["decalManifest"].S()));
                return true;
            };
            return result;
            });
        }, Schema({{"manifest", T("string")}, {"decals", T("string")}, {"folder", T("string")},
                   {"materialOnly", T("boolean")}, {"expectedParent", T("string")}, {"normalConvention", T("string")},
                   {"uv", T("object")}, {"delivery",T("object")}, {"warnings", T("array")}}, {"manifest", "folder", "materialOnly", "uv"}), true});
    bridge.Register({"shaderixel.decal_export", "Exporte les décalques visibles dans un nouveau dossier. Préréglages MeshShade, PNG, volumes JSON et géométrie OBJ et glTF.",
        Schema({{"folder", T("string", "Nouveau dossier absolu")}}, {"folder"}), true, {"folder"},
        [this, active](const Json& p, const std::string&) {
            auto* v = active();
            if (!v) return AiResult::Fail("WrongMode", "Projet Paint 3D requis");
            return ExportDecals(*v, p["folder"].S());
        }, Schema({{"manifest", T("string")}, {"count", T("integer")}}, {"manifest", "count"}), true});
}

bool App::LoadDecal(const std::string& path) {
    int w = 0, h = 0;
    Bytes rgba;
    SurfaceDecal preset;
    const bool isPreset = Utf8Path(path).extension() == ".json";
    if (isPreset) {
        if (!SetImage(preset, path, {}, false) || !Decode(*preset.image, rgba, w, h)) {
            Status("Préréglage MeshShade illisible : " + path); return false;
        }
    } else {
        // Keep the original stencil workflow for large source images.
        int c;
        auto* px = stbi_load(path.c_str(), &w, &h, &c, 4);
        if (!px) { Status("Image illisible : " + path); return false; }
        rgba.assign(px, px + size_t(w) * h * 4);
        stbi_image_free(px);
    }
    auto tex = gpu::Dev().CreateTexture(u32(w), u32(h), gpu::Format::RGBA8, "Decal");
    if (!tex) return false;
    ctx->Upload(tex.get(), rgba.data(), u32(w) * 4);
    decal.tex = std::move(tex);
    if (isPreset) decal.opacity = preset.opacity;
    decal.w = w; decal.h = h; decal.path = path;
    return true;
}

void App::PlaceDecal(DocView& view, float2 point, u32 width, u32 height) {
    auto& scene = *view.mesh;
    u32 triangle;
    float3 b;
    if (!PickMeshHit(scene, point, width, height, triangle, b)) { Status("Cliquez sur une surface du modèle"); return; }
    const auto* idx = scene.data.indices.data() + triangle * 3;
    const auto& v = scene.data.vertices;
    SurfaceDecal d;
    d.center = v[idx[0]].pos * b.x + v[idx[1]].pos * b.y + v[idx[2]].pos * b.z;
    d.normal = Normalize(v[idx[0]].normal * b.x + v[idx[1]].normal * b.y + v[idx[2]].normal * b.z);
    const auto forward = Normalize(scene.target - scene.camPos);
    const auto right = Normalize(Cross({0, 1, 0}, forward));
    d.up = Normalize(Cross(forward, right));
    if (Dot(d.normal, scene.camPos - d.center) <= 0) { Status("Face arrière du modèle"); return; }
    const float z = scene.ortho ? scene.distance : Dot(d.center - scene.camPos, forward);
    d.height = std::max(.0001f, 2 * z * std::tan(scene.fov * .5f) * decal.size);
    d.width = d.height * decal.w / std::max(decal.h, 1);
    d.rotation = decal.rotation; d.opacity = decal.opacity;
    d.mesh = decalMode == 2; d.depth = decalDepth; d.offset = decalOffset;
    d.roughness = decalRough; d.metallic = decalMetal;
    auto args = DecalProperties(d);
    args.Erase("id");
    args.Erase("pom");
    args["path"] = decal.path;
    auto result = bridge.Invoke("decal.add", args, {}, true);
    Status(result.errorCode.empty() ? "Décalque ajouté" : result.errorMessage);
}

void App::PrepareDecals(DocView& view) {
    MeshScene& s = *view.mesh;
    const auto& list = view.doc->S().decals;
    const auto& pom = view.doc->S().pom;
    const auto& inputs = view.doc->S().inputs;
    if (s.opticsSource != inputs.optics) {
        s.opticsSource.reset();
        s.opticsMap.reset();
        Bytes pixels;
        int w=0,h=0;
        if (inputs.optics && Decode(*inputs.optics,pixels,w,h)) {
            s.opticsMap=gpu::Dev().CreateTexture(w,h,gpu::Format::RGBA8,"Optical controls");
            if (s.opticsMap) {
                ctx->Upload(s.opticsMap.get(),pixels.data(),w*4);
                s.opticsSource=inputs.optics;
            }
        }
    }
    s.opticsFlags=s.opticsMap?inputs.opticsFlags:0;
    const auto masks = inputs.ice["enabled"].B() ? inputs.masks : nullptr;
    if (s.iceSource != masks) {
        s.iceSource.reset();
        s.iceMask.reset();
        Bytes pixels;
        int w = 0, h = 0;
        if (masks && Decode(*masks, pixels, w, h)) {
            s.iceMask = gpu::Dev().CreateTexture(w, h, gpu::Format::RGBA8, "IceData");
            if (s.iceMask) {
                ctx->Upload(s.iceMask.get(),pixels.data(),w*4);
                s.iceSource = masks;
            }
        }
    }
    s.pomParams = pom.Params();
    if (s.pomSource != pom.heightMap) {
        s.pomHeight.reset();
        s.pomSource.reset();
        if (pom.heightMap) {
            Bytes pixels;
            int w = 0, h = 0;
            if (Decode(*pom.heightMap, pixels, w, h)) {
                s.pomHeight = gpu::Dev().CreateTexture(w, h, gpu::Format::RGBA8, "POMHeight");
                if (s.pomHeight) {
                    ctx->Upload(s.pomHeight.get(), pixels.data(), w * 4);
                    s.pomSource = pom.heightMap;
                }
            }
        }
    }
    s.decalParams.clear();
    if (list.empty()) {
        s.decalImages.clear();
        s.decalAtlas.reset();
        return;
    }
    std::vector<std::shared_ptr<const Bytes>> images;
    for (const auto& d : list)
        if (d.enabled && d.image)
            for (const auto& map : {d.image, d.normalMap, d.orm, d.emissive, d.pom.enabled ? d.pom.heightMap : nullptr})
                if (map && std::find(images.begin(), images.end(), map) == images.end()) images.push_back(map);
    if (images.empty()) return;
    const int cols = int(std::ceil(std::sqrt(double(images.size()))));
    const int rows = (int(images.size()) + cols - 1) / cols;
    // Keep at most ~100 MiB of RGBA tiles for complex stacks.
    const int extent = images.size() <= 16 ? 1024 : images.size() <= 64 ? 512 : 256;
    const int pitch = extent + extent / 2;
    const int w = pitch * cols, h = extent * rows;
    if (!s.decalAtlas || images != s.decalImages) {
        Bytes atlas(size_t(w) * h * 4);
        for (int i = 0; i < int(images.size()); ++i) {
            Bytes pixels;
            int iw = 0, ih = 0;
            if (!Decode(*images[i], pixels, iw, ih)) continue;
            FillTile(atlas, w, i % cols * pitch, i / cols * extent, extent, std::move(pixels), iw, ih);
        }
        s.decalAtlas = gpu::Dev().CreateTexture(w, h, gpu::Format::RGBA8, "DecalAtlas");
        if (!s.decalAtlas) return;
        ctx->Upload(s.decalAtlas.get(), atlas.data(), w*4);
        s.decalImages = images;
    }
    for (const auto& d : list) {
        if (!d.enabled || !d.image) continue;
        const int i = int(std::find(images.begin(), images.end(), d.image) - images.begin());
        const auto frame = DecalAxes(d);
        const auto r = frame.right * (1.f / d.width);
        const auto down = frame.up * (-1.f / d.height);
        s.decalParams.push_back({d.center.x, d.center.y, d.center.z, d.depth * .5f});
        s.decalParams.push_back({d.normal.x, d.normal.y, d.normal.z, d.opacity});
        s.decalParams.push_back({r.x, r.y, r.z, float(i)});
        s.decalParams.push_back({down.x, down.y, down.z, float(extent)});
        s.decalParams.push_back({d.roughness, d.metallic, 1.f/w, 1.f/h});
        auto tile = [&](const SurfaceDecal::Map& m) {
            return m ? float(std::find(images.begin(), images.end(), m) - images.begin()) : -1.f;
        };
        s.decalParams.push_back({tile(d.normalMap), tile(d.orm), tile(d.emissive), float(cols)});
        s.decalParams.push_back(d.pom.Params(tile(d.pom.heightMap)));
    }
}

bool App::DrawPomSettings(PomSettings& p) {
    bool edit = ImGui::Checkbox("POM", &p.enabled);
    if (p.enabled) {
        edit |= ImGui::SliderFloat("Profondeur UV", &p.scale, 0, .25f, "%.4f", ImGuiSliderFlags_AlwaysClamp);
        edit |= ImGui::SliderInt("Pas min.", &p.minSteps, 2, p.maxSteps, "%d", ImGuiSliderFlags_AlwaysClamp);
        edit |= ImGui::SliderInt("Pas max.", &p.maxSteps, p.minSteps, 64, "%d", ImGuiSliderFlags_AlwaysClamp);
    }
    return edit;
}

void App::DrawDecalPublish() {
    auto& p = decalPublish;
    ImGui::SetNextWindowSize(ImVec2(420*dpi, 290*dpi), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Publier un décalque MeshShade", &p.open)) {
        ImGui::TextWrapped("Le composite actif fournit la couleur et la transparence. Les cartes suivantes sont facultatives.");
        auto pick = [&](const char* label, std::string& path) {
            ImGui::PushID(label);
            if (ImGui::Button(label)) {
                auto f = platform::OpenFileDialog(hwnd, L"Images\0*.png;*.jpg;*.jpeg;*.tga;*.bmp\0");
                if (!f.empty()) path = f;
            }
            if (!path.empty()) {
                ImGui::SameLine();
                if (ImGui::SmallButton("x")) path.clear();
                ImGui::SameLine();
                ImGui::TextUnformatted(PathUtf8(Utf8Path(path).filename()).c_str());
            }
            ImGui::PopID();
        };
        pick("Normal...", p.normal);
        if (!p.normal.empty()) ImGui::Checkbox("DirectX (-Y)", &p.directX);
        pick("ORM...", p.orm);
        pick("Emissive...", p.emissive);
        pick("Carte de hauteur...", p.heightMap);
        if (!p.heightMap.empty()) DrawPomSettings(p.pom);
        ImGui::SliderFloat("Opacité", &p.opacity, 0, 1);
        if (ImGui::Button("Publier dans un nouveau dossier...")) {
            auto file = platform::SaveFileDialog(hwnd, L"Dossier de décalque\0*.*\0", L"");
            if (!file.empty()) {
                auto args = Json::Object();
                args["folder"] = file;
                args["opacity"] = p.opacity;
                if (!p.normal.empty()) { args["normal"] = p.normal; args["directx_normal"] = p.directX; }
                if (!p.orm.empty()) args["orm"] = p.orm;
                if (!p.emissive.empty()) args["emissive"] = p.emissive;
                if (!p.heightMap.empty()) { args["heightMap"] = p.heightMap; args["pom"] = PomProperties(p.pom); }
                auto result = bridge.Invoke("decal.publish", args, {}, true);
                if (!result.errorCode.empty()) Status(result.errorMessage);
                else p.open = false;
            }
        }
    }
    ImGui::End();
}

void App::DrawDecals() {
    ImGui::SetNextWindowSize(ImVec2(430*dpi, 590*dpi), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Décalques 3D", &decalsOpen)) { ImGui::End(); return; }
    auto* v = Active();
    if (!v || !v->mesh || v->doc->kind != 1) {
        ImGui::TextWrapped("Ouvrez un projet Paint 3D.");
        ImGui::End(); return;
    }
    auto& doc = *v->doc;
    auto& list = doc.S().decals;
    if (ImGui::Button("Décalque projeté")) { decalMode = 1; ChooseTool(Tool::Projection); }
    ImGui::SameLine();
    if (ImGui::Button("Mesh décalque")) { decalMode = 2; ChooseTool(Tool::Projection); }
    if (ImGui::Button("Choisir une image...")) {
        auto file = platform::OpenFileDialog(hwnd, L"Images + MeshShade\0*.png;*.jpg;*.jpeg;*.tga;*.bmp;*.decal.json;*.sxdecal.json\0");
        if (!file.empty() && LoadDecal(file)) { if (!decalMode) decalMode = 1; ChooseTool(Tool::Projection); }
    }
    ImGui::SameLine();
    ImGui::TextDisabled("%s", PathUtf8(Utf8Path(decal.path).filename()).c_str());
    ImGui::TextWrapped("Choisissez le mode et l’image, puis cliquez sur le modèle. La peinture reste intacte.");
    ImGui::Separator();
    if (ImGui::BeginListBox("##decals", ImVec2(-1, 110*dpi))) {
        for (auto it = list.rbegin(); it != list.rend(); ++it) {
            ImGui::PushID(int(it->id));
            std::string label = (it->enabled ? "" : "(–) ") + std::string(it->mesh ? "Mesh  /  " : "Proj  /  ") + it->name;
            if (ImGui::Selectable(label.c_str(), decalSelected == it->id)) decalSelected = it->id;
            ImGui::PopID();
        }
        ImGui::EndListBox();
    }
    auto* current = FindDecal(doc, decalSelected);
    if (!current && !list.empty()) { current = &list.back(); decalSelected = current->id; }
    if (current) {
        auto d = *current;
        bool edit = ImGui::Checkbox("Visible", &d.enabled);
        ImGui::SameLine();
        edit |= ImGui::Checkbox("Mesh décalque", &d.mesh);
        edit |= ImGui::InputText("Nom", &d.name, ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::PushItemWidth(-125*dpi);
        auto drag = [&](const char* label, float& x, float step, float lo, float hi) {
            return ImGui::DragFloat(label, &x, step, lo, hi, "%.4f", ImGuiSliderFlags_AlwaysClamp);
        };
        edit |= ImGui::DragFloat3("Position", &d.center.x, .002f);
        edit |= ImGui::DragFloat3("Normale", &d.normal.x, .002f);
        edit |= drag("Largeur", d.width, .001f, .0001f, 100.f);
        edit |= drag("Hauteur", d.height, .001f, .0001f, 100.f);
        edit |= drag("Profondeur", d.depth, .001f, .0001f, 100.f);
        edit |= drag("Rotation", d.rotation, .25f, -360.f, 360.f);
        edit |= drag("Opacité", d.opacity, .005f, 0, 1);
        if (d.normalMap) ImGui::TextDisabled("Normal (+Y)");
        if (d.emissive) ImGui::TextDisabled("Emissive");
        if (d.orm) ImGui::TextDisabled("ORM");
        else {
            edit |= drag("Rugosité", d.roughness, .005f, 0, 1);
            edit |= drag("Métal", d.metallic, .005f, 0, 1);
        }
        if (d.mesh) edit |= drag("Décollage", d.offset, .0001f, 0, .1f);
        ImGui::PopItemWidth();
        std::string heightMap;
        if (ImGui::Button("Carte de hauteur...")) {
            heightMap = platform::OpenFileDialog(hwnd, L"Images\0*.png;*.jpg;*.jpeg;*.tga;*.bmp\0");
            if (!heightMap.empty()) { d.pom.enabled = true; edit = true; }
        }
        if (d.pom.heightMap) edit |= DrawPomSettings(d.pom);
        auto args = DecalProperties(d);
        if (!heightMap.empty()) args["heightMap"] = heightMap;
        int index = int(current - list.data());
        ImGui::BeginDisabled(index + 1 >= int(list.size()));
        if (ImGui::Button("Monter")) { args["index"] = index + 1; edit = true; }
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(index == 0);
        if (ImGui::Button("Descendre")) { args["index"] = index - 1; edit = true; }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Remplacer...")) {
            auto file = platform::OpenFileDialog(hwnd, L"Images + MeshShade\0*.png;*.jpg;*.jpeg;*.tga;*.bmp;*.decal.json;*.sxdecal.json\0");
            if (!file.empty()) {
                args["path"] = file;
                args.Erase("pom");
                if (Utf8Path(file).extension() == ".json") args.Erase("opacity");
                edit = true;
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Supprimer")) {
            Json id = Json::Object(); id["id"] = d.id;
            bridge.Invoke("decal.delete", id, {}, true);
        } else if (edit) {
            auto result = bridge.Invoke("decal.update", args, {}, true);
            if (!result.errorCode.empty()) Status(result.errorMessage);
        }
        if (ImGui::Button("Exporter les décalques...")) {
            const auto file = platform::SaveFileDialog(hwnd, L"Dossier de décalques\0*.*\0", L"");
            if (!file.empty()) {
                auto result = ExportDecals(*v, file);
                Status(result.errorCode.empty() ? result.result["manifest"].S() : result.errorMessage);
            }
        }
    }
    ImGui::End();
}
}  // namespace sx

#include "ui/App.h"
#include "ui/Procedural.h"
#include "mesh/MaterialTransfer.h"
#include "mesh/IceData.h"
#include "ui/IceInspection.h"
#include <set>
#include "ui/AiSchema.h"
#include "core/AppPaths.h"
#include "doc/Brushes.h"
#include "render/MeshPaint.h"
#include "render/Dispatch.h"

#include <filesystem>

namespace sx {
namespace {

using ai::Range;
using ai::T;

constexpr const char* channels[] = {"base_color", "roughness", "metallic", "normal", "emissive", "occlusion",
                                    "height", "opacity", "user0", "user1", "user2", "user3"};
static_assert(std::size(channels) == static_cast<size_t>(PbrChannel::Count));

Json UvInfo(const MeshData& mesh) {
    Json r = MaterialUVs(mesh).Describe();
    for (const auto& set : mesh.uvSets) r["sets"].Push(set);
    if (!mesh.uvSets.empty()) r["set"] = mesh.uvSet;
    return r;
}

Json Camera(const MeshScene& mesh) {
    Json r = Json::Object();
    r["yaw"] = mesh.yaw;
    r["pitch"] = mesh.pitch;
    r["distance"] = mesh.distance;
    r["fov"] = mesh.fov;
    for (float v : {mesh.target.x, mesh.target.y, mesh.target.z}) r["target"].Push(v);
    r["ortho"] = mesh.ortho;
    r["wireframe"] = mesh.wireframe;
    r["quality"] = mesh.quality;
    r["viewChannel"] = mesh.viewChannel;
    return r;
}

// Restore the interactive view even if preparing the preview throws.
struct PreviewState {
    MeshScene& s;
    float yaw = s.yaw, pitch = s.pitch, distance = s.distance, fov = s.fov, exposure = s.post.exposure;
    float3 target = s.target, pos = s.camPos;
    Mat4 vp = s.viewProj;
    bool ortho = s.ortho, wireframe = s.wireframe;
    int quality = s.quality, channel = s.viewChannel;
    float lightYaw=s.lightYaw, lightPitch=s.lightPitch, lightIntensity=s.lightIntensity, sunIntensity=s.sunIntensity;
    bool follow=s.lightFollow, floor=s.rtFloor,parallax=s.rtParallax;
    int samples=s.rtSamples, bounces=s.rtBounces;
    float denoise=s.rtDenoise;
    std::vector<MeshLight> lights=s.lights;
    gpu::TexturePtr color = std::move(s.color), depth = std::move(s.depth), ao = std::move(s.aoTex);
    PostChain post = std::move(s.postChain);

    ~PreviewState() {
        s.yaw = yaw;
        s.pitch = pitch;
        s.distance = distance;
        s.fov = fov;
        s.post.exposure = exposure;
        s.target = target;
        s.camPos = pos;
        s.viewProj = vp;
        s.ortho = ortho;
        s.wireframe = wireframe;
        s.quality = quality;
        s.viewChannel = channel;
        s.lightYaw=lightYaw; s.lightPitch=lightPitch; s.lightIntensity=lightIntensity; s.lightFollow=follow;
        s.rtFloor=floor;
        s.rtParallax=parallax;
        s.lights=std::move(lights);
        s.sunIntensity=sunIntensity; s.rtSamples=samples; s.rtBounces=bounces; s.rtDenoise=denoise;
        s.color = std::move(color);
        s.depth = std::move(depth);
        s.aoTex = std::move(ao);
        s.postChain = std::move(post);
    }
};

Json ChannelNames(u32 mask) {
    Json result = Json::Array();
    for (size_t i = 0; i < std::size(channels); ++i) if (mask & (1u << i)) result.Push(channels[i]);
    return result;
}

std::optional<u32> ChannelMask(const Json& array) {
    if (!array.IsArray()) return {};
    u32 result = 0;
    for (const auto& item : array.Elements()) {
        const auto channel = procedural::ChannelFromKey(item.S());
        if (!channel) return {};
        result |= 1u << (int)*channel;
    }
    return result;
}

bool Vector(const Json& j, size_t size, float low, float high) {
    return j.IsArray() && j.Size() == size && std::ranges::all_of(j.Elements(), [=](const auto& value) {
        return value.GetType() == Json::Type::Number && value.Num() >= low && value.Num() <= high;
    });
}

float Bounded(const Json& j, float fallback, float low, float high) {
    return static_cast<float>(std::clamp(j.Num(fallback), static_cast<double>(low), static_cast<double>(high)));
}

Json ViewPoints() {
    Json points = T("array", "Coordonnées normalisées [[x,y], ...] dans la vue 3D, origine en haut à gauche");
    points["minItems"] = 1;
    points["maxItems"] = 128;
    Json point = T("array");
    point["minItems"] = 2;
    point["maxItems"] = 2;
    point["items"] = Range("number", 0, 1);
    points["items"] = std::move(point);
    return points;
}

AiResult NoMesh() { return AiResult::Fail("NoMesh", "Ouvrez un projet ou un document avec un maillage"); }
}  // namespace

void App::RegisterAiPaint3D() {
    using namespace ai;
    RegisterMaterialInputs();
    RegisterPartPreview();
    bridge.Register({"shaderixel.paint3d_info", "Lit le maillage, les tuiles UDIM, la caméra, les canaux et les calques de matière. Utilisez avant de peindre ou de cibler un matériau.",
        Schema({}), false, {}, [this](const Json&, const std::string&) {
            auto* v = Active();
            if (!v || !v->mesh) return NoMesh();
            const auto& mesh = v->mesh->data;
            const auto& state = v->doc->S();
            Json r = Json::Object();
            r["document"] = v->uid;
            r["mesh"] = mesh.name;
            for (const auto& note : mesh.importNotes) r["importNotes"].Push(note);
            const auto& in = state.inputs;
            r["sources"] = in.sources;
            r["sourceMaterial"] = in.material;
            r["embedded"] = Json::Array();
            r["masks"] = Json::Array();
            for (const auto& mask : in.corrections) r["masks"].Push(mask);
            r["maskProfile"] = in.profile;
            r["ice"] = in.ice;
            r["effectiveDiffusion"]=iceqa::Effective(in);
            // embedded describes the in-memory GLB slot only. The project keeps
            // painted pixels and, on newer files, separate immutable PNG inputs.
            r["embeddedMeaning"]="source mesh payload available for a new import";
            for (const auto& [role,meta]:in.sources.Items()) {
                if (!meta.Has("source")) continue;
                auto& res=r["resources"][role];
                const auto& src=meta["source"].S();
                res["origin"]=src=="embedded"?"GLB":src=="COLOR_0"?"COLOR_0":"file";
                const bool original=in.originals.count(role) ||
                    (role=="masks" && in.masks) ||
                    ((role=="roughness" || role=="metalRough" || role=="orm") && in.roughness);
                bool present=original;
                if (role=="height") present|=bool(state.pom.heightMap);
                else if (role!="masks" && in.material) {
                    using C=PbrChannel;
                    auto channel=role=="baseColor"?C::BaseColor:role=="normal"?C::Normal:role=="emissive"?C::Emissive:
                        role=="metallic"?C::Metallic:role=="ao"?C::Occlusion:C::Roughness;
                    auto layer=MaterialChannelLayer(*v->doc,in.material,channel);
                    present|=layer && layer->surface && v->doc->GetSurface(layer->surface);
                }
                res["stored"]=present;
                res["backing"]=original?"documentPNG":present?"documentSurface":"missing";
                res["sourceUse"]=!present?"required":role=="masks" && in.profile["maskSource"].S()=="cvmesh"?
                    "rebuildVertexMask":original?"provenance":"repeatImport";
            }
            r["smartMaps"]["available"] = v->mesh->maps && v->mesh->mapsForRevision == v->mesh->revision;
            r["smartMaps"]["channels"] = "R=ambient_occlusion G=convexity B=concavity A=relative_thickness";
            r["color0"] = mesh.colorComponents == 4 ? "rgba" : mesh.colorComponents == 3 ? "rgb" :
                          mesh.colorComponents == -1 ? "partial" : "missing";
            const auto usage = DescribeSlots(mesh);
            for (const auto& slot : mesh.materials) {
                Json item = Json::Object();
                item["slot"] = slot.name;
                const auto& use = usage[size_t(&slot - mesh.materials.data())];
                item["triangles"] = use.triangles;
                item["repeatedTriangles"] = use.outside;
                item["repeatedByMaterial"] = bool(slot.tiledBaseColor.data || slot.tiledNormal.data || slot.tiledMetalRough.data);
                item["baseColor"] = !slot.baseColorData.empty();
                item["normalGL"] = bool(slot.normalData);
                item["metalRough"] = bool(slot.metalRoughData);
                item["packedAO"] = slot.packedOcclusion;
                item["ao"] = bool(slot.occlusionData);
                item["emissive"] = bool(slot.emissiveData);
                r["embedded"].Push(item);
            }
            r["uv"] = UvInfo(mesh);
            r["relief"] = ReliefOf(*v->doc).ToJson();
            r["vertices"] = static_cast<u32>(mesh.vertices.size());
            r["triangles"] = static_cast<u32>(mesh.indices.size() / 3);
            r["width"] = v->doc->Width(); r["height"] = v->doc->Height();
            r["camera"] = Camera(*v->mesh);
            r["channels"] = ChannelNames(v->doc->pbrChannels);
            r["pom"] = PomProperties(state.pom);
            r["pom"]["source"] = state.pom.heightMap ? "image" : "channel";
            r["activeLayer"] = state.activeLayer;
            r["maskEditing"] = state.editMask;
            r["udims"] = Json::Array();
            r["materials"] = Json::Array();
            r["presets"] = Json::Array();
            r["textureSets"] = Json::Array();
            for (auto udim : mesh.udims) r["udims"].Push(static_cast<u32>(udim));
            for (const auto& [set, region] : ExportParts(*v, true)) {
                Json row = Json::Object();
                row["name"] = set;
                row["width"] = region.Empty() ? v->doc->Width() : static_cast<u32>(region.Width());
                row["height"] = region.Empty() ? v->doc->Height() : static_cast<u32>(region.Height());
                row["channels"] = ChannelNames(v->doc->TextureSetChannels(set));
                r["textureSets"].Push(std::move(row));
            }
            for (Id id : MaterialIds(*v->doc)) {
                auto* layer = AnyMaterialLayer(*v->doc, id);
                if (!layer) continue;
                Json row = Json::Object();
                row["id"] = id; row["name"] = layer->name;
                row["kind"] = IsFolder3D(*v->doc, id) ? "folder" : IsPaintLayer3D(*v->doc, id) ? "paint" : "fill";
                row["visible"] = layer->visible;
                row["locked"] = layer->locked;
                row["active"] = materialSel == id;
                if (!layer->generator.empty()) Json::Parse(layer->generator, row["generator"]);
                row["folder"] = Folder3DOf(*v->doc, id);
                r["materials"].Push(std::move(row));
            }
            for (int i = 0; i < MaterialPresetCount(); ++i) r["presets"].Push(MaterialPresetName(i));
            return AiResult::Ok(std::move(r));
        }, Schema({{"camera", T("object")}, {"uv", T("object")}, {"udims", T("array")}, {"materials", T("array")}, {"textureSets", T("array")},
                   {"sources", T("object")}, {"sourceMaterial", T("integer")}, {"masks", T("array")}, {"color0", T("string")},
                   {"smartMaps", T("object")}, {"embedded", T("array")}},
                  {"camera", "udims", "materials", "textureSets"})});

    bridge.Register({"shaderixel.paint3d_new", "Crée le même projet Paint 3D que le dialogue Nouveau. Accepte une primitive ou un fichier OBJ, FBX, GLTF/GLB, avec UV automatiques ou tuiles natives. aspect donne largeur:hauteur, resolution est alors le plus grand côté et les UV du modèle sont gardées. uvSet choisit le canal UV du fichier (0 = premier, paint3d.check_source les liste).",
        Schema({{"mesh", Enum({"sphere", "cube", "plane", "file"})}, {"path", T("string")}, {"name", T("string")},
                {"resolution", Range("integer", 1024, 8192)},
                {"aspect", Enum({"1:1", "2:1", "1:2", "4:1", "1:4"})}, {"autoUv", T("boolean")}, {"perTile", T("boolean")},
                {"preserveUvs", T("boolean", "Fichier avec UV répétées. Conserve les UV sans générer d’atlas UDIM ni de tuiles par matériau.")},
                {"uvSet", Range("integer", 0, 7)},
                {"canonicalCharacter", T("boolean", "Quatre matériaux Head, Body, Eyes, Mouth ou UDIM 1001 à 1004. Résolution par tuile.")},
                {"tileResolutions", T("string")}, {"channels", T("array")}, {"basePreset", Range("integer", 0, 4096)}}),
        true, {"path"}, [this](const Json& p, const std::string&) {
            const auto mesh = p["mesh"].S("sphere");
            const auto path = Utf8Path(p["path"].S());
            if (mesh == "file") {
                if (!path.is_absolute() || !std::filesystem::is_regular_file(path))
                    return AiResult::Fail("FileError", "Choisissez le chemin absolu d’un maillage existant");
                if (path.extension() == L".uasset")
                    return AiResult::Fail("InvalidParameters", "Utilisez la conversion Unreal dans le dialogue ou importez le GLB");
            }
            const auto resolution = p["resolution"].Num(1024);
            if (resolution != 1024 && resolution != 2048 && resolution != 4096 && resolution != 8192)
                return AiResult::Fail("InvalidParameters", "Résolution attendue : 1024, 2048, 4096 ou 8192");
            auto options = decltype(p3dNew){};
            options.mesh = mesh == "file" ? 3 : mesh == "plane" ? 2 : mesh == "cube" ? 1 : 0;
            options.meshPath = p["path"].S();
            options.resolution = resolution == 8192 ? 3 : resolution == 4096 ? 2 : resolution == 2048 ? 1 : 0;
            options.autoUv = p["autoUv"].B();
            options.uvSet = p["uvSet"].I();
            if (options.uvSet && (mesh != "file" || options.autoUv))
                return AiResult::Fail("InvalidParameters", "uvSet demande un fichier FBX ou glTF, sans autoUv");
            options.resolutionPerTile = p["perTile"].B();
            options.tileResolutions = p["tileResolutions"].S();
            if (p["canonicalCharacter"].B()) {
                if (mesh!="file" || options.autoUv || p["preserveUvs"].B() || !options.tileResolutions.empty())
                    return AiResult::Fail("InvalidParameters", "Le personnage exige un fichier UV et quatre tuiles de même taille");
                options.tileMode = 4;
                options.resolutionPerTile = true;
            }
            if (p["preserveUvs"].B()) {
                if (mesh != "file" || options.autoUv || options.resolutionPerTile || !options.tileResolutions.empty())
                    return AiResult::Fail("InvalidParameters", "preserveUvs requiert un fichier sans autoUv, perTile ni tileResolutions");
                options.tileMode = 3;
            }
            const auto aspect = p["aspect"].S("1:1");
            options.aspect = aspect == "2:1" ? 1 : aspect == "1:2" ? 2 : aspect == "4:1" ? 3 : aspect == "1:4" ? 4 : 0;
            if (options.aspect && (options.autoUv || options.tileMode == 4 || options.resolutionPerTile || !options.tileResolutions.empty()))
                return AiResult::Fail("InvalidParameters", "Un atlas rectangulaire garde les UV du modèle, sans autoUv, perTile, tileResolutions ni canonicalCharacter");
            options.basePreset = p["basePreset"].I(1);
            if (options.basePreset >= MaterialPresetCount())
                return AiResult::Fail("InvalidParameters", "Préréglage de matière inconnu");
            if (p.Has("channels")) {
                const auto mask = ChannelMask(p["channels"]);
                if (!mask) return AiResult::Fail("InvalidParameters", "Nom de canal inconnu. Canaux : baseColor, roughness, metallic, normal, emissive, ao, height, opacity, user0 à user3");
                for (size_t i = 0; i < std::size(channels); ++i) options.channels[i] = (*mask & (1u << i)) != 0;
            }
            const auto previous = p3dNew;
            // Only the dedicated worker may discard the previous job. The
            // interactive app always opens an additional document as usual.
            if (AppPaths().batch) {
                if (std::string(AutomationPhase()) != "idle")
                    return AiResult::Fail("Busy","Tâche précédente en cours");
                while (!docs.empty()) CloseDocument(int(docs.size())-1, true);
                frameBeforeValid = false;
            }
            const size_t count = docs.size();
            p3dNew = std::move(options);
            try { NewPaint3DProject(); }
            catch (...) { p3dNew = previous; throw; }
            p3dNew = previous;
            if (docs.size() == count || !Active() || !Active()->mesh)
                return AiResult::Fail("CreateFailed", statusMsg);
            auto& d = *Active()->doc;
            if (!p["name"].S().empty()) d.SetName(p["name"].S());
            Json r = Json::Object();
            r["name"] = d.Name();
            r["width"] = d.Width(); r["height"] = d.Height();
            r["index"] = activeDoc;
            r["document"] = Active()->uid;
            for (const auto& note : Active()->mesh->data.importNotes) r["importNotes"].Push(note);
            return AiResult::Ok(std::move(r));
        }});

    auto setCamera = [this](MeshScene& s, const Json& p) {
        const char* presets[] = {"front", "back", "left", "right", "top", "bottom"};
        const auto found = std::ranges::find(presets, p["preset"].S());
        if (found != std::end(presets)) SetView3DPreset(s, static_cast<int>(found - std::begin(presets)));
        s.yaw = Bounded(p["yaw"], s.yaw, -20, 20);
        s.pitch = Bounded(p["pitch"], s.pitch, -1.5695f, 1.5695f);
        s.distance = Bounded(p["distance"], s.distance, 0.2f, 50);
        s.fov = Bounded(p["fov"], s.fov, 0.1f, 2.3f);
        s.ortho = p["ortho"].B(s.ortho);
        s.wireframe = p["wireframe"].B(s.wireframe);
        s.quality = std::clamp(p["quality"].I(s.quality), 0, 2);
        s.viewChannel = std::clamp(p["viewChannel"].I(s.viewChannel), 0, 20);
        if (p.Has("target")) s.target = {p["target"].At(0).F(), p["target"].At(1).F(), p["target"].At(2).F()};
    };
    bridge.Register({"shaderixel.paint3d_camera", "Règle la caméra orbitale de la vue 3D. Angles en radians. Utilisez un preset ou réglez la projection, le filaire, la qualité et le canal affiché.",
        Schema({{"preset", Enum({"front", "back", "left", "right", "top", "bottom"})}, {"yaw", Range("number", -20, 20)},
                {"pitch", Range("number", -1.5695, 1.5695)}, {"fov", Range("number", 0.1, 2.3)}, {"distance", Range("number", 0.2, 50)},
                {"target", T("array")}, {"ortho", T("boolean")}, {"wireframe", T("boolean")},
                {"quality", Range("integer", 0, 2)}, {"viewChannel", Range("integer", 0, 20)}}),
        true, {}, [this, setCamera](const Json& p, const std::string&) {
            auto* v = Active();
            if (!v || !v->mesh) return NoMesh();
            if (p.Has("target") && !Vector(p["target"], 3, -100, 100))
                return AiResult::Fail("InvalidParameters", "target attend trois coordonnées finies");
            auto& s = *v->mesh;
            setCamera(s, p);
            return AiResult::Ok(Camera(s));
        }});

    bridge.Register({"shaderixel.paint3d_preview",
        "Rendu raster ou pathtrace GPU des canaux PBR hors écran. Les deux modes utilisent les décalques, le POM et les finitions du projet. La caméra et l’exposition sont temporaires. "
        "Comparer parallax=false et true pour isoler le décalage UV en conservant les normales. PNG privé et réglages effectifs.",
        Schema({{"width", Range("integer", 64, 4096)}, {"height", Range("integer", 64, 4096)},
                {"supersample",Range("integer",1,4)},{"studio",Enum({"scene","neutral","softbox","rim","grazing"})},{"renderer",Enum({"raster","pathtrace"})},{"floor",T("boolean")},{"samples",Range("integer",1,256)},{"bounces",Range("integer",1,12)},
                {"denoise",Range("number",0,1)},{"lightYaw",Range("number",-20,20)},{"lightPitch",Range("number",-1.57,1.57)},
                {"lightIntensity",Range("number",0,20)},{"wireframe",T("boolean")},{"viewChannel",Range("integer",0,20)},
                {"faces",T("array","Indices des faces à isoler, depuis zéro")},{"islands",T("boolean","Étend les faces à leurs îlots UV")},
                {"parallax", T("boolean", "Autorise le POM configuré du matériau et des décalques, par défaut true")},
                {"scatter", T("boolean", "Active ou coupe temporairement la diffusion de la glace opaque")},
                {"exposure", Range("number", -12, 12)}, {"quality", Range("integer", 0, 1)},
                {"preset", Enum({"front", "back", "left", "right", "top", "bottom"})},
                {"yaw", Range("number", -20, 20)}, {"pitch", Range("number", -1.5695, 1.5695)},
                {"distance", Range("number", 0.2, 50)}, {"fov", Range("number", 0.1, 2.3)},
                {"target", T("array")}, {"ortho", T("boolean")}}),
        false, {}, [this, setCamera](const Json& p, const std::string& workspace) {
            auto* current = Active();
            if (!current || !current->mesh) return NoMesh();
            if (p.Has("target") && !Vector(p["target"], 3, -100, 100))
                return AiResult::Fail("InvalidParameters", "target attend trois coordonnées finies");
            return WhenChannelsReady(*current, [this, setCamera, p, workspace](DocView& view) -> AiResult {
            auto* v = &view;
            if (!v->mesh) return NoMesh();
            auto& s = *v->mesh;
            auto& renderer = v->renderer;
            if (!renderer.MeshPrepare(*v->doc, *ctx, s))
                return AiResult::Fail("NotReady", "Préparation du maillage en cours");
            const auto w = p["width"].U(1024), h = p["height"].U(1024);
            if (p["islands"].B() && !p.Has("faces")) return AiResult::Fail("InvalidParameters","Indiquez les faces à isoler");
            const u32 ss=p["supersample"].U(1);
            if (ss>1 && (p["renderer"].S()=="pathtrace" || ss*w>4096 || ss*h>4096))
                return AiResult::Fail("InvalidParameters","Suréchantillonnage raster uniquement, maximum 4096 px par axe avant réduction");
            auto light=[p](MeshScene& scene, Json& settings) {
                const auto studio=p["studio"].S("scene");
                settings["studio"]=studio;
                if (studio!="scene") scene.SetStudio(studio);
                if (p.Has("lightYaw") || p.Has("lightPitch")) {
                    scene.lightFollow=false;
                    scene.lightYaw=p["lightYaw"].F(studio=="scene"?.8f:scene.lightYaw);
                    scene.lightPitch=p["lightPitch"].F(studio=="scene"?.9f:scene.lightPitch);
                }
                if (p.Has("lightIntensity")) scene.lightIntensity=scene.sunIntensity=p["lightIntensity"].F();
                settings["environment"]=scene.envPath;
                settings["envRotation"]=scene.envRotation;
                settings["envIntensity"]=scene.envIntensity;
                settings["lightYaw"]=scene.lightYaw;
                settings["lightPitch"]=scene.lightPitch;
                settings["lightFollow"]=scene.lightFollow;
                settings["lightIntensity"]=scene.envAtlas?scene.sunIntensity:scene.lightIntensity;
            };
            if (p["renderer"].S()=="pathtrace") {
                if (p["viewChannel"].I() || p["wireframe"].B() || p.Has("faces") || p.Has("scatter"))
                    return AiResult::Fail("InvalidParameters","Inspection et option scatter sont disponibles en raster");
                auto trace=std::make_shared<std::unique_ptr<PtRenderState>>();
                auto capture=std::make_shared<AiResult>();
                auto version=v->doc->ContentVersion();
                AiResult job;
                job.done=false;
                job.poll=[this,trace,capture,version,v,p,light,setCamera,workspace,w,h,attempt=0](AiResult& out) mutable {
                    if (capture->poll) return capture->poll(out);
                    if (std::ranges::none_of(docs,[v](const auto& d){return d.get()==v;}) || !v->mesh || v->doc->ContentVersion()!=version || ++attempt>2048) {
                        out=AiResult::Fail("CaptureFailed","Projet modifié ou rendu interrompu"); return true;
                    }
                    auto& scene=*v->mesh;
                    PreviewState saved{scene};
                    setCamera(scene,p);
                    scene.quality=2;
                    scene.rtFloor=p["floor"].B(false);
                    scene.rtParallax=p["parallax"].B(true);
                    scene.viewChannel=0;
                    scene.wireframe=false;
                    scene.post.exposure=p["exposure"].F(saved.exposure);
                    scene.rtSamples=p["samples"].I(16);
                    scene.rtBounces=p["bounces"].I(4);
                    scene.rtDenoise=p["denoise"].F(.6f);
                    Json settings=Json::Object();
                    light(scene,settings);
                    struct Swap {
                        std::unique_ptr<PtRenderState>& a;
                        std::unique_ptr<PtRenderState>& b;
                        ~Swap(){a.swap(b);}
                    } restore{v->viewRT,*trace};
                    v->viewRT.swap(*trace);
                    // A minimized worker sleeps between frames. Don't let that idle time
                    // collapse the adaptive GPU budget down to four scanlines.
                    if (v->viewRT) v->viewRT->rowsPerFrame=std::max(v->viewRT->rowsPerFrame,std::min(h,262144u/w));
                    scene.UpdateCamera(float(w)/h);
                    auto* image=UpdateViewRayTrace(*v,w,h);
                    if (!image || !v->viewRT || RenderSamples(*v->viewRT)<scene.rtSamples) return false;
                    settings["camera"]=Camera(scene);
                    settings["renderer"]="pathtrace";
                    settings["floor"]=scene.rtFloor;
                    settings["samples"]=RenderSamples(*v->viewRT);
                    settings["bounces"]=scene.rtBounces;
                    settings["denoise"]=scene.rtDenoise;
                    settings["exposure"]=scene.post.exposure;
                    settings["parallax"]=scene.rtParallax;
                    settings["pom"]["active"]=v->viewRT->gpu.relief.x>0;
                    settings["decals"]=v->viewRT->gpu.decalCount;
                    settings["limitations"]="GPU UV relief at ray hits, without silhouette displacement. No anisotropy. Single scattering on closed meshes.";
                    settings["effectiveDiffusion"]=iceqa::Effective(v->doc->S().inputs)["pathtrace"];
                    settings["finish"]=static_cast<const Json&>(v->doc->S().inputs.sources)["finish"];
                    *capture=CapturePng(ctx->ReadbackTexture(image),workspace,settings);
                    if (capture->done) { out=*capture; return true; }
                    return false;
                };
                return job;
            }
            const bool parallax = p["parallax"].B(true) && !p["viewChannel"].I();
            PreviewState saved{s};
            setCamera(s, p);
            s.quality = std::min(s.quality, 1);
            s.viewChannel = p["viewChannel"].I();
            s.wireframe = p["wireframe"].B();
            Json settings=Json::Object();
            light(s,settings);
            s.post.exposure = p["exposure"].F(saved.exposure);
            auto material = GatherMaterial(*v);
            gpu::BufferPtr subset;
            if (p.Has("faces")) {
                const auto& requested=p["faces"];
                const auto& mesh=s.data;
                if (!requested.IsArray() || !requested.Size() || requested.Size()>128)
                    return AiResult::Fail("InvalidParameters","De 1 à 128 faces requises");
                auto groups=p["islands"].B()?iceqa::Islands(mesh):std::vector<u32>{};
                auto group=[&](u32 i){return groups.empty()?i:groups[i];};
                std::set<u32> keys;
                for (auto& index:requested.Elements()) {
                    if (index.GetType()!=Json::Type::Number || index.Num()<0 || index.Num()>=mesh.indices.size()/3 ||
                        index.Num()!=std::floor(index.Num())) return AiResult::Fail("InvalidParameters","Indice de face invalide");
                    keys.insert(group(index.U()));
                }
                std::vector<u32> selected;
                float3 lo{1e20f,1e20f,1e20f},hi=lo*(-1);
                for (u32 t=0;t<mesh.indices.size()/3;++t) if (keys.count(group(t))) {
                    for (int j=0;j<3;++j) {
                        auto i=mesh.indices[t*3+j];
                        selected.push_back(i);
                        auto a=mesh.vertices[i].pos;
                        lo={std::min(lo.x,a.x),std::min(lo.y,a.y),std::min(lo.z,a.z)};
                        hi={std::max(hi.x,a.x),std::max(hi.y,a.y),std::max(hi.z,a.z)};
                    }
                }
                if (!p.Has("target")) s.target=(hi+lo)*.5f;
                if (!p.Has("distance")) {
                    const float fit=Length(hi-lo)*.62f*std::max(1.f,float(h)/w);
                    s.distance=std::max(.2f,fit/std::tan(.5f*s.fov));
                    if (!p.Has("fov") && s.distance==.2f && fit>0)
                        s.fov=std::clamp(2.f*std::atan(fit/s.distance),.005f,s.fov);
                }
                if (!p.Has("yaw") && !p.Has("pitch")) {
                    auto n=mesh.vertices[mesh.indices[requested.At(0).U()*3]].normal;
                    s.yaw=std::atan2(n.x,-n.z);
                    s.pitch=std::asin(std::clamp(n.y,-1.f,1.f));
                }
                subset=gpu::Dev().CreateBuffer(*ctx,selected.data(),selected.size()*sizeof(u32),"Inspect UV faces");
                if (!subset) return AiResult::Fail("CaptureFailed","Sélection GPU indisponible");
                material.previewIndices=subset.get();material.previewCount=u32(selected.size());
                settings["selectedFaces"]=u32(selected.size()/3);settings["faces"]=requested;settings["islands"]=p["islands"].B();
            }
            if (s.viewChannel==17) {
                if (!material.iceMask) return AiResult::Fail("MissingMask","Profil de glace actif requis pour lire l’épaisseur");
                settings["whiteCm"]=material.iceParams.z*material.iceParams.w;
                settings["blackCm"]=0;
            }
            if (!p["scatter"].B(true)) material.iceParams.x = -1;
            auto* image = renderer.MeshRender(*ctx, s, material, w*ss, h*ss, parallax, true);
            gpu::TexturePtr resolved;
            if (ss>1 && image) {
                resolved=gpu::Dev().CreateTexture(w,h,gpu::Format::RGBA8,"Studio resolve");
                gpu::DispatchDesc pass;
                pass.pipeline=Kernel("mesh_resolve.slang");
                if (!resolved || !pass.pipeline) return AiResult::Fail("CaptureFailed","Réduction indisponible");
                pass.srv[0]=image; pass.uav[0]=resolved.get();
                SetConstants(pass,std::array<u32,6>{w,h,ss,0,0,0});
                Dispatch2D(*ctx,pass,w,h);
                image=resolved.get();
            }
            settings["supersample"]=ss;
            auto pixels = image && image->GetFormat() == gpu::Format::RGBA8 ? ctx->ReadbackTexture(image) : nullptr;
            settings["camera"] = Camera(s);
            settings["renderer"] = "raster";
            settings["exposure"] = s.post.exposure;
            settings["parallax"] = parallax;
            const auto& inputs=v->doc->S().inputs;
            if (inputs.sources.Has("finish")) settings["finish"]=inputs.sources["finish"];
            settings["effectiveDiffusion"]=iceqa::Effective(inputs)["raster"];
            settings["effectiveDiffusion"]["strength"]=std::max(0.f,material.iceParams.x);
            if (!p["scatter"].B(true)) settings["effectiveDiffusion"]["source"]="disabled";
            if (material.iceMask || material.iceParams.x>0) {
                settings["scatterStrength"] = std::max(0.f,material.iceParams.x);
                settings["shading"] = "opaque_ice_raster_approximation";
            }
            settings["pom"] = PomProperties(v->doc->S().pom);
            settings["pom"]["source"] = v->doc->S().pom.heightMap ? "image" : "channel";
            settings["pom"]["active"] = parallax && s.pomParams.x > 0 &&
                (s.pomHeight || material.tex[(int)PbrChannel::Height]);
            settings["uv"] = UvInfo(s.data);
            return CapturePng(pixels, workspace, std::move(settings));
            });
        }, Schema({{"width", T("integer")}, {"height", T("integer")}, {"reference", T("object")}, {"settings", T("object")}},
                  {"width", "height", "reference", "settings"})});

    bridge.Register({"shaderixel.paint3d_environment", "Charge un environnement HDRI dans la vue 3D ou modifie son intensité, sa rotation et son arrière-plan.",
        Schema({{"path", T("string")}, {"intensity", Range("number", 0, 20)}, {"rotation", Range("number", -20, 20)},
                {"background", T("boolean")}}), true, {"path"}, [this](const Json& p, const std::string&) {
            auto* v = Active();
            if (!v || !v->mesh) return NoMesh();
            auto& s = *v->mesh;
            const auto path = p["path"].S();
            if (!path.empty()) {
                std::string error;
                if (!Utf8Path(path).is_absolute()) return AiResult::Fail("InvalidParameters", "Chemin HDRI absolu requis");
                if (!LoadEnvironment(s, path, &error)) return AiResult::Fail("FileError", error);
            }
            s.envIntensity = Bounded(p["intensity"], s.envIntensity, 0, 20);
            s.envRotation = Bounded(p["rotation"], s.envRotation, -20, 20);
            s.envBackground = p["background"].B(s.envBackground);
            Json r = Json::Object();
            r["name"] = s.envName; r["intensity"] = s.envIntensity; r["rotation"] = s.envRotation;
            return AiResult::Ok(std::move(r));
        }});

    bridge.Register({"shaderixel.paint3d_brush", "Configure le matériau du pinceau 3D, les canaux et la projection. Utilisez paint3d_stroke pour appliquer le pinceau ou ui_input pour les outils interactifs.",
        Schema({{"size", Range("number", 1, 2048)}, {"flow", Range("number", 0, 1)}, {"opacity", Range("number", 0, 1)},
                {"hardness", Range("number", 0, 1)}, {"baseColor", T("array")}, {"roughness", Range("number", 0, 1)},
                {"metallic", Range("number", 0, 1)}, {"height", Range("number", 0, 1)}, {"occlusion", Range("number", 0, 1)},
                {"channels", T("array")}, {"normalProject", T("boolean")}, {"tip", T("boolean")}}),
        true, {}, [this](const Json& p, const std::string&) {
            auto* v = Active();
            if (!v || !v->mesh) return NoMesh();
            if (sim.view || meshStroking || fluidRun.active) return AiResult::Fail("Busy", "Terminez le geste en cours");
            if (p.Has("baseColor") && !Vector(p["baseColor"], 3, 0, 1) && !Vector(p["baseColor"], 4, 0, 1))
                return AiResult::Fail("InvalidParameters", "baseColor attend RGB ou RGBA en sRGB 0..1");
            if (p.Has("channels")) {
                const auto mask = ChannelMask(p["channels"]);
                if (!mask || !*mask) return AiResult::Fail("InvalidParameters", "Choisissez des canaux valides");
                for (size_t i = 0; i < std::size(channels); ++i) brush3D.use[i] = (*mask & (1u << i)) != 0;
            }
            if (p.Has("baseColor"))
                fg = {p["baseColor"].At(0).F(), p["baseColor"].At(1).F(), p["baseColor"].At(2).F(), p["baseColor"].At(3).F(1)};
            brush.size = Bounded(p["size"], brush.size, 1, 2048);
            brush.hardness = Bounded(p["hardness"], brush.hardness, 0, 1);
            brush.opacity = Bounded(p["opacity"], brush.opacity, 0, 1);
            brush.flow = Bounded(p["flow"], brush.flow, 0, 1);
            brush3D.rough = Bounded(p["roughness"], brush3D.rough, 0, 1);
            brush3D.metal = Bounded(p["metallic"], brush3D.metal, 0, 1);
            brush3D.height = Bounded(p["height"], brush3D.height, 0, 1);
            brush3D.occlusion = Bounded(p["occlusion"], brush3D.occlusion, 0, 1);
            brush3D.tip = p["tip"].B(brush3D.tip);
            brush3D.normalProject = p["normalProject"].B(brush3D.normalProject);
            Json output = Json::Object();
            output["size"] = brush.size; output["flow"] = brush.flow; output["opacity"] = brush.opacity;
            output["hardness"] = brush.hardness;
            u32 mask = 0;
            for (size_t i = 0; i < std::size(channels); ++i) if (brush3D.use[i]) mask |= 1u << i;
            output["channels"] = ChannelNames(mask);
            output["normalProject"] = brush3D.normalProject;
            return AiResult::Ok(std::move(output));
        }});

    bridge.Register({"shaderixel.paint3d_material", "Ajoute, sélectionne, renomme ou masque un calque de matière du projet Paint 3D. Activez un calque paint avant un geste.",
        Schema({{"action", Enum({"paint", "preset", "fill", "select", "update"})}, {"id", Range("integer", 1, 4294967295.0)},
                {"preset", Range("integer", 0, 4096)}, {"name", T("string")}, {"visible", T("boolean")},
                {"baseColor", T("array")}, {"roughness", Range("number", 0, 1)}, {"metallic", Range("number", 0, 1)},
                {"height", Range("number", 0, 1)}, {"fullMask", T("boolean")}}, {"action"}),
        true, {}, [this](const Json& p, const std::string&) {
            auto* v = Active();
            if (!v || !v->mesh || v->doc->kind != 1) return NoMesh();
            if (sim.view || meshStroking || fluidRun.active) return AiResult::Fail("Busy", "Terminez le geste en cours");
            auto& d = *v->doc;
            const auto action = p["action"].S();
            const auto name = p["name"].S();
            Id id = p["id"].U();
            if (action == "paint") {
                id = AddPaintLayer3D(*v, name.empty() ? "Peinture" : name);
            } else if (action == "preset") {
                const int preset = p["preset"].I(-1);
                if (preset < 0 || preset >= MaterialPresetCount()) return AiResult::Fail("InvalidParameters", "Préréglage inconnu");
                AddMaterialLayer(*v, preset);
                id = materialSel;
            } else if (action == "fill") {
                const auto& color = p["baseColor"];
                if (p.Has("baseColor") && !Vector(color, 3, 0, 1)) return AiResult::Fail("InvalidParameters", "baseColor attend RGB 0..1");
                if (!p.Has("baseColor") && !p.Has("roughness") && !p.Has("metallic") && !p.Has("height"))
                    return AiResult::Fail("InvalidParameters", "Indiquez au moins une valeur de matière");
                const float3 rgb{color.At(0).F(), color.At(1).F(), color.At(2).F()};
                const float rough = Bounded(p["roughness"], 0.5f, 0, 1), metal = Bounded(p["metallic"], 0, 0, 1),
                            height = Bounded(p["height"], 0.5f, 0, 1);
                id = AddMaterialLayerValues(*v, name.empty() ? "Matière" : name,
                    p.Has("baseColor") ? &rgb : nullptr, p.Has("roughness") ? &rough : nullptr,
                    p.Has("metallic") ? &metal : nullptr, p.Has("height") ? &height : nullptr, p["fullMask"].B(true));
            } else {
                if (!AnyMaterialLayer(d, id)) return AiResult::Fail("InvalidParameters", "Calque de matière introuvable");
                if (action == "select") SelectMaterial(d, id);
                else if (action == "update") {
                    Edit edit(d, v->history, "Matière 3D");
                    for (auto& layer : d.S().layers) if (layer.material == id) {
                        if (!name.empty()) layer.name = name;
                        if (p.Has("visible")) layer.visible = p["visible"].B();
                    }
                    d.SyncGraph();
                    edit.Commit();
                } else return AiResult::Fail("InvalidParameters", "Action de matière inconnue");
            }
            if (!id || !AnyMaterialLayer(d, id)) return AiResult::Fail("NotReady", "Aucun canal de matière compatible");
            Json result = Json::Object();
            result["id"] = id;
            result["activeLayer"] = d.S().activeLayer;
            return AiResult::Ok(std::move(result));
        }});

    bridge.Register({"shaderixel.paint3d_stroke", "Peint ou gomme un trait sur le maillage depuis la caméra actuelle. points contient [x,y] normalisés dans la vue. Le geste multicanal passe par le moteur de brosse 3D et est annulable.",
        Schema({{"points", ViewPoints()}, {"viewWidth", Range("integer", 128, 4096)}, {"viewHeight", Range("integer", 128, 4096)},
                {"erase", T("boolean")}, {"diameter", Range("number", 1, 2048)}}, {"points"}), true, {},
        [this](const Json& p, const std::string&) {
            auto* v = Active();
            if (!v || !v->mesh) return NoMesh();
            if (sim.view || meshStroking || fluidRun.active) return AiResult::Fail("Busy", "Terminez le geste en cours");
            const auto w = static_cast<u32>(std::clamp(p["viewWidth"].Num(1024), 128.0, 4096.0));
            const auto h = static_cast<u32>(std::clamp(p["viewHeight"].Num(1024), 128.0, 4096.0));
            std::vector<float2> points;
            for (const auto& point : p["points"].Elements()) {
                if (!Vector(point, 2, 0, 1)) return AiResult::Fail("InvalidParameters", "Point de vue incorrect");
                points.push_back({point.At(0).F() * w, point.At(1).F() * h});
            }
            if (points.empty() || points.size() > 128) return AiResult::Fail("InvalidParameters", "Le trait doit contenir de 1 à 128 points");
            auto& mesh = *v->mesh;
            mesh.UpdateCamera(static_cast<float>(w) / h);
            if (std::ranges::none_of(points, [&](auto point) { return PickMeshTriangle(mesh, point, w, h) >= 0; }))
                return AiResult::Fail("NoSurface", "Le trait ne touche pas le modèle");
            auto& renderer = v->renderer;
            auto& d = *v->doc;
            std::vector<float4> colors;
            auto surfaces = Paint3DTargets(*v, colors);
            if (surfaces.empty()) return AiResult::Fail("NoPaintLayer", "Sélectionnez un calque et des canaux de peinture");
            bool erase = p["erase"].B();
            BrushSettings b = erase ? eraser : brush;
            b.size = Bounded(p["diameter"], b.size, 1, 2048);
            if (d.PaintsMaskEdits()) {
                for (auto& color : colors) color = erase ? float4{0, 0, 0, 1} : float4{1, 1, 1, 1};
                erase = false;
            }
            auto tip = brush3D.tip ? TipDef(b) : nullptr;
            const float relative = tip && tip->spacing > 0 ? tip->spacing : b.spacing;
            const float spacing = std::max(1.0f, b.size * std::max(0.02f, relative));
            const float used = relative <= 0.35f ? 1.0f : spacing;
            const float flow = 1 - std::pow(std::max(0.0f, 1 - b.flow), used / spacing);
            std::vector<Dab> dabs;
            auto add = [&](float2 point) { dabs.push_back({point.x, point.y, b.size * 0.5f, flow}); };
            add(points.front());
            float remainder = 0;
            for (size_t i = 1; i < points.size(); ++i) {
                const float2 segment = points[i] - points[i - 1];
                const float length = Length(segment);
                if (length < 1e-4f) continue;
                float t = used - remainder;
                for (; t <= length; t += used) {
                    if (dabs.size() >= 10000) return AiResult::Fail("InvalidParameters", "Divisez ce geste en traits plus courts");
                    add(points[i - 1] + segment * (t / length));
                }
                remainder = std::max(0.0f, length - (t - used));
            }
            if (!renderer.MeshPrepare(d, *ctx, mesh) || !renderer.MeshRender(*ctx, mesh, GatherMaterial(*v), w, h))
                return AiResult::Fail("NotReady", "Le rendu du maillage est indisponible");
            const bool oldTip = renderer.meshTipOn, oldStencil = renderer.meshStencilOn, oldNormal = renderer.meshNormalMode;
            const Rect oldClip = renderer.meshClip;
            auto restore = [&] {
                renderer.meshTipOn = oldTip; renderer.meshStencilOn = oldStencil;
                renderer.meshNormalMode = oldNormal; renderer.meshClip = oldClip;
            };
            renderer.meshTipOn = false;
            if (tip) {
                EffectInstance fx;
                fx.params = b.tipParams;
                BindTipTextures(b, *tip);
                renderer.meshTipOn = renderer.BuildMeshTip(*ctx, *tip, fx, b);
                if (!renderer.meshTipOn) {
                    restore();
                    return AiResult::Fail("NotReady", "La pointe du pinceau est en cours de compilation");
                }
            }
            if (!renderer.BeginStrokeMulti(d, *ctx, surfaces)) {
                restore();
                return AiResult::Fail("NotReady", "Impossible de préparer le calque de peinture");
            }
            renderer.meshNormalMode = brush3D.normalProject;
            renderer.meshStencilOn = false;
            renderer.meshClip = {};
            renderer.MeshStrokeDabsMulti(d, *ctx, mesh, dabs, b, colors, erase);
            renderer.EndStrokeMulti(d, *ctx, v->history, "Peinture 3D");
            restore();
            Json r = Json::Object();
            r["dabs"] = static_cast<u32>(dabs.size());
            r["surfaces"] = static_cast<u32>(surfaces.size());
            return AiResult::Ok(std::move(r));
        }, Schema({{"dabs", T("integer")}, {"surfaces", T("integer")}}, {"dabs", "surfaces"})});

    bridge.Register({"shaderixel.paint3d_texture_set", "Règle les canaux d’une tuile UDIM ou d’un jeu de textures nommé. Consultez textureSets dans paint3d_info, puis spécifiez channels ou inherit.",
        Schema({{"name", T("string")}, {"channels", T("array")}, {"inherit", T("boolean")}}, {"name"}),
        true, {}, [this](const Json& p, const std::string&) {
            auto* v = Active();
            if (!v || !v->mesh || v->doc->kind != 1) return NoMesh();
            if (sim.view || meshStroking || fluidRun.active) return AiResult::Fail("Busy", "Terminez le geste en cours");
            const auto name = p["name"].S();
            const auto parts = ExportParts(*v, true);
            if (name.empty() || std::ranges::none_of(parts, [&](const auto& part) { return part.first == name; }))
                return AiResult::Fail("InvalidParameters", "Tuile ou jeu de textures introuvable");
            const bool inherit = p["inherit"].B();
            const auto mask = ChannelMask(p["channels"]);
            if (!inherit && !mask) return AiResult::Fail("InvalidParameters", "Fournissez les canaux ou choisissez inherit");
            SetTextureSetChannels(*v, name, mask.value_or(0), inherit);
            Json result = Json::Object();
            result["channels"] = ChannelNames(v->doc->TextureSetChannels(name));
            result["name"] = name;
            return AiResult::Ok(std::move(result));
        }});

    bridge.Register({"shaderixel.paint3d_bake", "Démarre, inspecte ou annule la cuisson des cartes du maillage. highPath et cagePath sont facultatifs pour le baker.",
        Schema({{"action", Enum({"start", "status", "cancel"})}, {"kind", Enum({"textures", "smart_masks"})},
                {"size", Range("integer", 512, 4096)}, {"highPath", T("string")}, {"cagePath", T("string")}}, {"action"}),
        true, {"highPath", "cagePath"}, [this](const Json& p, const std::string&) {
            auto* v = Active();
            if (!v || !v->mesh) return NoMesh();
            const auto action = p["action"].S();
            const bool smart = p["kind"].S() == "smart_masks";
            if (action == "start") {
                if (smart ? mapsBake.running : baker.running) return AiResult::Fail("Busy", "Une cuisson est déjà en cours");
                const int res = p["size"].I(1024);
                if (res != 512 && res != 1024 && res != 2048 && res != 4096)
                    return AiResult::Fail("InvalidParameters", "Taille attendue : 512, 1024, 2048 ou 4096");
                if (smart) {
                    const auto old = mapsResolution;
                    mapsResolution = res;
                    StartMeshMapsBake(*v);
                    mapsResolution = old;
                } else {
                    const auto high = p["highPath"].S(), cage = p["cagePath"].S();
                    if ((!high.empty() && !Utf8Path(high).is_absolute()) || (!cage.empty() && (!Utf8Path(cage).is_absolute() || high.empty())))
                        return AiResult::Fail("InvalidParameters", "Chemins de cuisson absolus requis. Une cage nécessite un modèle haute définition.");
                    baker.useHigh = !high.empty();
                    baker.highPath = high;
                    baker.cagePath = cage;
                    baker.sizeIndex = res == 4096 ? 3 : res == 2048 ? 2 : res == 1024 ? 1 : 0;
                    baker.exportPng = false;
                    StartBake(*v);
                    if (!baker.running) return AiResult::Fail("BakeFailed", statusMsg);
                }
            } else if (action == "cancel") {
                const auto cancel = smart ? mapsBake.cancel : baker.cancel;
                if (cancel) cancel->store(true);
            }
            const auto progress = smart ? mapsBake.progress : baker.progress;
            Json result = Json::Object();
            result["running"] = smart ? mapsBake.running : baker.running;
            result["mapsReady"] = v->mesh->maps && v->mesh->mapsForRevision == v->mesh->revision;
            result["progress"] = progress ? progress->load() : 0.f;
            return AiResult::Ok(std::move(result));
        }});
}

}  // namespace sx

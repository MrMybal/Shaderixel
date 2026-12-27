#include "ui/App.h"
#include "ui/DecalPackage.h"
#include "render/MeshPaint.h"

#include <filesystem>
#include <fstream>

namespace sx {
namespace {
namespace fs = std::filesystem;
Json Vec(float3 v) {
    auto a = Json::Array();
    a.Push(v.x); a.Push(v.y); a.Push(v.z);
    return a;
}
float3 Obj(float3 v) { return {v.x, v.y, -v.z}; }

using decalio::Write;
using decalio::WriteJson;

// glTF uses metres, Y up, a right-handed frame and a top-left UV origin.
bool WriteGltf(const fs::path& folder, const std::string& base, MeshData& mesh, const SurfaceDecal& decal,
               const Json& maps, float cm, const Json* finish = nullptr, bool cutout = false, const Json* colors = nullptr) {
    float3 lo{1e30f,1e30f,1e30f}, hi{-1e30f,-1e30f,-1e30f};
    for (auto& vertex : mesh.vertices) {
        auto& p = vertex.pos;
        p = Obj(p * (1.f / mesh.srcScale) + mesh.srcCenter) * (cm * .01f);
        vertex.normal = Obj(vertex.normal);
        lo = {std::min(lo.x,p.x), std::min(lo.y,p.y), std::min(lo.z,p.z)};
        hi = {std::max(hi.x,p.x), std::max(hi.y,p.y), std::max(hi.z,p.z)};
    }
    for (size_t i = 0; i < mesh.indices.size(); i += 3) {
        auto* ix = &mesh.indices[i];
        const auto& a = mesh.vertices[ix[0]];
        const auto& b = mesh.vertices[ix[1]];
        const auto& c = mesh.vertices[ix[2]];
        if (Dot(Cross(b.pos - a.pos, c.pos - a.pos), a.normal + b.normal + c.normal) < 0) std::swap(ix[1], ix[2]);
    }
    const auto vb = mesh.vertices.size() * sizeof(MeshVertex);
    const auto ib = mesh.indices.size() * sizeof(u32);
    if (mesh.color0.size() != mesh.vertices.size() || mesh.colorComponents < 3) colors = nullptr;
    const auto cb = colors ? mesh.color0.size() * sizeof(float4) : 0;
    std::ofstream binary(folder / (base + ".bin"), std::ios::binary);
    binary.write(reinterpret_cast<const char*>(mesh.vertices.data()), vb);
    binary.write(reinterpret_cast<const char*>(mesh.indices.data()), ib);
    if (colors) binary.write(reinterpret_cast<const char*>(mesh.color0.data()), cb);
    binary.close();
    if (!binary) return false;
    Json g = Json::Object();
    g["asset"]["version"] = "2.0";
    g["asset"]["generator"] = "Shaderixel";
    Json buffer = Json::Object();
    buffer["uri"] = base + ".bin";
    buffer["byteLength"] = u64(vb + ib + cb);
    g["buffers"].Push(buffer);
    for (int i = 0; i < 2; ++i) {
        Json v = Json::Object();
        v["buffer"] = 0;
        v["byteOffset"] = u64(i ? vb : 0);
        v["byteLength"] = u64(i ? ib : vb);
        v["target"] = i ? 34963 : 34962;
        if (!i) v["byteStride"] = int(sizeof(MeshVertex));
        g["bufferViews"].Push(v);
    }
    for (int i = 0; i < 4; ++i) {
        Json acc = Json::Object();
        acc["bufferView"] = i == 3 ? 1 : 0;
        acc["byteOffset"] = i == 3 ? 0 : i * 12;
        acc["componentType"] = i == 3 ? 5125 : 5126;
        acc["count"] = u64(i == 3 ? mesh.indices.size() : mesh.vertices.size());
        acc["type"] = i < 2 ? "VEC3" : i == 2 ? "VEC2" : "SCALAR";
        if (!i) { acc["min"] = Vec(lo); acc["max"] = Vec(hi); }
        g["accessors"].Push(acc);
    }
    if (colors) {
        Json view = Json::Object(), acc = Json::Object();
        view["buffer"] = 0;
        view["byteOffset"] = u64(vb + ib);
        view["byteLength"] = u64(cb);
        view["byteStride"] = int(sizeof(float4));
        view["target"] = 34962;
        g["bufferViews"].Push(view);
        acc["bufferView"] = 2;
        acc["componentType"] = 5126;
        acc["count"] = u64(mesh.color0.size());
        acc["type"] = mesh.colorComponents == 4 ? "VEC4" : "VEC3";
        g["accessors"].Push(acc);
    }
    Json sampler = Json::Object(), mat = Json::Object();
    sampler["wrapS"] = sampler["wrapT"] = finish ? 10497 : 33071;
    g["samplers"].Push(sampler);
    auto texture = [&](const char* key) {
        const auto i = u32(g["images"].Size());
        Json image = Json::Object(), tex = Json::Object();
        image["uri"] = maps[key];
        tex["source"] = i;
        tex["sampler"] = 0;
        g["images"].Push(image);
        g["textures"].Push(tex);
        return i;
    };
    mat["alphaMode"] = finish ? (cutout ? "MASK" : "OPAQUE") : "BLEND";
    if (finish && finish->IsObject()) {
        const auto& f=*finish;
        auto& extensions=mat["extensions"];
        if (f["coat"].F()>0) {
            g["extensionsUsed"].Push("KHR_materials_clearcoat");
            auto& coat=extensions["KHR_materials_clearcoat"];
            coat["clearcoatFactor"]=f["coat"];
            coat["clearcoatRoughnessFactor"]=f["coatRoughness"];
        }
        if (f["iridescence"].F()>0) {
            g["extensionsUsed"].Push("KHR_materials_iridescence");
            auto& film=extensions["KHR_materials_iridescence"];
            film["iridescenceFactor"]=f["iridescence"];
            film["iridescenceThicknessMinimum"]=f["filmNm"];
            film["iridescenceThicknessMaximum"]=f["filmNm"];
        }
        if (f["anisotropy"].F()!=0) {
            g["extensionsUsed"].Push("KHR_materials_anisotropy");
            auto& fiber=extensions["KHR_materials_anisotropy"];
            fiber["anisotropyStrength"]=std::abs(f["anisotropy"].F());
            fiber["anisotropyRotation"]=f["anisotropy"].F()<0?1.57079633f:0.f;
        }
        if (!extensions.Size()) mat.Erase("extensions");
        mat["extras"]["shaderixelFinish"]=f;
    }
    mat["name"] = base;
    auto& pbr = mat["pbrMetallicRoughness"];
    pbr["baseColorTexture"]["index"] = texture("base_color");
    pbr["baseColorFactor"] = ToJson(float4{1,1,1,decal.opacity});
    if (maps.Has("orm")) {
        const auto orm = texture("orm");
        mat["occlusionTexture"]["index"] = orm;
        pbr["metallicRoughnessTexture"]["index"] = orm;
    } else {
        pbr["roughnessFactor"] = decal.roughness;
        pbr["metallicFactor"] = decal.metallic;
    }
    if (maps.Has("normal")) mat["normalTexture"]["index"] = texture("normal");
    if (maps.Has("emissive")) {
        mat["emissiveTexture"]["index"] = texture("emissive");
        mat["emissiveFactor"] = Vec({1,1,1});
    }
    if (maps.Has("height")) {
        mat["extras"]["shaderixelPom"] = PomProperties(decal.pom);
        mat["extras"]["shaderixelPom"]["heightMap"] = maps["height"];
    }
    g["materials"].Push(mat);
    Json primitive = Json::Object(), node = Json::Object(), object = Json::Object(), scene = Json::Object();
    primitive["attributes"]["POSITION"] = 0;
    primitive["attributes"]["NORMAL"] = 1;
    primitive["attributes"]["TEXCOORD_0"] = 2;
    if (colors) primitive["attributes"]["COLOR_0"] = 4;
    primitive["indices"] = 3;
    primitive["material"] = 0;
    object["primitives"].Push(primitive);
    if (colors && colors->IsObject()) object["extras"]["vertexColors"] = *colors;
    g["meshes"].Push(object);
    node["mesh"] = 0;
    node["name"] = base;
    g["nodes"].Push(node);
    scene["nodes"].Push(0);
    g["scenes"].Push(scene);
    g["scene"] = 0;
    return WriteJson(folder / (base + ".gltf"), g);
}
}  // namespace

bool decalio::WriteModel(const fs::path& folder, MeshData& mesh, const Json& maps, float cm, const Json& finish, bool cutout, const Json* colors) {
    return WriteGltf(folder,"Model",mesh,SurfaceDecal{},maps,cm,&finish,cutout,colors);
}

AiResult App::ExportDecals(DocView& view, const std::string& folder) {
    const auto& decals = view.doc->S().decals;
    const auto& data = view.mesh->data;
    const auto dest = Utf8Path(folder);
    if (!dest.is_absolute() || dest.filename().empty() || !(data.srcScale > 0))
        return AiResult::Fail("InvalidParameters", "Dossier absolu et échelle valide requis");
    if (std::none_of(decals.begin(), decals.end(), [](const auto& d) { return d.enabled; }))
        return AiResult::Fail("InvalidParameters", "Aucun décalque visible");
    std::error_code ec;
    if (fs::exists(dest, ec)) return AiResult::Fail("AlreadyExists", "Choisissez un nouveau dossier");
    decalio::Package staging(dest);
    if (!staging.Begin()) return AiResult::Fail("WriteFailed", "Création du dossier impossible");
    const auto& scratch = staging.scratch;
    auto settings = UnrealSettings(*view.doc);
    const float cm = settings["importScale"].F(100);
    Json pack = Json::Object();
    pack["format"] = "shaderixel-decals"; pack["version"] = 1;
    pack["name"] = settings["name"];
    pack["contentFolder"] = settings["contentFolder"];
    pack["axes"] = "obj-y-up";
    pack["importScale"] = cm;
    pack["units"] = "source";
    pack["decals"] = Json::Array();
    std::map<const void*, std::string> images;
    for (const auto& d : decals) {
        if (!d.enabled) continue;
        const auto key = std::to_string(d.id);
        if (!d.image || d.image->empty()) return AiResult::Fail("InvalidImage", d.name);
        Json maps = Json::Object();
        auto store = [&](const char* name, const SurfaceDecal::Map& bytes) {
            if (!bytes) return true;
            auto [it, first] = images.emplace(bytes.get(), "T_Decal_" + key + "_" + name + ".png");
            maps[name] = it->second;
            return !first || Write(scratch / it->second, bytes->data(), bytes->size());
        };
        if (!store("base_color", d.image) || !store("normal", d.normalMap) ||
            !store("orm", d.orm) || !store("emissive", d.emissive))
            return AiResult::Fail("WriteFailed", d.name);
        const auto preset = "Decal_" + key + ".decal.json";
        if (!WriteJson(scratch / preset, decalio::Preset(maps, d.opacity)))
            return AiResult::Fail("WriteFailed", preset);
        const auto axes = DecalAxes(d);
        Json entry = DecalProperties(d);
        entry["image"] = maps["base_color"];
        if (d.pom.heightMap) {
            const auto native = "Decal_" + key + ".sxdecal.json";
            if (!store("height", d.pom.heightMap) || !WriteJson(scratch / native, decalio::NativePreset(maps, d.opacity, d.pom)))
                return AiResult::Fail("WriteFailed", native);
            entry["native"] = native;
        }
        entry["maps"] = maps;
        entry["preset"] = preset;
        entry["center"] = Vec(Obj(d.center * (1.f / data.srcScale) + data.srcCenter));
        entry["normal"] = Vec(Obj(axes.normal));
        entry["right"] = Vec(Obj(axes.right));
        entry["up"] = Vec(Obj(axes.up));
        entry.Erase("rotation"); // already applied to the basis
        for (const auto name : {"width", "height", "depth", "offset"}) entry[name] = entry[name].F() / data.srcScale;
        entry["order"] = u32(pack["decals"].Size());
        auto mesh = ClipDecal(data, d);
        if (!mesh.indices.empty()) {
            const auto base = "SM_Decal_" + key;
            std::string error;
            if (!SaveObj(PathUtf8(scratch / (base + ".obj")), mesh, true, &error, false) ||
                !WriteGltf(scratch, base, mesh, d, maps, cm))
                return AiResult::Fail("WriteFailed", "Maillage non écrit : " + base + " " + error);
            entry["obj"] = base + ".obj";
            entry["gltf"] = base + ".gltf";
            entry["triangles"] = u32(mesh.indices.size()/3);
        } else if (d.mesh) return AiResult::Fail("EmptyMesh", "Le volume ne touche aucune face orientée vers le décalque : " + d.name);
        pack["decals"].Push(std::move(entry));
    }
    const auto file = "Decals.sxdecals.json";
    if (!WriteJson(scratch / file, pack)) return AiResult::Fail("WriteFailed", file);
    if (!staging.Publish()) return AiResult::Fail("WriteFailed", "Publication impossible");
    Json result = Json::Object();
    result["manifest"] = PathUtf8(dest / file);
    result["count"] = u32(pack["decals"].Size());
    return AiResult::Ok(std::move(result));
}
}  // namespace sx

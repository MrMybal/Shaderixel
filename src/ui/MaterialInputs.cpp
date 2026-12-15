// Paint 3D source maps. Keep source samples in their authored byte space until
// the last step. Layers store the linear equivalent of the visual RGB values.
#include "ui/App.h"
#include "mesh/MaterialTransfer.h"
#include "mesh/MeshBake.h"
#include "ui/DecalPackage.h"
#include <future>
#include "ui/AiSchema.h"
#include "render/MeshPaint.h"
#include <stb_image.h>
#include <stb_image_write.h>
#include <filesystem>
#include <fstream>
#include <array>

namespace sx {
namespace {
using Bytes = std::vector<u8>;
using Channel = PbrChannel;

PngMap ReadSource(const std::string& path) {
    auto file = Utf8Path(path);
    if (!file.is_absolute() || !std::filesystem::is_regular_file(file)) return {};
    std::ifstream input(file, std::ios::binary | std::ios::ate);
    if (!input || input.tellg() < 24 || input.tellg() > 32*1024*1024) return {};
    auto bytes = std::make_shared<Bytes>(size_t(input.tellg()));
    if (!input.seekg(0).read(reinterpret_cast<char*>(bytes->data()), bytes->size())) return {};
    return bytes;
}

struct Image {
    int w = 0, h = 0, channels = 0;
    std::shared_ptr<const u8> rgba;
    bool Load(const PngMap& data) {
        if (!data || data->size() < 25 || data->size() > 32u*1024*1024 ||
            std::memcmp(data->data(), "\x89PNG\r\n\x1a\n", 8) ||
            !stbi_info_from_memory(data->data(), int(data->size()), &w, &h, &channels) ||
            w < 1 || h < 1 || w > 4096 || h > 4096 || data->at(24) == 16) return false;
        rgba.reset(stbi_load_from_memory(data->data(), int(data->size()), &w, &h, &channels, 4), stbi_image_free);
        return bool(rgba);
    }
    const u8* Pixel(size_t i) const { return rgba.get() + 4*i; }
};

u8 Quantize(float x) { return u8(std::clamp(x, 0.f, 1.f)*255.f + .5f); }

gpu::TexturePtr UploadMap(Document& doc, gpu::CommandContext& ctx, const Image& img, int component,
                          bool flipY = false, const Bytes* gray = nullptr, bool useAlpha = false) {
    const auto fmt = SurfaceFormat(doc.GetPrecision());
    const auto w = doc.Width(), h = doc.Height();
    auto texture = gpu::Dev().CreateTexture(w, h, fmt, "PBR source");
    if (!texture) return {};
    auto upload = [&]<class T>() {
        T lut[256];
        for (int i = 0; i < 256; ++i) {
            float v = SrgbToLinear(float(i)/255);
            if constexpr (sizeof(T) == 2) lut[i] = FloatToHalf(v);
            else lut[i] = v;
        }
        std::vector<T> buffer(size_t(w)*h*4);
        for (size_t i = 0; i < size_t(w)*h; ++i) {
            const auto* p = img.Pixel(i);
            T* dest = buffer.data() + i*4;
            if (useAlpha) {
                for (int k=0;k<4;++k) {
                    float value=(k==3 ? 1.f : SrgbToLinear(p[k]/255.f))*(p[3]/255.f);
                    if constexpr (sizeof(T)==2) dest[k]=FloatToHalf(value);
                    else dest[k]=value;
                }
                continue;
            }
            if (component >= 0) dest[0] = dest[1] = dest[2] = lut[gray ? (*gray)[i] : p[component]];
            else {
                dest[0] = lut[p[0]];
                dest[1] = lut[flipY ? 255-p[1] : p[1]];
                dest[2] = lut[p[2]];
            }
            dest[3] = lut[255];
        }
        ctx.Upload(texture.get(), buffer.data(), w * 4 * sizeof(T));
    };
    if (fmt == gpu::Format::RGBA32F) upload.operator()<float>();
    else upload.operator()<u16>();
    return texture;
}

std::vector<float> Weights(const Image& image, const Json& mask) {
    const auto c = std::string("rgba").find(mask["channel"].S());
    const float low = mask["low"].F(), high = mask["high"].F(1);
    if (c >= 4 || !(high > low)) return {};
    const int w = image.w, h = image.h;
    std::vector<float> values(size_t(w)*h);
    for (size_t i = 0; i < values.size(); ++i) {
        float v = std::clamp((image.Pixel(i)[c]/255.f - low)/(high-low), 0.f, 1.f);
        values[i] = (mask["invert"].B() ? 1.f-v : v) * mask["opacity"].F(1);
    }
    int radius = std::clamp(mask["blur"].I(), 0, 64);
    if (radius) {
        std::vector<float> temp(values.size());
        for (int axis : {0, 1}) {
            int length = axis ? h : w, step = axis ? w : 1;
            for (int line = 0; line < (axis ? w : h); ++line) {
                int start = axis ? line : line*w;
                auto at = [&](int x) { return values[start + step*std::clamp(x, 0, length-1)]; };
                double sum = 0;
                for (int x = -radius; x <= radius; ++x) sum += at(x);
                for (int x = 0; x < length; ++x) {
                    temp[start+x*step] = float(sum/(radius*2+1));
                    sum += double(at(x+radius+1)) - at(x-radius);
                }
            }
            values.swap(temp);
        }
    }
    return values;
}

Json DescribeInputs(const MaterialInputs& inputs) {
    Json result = Json::Object();
    result["material"] = inputs.material;
    result["sources"] = inputs.sources;
    result["masks"] = Json::Array();
    for (const auto& mask : inputs.corrections) result["masks"].Push(mask);
    result["maskProfile"] = inputs.profile;
    return result;
}

// CV2 companion positions are Z-up centimetres. The glTF loader converts to
// Y-up with a Z flip. Verify every seam copy AND triangle before transferring
// data. An artist's unrelated mesh of similar dimensions is not a match.
bool Companion(const std::string& path, const MeshData& mesh, std::vector<float4>& values, float& span) {
    auto file = Utf8Path(path);
    if (!file.is_absolute() || file.extension() != ".cvmesh") return false;
    std::ifstream input(file, std::ios::binary);
    u32 header[4];
    if (!input.read(reinterpret_cast<char*>(header), sizeof(header)) || header[0] != 0x135295e ||
        !header[1] || header[1] > mesh.vertices.size() || size_t(header[2])*3 != mesh.indices.size() || header[3]) return false;
    std::vector<float3> positions(header[1]);
    std::vector<float4> data(header[1]);
    std::vector<u32> indices(mesh.indices.size());
    auto read = [&](auto& vec) { return bool(input.read(reinterpret_cast<char*>(vec.data()), vec.size()*sizeof(vec[0]))); };
    if (!read(positions) || !input.seekg(positions.size()*sizeof(float3),std::ios::cur) || !read(data) || !read(indices)) return false;
    std::multimap<float,u32> order;
    float3 lo = positions[0], hi = lo;
    for (u32 j = 0; j < positions.size(); ++j) {
        auto p = positions[j];
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return false;
        order.emplace(p.x,j);
        lo = {std::min(lo.x,p.x),std::min(lo.y,p.y),std::min(lo.z,p.z)};
        hi = {std::max(hi.x,p.x),std::max(hi.y,p.y),std::max(hi.z,p.z)};
    }
    span = std::max({hi.x-lo.x,hi.y-lo.y,hi.z-lo.z});
    if (!(span > 0) || !std::isfinite(span)) return false;
    const float tolerance = std::max(1e-4f,span*1e-6f);
    std::vector<u32> original;
    for (const auto& vertex : mesh.vertices) {
        const auto g = vertex.pos*(100.f/mesh.srcScale) + mesh.srcCenter*100.f;
        const float3 p{g.x,g.z,g.y};
        u32 found = header[1];
        for (auto it = order.lower_bound(p.x-tolerance); it != order.end() && it->first <= p.x+tolerance; ++it) {
            if (Length(positions[it->second]-p) > tolerance) continue;
            if (found != header[1]) return false;
            found = it->second;
        }
        if (found == header[1]) return false;
        original.push_back(found);
        values.push_back(data[found]);
    }
    auto faces = [&](const std::vector<u32>& list, bool convert) {
        std::vector<std::array<u32,3>> result;
        for (size_t j = 0; j < list.size(); j+=3) {
            std::array<u32,3> tri = {list[j],list[j+1],list[j+2]};
            if (convert) for (auto& i : tri) i = original[i];
            std::sort(tri.begin(),tri.end());
            result.push_back(tri);
        }
        std::sort(result.begin(),result.end());
        return result;
    };
    return faces(indices,false) == faces(mesh.indices,true);
}

// Bake all four channels together. Count conflicting texels once even where
// multiple triangles overlap. Keep the first sample only on explicit request.
PngMap RasterData(const MeshData& mesh, const std::vector<float4>& values, int n, Json& report, bool keepFirst) {
    if (values.empty() || values.size() != mesh.vertices.size() || n < 1 || n > 4096) return {};
    for (auto m : values)
        for (int k = 0; k < 4; ++k)
            if (!(m[k] >= 0 && m[k] <= 1)) return {};
    Bytes pixels(size_t(n)*n*4), filled(size_t(n)*n);
    int covered = 0, conflicts = 0;
    for (size_t i = 0; i < mesh.indices.size(); i+=3) {
        auto a = mesh.indices[i], b = mesh.indices[i+1], c = mesh.indices[i+2];
        auto A = mesh.vertices[a].uv, B = mesh.vertices[b].uv, C = mesh.vertices[c].uv;
        for (auto uv : {A,B,C})
            if (!(uv.x >= -1e-5f && uv.x <= 1.00001f && uv.y >= -1e-5f && uv.y <= 1.00001f)) return {};
        const auto d = B-A, e = C-A;
        const double det = double(d.x)*e.y-double(d.y)*e.x;
        if (std::abs(det) < 1e-14) continue;
        int x0 = std::max(0,int(n*std::min({A.x,B.x,C.x}))), x1 = std::min(n-1,int(n*std::max({A.x,B.x,C.x})));
        int y0 = std::max(0,int(n*std::min({A.y,B.y,C.y}))), y1 = std::min(n-1,int(n*std::max({A.y,B.y,C.y})));
        for (int y = y0; y <= y1; ++y) for (int x = x0; x <= x1; ++x) {
            double px = (x+.5)/n-A.x, py = (y+.5)/n-A.y;
            double u = (px*e.y-py*e.x)/det, v = (py*d.x-px*d.y)/det;
            if (u < -1e-7 || v < -1e-7 || u+v > 1.0000001) continue;
            int index = y*n+x;
            for (int k = 0; k < 4; ++k) {
                u8 value = Quantize(float((1-u-v)*values[a][k] + u*values[b][k] + v*values[c][k]));
                auto& dest = pixels[4*index+k];
                if (filled[index]==1 && std::abs(int(dest)-value)>1) {
                    filled[index] = 255;
                    ++conflicts;
                }
                if (!filled[index]) dest = value;
            }
            if (!filled[index]) { ++covered; filled[index] = 1; }
        }
    }
    report["conflictingTexels"] = conflicts;
    report["coveredTexels"] = covered;
    if (!covered || (conflicts && !keepFirst)) return {};
    if (conflicts) {
        std::replace(filled.begin(),filled.end(),u8(255),u8(1));
        report["overlapPolicy"] = "first";
        report["warning"] = "UV en conflit. Seule la première face rencontrée est représentée sur ces texels.";
    }
    report["matchedVertices"] = u32(values.size());
    for (int step = 1; step <= 8; ++step) {
        for (int i = 0; i < n*n; ++i) {
            if (filled[i]) continue;
            for (auto j : {i-n,i+n,i-1,i+1}) {
                if (j<0 || j>=n*n || !filled[j] || filled[j]>step || (std::abs(j-i)==1 && i/n!=j/n)) continue;
                std::copy_n(&pixels[4*j],4,&pixels[4*i]);
                filled[i] = u8(step+1);
                break;
            }
        }
    }
    auto bytes = std::make_shared<Bytes>();
    auto append = [](void* dst, void* src, int size) {
        auto& buffer = *static_cast<Bytes*>(dst);
        const auto* p = static_cast<u8*>(src);
        buffer.insert(buffer.end(),p,p+size);
    };
    if (!stbi_write_png_to_func(append,bytes.get(),n,n,4,pixels.data(),4*n) || bytes->size()>32u*1024*1024) return {};
    return bytes;
}

// Align only the temporary source. The cage always follows the target file.
Json AlignSource(MeshData& source,const MeshData& target,const Json& p) {
    auto vec=[](float3 v){
        Json a=Json::Array();
        for (auto k:{v.x,v.y,v.z}) a.Push(k);
        return a;
    };
    float degrees=p["sourceYaw"].F();
    const float a=degrees*.01745329252f, c=std::cos(a), s=std::sin(a);
    auto rotate=[&](float3 v){return float3{c*v.x+s*v.z,v.y,-s*v.x+c*v.z};};
    const auto mode=p["alignment"].S("file");
    const auto pivot=(source.boundsMin+source.boundsMax)*.5f;
    const auto center=mode=="file" ? pivot : (target.boundsMin+target.boundsMax)*.5f;
    float3 lo{1e30f,1e30f,1e30f},hi{-1e30f,-1e30f,-1e30f};
    for (auto& vertex:source.vertices) {
        auto q=rotate(vertex.pos-pivot);
        lo={std::min(lo.x,q.x),std::min(lo.y,q.y),std::min(lo.z,q.z)};
        hi={std::max(hi.x,q.x),std::max(hi.y,q.y),std::max(hi.z,q.z)};
    }
    const float3 span=hi-lo,dims=target.boundsMax-target.boundsMin;
    float3 scale{1,1,1};
    if (mode=="fitBounds") {
        auto factor=[](float dst,float src){return src>1e-6f && dst>1e-6f ? dst/src : 1.f;};
        scale={factor(dims.x,span.x),factor(dims.y,span.y),factor(dims.z,span.z)};
    }
    const float3 offset{p["shiftX"].F(),p["shiftY"].F(),p["shiftZ"].F()};
    const auto shift=center+offset;
    if (mode!="file" || degrees!=0 || Length(offset)>0) {
        for (auto& vertex:source.vertices) {
            auto q=rotate(vertex.pos-pivot);
            if (mode!="file") q=q-(lo+hi)*.5f;
            vertex.pos=shift+float3{q.x*scale.x,q.y*scale.y,q.z*scale.z};
            auto n=rotate(vertex.normal);
            vertex.normal=Normalize({n.x/scale.x,n.y/scale.y,n.z/scale.z});
        }
    }
    Json info=Json::Object();
    info["mode"]=mode; info["sourceYaw"]=degrees; info["scale"]=vec(scale);
    info["sourceSpan"]=vec(span*(1/target.srcScale)); info["targetSpan"]=vec(dims*(1/target.srcScale));
    info["offset"]=vec(offset); info["sourceCenter"]=vec(pivot);
    return info;
}

AiResult Invalid(const std::string& message) { return AiResult::Fail("InvalidParameters", message); }
}  // namespace

bool CyclicAnchor(Document& doc, Id target, Id source);

void App::RegisterMaterialInputs() {
    using namespace ai;
    auto active = [this]() -> DocView* {
        auto* v = Active();
        return v && v->mesh && v->doc->kind == 1 && v->doc->Mode() == DocMode::Layers ? v : nullptr;
    };
    RegisterProjections();
    RegisterStudioMaterials();
    bridge.Register({"shaderixel.paint3d_project_reference",
        "Projette une image PNG sur la première surface visible depuis une caméra perspective. L’alpha de la référence et un masque rouge facultatif limitent la peinture. Crée un calque couleur modifiable.",
        Schema({{"image",T("string")},{"mask",T("string")},{"name",T("string")},{"yaw",Range("number",-20,20)},
                {"pitch",Range("number",-1.5695,1.5695)},{"distance",Range("number",.2,50)},{"fov",Range("number",.1,2.3)},
                {"target",T("array")},{"minDot",Range("number",0,1)}},{"image"}),
        true,{"image","mask"},[this,active](const Json& p,const std::string&) {
            auto* view=active();
            if (!view) return AiResult::Fail("NoMesh","Projet Paint 3D requis");
            auto& doc=*view->doc;
            if (doc.Width()!=doc.Height() || doc.Width()>4096 || !FindChannelGroup(doc,Channel::BaseColor) ||
                !view->mesh->data.udims.empty() || !view->mesh->data.uvTiles.empty())
                return Invalid("Un atlas couleur carré de 4096 px maximum est requis");
            Image source,mask;
            if (!source.Load(ReadSource(p["image"].S()))) return Invalid("Référence PNG 8 bits requise");
            if (p.Has("mask") && (!mask.Load(ReadSource(p["mask"].S())) || mask.w!=source.w || mask.h!=source.h))
                return Invalid("Le masque doit avoir la résolution de la référence");
            auto& scene=*view->mesh;
            const float yaw=p["yaw"].F(scene.yaw), pitch=p["pitch"].F(scene.pitch), distance=p["distance"].F(scene.distance);
            TransferSettings o;
            o.reference=true; o.size=int(doc.Width()); o.fov=p["fov"].F(scene.fov); o.minDot=p["minDot"].F(); o.padding=0;
            o.target=scene.target;
            if (p.Has("target")) {
                const auto& t=p["target"];
                if (!t.IsArray() || t.Size()!=3 || !std::ranges::all_of(t.Elements(),[](const auto& k){
                    return k.GetType()==Json::Type::Number && std::abs(k.Num())<=100;
                })) return Invalid("Cible XYZ attendue");
                o.target={t.At(0).F(),t.At(1).F(),t.At(2).F()};
            }
            o.eye=o.target+float3{cosf(pitch)*sinf(yaw),sinf(pitch),-cosf(pitch)*cosf(yaw)}*distance;
            auto work=std::async(std::launch::async,[low=scene.data,o,source,mask](){
                std::vector<TransferMap> maps(1);
                auto& map=maps.front();
                map.role="baseColor"; map.w=source.w; map.h=source.h;
                map.rgba.assign(source.rgba.get(),source.rgba.get()+source.w*source.h*4);
                if (mask.rgba) for (int i=0;i<map.w*map.h;++i)
                    map.rgba[4*i+3]=u8((int(map.rgba[4*i+3])*mask.Pixel(i)[0]+127)/255);
                return TransferMaterial(low,nullptr,nullptr,maps,o);
            }).share();
            AiResult job;
            job.done=false;
            job.poll=[this,active,view,work,p,o,yaw,pitch,distance,version=doc.ContentVersion(),rev=scene.revision](AiResult& out) {
                if (work.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return false;
                if (view!=active() || view->mesh->revision!=rev || view->doc->ContentVersion()!=version) {
                    out=AiResult::Fail("Conflict","Le projet a changé pendant la projection"); return true;
                }
                const auto& result=work.get();
                if (!result.error.empty() || result.covered==result.missed) {
                    out=Invalid(result.error.empty()?"Aucune surface visible":result.error); return true;
                }
                auto& d=*view->doc;
                Image image;
                image.w=image.h=o.size;
                image.rgba=std::shared_ptr<const u8>(result.maps.front().rgba.data(),[](const u8*){});
                auto texture=UploadMap(d,*ctx,image,-1,false,nullptr,true);
                if (!texture) { out=AiResult::Fail("NotReady","Mémoire GPU insuffisante"); return true; }
                Edit edit(d,view->history,"Projection de référence");
                Layer layer;
                layer.id=d.NewId(); layer.material=d.NewId(); layer.surface=d.NewId();
                layer.parent=FindChannelGroup(d,Channel::BaseColor);
                layer.name=p["name"].S("Référence projetée"); layer.kind=LayerKind::Pixel;
                layer.mask=d.CreateSurface({1,1,1,1});
                d.S().surfaces[layer.surface].tex=std::move(texture);
                d.TouchSurface(layer.surface);
                d.S().layers.insert(d.S().layers.begin()+d.LayerIndex(layer.parent),layer);
                d.S().activeLayer=layer.id;
                d.S().editMask=false;
                d.SyncGraph();
                edit.Commit();
                auto& r=out.result;
                r["material"]=layer.material; r["visible"]=result.covered-result.missed; r["overlaps"]=result.overlaps;
                r["camera"]["yaw"]=yaw; r["camera"]["pitch"]=pitch; r["camera"]["distance"]=distance; r["camera"]["fov"]=o.fov;
                for (auto v:{o.target.x,o.target.y,o.target.z}) r["camera"]["target"].Push(v);
                return true;
            };
            return job;
        }});

    bridge.Register({"shaderixel.paint3d_finish",
        "Finition paramétrable. En raster, réfraction de l’environnement selon thicknessCm. En path tracing, absorption par trajet dans un volume fermé. unitToCm est le nombre de cm par unité source. La diffusion utilise thicknessCm ou le masque d’épaisseur du profil actif. La force d’auto-ombrage POM agit sur la lumière principale.",
        Schema({{"preset",Enum({"standard","ice","frost","wax","resin","skin","organic","nacre","glass","amber"})},
                {"coat",Range("number",0,1)},{"coatRoughness",Range("number",.03,1)},
                {"anisotropy",Range("number",-.95,.95)},{"iridescence",Range("number",0,1)},
                {"filmNm",Range("number",50,2000)},{"microRelief",Range("number",0,1)},
                {"frost",Range("number",0,1)},{"selfShadow",Range("number",0,1)},{"depthOffset",T("boolean")},
                {"transmission",Range("number",0,1)},{"ior",Range("number",1,2.8)},{"absorption",T("array")},
                {"absorptionCm",Range("number",.001,1e6)},{"unitToCm",Range("number",.00001,1e5)},
                {"scatter",Range("number",0,1)},{"depthCm",Range("number",.001,100000)},{"thicknessCm",Range("number",0,1e6)},
                {"tint",T("array")}}),true,{},[active](const Json& p,const std::string&) {
            auto* v=active();
            if (!v) return AiResult::Fail("NoMesh","Projet Paint 3D requis");
            auto& d=*v->doc;
            const auto& inputs=d.S().inputs;
            Json f=inputs.sources["finish"];
            if (p.Has("preset")||!f.IsObject()) {
                f=Json::Object();
                auto preset=p["preset"].S("standard");
                f["preset"]=preset;
                f["coatRoughness"]=.14; f["filmNm"]=420; f["thicknessCm"]=1; f["depthCm"]=1;
                auto medium=[&](double strength,double depth,double red,double green,double blue) {
                    f["scatter"]=strength; f["depthCm"]=depth;
                    f["tint"]=Json::Array();
                    for (auto k:{red,green,blue}) f["tint"].Push(k);
                };
                if (preset=="glass" || preset=="amber") {
                    f["transmission"]=1; f["ior"]=1.51; f["absorptionCm"]=10;
                    f["absorption"]=Json::Array();
                    for (auto k:preset=="glass" ? std::array<double,3>{.93,.99,.97} : std::array<double,3>{.98,.49,.09})
                        f["absorption"].Push(k);
                } else if (preset=="ice"||preset=="frost") {
                    medium(.65,40,.28,.72,1);
                    f["coat"]=.4;
                    if (preset=="frost") { f["frost"]=.7; f["microRelief"]=.35; }
                } else if (preset=="wax") medium(.78,1.8,1,.62,.27);
                else if (preset=="resin") { medium(.42,3,1,.5,.18); f["coat"]=.8; }
                else if (preset=="skin") { medium(.68,.35,1,.22,.11); f["microRelief"]=.12; }
                else if (preset=="organic") medium(.6,1.2,.65,.95,.45);
                else if (preset=="nacre") { f["iridescence"]=.72; f["coat"]=.65; f["anisotropy"]=.24; }
            }
            if (p.Has("tint") && (!p["tint"].IsArray()||p["tint"].Size()!=3||
                !std::ranges::all_of(p["tint"].Elements(),[](auto& n){return n.GetType()==Json::Type::Number&&n.Num()>=0&&n.Num()<=1;})))
                return Invalid("tint attend trois composantes linéaires de 0 à 1");
            if (p.Has("absorption") && (!p["absorption"].IsArray()||p["absorption"].Size()!=3||
                !std::ranges::all_of(p["absorption"].Elements(),[](auto& n){return n.GetType()==Json::Type::Number&&n.Num()>=0&&n.Num()<=1;})))
                return Invalid("absorption attend trois transmittances linéaires de 0 à 1 à la distance absorptionCm");
            for (auto& [k,value]:p.Items()) f[k]=value;
            if (f.Has("scatter") && f["scatter"].F()>0 && !f.Has("tint")) {
                f["tint"]=Json::Array();
                for (int i=0;i<3;++i) f["tint"].Push(1);
            }
            Edit edit(d,v->history,"Finition de surface");
            d.S().inputs.sources["finish"]=f;
            edit.Commit();
            return AiResult::Ok(f);
        }});


    for (bool transfer : {false,true}) {
        Json schema=Schema({{"folder",T("string")},{"size",Range("integer",16,4096)}},{"folder"});
        if (transfer) schema=Schema({{"folder",T("string")},{"sourceMesh",T("string")},{"cage",T("string")},
            {"alignment",Enum({"file","center","fitBounds"})},{"sourceYaw",Range("number",-360,360)},
            {"shiftX",Range("number",-100,100)},{"shiftY",Range("number",-100,100)},{"shiftZ",Range("number",-100,100)},
            {"front",Range("number",0,10)},{"back",Range("number",0,10)},{"minDot",Range("number",-1,1)},
            {"matchByName",T("boolean")},{"padding",Range("integer",0,64)},{"embedded",T("boolean")},
            {"baseColor",T("string")},{"normal",T("string")},{"normalConvention",Enum({"OpenGL","DirectX"})},
            {"orm",T("string")},{"height",T("string")},{"masks",T("string")},{"roughness",T("string")},
            {"ao",T("string")},{"metallic",T("string")}},{"folder","sourceMesh"});
        bridge.Register({transfer?"shaderixel.paint3d_reproject":"shaderixel.paint3d_analyze",
            transfer?"Transfère les PNG ou les textures GLB vers les UV actifs. front/back en unités normalisées du modèle cible. Cage optionnelle de même topologie. Contrôlez missed et overlaps avant import_maps avec maps."
                    :"Inspecte les UV du maillage actif à la résolution de cuisson. Écrit diagnostic.png et report.json dans un nouveau dossier.",
            schema,true,{"folder","sourceMesh","cage","baseColor","normal","orm","height","masks","roughness","ao","metallic"},
            [active,transfer](const Json& p,const std::string&) {
                auto* v=active();
                if (!v) return AiResult::Fail("NoMesh","Projet Paint 3D requis");
                const auto& mesh=v->mesh->data;
                if (transfer && (mesh.materials.size()>1 || !mesh.udims.empty() || !mesh.uvTiles.empty() || v->doc->Width()!=v->doc->Height()))
                    return Invalid("Cible carrée à jeu de textures unique requise");
                if (p.Has("normal")!=p.Has("normalConvention")) return Invalid("Indiquez normal et normalConvention ensemble");
                if (p.Has("orm") && (p.Has("roughness") || p.Has("ao") || p.Has("metallic"))) return Invalid("ORM ou canaux séparés");
                auto pack=std::make_shared<decalio::Package>(Utf8Path(p["folder"].S()));
                if (!pack->Begin()) return AiResult::Fail(pack->code,pack->message);
                TransferSettings o;
                o.size=p["size"].I(int(v->doc->Width()));
                o.front=p["front"].F(.05f); o.back=p["back"].F(.05f);
                o.minDot=p["minDot"].F(); o.padding=p["padding"].I(8); o.matchByName=p["matchByName"].B();
                if (o.size>4096) return Invalid("Résolution maximale 4096");
                auto task=std::async(std::launch::async,[low=mesh,p,pack,o,transfer] {
                    MeshData high,cage;
                    Json report=Json::Object();
                    std::vector<TransferMap> maps;
                    std::string error;
                    if (transfer) {
                        auto read=[&](const char* key,MeshData& m) {
                            if (!Utf8Path(p[key].S()).is_absolute() || !LoadMesh(p[key].S(),m,&error)) return false;
                            TransformToMeshSpace(m,low);
                            return true;
                        };
                        if (!read("sourceMesh",high) || (p.Has("cage")&&!read("cage",cage)))
                            return AiResult::Fail("FileError","Maillage ou cage invalide "+error);
                        if (high.materials.size()>1 || !high.udims.empty() || !high.uvTiles.empty())
                            return Invalid("Un seul jeu de textures source requis");
                        report["alignment"]=AlignSource(high,low,p);
                        std::map<std::string,PngMap> files;
                        bool split=p.Has("ao")||p.Has("roughness")||p.Has("metallic");
                        if (p["embedded"].B(true)&&!high.materials.empty()) {
                            auto& slot=high.materials.front();
                            if (!slot.baseColorData.empty()) files["baseColor"]=std::make_shared<Bytes>(slot.baseColorData);
                            if (slot.normalData) files["normal"]=slot.normalData;
                            if (!split && slot.metalRoughData) files["orm"]=slot.metalRoughData;
                        }
                        for (auto key:{"baseColor","normal","orm","height","masks","roughness","ao","metallic"})
                            if (p.Has(key)) files[key]=ReadSource(p[key].S());
                        if (files.empty()) return Invalid("Fournissez un PNG ou une texture GLB embarquée");
                        for (auto& [key,file]:files) {
                            report["sources"][key]=p.Has(key)?p[key].S():"embedded";
                            Image img;
                            if (!img.Load(file)||((key=="normal"||key=="orm")&&img.channels<3))
                                return Invalid("PNG absent ou invalide pour "+key);
                            auto& rgba=maps.emplace_back(TransferMap{key,img.w,img.h,{}}).rgba;
                            rgba.assign(img.rgba.get(),img.rgba.get()+img.w*img.h*4);
                            if (key=="normal"&&p["normalConvention"].S("OpenGL")=="OpenGL")
                                for (size_t j=1;j<rgba.size();j+=4) rgba[j]=255-rgba[j];
                            if (key=="orm"&&!p.Has(key)&&!high.materials.front().packedOcclusion)
                                for (size_t j=0;j<rgba.size();j+=4) rgba[j]=255;
                        }
                    }
                    auto result=TransferMaterial(low,transfer?&high:nullptr,p.Has("cage")?&cage:nullptr,maps,o);
                    if (!result.error.empty()) return Invalid(result.error);
                    report["request"]=p;
                    report["front"]=o.front; report["back"]=o.back; report["minDot"]=o.minDot;
                    report["target"]=low.name; report["targetScale"]=low.srcScale;
                    report["padding"]=o.padding; report["matchByName"]=o.matchByName; report["size"]=o.size; report["covered"]=result.covered;
                    report["triangles"]=u64(low.indices.size()/3); report["vertices"]=u64(low.vertices.size());
                    report["coverage"]=double(result.covered)/(o.size*o.size);
                    report["overlaps"]=result.overlaps; report["missed"]=result.missed;
                    report["missRate"]=result.covered?double(result.missed)/result.covered:1.;
                    report["outsideTriangles"]=result.outside; report["degenerateTriangles"]=result.degenerate;
                    report["diagnostic"]=PathUtf8(pack->dest/"diagnostic.png");
                    report["legend"]="R = miss, G = covered hit, B = overlapping UVs";
                    auto save=[&](const std::string& file,const Bytes& pixels) {
                        Bytes encoded;
                        auto append=[](void* dst,void* src,int count){
                            auto& b=*static_cast<Bytes*>(dst);
                            auto a=static_cast<u8*>(src);
                            b.insert(b.end(),a,a+count);
                        };
                        return stbi_write_png_to_func(append,&encoded,o.size,o.size,4,pixels.data(),4*o.size)
                            && decalio::Write(pack->scratch/file,encoded.data(),encoded.size());
                    };
                    if (!save("diagnostic.png",result.diagnostic)) return AiResult::Fail("WriteFailed","Diagnostic PNG");
                    for (auto& map:result.maps) {
                        auto file=map.role+".png";
                        if (!save(file,map.rgba)) return AiResult::Fail("WriteFailed",file);
                        report["maps"][map.role]=PathUtf8(pack->dest/file);
                        if (map.role=="normal") report["maps"]["normalConvention"]="DirectX";
                    }
                    if (transfer) {
                        report["missing"]=Json::Array();
                        for (auto role:{"baseColor","normal","orm","height","masks"})
                            if (!report["maps"].Has(role)) report["missing"].Push(role);
                    }
                    if (!decalio::WriteJson(pack->scratch/"report.json",report)) return AiResult::Fail("WriteFailed","report.json");
                    return AiResult::Ok(report);
                }).share();
                AiResult job;
                job.done=false;
                job.poll=[pack,task](AiResult& out) {
                    if (task.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return false;
                    try { out=task.get(); }
                    catch (const std::exception& e) { out=AiResult::Fail("TransferFailed",e.what()); }
                    if (out.errorCode.empty() && !pack->Publish()) out=AiResult::Fail(pack->code,pack->message);
                    return true;
                };
                return job;
            }});
    }
    bridge.Register({"shaderixel.paint3d_import_maps",
        "Importe les PNG 8 bits à la résolution du projet, en une opération. embedded lit les cartes GLB du slot unique, "
        "un chemin explicite est prioritaire. ORM = AO/Rugosité/Métal. Hauteur réservée au POM sans l’activer.",
        Schema({{"embedded", T("boolean")}, {"publishedFolder", T("string","Dossier final indiqué dans les métadonnées après publication du lot")}, {"slot", T("string")}, {"baseColor", T("string")}, {"normal", T("string")},
                {"normalConvention", Enum({"DirectX", "OpenGL"})}, {"orm", T("string")}, {"roughness", T("string")},
                {"ao", T("string")}, {"metallic", T("string")}, {"masks", T("string")}, {"height", T("string")}}),
        true, {"baseColor", "normal", "orm", "roughness", "ao", "metallic", "masks", "height"},
        [this, active](const Json& p, const std::string&) {
            auto* v = active();
            if (!v) return AiResult::Fail("NoMesh", "Projet Paint 3D requis");
            auto& d = *v->doc;
            auto& s = d.S();
            const auto& mesh = v->mesh->data;
            if (!mesh.udims.empty() || !mesh.uvTiles.empty() || mesh.materials.size() > 1)
                return Invalid("Import global ambigu. Utilisez un seul jeu de textures sans tuilage automatique.");
            const auto* slot = mesh.materials.empty() ? nullptr : &mesh.materials.front();
            if (p.Has("slot") && (!slot || p["slot"].S() != slot->name)) return Invalid("Slot de matériau inconnu");
            if (p.Has("normal") != p.Has("normalConvention")) return Invalid("Indiquez normal et normalConvention ensemble");
            if (p.Has("orm") && (p.Has("roughness") || p.Has("metallic") || p.Has("ao")))
                return Invalid("ORM et ses canaux séparés sont exclusifs");
            MaterialInputs next = s.inputs;
            std::map<std::string, PngMap> files;
            if (p["embedded"].B()) {
                if (!slot) return Invalid("Aucun matériau embarqué");
                if (!slot->baseColorData.empty()) files["baseColor"] = std::make_shared<const Bytes>(slot->baseColorData);
                if (slot->normalData) files["normal"] = slot->normalData;
                if (slot->metalRoughData && !p.Has("orm") && !p.Has("roughness") && !p.Has("metallic") && !p.Has("ao"))
                    files[slot->packedOcclusion ? "orm" : "metalRough"] = slot->metalRoughData;
                if (files.empty()) return Invalid("Aucune carte embarquée disponible");
            }
            for (const auto* role : {"baseColor", "normal", "orm", "roughness", "ao", "metallic", "masks", "height"})
                if (p.Has(role)) files[role] = ReadSource(p[role].S());
            if (files.empty()) return Invalid("Choisissez au moins une carte");
            std::map<Channel, gpu::TexturePtr> prepared;
            for (const auto& [role, file] : files) {
                Image image;
                if (next.sources.Has(role)) return Invalid(role + " déjà lié. Import annulé pour préserver la source.");
                if (!image.Load(file)) return AiResult::Fail("FileError", role + " : PNG 8 bits invalide ou absent (4096 px, 32 Mio max)");
                if (image.w != int(d.Width()) || image.h != int(d.Height()))
                    return Invalid(role + " : résolution différente du projet");
                if ((role == "normal" || role == "orm" || role == "metalRough") && image.channels < 3)
                    return Invalid(role + " : RGB requis");
                auto& meta = next.sources[role];
                meta["source"] = p.Has(role) ? p[role].S() : "embedded";
                if (p.Has(role) && p.Has("publishedFolder")) {
                    auto final=Utf8Path(p["publishedFolder"].S());
                    if (!final.is_absolute()) return Invalid("Dossier publié absolu requis");
                    meta["source"]=PathUtf8(final/Utf8Path(p[role].S()).filename());
                }
                meta["slot"] = slot ? slot->name : "";
                meta["width"] = image.w; meta["height"] = image.h;
                meta["colorSpace"] = role == "baseColor" ? "sRGB" : "linear";
                const bool gl = role == "normal" && p["normalConvention"].S("OpenGL") == "OpenGL";
                if (role == "normal") {
                    meta["input"] = gl ? "OpenGL" : "DirectX";
                    meta["output"] = "DirectX";
                }
                auto prepare = [&](Channel channel, int component) {
                    if (next.material && MaterialChannelLayer(d, next.material, channel)) return false;
                    if (!FindChannelGroup(d, channel)) return false;
                    prepared[channel] = UploadMap(d, *ctx, image, component, gl);
                    return bool(prepared[channel]);
                };
                bool ok = true;
                if (role == "height") {
                    if (s.pom.heightMap) return Invalid("Une hauteur POM est déjà liée");
                } else if (role == "masks") next.masks = file;
                else if (role == "normal") ok = prepare(Channel::Normal, -1);
                else if (role == "baseColor") ok = prepare(Channel::BaseColor, -1);
                else if (role == "ao") ok = prepare(Channel::Occlusion, 0);
                else if (role == "metallic") ok = prepare(Channel::Metallic, 0);
                else {
                    next.roughness = file;
                    ok = prepare(Channel::Roughness, role == "roughness" ? 0 : 1);
                    if (role != "roughness") ok &= prepare(Channel::Metallic, 2);
                    if (role == "orm") ok &= prepare(Channel::Occlusion, 0);
                }
                if (!ok) return Invalid(role + " : canal absent, déjà lié ou mémoire insuffisante");
            }
            Edit change(d, v->history, "Importer des cartes PBR");
            if (!next.material && !prepared.empty()) next.material = d.NewId();
            for (auto& [channel, texture] : prepared) {
                Layer layer;
                layer.id = d.NewId();
                layer.kind = LayerKind::Pixel;
                layer.name = "Sources PBR";
                layer.parent = FindChannelGroup(d, channel);
                layer.material = next.material;
                layer.locked = true;
                layer.surface = d.NewId();
                s.surfaces[layer.surface].tex = std::move(texture);
                d.TouchSurface(layer.surface);
                // Place the source above the default material, below subsequent painting.
                auto where = s.layers.begin() + d.LayerIndex(layer.parent);
                for (auto it = s.layers.begin(); it != where; ++it)
                    if (it->parent == layer.parent && it->material && it->kind == LayerKind::Pixel) { where = it; break; }
                s.layers.insert(where, std::move(layer));
            }
            if (files.count("height")) s.pom.heightMap = files.at("height");
            s.inputs = std::move(next);
            d.SyncGraph();
            change.Commit();
            return AiResult::Ok(DescribeInputs(s.inputs));
        }});

    bridge.Register({"shaderixel.paint3d_ice",
        "Glace opaque qanga.ice.v1. Première utilisation : maskSource (COLOR_0, cvmesh ou masks RGBA), spanCm sauf pour cvmesh. "
        "Alpha = racine de l’épaisseur relative. Scale est uniforme. Les cartes de cuisson Paint 3D n’ont pas ce profil.",
        Schema({{"maskSource",Enum({"COLOR_0","cvmesh","masks"})},{"companion",T("string")},{"enabled",T("boolean")},
                {"overlapPolicy",Enum({"reject","first"})},
                {"spanCm",Range("number",.001,10000000)},{"Scale",Range("number",.001,10000)},{"assetId",T("string")},
                {"ScatterStrength",Range("number",0,1)},{"DepthCm",Range("number",.01,100000)},
                {"TransmissionTint",T("array","RGB linéaire 0..1")},{"mipBias",Range("integer",0,1)}}),
        true, {"companion"}, [this,active](const Json& p, const std::string&) {
            auto* v = active();
            if (!v) return AiResult::Fail("NoMesh","Projet Paint 3D requis");
            auto& d = *v->doc;
            const auto& mesh = v->mesh->data;
            auto next = d.S().inputs;
            auto& profile = next.profile;
            auto& ice = next.ice;
            const auto type = p["maskSource"].S();
            if (p.Has("companion") != (type == "cvmesh")) return Invalid("cvmesh requiert un fichier companion");
            if (p.Has("TransmissionTint")) {
                auto& tint = p["TransmissionTint"];
                if (!tint.IsArray() || tint.Size()!=3 || !std::ranges::all_of(tint.Elements(),[](const auto& k){
                    return k.GetType()==Json::Type::Number && k.Num()>=0 && k.Num()<=1;
                })) return Invalid("TransmissionTint attend trois composantes linéaires entre 0 et 1");
            }
            if (!type.empty()) {
                if (!next.corrections.empty() || (type!="masks" && next.masks)) return Invalid("Une source de masques est déjà liée");
                if (d.Width()!=d.Height() || d.Width()>4096 || mesh.materials.size()>1 || !mesh.udims.empty())
                    return Invalid("Un seul atlas carré de 4096 px maximum est requis");
                float span = p["spanCm"].F();
                profile = Json::Object();
                if (type != "masks") {
                    std::vector<float4> data;
                    if (type == "COLOR_0") {
                        if (mesh.colorComponents!=4 || mesh.color0.size()!=mesh.vertices.size())
                            return AiResult::Fail("MissingMask","COLOR_0 RGBA absent ou incomplet. Indiquez un compagnon .cvmesh ou une carte masks RGBA.");
                        data = mesh.color0;
                    } else {
                        float measured = 0;
                        if (!Companion(p["companion"].S(),mesh,data,measured))
                            return AiResult::Fail("MeshMismatch","Compagnon illisible, sommets ambigus ou triangles différents");
                        if (span && std::abs(span-measured)>.001f*measured) return Invalid("spanCm ne correspond pas au compagnon");
                        span = measured;
                    }
                    if (!span) return Invalid("spanCm est requis pour COLOR_0");
                    profile["constantAlpha"] = std::ranges::all_of(data,[&](float4 m){return m.w==data.front().w;});
                    next.masks = RasterData(mesh,data,int(d.Width()),profile,p["overlapPolicy"].S()=="first");
                    if (!next.masks && profile["conflictingTexels"].I() && p["overlapPolicy"].S()!="first")
                        return AiResult::Fail("UVConflict",std::to_string(profile["conflictingTexels"].I())+" texels en conflit sur "+
                            std::to_string(profile["coveredTexels"].I())+". Corrigez les UV ou choisissez overlapPolicy=first.");
                    if (!next.masks) return Invalid("Données hors limites, UV invalides ou PNG supérieur à 32 Mio");
                    next.sources["masks"]["source"] = p["companion"].S("COLOR_0");
                    next.sources["masks"]["colorSpace"] = "linear";
                } else {
                    Image map;
                    if (!next.masks || !map.Load(next.masks) || map.channels!=4 || !span)
                        return Invalid("Carte masks RGBA et spanCm requis");
                    bool same = true;
                    for (int i=1;i<map.w*map.h && same;++i) same = map.Pixel(i)[3]==map.Pixel(0)[3];
                    profile["constantAlpha"] = same;
                }
                profile["schemaVersion"] = 1;
                profile["assetId"] = p["assetId"].S(mesh.name);
                profile["materialSlot"] = mesh.materials.empty() ? "" : mesh.materials.front().name;
                profile["maskProfile"] = "qanga.ice.v1";
                profile["maskSource"] = type;
                profile["maskBasis"] = "asset_local_z_up";
                profile["colorSpace"] = "linear";
                profile["alphaUsage"] = "data";
                profile["channels"]["r"] = "curvature_neutral_0.5";
                profile["channels"]["g"] = "normal_z_times_0.5_plus_0.5";
                profile["channels"]["b"] = "height_normalized";
                profile["channels"]["a"] = "sqrt_thickness_over_span";
                profile["spanCm"] = span;
                profile["thicknessCm"] = "A * A * spanCm * Scale";
                profile["scaleMode"] = "uniform_only";
                ice["ScatterStrength"] = .65f; ice["DepthCm"] = 40.f; ice["Scale"] = 1.f;
                ice["TransmissionTint"] = Json::Array();
                ice["TransmissionTint"].Push(.28f); ice["TransmissionTint"].Push(.72f); ice["TransmissionTint"].Push(1.f);
                ice["mipBias"] = 0;
                ice["enabled"] = true;
            } else if (!profile.IsObject() || !next.masks) return Invalid("Choisissez une source de masque explicite");
            else if (p.Has("spanCm") || p.Has("assetId")) return Invalid("Les dimensions et l’identifiant sont liés à la source");
            for (auto k : {"ScatterStrength","DepthCm","Scale","TransmissionTint","enabled","mipBias"})
                if (p.Has(k)) ice[k] = p[k];
            if (ice["enabled"].B() && (d.S().pom.enabled || (d.pbrChannels & (1u << int(Channel::Opacity)))))
                return Invalid("Ce profil opaque requiert un projet sans découpe et sans POM actif");
            ice["sourceSize"] = d.Width();
            ice["targetSize"] = d.Width() >> ice["mipBias"].I();
            ice["allowedMips"] = int(std::log2(d.Width())) + 1 - ice["mipBias"].I();
            ice["preview"] = "opaque_ice_raster_approximation";
            Edit change(d,v->history,"Diffusion de la glace");
            d.S().inputs = std::move(next);
            change.Commit();
            Json result = DescribeInputs(d.S().inputs);
            result["ice"] = d.S().inputs.ice;
            return AiResult::Ok(std::move(result));
        }});

    bridge.Register({"shaderixel.paint3d_mask",
        "Correction de rugosité non destructive, dans l’ordre des masques. Chaque étape applique saturate(rugosité + delta × masque). "
        "Source masks linéaire de paint3d.import_maps. Relire les identifiants dans paint3d.info.",
        Schema({{"action", Enum({"add","update","delete","move"})}, {"id", Range("integer",1,1073741823)},
                {"name", T("string")}, {"channel", Enum({"r","g","b","a"})}, {"index", Range("integer",0,31)},
                {"enabled", T("boolean")}, {"invert", T("boolean")}, {"low", Range("number",0,1)}, {"high", Range("number",0,1)},
                {"opacity", Range("number",0,1)}, {"blur", Range("integer",0,64)}, {"delta", Range("number",-1,1)}}, {"action"}),
        true, {}, [this,active](const Json& p, const std::string&) {
            auto* v = active();
            if (!v) return AiResult::Fail("NoMesh", "Projet Paint 3D requis");
            auto& d = *v->doc;
            auto& inputs = d.S().inputs;
            auto* layer = inputs.material ? MaterialChannelLayer(d, inputs.material, Channel::Roughness) : nullptr;
            if (!layer || !layer->locked || !d.GetSurface(layer->surface) || !inputs.roughness || !inputs.masks)
                return Invalid("Source de rugosité verrouillée et carte masks requises");
            auto masks = inputs.corrections;
            const auto action = p["action"].S();
            auto it = std::ranges::find_if(masks, [&](const Json& mask) { return mask["id"].U() == p["id"].U(); });
            if (action == "add") {
                if (masks.size() >= 32 || p["name"].S().empty() || !p.Has("channel")) return Invalid("Nom et canal requis, 32 masques maximum");
                auto& item = masks.emplace_back(Json::Object());
                item["id"] = d.S().nextId;
                item["enabled"] = true;
                item["delta"] = 0.f;
                item["opacity"] = 1.f;
                it = masks.end()-1;
            } else if (it == masks.end()) return Invalid("Masque inconnu");
            if (action == "delete") masks.erase(it);
            else if (action == "move") {
                if (!p.Has("index") || p["index"].U() >= masks.size()) return Invalid("Index cible hors limites");
                auto moved = *it;
                masks.erase(it);
                masks.insert(masks.begin()+p["index"].I(), std::move(moved));
            } else {
                for (auto key : {"name","enabled","channel","delta","opacity","low","high","blur","invert"})
                    if (p.Has(key)) (*it)[key] = p[key];
                if ((*it)["name"].S().empty() || (*it)["low"].F() >= (*it)["high"].F(1))
                    return Invalid("Nom requis et seuil bas strictement inférieur au seuil haut");
            }
            // Metadata-only changes (in particular the three initial neutral
            // corrections) must not duplicate a 4K GPU surface in history.
            auto activeStack = [](const auto& items) {
                Json signature = Json::Array();
                for (auto mask : items) if (mask["enabled"].B(true) && mask["delta"].F()) {
                    mask.Erase("name");
                    signature.Push(std::move(mask));
                }
                return signature.Dump(0);
            };
            const bool needsAlpha = std::ranges::any_of(masks,[](const Json& m) { return m["channel"].S()=="a"; });
            if (!needsAlpha && activeStack(inputs.corrections) == activeStack(masks)) {
                Edit change(d,v->history,"Masques de rugosité");
                if (action=="add") d.NewId();
                inputs.corrections = std::move(masks);
                change.Commit();
                return AiResult::Ok(DescribeInputs(inputs));
            }
            Image rough, source;
            if (!rough.Load(inputs.roughness) || !source.Load(inputs.masks) ||
                rough.w != int(d.Width()) || rough.h != int(d.Height()) || source.w != rough.w || source.h != rough.h)
                return Invalid("Source absente ou dimensions modifiées");
            const int c = inputs.sources.Has("roughness") ? 0 : 1;
            std::vector<float> result(size_t(rough.w)*rough.h);
            for (size_t i = 0; i < result.size(); ++i) result[i] = rough.Pixel(i)[c]/255.f;
            for (const auto& mask : masks) {
                if (mask["channel"].S() == "a" && source.channels != 4 && source.channels != 2)
                    return Invalid("La source ne possède pas de canal alpha");
                if (!mask["enabled"].B(true) || !mask["delta"].F()) continue;
                auto values = Weights(source, mask);
                if (values.empty()) return Invalid("Réglages du masque invalides");
                float delta = mask["delta"].F();
                for (size_t i = 0; i < result.size(); ++i)
                    result[i] = std::clamp(result[i]+delta*values[i], 0.f, 1.f);
            }
            Bytes gray(result.size());
            std::transform(result.begin(), result.end(), gray.begin(), Quantize);
            auto texture = UploadMap(d, *ctx, rough, c, false, &gray);
            if (!texture) return AiResult::Fail("NotReady", "Mémoire vidéo insuffisante");
            Edit change(d, v->history, "Correction de rugosité");
            if (action == "add") d.NewId();
            // The previous texture remains alive in the undo snapshot.
            inputs.corrections = std::move(masks);
            d.GetSurface(layer->surface)->tex = std::move(texture);
            d.TouchSurface(layer->surface);
            change.Commit();
            return AiResult::Ok(DescribeInputs(inputs));
        }});

    bridge.Register({"shaderixel.paint3d_smart_material",
        "Bibliothèque de piles de remplissages et de masques. list donne aussi les sources indexées depuis zéro. apply ajoute les couches en une opération annulable. save enregistre les remplissages sans pixels peints.",
        Schema({{"action",Enum({"list","apply","save"})},{"name",T("string")},{"description",T("string")}},{"action"}),
        true,{},[this,active](const Json& p,const std::string&) {
            const auto action=p["action"].S(), name=p["name"].S();
            auto* v=active();
            Json out=Json::Object();
            if (action=="list") {
                out["library"]=Json::Array();
                for (auto& m:SmartMaterials()) out["library"].Push(m);
                if (v) {
                    const auto& mesh=v->mesh->data;
                    out["vertexChannels"]=mesh.colorComponents;
                    out["parts"]=Json::Array(); out["slots"]=Json::Array();
                    for (auto& n:mesh.partNames) out["parts"].Push(n);
                    for (auto& m:mesh.materials) out["slots"].Push(m.name);
                }
                return AiResult::Ok(out);
            }
            if (!v || name.empty()) return Invalid("Projet 3D et nom requis");
            out["name"]=name;
            if (action=="save") {
                if (name.size()>96 || name.find_first_of("/\\:*?\"<>|")!=std::string::npos ||
                    name.back()=='.' || name.back()==' ' || std::ranges::any_of(name,[](unsigned char c){return c<32;}))
                    return Invalid("Nom de bibliothèque invalide");
                for (auto& m:SmartMaterials()) if (m["name"].S()==name) return Invalid("Nom déjà présent");
                if (std::filesystem::exists(Utf8Path(SmartMaterialUserDir()+"/"+name+".json")) ||
                    !SaveSmartMaterial(*v,name,p["description"].S())) return Invalid("Impossible de créer ce matériau");
                return AiResult::Ok(out);
            }
            for (auto& m:SmartMaterials()) if (m["name"].S()==name) {
                ApplySmartMaterial(*v,m);
                out["layers"]=(int)m["layers"].Size();
                return AiResult::Ok(out);
            }
            return Invalid("Matériau intelligent inconnu");
        },{},true});

    bridge.Register({"shaderixel.paint3d_generator",
        "Affecte un masque intelligent natif à un calque de remplissage. Les arêtes, creux, zones occultées et parties fines "
        "nécessitent paint3d.bake avec kind=smart_masks. Abrasion prend widthCm et unitToCm. Pour vertex, part ou slot, voir les indices de smart_material list.",
        Schema({{"material", Range("integer",1,1073741823)},
                {"type", Enum({"edge","cavity","dust","gradient","occlusion","noise","thin","full","anchor","streaks","vertex","part","slot","deposit","rust","corrosion","curvature","rain","abrasion"})},
                {"amount", Range("number",0,1)}, {"contrast", Range("number",.5,20)}, {"noise", Range("number",0,1)},
                {"detailScale", Range("number",.01,2000)}, {"detailMix",Range("number",0,1)}, {"streakLength",Range("number",1,100)},
                {"widthCm",Range("number",.0001,1e6)},{"unitToCm",Range("number",.00001,1e5)}, {"index",Range("integer",0,65535)},
                {"source",Range("integer",1,1073741823)}, {"channel",Range("integer",-1,11)}, {"anchor",Range("integer",0,3)}, {"radius",Range("number",0,64)},
                {"scale", Range("number",.01,1000)}, {"seed", Range("integer",0,65535)}, {"invert", T("boolean")},
                {"direction", Enum({"+Y","-Y","+X","-X","+Z","-Z"})}}, {"material","type"}),
        true, {}, [this,active](const Json& p, const std::string&) {
            auto* v = active();
            if (!v) return AiResult::Fail("NoMesh", "Projet Paint 3D requis");
            auto& d = *v->doc;
            Id id = p["material"].U();
            auto* layer = AnyMaterialLayer(d,id);
            if (!layer || !layer->mask || IsFolder3D(d,id) || IsPaintLayer3D(d,id)) return Invalid("Remplissage avec masque requis");
            const char* types[] = {"edge","cavity","dust","gradient","occlusion","noise","thin","full","anchor","streaks","vertex","part","slot","deposit","rust","corrosion","curvature","rain","abrasion"};
            const char* directions[] = {"+Y","-Y","+X","-X","+Z","-Z"};
            int type = int(std::ranges::find(types,p["type"].S()) - types);
            if (type>=9) type+=4; // 9..12 are raw mesh maps.
            if (type==8) {
                Id src=p["source"].U();
                int channel=p["channel"].I(-1);
                auto* ref=channel<0 ? AnyMaterialLayer(d,src) : MaterialChannelLayer(d,src,Channel(channel));
                if (!src || !ref || (channel<0 ? !ref->mask && !IsPaintLayer3D(d,src) : !ref->surface) || CyclicAnchor(d,id,src))
                    return Invalid("Ancre absente, canal indisponible ou dépendance circulaire");
            } else if (p.Has("source")||p.Has("anchor")||p.Has("channel")||p.Has("radius")) return Invalid("Ces paramètres nécessitent type=anchor");
            const int dir = int(std::ranges::find(directions,p["direction"].S("+Y")) - directions);
            auto& mesh = *v->mesh;
            if (type>=14 && type<=16) {
                int count=type==14 ? mesh.data.colorComponents : type==15 ? (int)mesh.data.partNames.size() : (int)mesh.data.materials.size();
                if (p["index"].I()>=count) return Invalid("Source absente ou indice hors limites. Voir paint3d.smart_material, action list.");
            } else if (p.Has("index")) return Invalid("index est réservé à vertex, part et slot");
            if (type==22) {
                if (!p.Has("widthCm") || !p.Has("unitToCm")) return Invalid("Abrasion : widthCm et unitToCm requis");
                if (p["widthCm"].F()*mesh.data.srcScale/p["unitToCm"].F()>.25f) return Invalid("Bande trop large pour ce maillage");
            } else if (p.Has("widthCm") || p.Has("unitToCm")) return Invalid("Largeur physique réservée à abrasion");
            if (type>=14 && d.Width()>4096) return Invalid("Résolution maximale de 4096 pour ce masque");
            if ((type == 0 || type == 1 || type == 4 || type == 6 || (type>=18 && type<=20)) &&
                (!mesh.maps || mesh.mapsForRevision != mesh.revision))
                return AiResult::Fail("NotReady", "Cuisez d’abord les cartes smart_masks du modèle actif");
            if (!v->renderer.MeshPrepare(d,*ctx,mesh)) return AiResult::Fail("NotReady", "Maillage en préparation");
            Json g = p;
            g.Erase("material"); g.Erase("direction");
            g["type"] = type; g["dir"] = dir;
            if (type>=14 && !p.Has("noise")) g["noise"]=0;
            if (type==14 && !p.Has("contrast")) g["contrast"]=1;
            const auto text = g.Dump(0);
            Edit edit(d,v->history,"Masque intelligent");
            for (auto& l : d.S().layers) if (l.material == id) l.generator = text;
            v->renderer.Prepare(d,*ctx);
            UpdateSmartMasks(*v);
            edit.Commit();
            Json result = p;
            result["generator"] = g;
            result["sharedUVs"] = "Les surfaces qui partagent les mêmes texels partagent aussi le masque.";
            return AiResult::Ok(std::move(result));
        }});

    bridge.Register({"shaderixel.paint3d_mask_preview",
        "Exporte le masque isolé en niveaux de gris linéaires, après niveaux, inversion, opacité et flou. "
        "Utilisez id pour une correction, channel pour les données brutes, material pour un remplissage ou smartMap pour une carte cuite.",
        Schema({{"id", T("integer")}, {"channel", Enum({"r","g","b","a"})}, {"material", Range("integer",1,1073741823)},
                {"smartMap", Enum({"ao","convexity","concavity","relativeThickness"})},
                {"x",Range("integer",0,4095)},{"y",Range("integer",0,4095)}}),
        false, {}, [this,active](const Json& p, const std::string& workspace) {
            auto* v = active();
            if (!v) return AiResult::Fail("NoMesh", "Projet Paint 3D requis");
            const auto& inputs = v->doc->S().inputs;
            if (p.Has("id")+p.Has("channel")+p.Has("material")+p.Has("smartMap") != 1)
                return Invalid("Indiquez id, channel, material ou smartMap");
            if (p.Has("x") != p.Has("y") || (p.Has("x") && !p.Has("channel")))
                return Invalid("Pour lire une valeur brute, indiquez channel, x et y");
            if (p.Has("material") || p.Has("smartMap")) {
                auto& mesh = *v->mesh;
                gpu::Texture* texture = nullptr;
                int component = 0;
                if (p.Has("material")) {
                    auto* layer = AnyMaterialLayer(*v->doc,p["material"].U());
                    auto* surface = layer && layer->mask ? v->doc->GetSurface(layer->mask) : nullptr;
                    if (surface) texture = surface->tex.get();
                } else {
                    const char* channels[] = {"ao","convexity","concavity","relativeThickness"};
                    component = int(std::ranges::find(channels,p["smartMap"].S())-channels);
                    if (mesh.mapsForRevision == mesh.revision) texture = mesh.maps.get();
                }
                if (!texture || component >= 4) return AiResult::Fail("NotReady", "Masque non disponible");
                auto rb = ctx->ReadbackTexture(texture);
                if (!rb) return AiResult::Fail("NotReady","Lecture GPU indisponible");
                auto pixels = std::make_shared<gpu::Readback>();
                auto job = CapturePng(pixels,workspace,p);
                if (job.done) return job;
                auto encode = std::move(job.poll);
                job.poll = [rb,pixels,component,encode](AiResult& out) {
                    if (!rb->ready) return false;
                    const size_t count = size_t(rb->width)*rb->height;
                    bool half = rb->format == gpu::Format::RGBA16F;
                    if ((!half && rb->format != gpu::Format::RGBA32F) || rb->data.size() != count*(half ? 8 : 16)) {
                        out = AiResult::Fail("CaptureFailed","Format du masque non pris en charge"); return true;
                    }
                    pixels->width = rb->width; pixels->height = rb->height; pixels->data.resize(4*count,255);
                    for (size_t i = 0; i < count; ++i) {
                        const auto j = i*4+component;
                        const float value = half ? HalfToFloat(reinterpret_cast<const u16*>(rb->data.data())[j])
                                                 : reinterpret_cast<const float*>(rb->data.data())[j];
                        std::fill_n(pixels->data.data()+i*4,3,Quantize(value));
                    }
                    pixels->ready = true;
                    return encode(out);
                };
                return job;
            }
            Json settings = p;
            if (p.Has("id")) {
                auto it = std::ranges::find_if(inputs.corrections, [&](const Json& item) { return item["id"].U() == p["id"].U(); });
                if (it == inputs.corrections.end()) return Invalid("Masque inconnu");
                settings = *it;
            }
            Image source;
            if (!source.Load(inputs.masks)) return Invalid("Aucune carte masks");
            if (settings["channel"].S() == "a" && source.channels != 4 && source.channels != 2) return Invalid("Canal alpha absent");
            auto values = Weights(source, settings);
            if (values.empty()) return Invalid("Canal invalide");
            if (p.Has("x")) {
                int x = p["x"].I(), y = p["y"].I();
                if (x >= source.w || y >= source.h) return Invalid("Coordonnées hors de la carte");
                const double value = values[size_t(y)*source.w+x];
                settings["value"] = value;
                if (inputs.profile["maskProfile"].S()=="qanga.ice.v1" && p["channel"].S()=="a") {
                    settings["thicknessCm"] = value*value*inputs.profile["spanCm"].Num()*inputs.ice["Scale"].Num(1);
                    settings["saturated"] = value >= 1;
                    settings["scaleMode"] = "uniform_only";
                }
            }
            auto pixels = std::make_shared<gpu::Readback>();
            pixels->width = source.w; pixels->height = source.h; pixels->ready = true;
            pixels->data.resize(values.size()*4, 255);
            for (size_t i = 0; i < values.size(); ++i)
                std::fill_n(pixels->data.data()+i*4, 3, Quantize(values[i]));
            return CapturePng(pixels, workspace, std::move(settings));
        }, Schema({{"width", T("integer")}, {"height", T("integer")}, {"reference", T("object")}, {"settings", T("object")}},
                  {"width", "height", "reference", "settings"})});
}

} // namespace sx

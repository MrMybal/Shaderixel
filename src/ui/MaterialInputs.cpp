// Paint 3D source maps. Keep source samples in their authored byte space until
// the last step. Layers store the linear equivalent of the visual RGB values.
#include "ui/App.h"
#include "ai/Character.h"
#include "mesh/IceData.h"
#include "ui/IceInspection.h"
#include "ui/SurfaceRecipes.h"
#include "mesh/MaterialTransfer.h"
#include "mesh/MeshBake.h"
#include "mesh/SurfaceAnalysis.h"
#include "mesh/SurfaceStudio.h"
#include "skin/Skin.h"
#include "ui/DecalPackage.h"
#include <future>
#include <utility>
#include "ui/AiSchema.h"
#include "render/MeshPaint.h"
#include "io/ImageWrite.h"
#include <stb_image.h>
#include <stb_image_write.h>
#include <filesystem>
#include <fstream>
#include <array>

namespace sx {
// What a textured model asks of an import: used before any atlas is created.
Json DescribeSource(const MeshData& mesh) {
    Json r=Json::Object();
    r["name"]=mesh.name;
    r["triangles"]=u64(mesh.indices.size()/3);
    r["uvSets"]=Json::Array();
    for (const auto& set:mesh.uvSets) r["uvSets"].Push(set);
    r["uvSet"]=mesh.uvSet;
    r["color0"]=mesh.colorComponents==4?"rgba":mesh.colorComponents==3?"rgb":mesh.colorComponents==-1?"partial":"missing";
    r["materials"]=Json::Array();
    r["issues"]=Json::Array();
    const auto slots=DescribeSlots(mesh);
    bool plain=false,moved=false,factors=false,invalid=false,outside=false;
    size_t used=0;
    for (size_t i=0;i<slots.size();++i) {
        const auto& s=slots[i];
        const auto* m=i<mesh.materials.size()?&mesh.materials[i]:nullptr;
        Json row=Json::Object();
        row["slot"]=s.name; row["index"]=u64(i); row["triangles"]=s.triangles;
        if (s.triangles) {
            ++used;
            row["uvMin"].Push(s.low.x); row["uvMin"].Push(s.low.y);
            row["uvMax"].Push(s.high.x); row["uvMax"].Push(s.high.y);
            row["crossingTriangles"]=s.crossing; row["outsideTriangles"]=s.outside;
            invalid|=s.invalid; outside|=s.outside>0;
        }
        bool transformed=false;
        row["maps"]=Json::Object();
        if (m) {
            auto map=[&](const char* role,bool direct,const MeshMaterialInfo::TiledMap& tiled) {
                row["maps"][role]=direct?"embedded":tiled.data?"repeated":m->pbrFactors?"factor":"missing";
                plain|=direct; moved|=bool(tiled.data); transformed|=bool(tiled.data);
            };
            map("baseColor",!m->baseColorData.empty(),m->tiledBaseColor);
            map("normal",bool(m->normalData),m->tiledNormal);
            map("orm",bool(m->metalRoughData),m->tiledMetalRough);
            if (m->occlusionData) row["maps"]["ao"]="embedded";
            if (m->emissiveData) row["maps"]["emissive"]="embedded";
            if (m->pbrFactors) {
                auto& f=row["factors"];
                for (float v:{m->baseColor.x,m->baseColor.y,m->baseColor.z}) f["baseColor"].Push(v);
                f["roughness"]=m->roughness; f["metallic"]=m->metallic; f["normalScale"]=m->normalScale;
                factors|=(!m->baseColorData.empty() && (m->baseColor.x!=1 || m->baseColor.y!=1 || m->baseColor.z!=1)) ||
                    (m->metalRoughData && (m->roughness!=1 || m->metallic!=1)) || (m->normalData && m->normalScale!=1);
            }
        }
        row["addressing"]=s.outside || transformed ? "repeat" : "bounded";
        r["materials"].Push(row);
    }
    const bool direct=mesh.hasUvs && !invalid && plain && !moved && used<=1 && mesh.materials.size()<=1;
    const bool transfer=mesh.hasUvs && !invalid && (plain || moved) && used<=128;
    auto issue=[&](const char* text) { r["issues"].Push(text); };
    if (!mesh.hasUvs) issue("Le modèle n’a pas d’UV.");
    if (invalid) issue("Coordonnées UV non finies.");
    if (!plain && !moved) issue("Aucune texture embarquée. Donnez les cartes à paint3d.reproject ou paint3d.import_maps.");
    if (transfer && !direct) {
        if (mesh.materials.size()>1) issue("Plusieurs matériaux : une seule texture les réunit après reprojection.");
        if (moved) issue("Textures répétées par la matière (KHR_texture_transform).");
        if (outside) issue("Faces répétées : le motif est conservé, sa finesse dépend de la taille de l’atlas.");
    }
    if (direct && factors) issue("import_maps ne reprend pas les facteurs de la matière. paint3d.reproject les applique.");
    r["paths"]["import_maps"]=direct; r["paths"]["reproject"]=transfer;
    r["recommended"]=direct && !factors ? "import_maps" : transfer ? "reproject" : "none";
    for (const auto& note:mesh.importNotes) r["importNotes"].Push(note);
    return r;
}

namespace {
using Bytes = std::vector<u8>;
using Channel = PbrChannel;

Json SurfaceFinish(const std::string& preset) {
    if (preset=="layered_skin") return surface::LayeredSkin();
    Json f=Json::Object();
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
    return f;
}

constexpr std::streamoff kSourceLimit = 256*1024*1024;
constexpr int kSourceSide = 8192;

PngMap ReadSource(const std::string& path, std::streamoff limit = kSourceLimit) {
    auto file = Utf8Path(path);
    if (!file.is_absolute() || !std::filesystem::is_regular_file(file)) return {};
    std::ifstream input(file, std::ios::binary | std::ios::ate);
    if (!input || input.tellg() < 24 || input.tellg() > limit) return {};
    auto bytes = std::make_shared<Bytes>(size_t(input.tellg()));
    if (!input.seekg(0).read(reinterpret_cast<char*>(bytes->data()), bytes->size())) return {};
    return bytes;
}

struct Image {
    int w = 0, h = 0, channels = 0;
    std::shared_ptr<const u8> rgba;
    std::shared_ptr<const u16> deep;  // the 16 bits of the file, when asked for
    bool Load(const PngMap& data, bool wide = false) {
        if (!data || data->size() < 25 || data->size() > size_t(kSourceLimit) ||
            std::memcmp(data->data(), "\x89PNG\r\n\x1a\n", 8) ||
            !stbi_info_from_memory(data->data(), int(data->size()), &w, &h, &channels) ||
            w < 1 || h < 1 || w > kSourceSide || h > kSourceSide || (data->at(24) == 16 && !wide)) return false;
        if (data->at(24) == 16) deep.reset(stbi_load_16_from_memory(data->data(), int(data->size()), &w, &h, &channels, 4), stbi_image_free);
        rgba.reset(stbi_load_from_memory(data->data(), int(data->size()), &w, &h, &channels, 4), stbi_image_free);
        return bool(rgba);
    }
    const u8* Pixel(size_t i) const { return rgba.get() + 4*i; }
};

// A source as the project stores it: 8-bit PNG at the size of the project.
struct SourceMap { PngMap png; std::string note, error; };

bool StoredAsIs(const PngMap& data, int width, int height) {
    int w = 0, h = 0, c = 0;
    return data && data->size() >= 25 && data->size() <= size_t(kSourceLimit) && !std::memcmp(data->data(), "\x89PNG\r\n\x1a\n", 8) &&
        data->at(24) != 16 && stbi_info_from_memory(data->data(), int(data->size()), &w, &h, &c) && w == width && h == height;
}

// PNG 8 or 16 bits, JPG, TGA, BMP of any size. Colors are averaged as light, data as they are, normals keep their length.
SourceMap AdaptSource(const PngMap& data, const std::string& role, int width, int height) {
    if (StoredAsIs(data, width, height)) return {data, {}, {}};
    int w = 0, h = 0, channels = 0;
    if (!data || data->size() > size_t(INT_MAX) || !stbi_info_from_memory(data->data(), int(data->size()), &w, &h, &channels))
        return {{}, {}, "fichier absent ou format non reconnu (PNG, JPG, TGA, BMP)"};
    if (w > 16384 || h > 16384) return {{}, {}, "image de plus de 16384 px"};
    const bool color = role == "baseColor" || role == "emissive", normal = role == "normal";
    const bool deep = stbi_is_16_bit_from_memory(data->data(), int(data->size())) != 0;
    std::vector<u8> pixels;
    if (deep) {
        std::unique_ptr<u16, void (*)(void*)> source(stbi_load_16_from_memory(data->data(), int(data->size()), &w, &h, &channels, 4), stbi_image_free);
        if (!source) return {{}, {}, "image illisible"};
        if (color) {
            Bytes low(size_t(w)*h*4);
            for (size_t i = 0; i < low.size(); ++i) low[i] = u8((source.get()[i]*255u + 32767u)/65535u);
            pixels = ResizeRgba8(low.data(), w, h, width, height, true);
        } else {
            const auto resized = ResizeRgba16(source.get(), w, h, width, height);
            pixels.resize(resized.size());
            for (size_t i = 0; i < resized.size(); ++i) pixels[i] = u8((resized[i]*255u + 32767u)/65535u);
        }
    } else {
        std::unique_ptr<u8, void (*)(void*)> source(stbi_load_from_memory(data->data(), int(data->size()), &w, &h, &channels, 4), stbi_image_free);
        if (!source) return {{}, {}, "image illisible"};
        pixels = ResizeRgba8(source.get(), w, h, width, height, color);
    }
    const size_t count = size_t(width)*height;
    if (pixels.size() != count*4) return {{}, {}, "mémoire insuffisante"};
    if (normal && (w != width || h != height)) for (size_t i = 0; i < count; ++i) {
        u8* p = &pixels[4*i];
        const float x = p[0]-127.5f, y = p[1]-127.5f, z = p[2]-127.5f, length = std::sqrt(x*x + y*y + z*z);
        if (length < 1) continue;
        p[0] = u8(std::clamp(127.5f + 127.5f*x/length + .5f, 0.f, 255.f));
        p[1] = u8(std::clamp(127.5f + 127.5f*y/length + .5f, 0.f, 255.f));
        p[2] = u8(std::clamp(127.5f + 127.5f*z/length + .5f, 0.f, 255.f));
    }
    // The channels of the file are kept: a gray image must not pass for a normal, nor an opaque mask for one with alpha.
    const int kept = std::clamp(channels, 1, 4);
    Bytes packed(count*kept);
    for (size_t i = 0; i < count; ++i) for (int c = 0; c < kept; ++c) packed[i*kept+c] = pixels[4*i+(kept == 2 && c == 1 ? 3 : c)];
    auto png = std::make_shared<Bytes>();
    const auto append = [](void* dst, void* src, int n) {
        auto& bytes = *static_cast<Bytes*>(dst);
        bytes.insert(bytes.end(), static_cast<u8*>(src), static_cast<u8*>(src)+n);
    };
    if (!stbi_write_png_to_func(append, png.get(), width, height, kept, packed.data(), width*kept)) return {{}, {}, "échec de l’encodage PNG"};
    if (png->size() > size_t(kSourceLimit)) return {{}, {}, "plus de 256 Mio une fois ramené à la taille du projet"};
    std::string note;
    if (w != width || h != height) note = std::to_string(w) + "x" + std::to_string(h) + " ramené à " + std::to_string(width) + "x" + std::to_string(height);
    if (deep) note += std::string(note.empty() ? "" : ", ") + "16 bits ramenés à 8";
    if (note.empty()) note = "converti en PNG";
    return {png, note, {}};
}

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
            if (useAlpha && img.deep) {
                const u16* wide = img.deep.get() + 4*i;
                for (int k = 0; k < 4; ++k) {
                    const float value = (k == 3 ? 1.f : SrgbToLinear(wide[k]/65535.f))*(wide[3]/65535.f);
                    if constexpr (sizeof(T) == 2) buffer[4*i+k] = FloatToHalf(value);
                    else buffer[4*i+k] = value;
                }
                continue;
            }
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

bool CharacterAtlas(const MeshData& mesh) {
    return mesh.udimCols==2 && mesh.udimScale.empty() && mesh.udims==std::vector<u16>{1001,1002,1003,1004};
}

// Build each atlas independently. Existing source storage, undo and corrections
// then use the same path as an ordinary packed Paint 3D import.
PngMap CharacterAtlasMap(const std::filesystem::path& dir, int size, std::string_view name) {
    if (size>kSourceSide || size%2) return {};
    const int n=size/2;
    Bytes atlas(size_t(size)*size*4,0);
    for (int zone=0;zone<4;++zone) {
        if (zone && name.starts_with("Regions")) continue;
        Image tile;
        auto file=dir/character::zones[zone]/(std::string(name)+".png");
        if (!tile.Load(ReadSource(PathUtf8(file))) || tile.w!=n || tile.h!=n ||
            tile.channels!=((name=="SSS" || name=="Height")?1:name.starts_with("Regions")?4:3)) return {};
        for (int y=0;y<n;++y) {
            auto offset=size_t(y+n*(zone/2))*size+n*(zone%2);
            std::memcpy(atlas.data()+4*offset,tile.Pixel(size_t(y)*n),4*n);
        }
    }
    auto png=std::make_shared<Bytes>();
    auto append=[](void* dst,void* src,int nbytes) {
        auto& bytes=*static_cast<Bytes*>(dst);
        bytes.insert(bytes.end(),static_cast<u8*>(src),static_cast<u8*>(src)+nbytes);
    };
    if (!stbi_write_png_to_func(append,png.get(),size,size,4,atlas.data(),size*4) || png->size()>32u*1024*1024) return {};
    return png;
}

std::vector<float> Weights(const Image& image, const Json& mask) {
    const auto c = std::string("rgba").find(mask["channel"].S());
    const float low = mask["low"].F(), high = mask["high"].F(1);
    if (c >= 4 || !(high > low)) return {};
    const int w = image.w, h = image.h;
    const int zone=mask["udim"].I()-1001;
    const bool scoped=mask.Has("udim");
    if (scoped && (zone<0 || zone>3 || w%2 || h%2)) return {};
    const int width=scoped?w/2:w, height=scoped?h/2:h;
    const int first=scoped?(zone/2)*height*w+(zone%2)*width:0;
    std::vector<float> values(size_t(w)*h);
    for (int y=0;y<height;++y) for (int x=0;x<width;++x) {
        const size_t i=first+y*w+x;
        float v = std::clamp((image.Pixel(i)[c]/255.f - low)/(high-low), 0.f, 1.f);
        values[i] = (mask["invert"].B() ? 1.f-v : v) * mask["opacity"].F(1);
    }
    int radius = std::clamp(mask["blur"].I(), 0, 64);
    if (radius) {
        std::vector<float> temp(values.size());
        for (int axis : {0, 1}) {
            int length = axis ? height : width, step = axis ? w : 1;
            for (int line = 0; line < (axis ? width : height); ++line) {
                int start = first+(axis ? line : line*w);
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

// Bake all four channels together. Count conflicting texels once even where
// multiple triangles overlap. Keep the first sample only on explicit request.
PngMap RasterData(const MeshData& mesh, const std::vector<float4>& values, int n, Json& report, bool keepFirst, const Json* inspection=nullptr) {
    auto fail=[&](const char* code,const char* why)->PngMap { iceqa::Error(report,code,why);return {}; };
    if (values.empty() || values.size()!=mesh.vertices.size()) return fail("MaskVertexCount","Nombre de données RGBA incohérent");
    if (n<1 || n>4096) return fail("MaskSize","Résolution de masque hors de 1 à 4096");
    if (!iceqa::CheckUV(mesh,report)) return {};
    std::vector<u32> first, islands;
    if (inspection) {
        first.resize(size_t(n)*n);
        report["conflicts"]=Json::Array();
        report["size"]=n;
        report["indexBasis"]="GLB triangles, zero-based. Pixel origin top left.";
    }
    Bytes pixels(size_t(n)*n*4), filled(size_t(n)*n);
    int covered = 0, conflicts = 0;
    for (size_t i = 0; i < mesh.indices.size(); i+=3) {
        auto a = mesh.indices[i], b = mesh.indices[i+1], c = mesh.indices[i+2];
        auto A = mesh.vertices[a].uv, B = mesh.vertices[b].uv, C = mesh.vertices[c].uv;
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
            if (inspection && !filled[index]) first[index]=u32(i/3);
            for (int k = 0; k < 4; ++k) {
                u8 value = Quantize(float((1-u-v)*values[a][k] + u*values[b][k] + v*values[c][k]));
                auto& dest = pixels[4*index+k];
                if (filled[index]==1 && std::abs(int(dest)-value)>1) {
                    if (inspection && conflicts>=(*inspection)["offset"].I() &&
                        report["conflicts"].Size()<(*inspection)["limit"].U(12)) {
                        if (islands.empty()) islands=iceqa::Islands(mesh);
                        Json event=Json::Object();
                        event["x"]=x;event["y"]=y;event["id"]=conflicts;
                        event["x2k"]=int((x+.5)*2048/n);event["y2k"]=int((y+.5)*2048/n);
                        std::string channels;
                        for (int component=0;component<4;++component) {
                            u8 other=Quantize(float((1-u-v)*values[a][component]+u*values[b][component]+v*values[c][component]));
                            if (std::abs(int(pixels[4*index+component])-other)>1) channels+="RGBA"[component];
                        }
                        event["channels"]=channels;
                        for (u32 tri:{first[index],u32(i/3)}) {
                            Json f=Json::Object();
                            f["triangle"]=tri;f["island"]=islands[tri];
                            double alpha=tri==first[index]?pixels[4*index+3]/255.:
                                Quantize(float((1-u-v)*values[a].w+u*values[b].w+v*values[c].w))/255.;
                            f["alpha"]=alpha;
                            f["thicknessCm"]=alpha*alpha*report["spanCm"].Num()*(*inspection)["Scale"].Num(1);
                            event["faces"].Push(f);
                        }
                        report["conflicts"].Push(event);
                    }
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
    if (!covered) return fail("UVEmpty","Aucun centre de texel couvert par UV0");
    if (inspection) {
        const auto next=(*inspection)["offset"].U()+u32(report["conflicts"].Size());
        if (next<u32(conflicts)) report["nextOffset"]=next;
    }
    if (conflicts && !keepFirst) return fail("UVConflict","Les faces en recouvrement ont des valeurs différentes");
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
    if (!stbi_write_png_to_func(append,bytes.get(),n,n,4,pixels.data(),4*n))
        return fail("MaskEncoding","Échec de l’encodage PNG du masque");
    report["pngBytes"]=u32(bytes->size());
    if (bytes->size()>32u*1024*1024) return fail("MaskPNGTooLarge","Le masque PNG dépasse 32 Mio");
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

Json MorphologyStack(const Json& m,const Json& p) {
    Json stack=m;
    if (m["family"].S()=="morphology") {
        Json layers=Json::Array();
        for (auto layer:m["layers"].Elements()) {
            auto& mask=layer["mask"];
            if (mask["type"].I()>=27) {
                mask["seed"]=p["seed"].I(42);
                mask["scale"]=std::clamp(mask["scale"].F()*p["frequency"].F(1),.01f,1000.f);
                if (mask["type"].I()>=37) for (auto k:{"growth","moisture"}) if (p.Has(k)) mask[k]=p[k];
            }
            layers.Push(layer);
        }
        stack["layers"]=layers;
    }
    return stack;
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
    RegisterProcedural();
    RegisterSurfaceOps();
    RegisterVertexColors();
    RegisterSurfaceStudio();
    bridge.Register({"shaderixel.paint3d_features",
        "Analyse sans modification. Candidats par arête et zones planes, dans le repère normalisé. Les plis rentrants peuvent être de simples pliages.",
        Schema({{"limit",Range("integer",0,128)}}),false,{},[active](const Json& p,const std::string&) {
            auto* v=active();
            if (!v) return AiResult::Fail("NoMesh","Projet Paint 3D requis");
            const auto& m=v->mesh->data;
            const auto& a=v->mesh->Forms();
            auto vec=[](float3 v){Json j=Json::Array(); for (float f:{v.x,v.y,v.z}) j.Push(f); return j;};
            Json out=Json::Object();
            out["srcScale"]=m.srcScale; out["srcCenter"]=vec(m.srcCenter);
            out["patches"]=u32(a.patches.size()); out["directionalVertices"]=a.directional;
            out["weldedVertices"]=u32(a.fibers.size());
            u32 limit=p["limit"].U(12);
            for (auto k:{"weld","joint","assembly"}) {
                u8 flag=std::string_view(k)=="weld"?form::Weld:std::string_view(k)=="joint"?form::Joint:form::Assembly;
                Json& section=out[k];
                section["segments"]=Json::Array();
                u32 count=0,named=0;
                for (auto tag:a.tags) if (tag&flag) ++named;
                for (auto& edge:a.lines) if (edge.flags&flag) {
                    if (count++>=limit) continue;
                    Json j=Json::Object();
                    j["a"]=vec(edge.a); j["b"]=vec(edge.b);
                    j["first"]=edge.first; j["second"]=edge.second;
                    j["interface"]=edge.interfaceEdge; j["concave"]=edge.concave;
                    j["nearContact"]=edge.proximity;
                    j["named"]=bool((a.tags[edge.first]|a.tags[edge.second])&flag);
                    section["segments"].Push(j);
                }
                section["count"]=count; section["namedFaces"]=named;
            }
            out["planes"]=Json::Array();
            std::vector<u32> order;
            for (u32 i=0;i<a.patches.size();++i) if (a.patches[i].area>=.003f) order.push_back(i);
            out["usablePatches"]=u32(order.size());
            std::partial_sort(order.begin(),order.begin()+std::min<size_t>(limit,order.size()),order.end(),
                [&](u32 a1,u32 a2){return a.patches[a1].area>a.patches[a2].area;});
            for (u32 i=0;i<std::min<size_t>(limit,order.size());++i) {
                const auto& q=a.patches[order[i]];
                Json j=Json::Object();
                j["patch"]=order[i]; j["area"]=q.area; j["center"]=vec(q.center);
                j["normal"]=vec(q.n); j["up"]=vec(q.up);
                j["width"]=q.x1-q.x0; j["height"]=q.y1-q.y0;
                j["part"]=q.first<m.triPart.size()?int(m.triPart[q.first]):-1;
                j["slot"]=q.first<m.triMaterial.size()?int(m.triMaterial[q.first]):-1;
                out["planes"].Push(j);
            }
            return AiResult::Ok(out);
        }});

    bridge.Register({"shaderixel.paint3d_fungi",
        "Fructifications 3D en groupes selon pente et courbure. Taille normalisée. dryRun calcule sans écrire. Sinon folder est un nouveau dossier absolu pour OBJ et MTL en unités source.",
        Schema({{"folder",T("string")},{"seed",Range("integer",0,65535)},{"count",Range("integer",1,512)},
                {"size",Range("number",.001,.4)},{"growth",Range("number",0,1)},{"moisture",Range("number",0,1)},
                {"up",Enum({"+Y","+Z","-Y","-Z","+X","-X"})},{"dryRun",T("boolean")}}),
        true,{"folder"},[active](const Json& p,const std::string&) {
            auto* v=active();
            if (!v) return AiResult::Fail("NoMesh","Projet Paint 3D requis");
            auto up=p["up"].S("+Y");
            float sign=up[0]=='-'?-1.f:1.f;
            const auto& m=v->mesh->data;
            auto roots=form::Colonize(m,v->mesh->Forms(),p["seed"].U(42),p["count"].I(48),p["size"].F(.055f),
                p["moisture"].F(.65f),p["growth"].F(.8f),{up[1]=='X'?sign:0,up[1]=='Y'?sign:0,up[1]=='Z'?sign:0});
            Json result=Json::Object();
            result["count"]=u32(roots.size()); result["dryRun"]=p["dryRun"].B();
            if (p["dryRun"].B() || roots.empty()) return AiResult::Ok(result);
            decalio::Package pack(Utf8Path(p["folder"].S()));
            if (!pack.Begin()) return AiResult::Fail(pack.code,pack.message);
            std::ofstream obj(pack.scratch/"Fungi.obj");
            obj.imbue(std::locale::classic()); obj.precision(9);
            obj<<"mtllib Fungi.mtl\n";
            form::WriteFungi(m,roots,obj);
            obj.close();
            const std::string mtl="newmtl Stipe\nKd 0.6 0.39 0.21\nnewmtl Gills\nKd 0.29 0.14 0.065\nnewmtl Cap\nKd 0.56 0.122 0.034\n";
            if (!obj || !decalio::Write(pack.scratch/"Fungi.mtl",mtl.data(),mtl.size()))
                return AiResult::Fail("WriteFailed","Écriture des champignons impossible");
            if (!pack.Publish()) return AiResult::Fail(pack.code,pack.message);
            result["mesh"]=PathUtf8(pack.dest/"Fungi.obj");
            return AiResult::Ok(result);
        }});


    bridge.Register({"shaderixel.paint3d_generate",
        "Génère des couches PBR éditables à partir des slots du mesh actif. materials donne un identifiant par slot ou une seule matière commune. Les piles morphology ont une fréquence relative frequency et couvrent le mesh entier. dryRun renvoie le plan et les coûts. Cuisez smart_masks avant les finitions usées ou attendez la cuisson automatique.",
        Schema({{"style",Enum({"industrial_sci_fi","industrial","sci_fi","space","alien","nature","architecture"})},
            {"frequency",Range("number",.1,10)},{"growth",Range("number",0,1)},{"moisture",Range("number",0,1)},
            {"materials",T("array")},{"seed",Range("integer",0,65535)},{"age",Range("number",0,120)},
            {"wear",Range("number",0,1)},{"environment",Enum({"dry","marine","interior","outdoor","vacuum"})},
            {"unitToCm",Range("number",.001,10000)},{"dryRun",T("boolean")}}),
        true,{},[this,active](const Json& p,const std::string&) {
            auto* v=active();
            if (!v) return AiResult::Fail("NoMesh","Projet Paint 3D requis");
            auto& d=*v->doc;
            auto& scene=*v->mesh;
            auto& mesh=scene.data;
            const auto& ids=p["materials"];
            size_t slots=std::max(size_t(1),mesh.materials.size());
            if (p.Has("materials") && (!ids.IsArray() || !(ids.Size()==1 || ids.Size()==slots)))
                return Invalid("Indiquez une matière commune ou une matière par slot dans l’ordre de paint3d.info");
            if (ids.Size()==1) slots=1;
            if (slots>16) return Invalid("Au-delà de 16 slots, choisissez une matière commune ou séparez les objets.");
            const int seed=p["seed"].I(42);
            const auto style=p["style"].S("industrial_sci_fi"), env=p["environment"].S("outdoor");
            float wear=p["wear"].F(std::clamp(p["age"].F(5)/20.f,0.f,1.f));
            Json plan=Json::Object(),stack=Json::Object();
            stack["name"]=style;
            plan["seed"]=seed;plan["wear"]=wear;plan["style"]=style;plan["environment"]=env;
            for (size_t i=0;i<slots;i++) {
                std::string slot=i<mesh.materials.size()?mesh.materials[i].name:"";
                auto* recipe=surface::Find(ids.At(i).S());
                if (ids.Size() && !recipe) {
                    const Json* morph=nullptr;
                    for (auto& sm:SmartMaterials()) if (!sm["external"].B() && sm["family"].S()=="morphology" &&
                        sm["preset"].S()==ids.At(i).S()) {morph=&sm;break;}
                    if (!morph) return Invalid("Matière inconnue. Consultez paint3d.smart_material list");
                    if (slots!=1) return Invalid("Une pile morphologique s’applique au mesh entier. Donnez une seule matière.");
                    stack=MorphologyStack(*morph,p);
                    Json entry=Json::Object();
                    entry["slot"]=slot; entry["index"]=0; entry["preset"]=ids.At(i); entry["inferred"]=false;
                    plan["assignments"].Push(entry);
                    plan["style"]="morphology";
                    if (!p.Has("wear") && !p.Has("age")) wear=0;
                    plan["wear"]=wear;
                    continue;
                }
                bool inferred=!ids.Size();
                if (!recipe) {
                    auto name=slot;
                    for (auto& ch:name) ch=char(std::tolower((unsigned char)ch));
                    for (auto& r:surface::library) if (name.find(r.id)!=std::string::npos) {recipe=&r;break;}
                    if (!recipe) for (auto& r:surface::library) if (r.family==style) {recipe=&r;break;}
                }
                if (!recipe) return Invalid("Style inconnu");
                auto m=surface::Definition(*recipe,seed);
                Json base=m["layers"].At(0);
                if (slots>1) {
                    base["mask"]["type"]=16;base["mask"]["index"]=int(i);
                    base["mask"]["amount"]=.5f;base["mask"]["noise"]=0;
                }
                stack["layers"].Push(base);
                Json entry=Json::Object();entry["slot"]=slot;entry["index"]=int(i);entry["preset"]=recipe->id;
                entry["inferred"]=inferred;plan["assignments"].Push(entry);
            }
            if ((p.Has("moisture")||p.Has("growth")) && stack["preset"].S()!="living_rock")
                return Invalid("growth et moisture nécessitent living_rock");
            if (p.Has("frequency") && plan["style"].S()!="morphology") return Invalid("frequency nécessite une pile morphologique");
            auto overlay=[&](const char* name,int type,float amount,float3 col,float rough,float metal,float depth) {
                Json l=Json::Object();l["name"]=name;
                if (col.x>=0) for(float x:{col.x,col.y,col.z}) l["color"].Push(x);
                l["rough"]=rough;
                if (metal>=0) l["metal"]=metal;
                if (depth>=0) l["height"]=depth;
                auto& g=l["mask"];g["type"]=type;g["amount"]=std::clamp(amount,.01f,.9f);
                g["seed"]=(seed+type*37)%65536;g["scale"]=type==26?26:11;g["detailScale"]=type==26?149:82;g["detailMix"]=.4f;
                g["contrast"]=6;g["noise"]=.16f;g["dir"]=0;
                stack["layers"].Push(l);
            };
            bool steel=slots==1 && plan["assignments"].At(0)["preset"].S()=="painted_steel";
            if (wear>0) {
                if (steel) {
                    overlay("Apprêt exposé",26,.10f+.53f*wear,{.32f,.22f,.16f},.69f,0,.493f);
                    overlay("Éclats jusqu’au métal",26,.035f+.48f*wear,{.64f,.66f,.69f},.32f,1,.481f);
                    if (env!="vacuum") overlay("Oxydation",18,.07f+wear*(env=="marine"?.52f:.29f),{.42f,.17f,.08f},.89f,0,.498f);
                }
                overlay("Polissage",25,.06f+.32f*wear,{-1,0,0},.2f,-1,-1);
                if (env!="vacuum") overlay("Dépôts",17,.05f+.32f*wear,{.55f,.49f,.41f},.92f,0,.513f);
                if (env=="marine" || env=="outdoor") {
                    overlay("Coulures",23,.28f+.42f*wear,{.22f,.19f,.14f},.66f,0,-1);
                    overlay("Humidité",24,.18f+.36f*wear,{-1,0,0},.12f,-1,-1);
                }
            }
            const auto side=d.Width();
            plan["resolution"]=side;plan["layers"]=int(stack["layers"].Size());
            plan["estimatedSurfaceMiB"]=double(side)*d.Height()*(slots*8+(stack["layers"].Size()-slots)*3)*8/1048576.;
            plan["estimatedBCMiB"]=double(side)*d.Height()*4*4/3/1048576.;
            plan["assumptions"]="RGBA16F working surfaces, four BC7/BC5 maps including mipmaps. Shared UVs share details.";
            double area=0,uvArea=0;
            for (size_t i=0;i+2<mesh.indices.size();i+=3) {
                const auto& a=mesh.vertices[mesh.indices[i]];
                const auto& b=mesh.vertices[mesh.indices[i+1]];
                const auto& c=mesh.vertices[mesh.indices[i+2]];
                area+=.5*Length(Cross(b.pos-a.pos,c.pos-a.pos));
                auto u=b.uv-a.uv,w=c.uv-a.uv;
                uvArea+=.5*std::abs(u.x*w.y-u.y*w.x);
            }
            if (area>0) plan["texelsPerCm"]=std::sqrt(uvArea/area)*side*mesh.srcScale/p["unitToCm"].F(100);
            if (slots==1) {
                auto id=plan["assignments"].At(0)["preset"].S();
                if (id=="tissue" || id=="chitin") id="organic";
                if (id=="crystal") id="glass";
                if (id=="nacre" || id=="organic" || id=="ice" || id=="glass" || id=="layered_skin") {
                    auto finish=SurfaceFinish(id);
                    finish["unitToCm"]=p["unitToCm"].F(100);
                    stack["finish"]=finish;
                    plan["finish"]=finish;
                }
            }
            if (p["dryRun"].B()) {
                if (slots<=8) plan["recipe"]=stack;
                else plan["recipeOmitted"]=true;
                return AiResult::Ok(plan);
            }
            if (side>4096 || side!=d.Height() || slots>16 || slots*size_t(side)*side>67108864)
                return Invalid("Réduisez les slots ou la résolution du projet carré (4096 maximum)");
            if (!v->renderer.MeshPrepare(d,*ctx,scene)) return AiResult::Fail("NotReady","Maillage en préparation");
            const auto first=d.S().nextId;
            ApplySmartMaterial(*v,stack);
            v->renderer.Prepare(d,*ctx);
            UpdateProjections(*v);
            UpdateSmartMasks(*v,true);
            std::set<Id> made;
            for (auto& layer:d.S().layers) if (layer.material>=first) made.insert(layer.material);
            for (auto id:made) plan["materials"].Push(id);
            if (made.size()!=stack["layers"].Size()) return AiResult::Fail("NotReady","Création incomplète. Annulez le groupe et vérifiez les canaux disponibles.");
            plan["baking"]=mapsBake.running;
            return AiResult::Ok(plan);
        }});

    // One editable color layer holding a projected image.
    auto place=[this](DocView& view,const Image& image,const std::string& name) {
        auto& d=*view.doc;
        auto texture=UploadMap(d,*ctx,image,-1,false,nullptr,true);
        if (!texture) return Id(0);
        Edit edit(d,view.history,"Projection de référence");
        Layer layer;
        layer.id=d.NewId(); layer.material=d.NewId(); layer.surface=d.NewId();
        layer.parent=FindChannelGroup(d,Channel::BaseColor);
        layer.name=name; layer.kind=LayerKind::Pixel;
        layer.mask=d.CreateSurface({1,1,1,1});
        d.S().surfaces[layer.surface].tex=std::move(texture);
        d.TouchSurface(layer.surface);
        d.S().layers.insert(d.S().layers.begin()+d.LayerIndex(layer.parent),layer);
        d.S().activeLayer=layer.id;
        d.S().editMask=false;
        d.SyncGraph();
        edit.Commit();
        return layer.material;
    };
    // Several aligned photos, on the UVs the project has now.
    auto blend=[active,place](const Json& p,DocView& view) {
        struct Result { Image image; Json report; std::string error; };
        for (const char* key:{"image","mask","yaw","pitch","distance","fov","target","minDot"})
            if (p.Has(key)) return Invalid(std::string(key)+" ne s’applique pas à plusieurs photos : utilisez photos, ou view pour une seule");
        if (p.Has("photos") && (!p["photos"].IsArray() || !p["photos"].Size())) return Invalid("photos attend une liste");
        auto work=std::async(std::launch::async,[p,mesh=view.mesh->data,w=int(view.doc->Width()),h=int(view.doc->Height())]() mutable {
            Result out;
            try {
                PhotoViews file;
                std::string error;
                if (!LoadPhotoViews(p["views"].S(),file,error)) throw std::runtime_error(error);
                PhotoViews set=file;
                std::vector<skin::PhotoInput> inputs;
                auto map=[](const Json& path,const PhotoView& photo) {
                    auto image=skin::Read(path.S(),{false,1});
                    if (image.w!=photo.w || image.h!=photo.h) throw std::runtime_error("Le masque de "+photo.name+" doit avoir la taille de la photo");
                    return image;
                };
                auto number=[](const Json& row,const char* key,float& to,double low,double high) {
                    if (!row.Has(key)) return;
                    const double x=row[key].Num(NAN);
                    if (!(x>=low && x<=high)) throw std::runtime_error(std::string(key)+" hors limites");
                    to=float(x);
                };
                if (p.Has("photos")) {
                    set.views.clear();
                    for (const auto& row:p["photos"].Elements()) {
                        if (!row.IsObject()) throw std::runtime_error("photos attend des objets {view, weight, mask, keep, minFacing}");
                        for (const auto& [key,value]:row.Items())
                            if (key!="view" && key!="weight" && key!="mask" && key!="keep" && key!="minFacing") throw std::runtime_error("photos : champ inconnu "+key);
                        const auto* photo=file.Find(row["view"].S());
                        if (!photo) throw std::runtime_error("Vue inconnue : "+row["view"].S());
                        if (set.Find(photo->name)) throw std::runtime_error("Vue en double : "+photo->name);
                        set.views.push_back(*photo);
                    }
                }
                skin::NeedMemory(double(w)*h*(170+8*set.views.size()));
                for (size_t k=0;k<set.views.size();++k) {
                    auto& input=inputs.emplace_back(skin::OpenPhoto(set.views[k]));
                    const Json row=p.Has("photos")?p["photos"].At(k):Json::Object();
                    number(row,"weight",input.weight,.001,1000);
                    number(row,"minFacing",input.minFacing,0,.99);
                    if (row.Has("keep")) input.keep=map(row["keep"],input.view);
                    if (row.Has("mask")) { input.reject=map(row["mask"],input.view); for (float& x:input.reject.v) x=1-x; }
                }
                skin::SurfaceOptions o;
                o.unitToCm=p["unitToCm"].Num(100); o.zUp=p["meshUp"].S()=="z"; o.w=w; o.h=h;
                std::copy_n(set.origin,3,o.origin);
                const skin::Surface surface(std::move(mesh),o);
                auto made=skin::ProjectPhotos(surface,set,inputs,{});
                // The layer fades where the last photo ends. Color and opacity go past the islands for the filtering.
                skin::Image rgba(w,h,4);
                for (size_t i=0;i<rgba.Count();++i) {
                    const float t=std::clamp((made.confidence.v[i]-.2f)/.6f,0.f,1.f);
                    std::copy_n(made.color.At(i),3,rgba.At(i));
                    rgba.At(i)[3]=t*t*(3-2*t);
                }
                skin::Pad(rgba,surface.Mask(),8);
                auto deep=std::shared_ptr<u16>(new u16[rgba.v.size()],std::default_delete<u16[]>());
                skin::Parallel(rgba.Count(),4096,[&](size_t a,size_t b) {
                    for (size_t i=a;i<b;++i) for (int c=0;c<4;++c) {
                        const float x=std::clamp(rgba.At(i)[c],0.f,1.f);
                        deep.get()[4*i+c]=u16(std::lround((c==3?x:LinearToSrgb(x))*65535));
                    }
                });
                out.image.w=w; out.image.h=h; out.image.deep=deep;
                out.report=made.report;
                if (surface.overlaps) out.report["overlapping_texels"]=surface.overlaps;
                if (!(made.report["seen_cm2"].Num()>0)) out.error="Aucune surface visible";
            } catch (const std::exception& e) { out.error=e.what(); }
            return out;
        }).share();
        AiResult job;
        job.done=false;
        job.ended=[work]{return work.wait_for(std::chrono::seconds(0))==std::future_status::ready;};
        job.poll=[active,place,p,work,view=&view,version=view.doc->ContentVersion(),rev=view.mesh->revision](AiResult& out) {
            if (work.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return false;
            if (view!=active() || view->mesh->revision!=rev || view->doc->ContentVersion()!=version) {
                out=AiResult::Fail("Conflict","Le projet a changé pendant la projection"); return true;
            }
            const auto& made=work.get();
            if (!made.error.empty()) { out=Invalid(made.error); return true; }
            const Id material=place(*view,made.image,p["name"].S("Photos projetées"));
            if (!material) { out=AiResult::Fail("NotReady","Mémoire GPU insuffisante"); return true; }
            out.result=made.report;
            out.result["material"]=material;
            return true;
        };
        return job;
    };
    Json photos=T("array","Photos de views à mélanger. Absent : toutes");
    photos["items"]=T("object","{view, weight, mask, keep, minFacing}. weight : priorité, 0,001 à 1000 (défaut selon l’angle). mask : rouge = peinture permise. keep : blanc = pris même de biais");
    bridge.Register({"shaderixel.paint3d_project_reference",
        "Projette une image PNG sur la première surface visible depuis une caméra perspective. L’alpha de la référence et un masque rouge facultatif limitent la peinture. Crée un calque couleur modifiable. "
        "Le projet peut être rectangulaire, 8192 px au plus par côté. Une référence en 16 bits garde sa précision. "
        "Avec views et view, la caméra exacte de la photo vient du fichier meshshade.photo_views.v1 et remplace yaw, pitch, distance, fov et target. "
        "Avec views seul ou photos, plusieurs photos calées sont accordées en couleur et mélangées sans raccord dans un seul calque, au processeur.",
        Schema({{"image",T("string","Facultative avec views : la photo de la vue")},{"mask",T("string")},{"name",T("string")},
                {"views",T("string","Fichier des photos calées")},{"view",T("string","Nom de la photo")},
                {"photos",photos},
                {"unitToCm",Range("number",.00001,1e5)},{"meshUp",Enum({"y","z"})},{"yaw",Range("number",-20,20)},
                {"pitch",Range("number",-1.5695,1.5695)},{"distance",Range("number",.2,50)},{"fov",Range("number",.1,2.3)},
                {"target",T("array")},{"minDot",Range("number",0,1)}}),
        true,{"image","mask","views"},[this,active,place,blend](const Json& p,const std::string&) {
            auto* view=active();
            if (!view) return AiResult::Fail("NoMesh","Projet Paint 3D requis");
            auto& doc=*view->doc;
            if (std::max(doc.Width(),doc.Height())>u32(kSourceSide) || !FindChannelGroup(doc,Channel::BaseColor) ||
                !view->mesh->data.udims.empty() || !view->mesh->data.uvTiles.empty())
                return Invalid("Un atlas couleur de 8192 px maximum par côté est requis, sans UDIM");
            if (!p.Has("views") && (p.Has("view") || p.Has("photos"))) return Invalid("Indiquez aussi views, le fichier des photos calées");
            if (p.Has("view") && p.Has("photos")) return Invalid("Indiquez view ou photos");
            if (p.Has("views") && !p.Has("view")) return blend(p,*view);
            std::optional<PhotoCamera> camera;
            std::string picture=p["image"].S();
            if (p.Has("views")) {
                PhotoViews set;
                std::string error;
                if (!LoadPhotoViews(p["views"].S(),set,error)) return AiResult::Fail("FileError",error);
                const auto* photo=set.Find(p["view"].S());
                if (!photo) return Invalid("Vue inconnue : "+p["view"].S());
                ModelFrame frame;
                frame.unitToCm=p["unitToCm"].Num(100); frame.zUp=p["meshUp"].S()=="z";
                std::copy_n(set.origin,3,frame.origin);
                camera=CameraOf(set,*photo,frame,view->mesh->data);
                if (picture.empty()) picture=photo->image;
            }
            Image source,mask;
            if (!source.Load(ReadSource(picture),true)) return Invalid("Référence PNG requise, 8 ou 16 bits, 8192 px et 256 Mio au plus");
            if (camera && (source.w!=camera->w || source.h!=camera->h)) return Invalid("L’image n’a pas la taille de la photo calée");
            if (p.Has("mask") && (!mask.Load(ReadSource(p["mask"].S()),true) || mask.w!=source.w || mask.h!=source.h))
                return Invalid("Le masque doit avoir la résolution de la référence");
            auto& scene=*view->mesh;
            const float yaw=p["yaw"].F(scene.yaw), pitch=p["pitch"].F(scene.pitch), distance=p["distance"].F(scene.distance);
            TransferSettings o;
            o.camera=camera;
            o.reference=true; o.size=int(doc.Width()); o.height=int(doc.Height()); o.fov=p["fov"].F(scene.fov); o.minDot=p["minDot"].F(); o.padding=0;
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
                const size_t count=size_t(source.w)*source.h;
                if (source.deep) {
                    map.deep.assign(source.deep.get(),source.deep.get()+4*count);
                    if (mask.rgba) for (size_t i=0;i<count;++i) map.deep[4*i+3]=u16((u32(map.deep[4*i+3])*mask.Pixel(i)[0]+127)/255);
                    return TransferMaterial(low,nullptr,nullptr,maps,o);
                }
                map.rgba.assign(source.rgba.get(),source.rgba.get()+4*count);
                if (mask.rgba) for (size_t i=0;i<count;++i)
                    map.rgba[4*i+3]=u8((int(map.rgba[4*i+3])*mask.Pixel(i)[0]+127)/255);
                return TransferMaterial(low,nullptr,nullptr,maps,o);
            }).share();
            AiResult job;
            job.done=false;
            job.ended=[work]{return work.wait_for(std::chrono::seconds(0))==std::future_status::ready;};
            job.poll=[active,place,view,work,p,o,yaw,pitch,distance,version=doc.ContentVersion(),rev=scene.revision](AiResult& out) {
                if (work.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return false;
                if (view!=active() || view->mesh->revision!=rev || view->doc->ContentVersion()!=version) {
                    out=AiResult::Fail("Conflict","Le projet a changé pendant la projection"); return true;
                }
                const auto& result=work.get();
                if (!result.error.empty() || result.covered==result.missed) {
                    out=Invalid(result.error.empty()?"Aucune surface visible":result.error); return true;
                }
                Image image;
                image.w=o.size; image.h=o.height;
                const auto& projected=result.maps.front();
                image.rgba=std::shared_ptr<const u8>(projected.rgba.data(),[](const u8*){});
                if (!projected.deep.empty()) image.deep=std::shared_ptr<const u16>(projected.deep.data(),[](const u16*){});
                const Id material=place(*view,image,p["name"].S("Référence projetée"));
                if (!material) { out=AiResult::Fail("NotReady","Mémoire GPU insuffisante"); return true; }
                auto& r=out.result;
                r["material"]=material; r["visible"]=result.covered-result.missed; r["overlaps"]=result.overlaps;
                if (o.camera) { r["camera"]["view"]=p["view"]; r["camera"]["focalPx"]=o.camera->focal; return true; }
                r["camera"]["yaw"]=yaw; r["camera"]["pitch"]=pitch; r["camera"]["distance"]=distance; r["camera"]["fov"]=o.fov;
                for (auto v:{o.target.x,o.target.y,o.target.z}) r["camera"]["target"].Push(v);
                return true;
            };
            return job;
        }});

    bridge.Register({"shaderixel.paint3d_finish",
        "Finition paramétrable. En raster, réfraction de l’environnement selon thicknessCm. En path tracing, absorption par trajet dans un volume fermé. unitToCm est le nombre de cm par unité source. La diffusion utilise thicknessCm ou le masque d’épaisseur du profil actif. La force d’auto-ombrage POM agit sur la lumière principale.",
        Schema({{"preset",Enum({"standard","ice","frost","wax","resin","skin","layered_skin","organic","nacre","glass","amber"})},
                {"coat",Range("number",0,1)},{"coatRoughness",Range("number",.03,1)},
                {"anisotropy",Range("number",-.95,.95)},{"iridescence",Range("number",0,1)},
                {"filmNm",Range("number",50,2000)},{"microRelief",Range("number",0,1)},
                {"frost",Range("number",0,1)},{"selfShadow",Range("number",0,1)},{"depthOffset",T("boolean")},
                {"transmission",Range("number",0,1)},{"ior",Range("number",1,2.8)},{"absorption",T("array")},
                {"absorptionCm",Range("number",.001,1e6)},{"unitToCm",Range("number",.00001,1e5)},
                {"epidermisCm",Range("number",.0001,10)},{"dermisCm",Range("number",.001,100)},
                {"melanin",Range("number",0,1)},{"blood",Range("number",0,1)},
                {"scatter",Range("number",0,1)},{"depthCm",Range("number",.001,100000)},{"thicknessCm",Range("number",0,1e6)},
                {"tint",T("array")}}),true,{},[active](const Json& p,const std::string&) {
            auto* v=active();
            if (!v) return AiResult::Fail("NoMesh","Projet Paint 3D requis");
            auto& d=*v->doc;
            const auto& inputs=d.S().inputs;
            Json f=inputs.sources["finish"];
            if (p.Has("preset")||!f.IsObject()) {
                f=SurfaceFinish(p["preset"].S("standard"));
            }
            if (f["preset"].S()!="layered_skin" && (p.Has("blood")||p.Has("melanin")||p.Has("epidermisCm")||p.Has("dermisCm")))
                return Invalid("Sélectionnez le profil layered_skin pour les paramètres cutanés");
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
        Json schema=Schema({{"beforeMesh",T("string","Modèle avant sculpture, même ordre de faces et mêmes UV")},{"folder",T("string")},{"size",Range("integer",16,16384)},{"height",Range("integer",16,16384)}},{"folder"});
        if (transfer) schema=Schema({{"selectionMask",T("string","PNG rouge ≥ 128 pour autoriser les changements")},{"baselineFolder",T("string","Cartes initiales par rôle, format de sortie de reproject")},{"sourceFolder",T("string","Dossier des PNG slot-0.1001.baseColor.png, slot-1.1002.orm.png…")},{"emissive",T("string")},{"folder",T("string")},{"sourceMesh",T("string")},{"cage",T("string")},
            {"alignment",Enum({"file","center","fitBounds"})},{"sourceYaw",Range("number",-360,360)},
            {"shiftX",Range("number",-100,100)},{"shiftY",Range("number",-100,100)},{"shiftZ",Range("number",-100,100)},
            {"addressing",Enum({"auto","repeat","udim"})},
            {"front",Range("number",0,10)},{"back",Range("number",0,10)},{"minDot",Range("number",-1,1)},
            {"matchByName",T("boolean")},{"padding",Range("integer",0,64)},{"embedded",T("boolean")},
            {"baseColor",T("string")},{"normal",T("string")},{"normalConvention",Enum({"OpenGL","DirectX"})},
            {"orm",T("string")},{"height",T("string")},{"masks",T("string")},{"roughness",T("string")},
            {"ao",T("string")},{"metallic",T("string")}},{"folder","sourceMesh"});
        bridge.Register({transfer?"shaderixel.paint3d_reproject":"shaderixel.paint3d_analyze",
            transfer?"Transfère les PNG ou les textures GLB vers les UV actifs. front/back en unités normalisées du modèle cible. Cage optionnelle de même topologie. Contrôlez missed et overlaps avant import_maps avec maps. "
                     "Les UV répétés, les répétitions et les facteurs glTF de chaque matériau sont appliqués. addressing=udim refuse les faces à cheval sur deux tuiles."
                    :"Inspecte les UV du maillage actif à la résolution de cuisson. Écrit diagnostic.png et report.json dans un nouveau dossier.",
            schema,true,{"folder","beforeMesh","selectionMask","baselineFolder","sourceMesh","sourceFolder","emissive","cage","baseColor","normal","orm","height","masks","roughness","ao","metallic"},
            [active,transfer](const Json& p,const std::string&) {
                auto* v=active();
                if (!v) return AiResult::Fail("NoMesh","Projet Paint 3D requis");
                const auto& mesh=v->mesh->data;
                if (p.Has("selectionMask")!=p.Has("baselineFolder")) return Invalid("Associez selectionMask et baselineFolder");
                if (p.Has("normal")!=p.Has("normalConvention") && !p.Has("sourceFolder")) return Invalid("Indiquez normal et normalConvention ensemble");
                if (p.Has("orm") && (p.Has("roughness") || p.Has("ao") || p.Has("metallic"))) return Invalid("ORM ou canaux séparés");
                auto pack=std::make_shared<decalio::Package>(Utf8Path(p["folder"].S()));
                if (!pack->Begin()) return AiResult::Fail(pack->code,pack->message);
                TransferSettings o;
                o.size=p["size"].I(int(v->doc->Width()));
                // A size alone keeps the proportions of the project.
                o.height=p["height"].I(p.Has("size")?int(std::lround(double(o.size)*v->doc->Height()/v->doc->Width())):int(v->doc->Height()));
                o.front=p["front"].F(.05f); o.back=p["back"].F(.05f);
                o.minDot=p["minDot"].F(); o.padding=p["padding"].I(8); o.matchByName=p["matchByName"].B();
                if (std::max(o.size,o.height)>16384 || std::min(o.size,o.height)<16) return Invalid("Résolution de 16 à 16384 par côté");
                auto task=std::async(std::launch::async,[low=mesh,p,pack,o,transfer] {
                    MeshData high,cage;
                    Json report=Json::Object();
                    std::vector<TransferMap> maps;
                    std::vector<int> sourceTiles;
                    std::string error;
                    if (transfer) {
                        auto read=[&](const char* key,MeshData& m) {
                            if (!Utf8Path(p[key].S()).is_absolute() || !LoadMesh(p[key].S(),m,&error)) return false;
                            TransformToMeshSpace(m,low);
                            return true;
                        };
                        if (!read("sourceMesh",high) || (p.Has("cage")&&!read("cage",cage)))
                            return AiResult::Fail("FileError","Maillage ou cage invalide "+error);
                        report["alignment"]=AlignSource(high,low,p);
                        auto folder=Utf8Path(p["sourceFolder"].S());
                        if (p.Has("sourceFolder") && (!folder.is_absolute() || !std::filesystem::is_directory(folder)))
                            return Invalid("Dossier source absolu requis");
                        // Files numbered by UDIM keep that meaning. Anything else leaving 0-1 repeats, as in glTF.
                        const auto addressing=p["addressing"].S("auto");
                        const auto slots=DescribeSlots(high);
                        std::vector<bool> repeat(slots.size());
                        for (size_t i=0;i<slots.size();++i) {
                            const auto& s=slots[i];
                            const auto label="Matériau "+std::to_string(i)+(s.name.empty()?"":" ("+s.name+")")+" : ";
                            if (s.invalid) return Invalid(label+"coordonnées UV non finies");
                            if (addressing=="udim") {
                                if (s.crossing) return Invalid(label+std::to_string(s.crossing)+" faces sur "+std::to_string(s.triangles)+
                                    " à cheval sur deux tuiles UDIM. Utilisez addressing=repeat pour une texture répétée.");
                                continue;
                            }
                            bool numbered=false;
                            std::error_code ec;
                            const auto start="slot-"+std::to_string(i)+".";
                            if (addressing=="auto" && p.Has("sourceFolder")) for (auto& entry:std::filesystem::directory_iterator(folder,ec)) {
                                const auto name=PathUtf8(entry.path().filename());
                                numbered|=name.starts_with(start) && !name.starts_with(start+"1001.");
                            }
                            if (numbered && s.crossing) return Invalid(label+std::to_string(s.crossing)+" faces à cheval sur deux tuiles, avec des cartes numérotées par UDIM. "
                                "Dépliez ces faces, ou addressing=repeat pour répéter la tuile 1001.");
                            const auto* slot=i<high.materials.size()?&high.materials[i]:nullptr;
                            const bool transformed=p["embedded"].B(true) && slot && (slot->tiledBaseColor.data || slot->tiledNormal.data || slot->tiledMetalRough.data);
                            repeat[i]=!numbered && (s.outside || transformed);
                        }
                        sourceTiles=MaterialTiles(high,repeat);
                        std::set<int> keys(sourceTiles.begin(),sourceTiles.end());
                        if (keys.count(-1)) return Invalid("UV source hors de l’espace UDIM. Utilisez addressing=repeat pour une texture répétée.");
                        if (keys.empty() || keys.size()>128) return Invalid("De 1 à 128 jeux source requis, "+std::to_string(keys.size())+" trouvés");
                        const bool tiled=keys.size()>1 || *keys.begin()!=0 || p.Has("sourceFolder");
                        std::map<std::string,std::shared_ptr<TransferMap>> shared;  // materials often use the same images
                        std::map<std::string,size_t> byRole;
                        size_t decoded=0;
                        for (int tile:keys) {
                            int index=tile/1000;
                            const bool repeats=tile%1000==kRepeatTile;
                            auto prefix="slot-"+std::to_string(index)+"."+std::to_string(repeats?1001:1001+tile%1000);
                            auto* slot=size_t(index)<high.materials.size()?&high.materials[index]:nullptr;
                            std::map<std::string,PngMap> files;
                            std::map<std::string,TransferUse> uses;
                            std::set<std::string> external;
                            const bool embedded=p["embedded"].B(true) && slot;
                            if (embedded) {
                                auto take=[&](const char* role,PngMap plain,const MeshMaterialInfo::TiledMap& moved) {
                                    if (plain && !plain->empty()) files[role]=plain;
                                    else if (moved.data) { files[role]=moved.data; uses[role].scale=moved.scale; uses[role].offset=moved.offset; }
                                };
                                take("baseColor",std::make_shared<Bytes>(slot->baseColorData),slot->tiledBaseColor);
                                take("normal",slot->normalData,slot->tiledNormal);
                                take("orm",slot->metalRoughData,slot->tiledMetalRough);
                                if (slot->pbrFactors) {
                                    uses["baseColor"].gain={slot->baseColor.x,slot->baseColor.y,slot->baseColor.z,1};
                                    uses["orm"].gain={1,slot->roughness,slot->metallic,1};
                                    uses["normal"].gain={slot->normalScale,slot->normalScale,1,1};
                                }
                            }
                            for (auto role:{"baseColor","normal","orm","height","masks","roughness","ao","metallic","emissive"}) {
                                auto file=folder/(prefix+"."+role+".png");
                                if (p.Has("sourceFolder") && std::filesystem::is_regular_file(file)) {
                                    files[role]=ReadSource(PathUtf8(file));external.insert(role);
                                } else if (p.Has(role)) { files[role]=ReadSource(p[role].S());external.insert(role); }
                            }
                            if (external.count("normal") && !p.Has("normalConvention"))
                                return Invalid("Précisez normalConvention pour la carte normale de "+prefix);
                            if (files.count("ao") || files.count("roughness") || files.count("metallic")) {
                                if (external.count("orm")) return Invalid("ORM et canaux séparés dans "+prefix);
                                files.erase("orm");
                            }
                            // A material without one of the maps still has the value of its factors.
                            const bool constants=embedded && slot->pbrFactors && tiled && !p.Has("sourceFolder");
                            if (files.empty() && !constants) return Invalid("Aucune carte dans "+prefix);
                            if (constants) for (auto role:{"baseColor","normal","orm"}) files.emplace(role,nullptr);
                            if (tiled) {
                                auto& row=report["sets"][prefix];
                                if (slot) row["material"]=slot->name;
                                row["addressing"]=repeats?"repeat":"tile";
                                if (embedded && (slot->emissiveData || Length(slot->emissive)>0)) row["notTransferred"].Push("emissive");
                                if (embedded && slot->occlusionData) row["notTransferred"].Push("ao");
                            }
                            for (auto& [key,file]:files) {
                                const auto* origin=external.count(key)?"file":file?"embedded":"factor";
                                if (tiled) report["sets"][prefix][key]=origin;
                                else report["sources"][key]=p.Has(key)?p[key].S():"embedded";
                                const auto use=external.count(key)?TransferUse{}:uses[key];
                                const bool openGL=key=="normal" && (!external.count(key) || p["normalConvention"].S("OpenGL")=="OpenGL");
                                const bool unpacked=key=="orm" && file && !external.count(key) && slot && !slot->packedOcclusion && !slot->tiledPackedOcclusion;
                                const auto id=key+(openGL?"/gl":"")+(unpacked?"/mr":"")+"/"+(file?std::to_string(file->size())+"/"+
                                    std::to_string(std::hash<std::string_view>{}({reinterpret_cast<const char*>(file->data()),file->size()})):"factor");
                                auto& ready=shared[id];
                                const bool cached=bool(ready);
                                Image img;
                                if (!cached && file) {
                                    // Embedded images may be JPEG or 16 bits, files stay 8-bit PNG.
                                    if (!img.Load(file) && !external.count(key)) {
                                        int w=0,h=0;
                                        if (stbi_info_from_memory(file->data(),int(file->size()),&w,&h,&img.channels) && w>0 && h>0 && w<=8192 && h<=8192)
                                            img.rgba.reset(stbi_load_from_memory(file->data(),int(file->size()),&img.w,&img.h,&img.channels,4),stbi_image_free);
                                    }
                                    if (!img.rgba||((key=="normal"||key=="orm")&&img.channels<3))
                                        return Invalid("Image absente ou invalide pour "+prefix+" / "+key);
                                    decoded+=size_t(img.w)*img.h*4;
                                    if (decoded>1024ull*1024*1024) return Invalid("Cartes source décodées au-delà de 1 Gio. Réduisez la résolution.");
                                }
                                if (!byRole.count(key)) {
                                    byRole[key]=maps.size();
                                    maps.emplace_back().role=key;
                                }
                                auto& base=maps.at(byRole.at(key));
                                if (!cached) {
                                    ready=std::make_shared<TransferMap>();
                                    ready->role=key;ready->w=file?img.w:1;ready->h=file?img.h:1;
                                    auto& rgba=ready->rgba;
                                    if (file) rgba.assign(img.rgba.get(),img.rgba.get()+size_t(img.w)*img.h*4);
                                    else if (key=="normal") rgba={128,128,255,255};
                                    else rgba={255,255,255,255};
                                    if (openGL && file) for (size_t j=1;j<rgba.size();j+=4) rgba[j]=255-rgba[j];
                                    if (unpacked) for (size_t j=0;j<rgba.size();j+=4) rgba[j]=255;
                                }
                                // A single set in 0-1 also goes through its tile, for the factors of the material.
                                base.tiles[tile]=ready;
                                base.uses[tile]=use;
                            }
                        }
                        if (maps.empty()) return Invalid("Aucune carte source");
                        if (std::ranges::all_of(shared,[](auto& entry){return entry.first.ends_with("/factor");}))
                            return Invalid("Aucune carte dans le modèle source");
                        if (tiled) for (auto& map:maps) for (int key:keys) if (!map.tiles.count(key))
                            return Invalid(map.role+" absente pour slot "+std::to_string(key/1000)+", UDIM "+std::to_string(1001+key%1000));
                        if (!low.udims.empty() || !low.uvTiles.empty() || low.materials.size()>1)
                            report["maps"]["packedAtlas"]=true;
                    }
                    MeshData previous;
                    auto settings=o;
                    if (p.Has("beforeMesh")) {
                        if (!Utf8Path(p["beforeMesh"].S()).is_absolute() || !LoadMesh(p["beforeMesh"].S(),previous,&error))
                            return AiResult::Fail("FileError","Maillage avant sculpture illisible "+error);
                        settings.previous=&previous;
                    }
                    if (transfer) settings.tiles=&sourceTiles;
                    auto result=TransferMaterial(low,transfer?&high:nullptr,p.Has("cage")?&cage:nullptr,maps,settings);
                    if (!result.error.empty()) return Invalid(result.error);
                    report["request"]=p;
                    report["front"]=o.front; report["back"]=o.back; report["minDot"]=o.minDot;
                    report["target"]=low.name; report["targetScale"]=low.srcScale;
                    report["padding"]=o.padding; report["matchByName"]=o.matchByName; report["size"]=o.size; if (o.height!=o.size) report["height"]=o.height; report["covered"]=result.covered;
                    report["triangles"]=u64(low.indices.size()/3); report["vertices"]=u64(low.vertices.size());
                    report["coverage"]=double(result.covered)/(double(o.size)*o.height);
                    report["overlaps"]=result.overlaps; report["missed"]=result.missed;
                    // Repeated textures keep their scale: past this share, a larger atlas would keep more of their detail.
                    if (transfer) report["method"]=result.sameGeometry?"sameGeometry":"rays";
                    if (transfer) report["reducedDetail"]=result.covered?double(result.reduced)/result.covered:0.;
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
                        return stbi_write_png_to_func(append,&encoded,o.size,o.height,4,pixels.data(),4*o.size)
                            && decalio::Write(pack->scratch/file,encoded.data(),encoded.size());
                    };
                    if (settings.previous) {
                        auto& stats=report["densityChange"];
                        stats["map"]=PathUtf8(pack->dest/"density.png");
                        stats["reference"]=p["beforeMesh"];
                        stats["legend"]="Texels per file unit, after / before. Red = half, gray = same, blue = double. Magenta = degenerate.";
                        int degenerate=0,reduced=0,increased=0,stretched=0;
                        float least=INFINITY,most=0,peak=0;
                        for (u32 t=0;t<result.densityRatio.size();++t) {
                            float density=result.densityRatio[t],stretch=result.stretchRatio[t];
                            if (density<=0) {++degenerate;continue;}
                            if (density<least) {least=density;stats["minFace"]=t;}
                            if (density>most) {most=density;stats["maxFace"]=t;}
                            if (stretch>peak) {peak=stretch;stats["stretchFace"]=t;}
                            if (stretch>1.25f) ++stretched;
                            if (density<.8f) ++reduced;
                            if (density>1.2f) ++increased;
                        }
                        if (!std::isfinite(least)) return Invalid("Comparaison sans face exploitable");
                        stats["minRatio"]=least;stats["maxRatio"]=most;
                        stats["maxAnisotropy"]=peak;stats["anisotropyAbove1_25"]=stretched;
                        stats["below80Percent"]=reduced;stats["above120Percent"]=increased;
                        stats["degenerateGeometry"]=degenerate;
                        if (!save("density.png",result.density)) return AiResult::Fail("WriteFailed","density.png");
                    }
                    if (p.Has("selectionMask")) {
                        Image selection;
                        const auto folder=Utf8Path(p["baselineFolder"].S());
                        if (!folder.is_absolute() || !selection.Load(ReadSource(p["selectionMask"].S())) ||
                            selection.w!=o.size || selection.h!=o.height)
                            return Invalid("Dossier de référence absolu et masque de sélection PNG de même résolution requis");
                        auto& stats=report["local"];
                        int selected=0,misses=0,overlaps=0,background=0;
                        const int count=o.size*o.height;
                        Bytes allowed(count);
                        for (int i=0;i<count;++i) {
                            if (selection.Pixel(i)[0]<128) continue;
                            ++selected;
                            auto diag=&result.diagnostic[i*4];
                            if (diag[0]) ++misses;
                            if (diag[2]) ++overlaps;
                            if (!diag[0] && !diag[1]) ++background;
                            allowed[i]=diag[1] && !diag[0] && !diag[2];
                        }
                        if (!selected) return Invalid("Sélection vide (rouge ≥ 128)");
                        stats["selected"]=selected;stats["misses"]=misses;stats["overlaps"]=overlaps;
                        stats["background"]=background;
                        for (auto& map:result.maps) {
                            Image base;
                            auto path=PathUtf8(folder/(map.role+".png"));
                            if (!base.Load(ReadSource(path)) || base.w!=o.size || base.h!=o.height)
                                return Invalid("Carte initiale absente ou dimensions incorrectes "+path);
                            int changed=0,protectedPixels=0,outside=0;
                            for (int i=0;i<count;++i) {
                                auto dest=&map.rgba[i*4];
                                auto initial=base.Pixel(i);
                                if (!allowed[i]) {
                                    if (std::memcmp(dest,initial,4)) ++protectedPixels;
                                    std::copy_n(initial,4,dest);
                                }
                                if (std::memcmp(dest,initial,4)) {
                                    if (selection.Pixel(i)[0]<128) ++outside;
                                    ++changed;
                                }
                            }
                            auto& row=stats["maps"][map.role];
                            row["changed"]=changed;row["preventedChanges"]=protectedPixels;row["changedOutsideSelection"]=outside;
                            if (outside) return AiResult::Fail("ProtectedPixels","Modification hors sélection");
                        }
                    }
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
                job.ended=[task]{return task.wait_for(std::chrono::seconds(0))==std::future_status::ready;};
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
        "Importe des cartes en une opération : PNG 8 ou 16 bits, JPG, TGA ou BMP, ramenés à la résolution du projet (notes dans la réponse). "
        "replace=true remplace une carte déjà liée et réapplique les corrections. embedded lit les cartes GLB du slot unique, "
        "un chemin explicite est prioritaire. ORM = AO/Rugosité/Métal. Hauteur réservée au POM sans l’activer.",
        Schema({{"characterPack",T("string","Dossier du pack 4 tuiles, 1024 ou 2048 px par tuile")},
                {"characterMask",Enum({"SSS","Regions0","Regions1"})},
                {"replace", T("boolean","Remplace les cartes déjà liées par celles données ici")},
                {"packedAtlas", T("boolean","PNG déjà dans les UV compactées du projet")},{"embedded", T("boolean")}, {"emissive", T("string")}, {"publishedFolder", T("string","Dossier final indiqué dans les métadonnées après publication du lot")}, {"slot", T("string")}, {"baseColor", T("string")}, {"normal", T("string")},
                {"normalConvention", Enum({"DirectX", "OpenGL"})}, {"orm", T("string")}, {"roughness", T("string")},
                {"ao", T("string")}, {"metallic", T("string")}, {"masks", T("string")}, {"height", T("string")}}),
        true, {"characterPack","baseColor", "normal", "orm", "roughness", "ao", "metallic", "masks", "height","emissive"},
        [this, active](const Json& p, const std::string&) {
            auto* v = active();
            if (!v) return AiResult::Fail("NoMesh", "Projet Paint 3D requis");
            auto& d = *v->doc;
            auto& s = d.S();
            const auto& mesh = v->mesh->data;
            const bool characterPack=p.Has("characterPack");
            if (characterPack && (!CharacterAtlas(mesh) || !Utf8Path(p["characterPack"].S()).is_absolute()
                || p.Size()>1u+p.Has("characterMask")+p.Has("replace")))
                return Invalid("characterPack exige un atlas canonique et un chemin absolu, sans autres cartes");
            if (!characterPack && p.Has("characterMask")) return Invalid("characterPack requis");
            if ((!mesh.udims.empty() || !mesh.uvTiles.empty() || mesh.materials.size()>1) && !p["packedAtlas"].B() && !characterPack)
                return Invalid("Utilisez paint3d.reproject puis packedAtlas=true pour une cible multi-matériaux ou UDIM. "
                    "Ouvrez d’abord le modèle avec autoUv=true, puis reproject avec ce modèle en sourceMesh. paint3d.check_source décrit chaque matériau.");
            if (p["packedAtlas"].B() && (p["embedded"].B() || p.Has("slot"))) return Invalid("Un atlas projeté utilise les PNG de la cible");
            const auto* slot = mesh.materials.empty() || p["packedAtlas"].B() || characterPack ? nullptr : &mesh.materials.front();
            if (p.Has("slot") && (!slot || p["slot"].S() != slot->name)) return Invalid("Slot de matériau inconnu");
            if (p.Has("normal") != p.Has("normalConvention")) return Invalid("Indiquez normal et normalConvention ensemble");
            if (p.Has("orm") && (p.Has("roughness") || p.Has("metallic") || p.Has("ao")))
                return Invalid("ORM et ses canaux séparés sont exclusifs");
            std::map<std::string, PngMap> files;
            if (characterPack) {
                auto dir=Utf8Path(p["characterPack"].S());
                const auto mask=p["characterMask"].S("SSS");
                for (auto [role,name]:std::array<std::pair<const char*,const char*>,5>{{
                    {"baseColor","Albedo"},{"orm","ORM"},{"normal","Normal"},{"height","Height"},{"masks",mask.c_str()}}}) {
                    files[role]=CharacterAtlasMap(dir,int(d.Width()),name);
                    if (!files[role]) return Invalid(std::string("Carte canonique absente, incompatible ou trop grande : ")+name);
                }
            }
            if (p["embedded"].B()) {
                if (!slot) return Invalid("Aucun matériau embarqué");
                if (!slot->baseColorData.empty()) files["baseColor"] = std::make_shared<const Bytes>(slot->baseColorData);
                if (slot->normalData) files["normal"] = slot->normalData;
                if (slot->metalRoughData && !p.Has("orm") && !p.Has("roughness") && !p.Has("metallic") && !p.Has("ao"))
                    files[slot->packedOcclusion ? "orm" : "metalRough"] = slot->metalRoughData;
                // Separate glTF maps, when the project has the channel to receive them.
                if (slot->occlusionData && !p.Has("orm") && !p.Has("ao") && FindChannelGroup(d, Channel::Occlusion)) files["ao"] = slot->occlusionData;
                if (slot->emissiveData && FindChannelGroup(d, Channel::Emissive)) files["emissive"] = slot->emissiveData;
                if (files.empty()) return Invalid(slot->tiledBaseColor.data || slot->tiledNormal.data || slot->tiledMetalRough.data ?
                    "Cartes embarquées répétées par la matière (KHR_texture_transform). Ouvrez le modèle avec autoUv=true puis utilisez paint3d.reproject." :
                    "Aucune carte embarquée disponible");
            }
            for (const auto* role : {"baseColor", "normal", "orm", "roughness", "ao", "metallic", "masks", "height","emissive"})
                if (p.Has(role)) {
                    const auto path=Utf8Path(p[role].S());
                    std::error_code ec;
                    const bool mask=std::string_view(role)=="masks";
                    const std::streamoff limit=kSourceLimit;  // reduced to the project's size below
                    if (path.is_absolute() && std::filesystem::file_size(path,ec)>u64(limit) && !ec)
                        return AiResult::Fail(mask?"MaskPNGTooLarge":"PNGTooLarge",
                                              p[role].S()+" dépasse la limite de "+std::to_string(limit>>20)+" Mio");
                    files[role]=ReadSource(p[role].S(),limit);
                    if (!files[role]) return AiResult::Fail("FileError", std::string(role) + " : fichier absent ou illisible");
                }
            if (files.empty()) return Invalid("Choisissez au moins une carte");
            if (!p["replace"].B()) for (const auto& [role, file] : files)
                if (std::as_const(s.inputs.sources).Has(role))
                    return Invalid(role + " déjà lié. Ajoutez replace=true pour remplacer cette carte.");
            const std::string slotName = slot ? slot->name : "";
            const auto apply = [this, active, p, characterPack, slotName, uid = v->uid](const std::map<std::string, PngMap>& files, const Json& notes) {
            auto* v = active();
            if (!v || v->uid != uid) return AiResult::Fail("NoDocument", "Le projet a été fermé ou un autre onglet est devenu actif pendant la conversion");
            auto& d = *v->doc;
            auto& s = d.S();
            const bool replace = p["replace"].B();
            MaterialInputs next = s.inputs;
            // A new packed map also provides what separate maps gave before; the reverse keeps the packed map for its other channels.
            if (replace) for (const char* packed : {"orm", "metalRough"}) if (files.count(packed)) {
                const bool orm = std::string_view(packed) == "orm";
                if (!orm && next.originals.count("orm") && !next.originals.count("ao")) {  // its occlusion stays in use
                    next.originals["ao"] = next.originals["orm"];
                    const Json previous = next.sources["orm"];
                    next.sources["ao"] = previous;
                }
                for (const char* role : {"roughness", "metallic", orm ? "metalRough" : "orm"}) { next.sources.Erase(role); next.originals.erase(role); }
                if (orm) { next.sources.Erase("ao"); next.originals.erase("ao"); }
            }
            bool replaced = false;
            std::map<Channel, gpu::TexturePtr> prepared;
            for (const auto& [role, file] : files) {
                Image image;
                replaced |= std::as_const(s.inputs.sources).Has(role);
                if (!image.Load(file)) return AiResult::Fail("FileError", role + " : PNG 8 bits invalide ou absent (8192 px, 256 Mio max)");
                if (image.w != int(d.Width()) || image.h != int(d.Height()))
                    return Invalid(role + " : résolution différente du projet");
                if ((role == "normal" || role == "orm" || role == "metalRough") && image.channels < 3)
                    return Invalid(role + " : RGB requis");
                auto& meta = next.sources[role];
                meta["source"] = characterPack ? p["characterPack"].S() : p.Has(role) ? p[role].S() : "embedded";
                if (characterPack && role=="masks") meta["characterMask"]=p["characterMask"].S("SSS");
                if (p.Has(role) && p.Has("publishedFolder")) {
                    auto final=Utf8Path(p["publishedFolder"].S());
                    if (!final.is_absolute()) return Invalid("Dossier publié absolu requis");
                    meta["source"]=PathUtf8(final/Utf8Path(p[role].S()).filename());
                }
                meta["slot"] = slotName;
                if (notes.Has(role)) meta["note"] = notes[role]; else meta.Erase("note");
                meta["width"] = image.w; meta["height"] = image.h;
                meta["colorSpace"] = (role=="emissive" || role == "baseColor") ? "sRGB" : "linear";
                const bool gl = role == "normal" && !characterPack && p["normalConvention"].S("OpenGL") == "OpenGL";
                if (role == "normal") {
                    meta["input"] = gl ? "OpenGL" : "DirectX";
                    meta["output"] = "DirectX";
                }
                auto prepare = [&](Channel channel, int component) {
                    if (const auto* bound = next.material ? MaterialChannelLayer(d, next.material, channel) : nullptr) {
                        if (!replace || !bound->locked || !d.GetSurface(bound->surface)) return false;
                        replaced = true;
                    }
                    if (!FindChannelGroup(d, channel)) return false;
                    prepared[channel] = UploadMap(d, *ctx, image, component, gl);
                    return bool(prepared[channel]);
                };
                bool ok = true;
                if (role!="masks") next.originals[role]=file;
                if (role == "height") {
                    if (s.pom.heightMap && !replace) return Invalid("Une hauteur POM est déjà liée. Ajoutez replace=true pour la remplacer.");
                    replaced |= bool(s.pom.heightMap);
                } else if (role == "masks") next.masks = file;
                else if (role == "normal") ok = prepare(Channel::Normal, -1);
                else if (role == "emissive") ok = prepare(Channel::Emissive, -1);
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
            // The corrections were computed on the previous maps: switched off here, then on again from the new ones.
            std::vector<Id> corrections;
            if (replaced && !next.profile.IsObject()) {
                for (auto& mask : next.corrections) if (mask["enabled"].B(true)) {
                    corrections.push_back(mask["id"].U());
                    mask["enabled"] = false;
                }
                next.optics = nullptr;
                next.opticsFlags = 0;
                // Maps kept with corrections baked in their layer come back to their original first (paint3d.mask below).
            }
            v->history.BeginGroup();
            struct Group { History& h; ~Group() { h.EndGroup(); } } group{v->history};
            Edit change(d, v->history, "Importer des cartes PBR");
            if (!next.material && !prepared.empty()) next.material = d.NewId();
            for (auto& [channel, texture] : prepared) {
                if (const auto* bound = MaterialChannelLayer(d, next.material, channel)) {
                    d.GetSurface(bound->surface)->tex = std::move(texture);
                    d.CancelPendingClear(bound->surface);
                    d.TouchSurface(bound->surface);
                    continue;
                }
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
            std::string warning;
            for (Id id : corrections) {
                Json enable = Json::Object();
                enable["action"] = "update"; enable["id"] = id; enable["enabled"] = true;
                const auto applied = bridge.Invoke("shaderixel.paint3d_mask", enable, {}, true);
                if (!applied.errorCode.empty()) warning = "Correction " + std::to_string(id) + " désactivée : " + applied.errorMessage;
            }
            auto reply = DescribeInputs(d.S().inputs);
            if (notes.Size()) reply["notes"] = notes;
            if (!warning.empty()) reply["warning"] = warning;
            return AiResult::Ok(std::move(reply));
            };
            const int width = int(d.Width()), height = int(d.Height());
            if (std::ranges::all_of(files, [&](const auto& item) { return StoredAsIs(item.second, width, height); }))
                return apply(files, Json::Object());
            // Decoding, resizing and encoding 4K maps takes seconds: not on the interface thread.
            using Adapted = std::map<std::string, SourceMap>;
            auto task = std::make_shared<std::future<Adapted>>(std::async(std::launch::async, [files, width, height] {
                Adapted out;
                for (const auto& [role, file] : files) out[role] = AdaptSource(file, role, width, height);
                return out;
            }));
            AiResult job;
            job.done = false;
            job.ended = [task] { return !task->valid() || task->wait_for(std::chrono::seconds(0)) == std::future_status::ready; };
            job.poll = [task, apply](AiResult& out) {
                if (task->wait_for(std::chrono::seconds(0)) != std::future_status::ready) return false;
                std::map<std::string, PngMap> ready;
                Json notes = Json::Object();
                for (auto& [role, map] : task->get()) {
                    if (!map.error.empty()) { out = AiResult::Fail("FileError", role + " : " + map.error); return true; }
                    if (!map.note.empty()) notes[role] = map.note;
                    ready[role] = map.png;
                }
                out = apply(ready, notes);
                return true;
            };
            return job;
        }});

    bridge.Register({"shaderixel.paint3d_check_source",
        "Lit un modèle texturé sans l’ouvrir ni créer de projet. Pour chaque matériau : UV, faces répétées, cartes et facteurs présents. "
        "recommended indique la suite. import_maps conserve les UV, reproject demande une cible autoUv, none explique le blocage dans issues. "
        "uvSets liste les canaux UV du fichier. expected annonce les cartes attendues, une liste pour tous les matériaux ou {matériau: [cartes]} : complete et missing disent ce qui manque. "
        "Un modèle ne transporte jamais la hauteur, à fournir en fichier.",
        Schema({{"path",T("string","Modèle GLB, glTF, OBJ ou FBX, chemin absolu")},{"uvSet",Range("integer",0,7)},{"expected",Json::Object()}},{"path"}),false,{"path"},
        [](const Json& p,const std::string&) {
            const auto path=Utf8Path(p["path"].S());
            std::error_code ec;
            if (!path.is_absolute() || !std::filesystem::is_regular_file(path,ec)) return AiResult::Fail("FileError","Modèle absent ou chemin non absolu");
            static const std::set<std::string> roles{"baseColor","normal","orm","ao","emissive","height","opacity","color0"};
            const Json expected=p["expected"];
            auto known=[&](const Json& list) {
                return list.IsArray() && std::ranges::all_of(list.Elements(),[&](const Json& x){return roles.count(x.S())>0;});
            };
            bool valid=!p.Has("expected") || known(expected) || expected.IsObject();
            if (expected.IsObject()) for (const auto& item:expected.Items()) valid&=known(item.second);
            if (!valid) return AiResult::Fail("InvalidParameters","expected attend baseColor, normal, orm, ao, emissive, height, opacity ou color0");
            auto task=std::async(std::launch::async,[file=p["path"].S(),set=p["uvSet"].I(),expected] {
                MeshData mesh;
                std::string error;
                if (!LoadMesh(file,mesh,&error,set)) return AiResult::Fail("FileError","Modèle illisible "+error);
                Json r=DescribeSource(mesh);
                if (expected.IsNull()) return AiResult::Ok(r);
                r["missing"]=Json::Array();
                auto compare=[&](const std::string& slot,const Json* row,const Json& list) {
                    for (const auto& role:list.Elements()) {
                        const std::string name=role.S();
                        const auto state=row?(*row)["maps"][name].S():std::string();
                        // Height has no place in these formats, a constant factor is not a map.
                        const bool present=name=="color0"?mesh.colorComponents>=3:state=="embedded" || state=="repeated";
                        if (present) continue;
                        Json lack=Json::Object();
                        lack["material"]=slot; lack["map"]=name;
                        lack["reason"]=!row?"material absent":name=="height"?"not carried by the file":state=="factor"?"constant value only":"missing";
                        r["missing"].Push(lack);
                    }
                };
                const Json rows=std::as_const(r)["materials"];
                if (expected.IsArray()) for (const auto& row:rows.Elements()) compare(row["slot"].S(),&row,expected);
                else for (const auto& item:expected.Items()) {
                    const Json* found=nullptr;
                    for (const auto& row:rows.Elements()) if (row["slot"].S()==item.first) found=&row;
                    compare(item.first,found,item.second);
                }
                r["complete"]=std::as_const(r)["missing"].Size()==0;
                return AiResult::Ok(r);
            }).share();
            AiResult job;
            job.done=false;
            job.ended=[task]{return task.wait_for(std::chrono::seconds(0))==std::future_status::ready;};
            job.poll=[task](AiResult& out) {
                if (task.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return false;
                try { out=task.get(); }
                catch (const std::exception& e) { out=AiResult::Fail("FileError",e.what()); }
                return true;
            };
            return job;
        },{},true});
    bridge.Register({"shaderixel.paint3d_ice_validate",
        "Contrôle en lecture seule. Sans projet, vérifie le .cvmesh d’origine. project=true contrôle aussi la géométrie et les UV actifs. "
        "size lance la projection sans modifier le projet. Les conflits donnent le pixel, les faces, les îlots et l’épaisseur. "
        "Les indices du profil sont ceux du .cvmesh, avant les coutures. repairRoundoff simule la correction en mémoire.",
        Schema({{"companion",T("string")},{"project",T("boolean")},{"repairRoundoff",T("boolean")},
            {"size",Range("integer",16,4096)},{"Scale",Range("number",.001,10000)},{"spanCm",Range("number",.001,10000000)},
            {"offset",Range("integer",0,16777215)},{"limit",Range("integer",1,48)},{"assetId",T("string")}}),
        false,{"companion"},[active](const Json& p,const std::string&) {
            const bool needs=p["project"].B() || p.Has("size") || !p.Has("companion");
            auto* view=needs?active():nullptr;
            if (needs && !view) return AiResult::Fail("NoMesh","Projet Paint 3D requis pour la projection");
            const auto* mesh=view?&view->mesh->data:nullptr;
            Json r=Json::Object();
            r["valid"]=true;r["assetId"]=p["assetId"].S(mesh?mesh->name:"");
            float span=p["spanCm"].F();
            std::vector<float4> data;
            if (p.Has("companion")) {
                if (!iceqa::Companion(p["companion"].S(),mesh,data,span,r,p["repairRoundoff"].B()))
                    return AiResult::Ok(r);
                if (p.Has("spanCm") && std::abs(span-p["spanCm"].F())>.001f*span) {
                    iceqa::Error(r,"SpanMismatch","spanCm ne correspond pas au compagnon");
                    return AiResult::Ok(r);
                }
            } else {
                if (mesh->colorComponents!=4 || mesh->color0.size()!=mesh->vertices.size())
                    return AiResult::Fail("MissingMask","COLOR_0 RGBA absent. Indiquez un compagnon .cvmesh.");
                data=mesh->color0;
                r["indexBasis"]="COLOR_0"; r["spanCm"]=span;
                if (!iceqa::Validate(data,r,p["repairRoundoff"].B())) return AiResult::Ok(r);
            }
            if (mesh && !iceqa::CheckUV(*mesh,r)) return AiResult::Ok(r);
            if (span>0) {
                for (auto k:{"min","max"}) {
                    double a=std::clamp(r["channels"]["A"][k].Num(),0.,1.);
                    r["vertexThicknessCm"][k]=a*a*span*p["Scale"].Num(1);
                }
                r["alphaHalfCm"]=span*.25*p["Scale"].Num(1);
            }
            if (p.Has("size")) {
                if (!span) return Invalid("spanCm requis pour la projection de COLOR_0");
                auto& projected=r["projection"];
                projected["spanCm"]=span;
                auto bytes=RasterData(*mesh,data,p["size"].I(),projected,true,&p);
                if (!bytes) iceqa::Error(r,projected["code"].S().c_str(),projected["message"].S());
                r["requiresFirstPolicy"]=projected["conflictingTexels"].I()>0;
            }
            return AiResult::Ok(r);
        }});

    bridge.Register({"shaderixel.paint3d_ice",
        "Glace opaque qanga.ice.v1. Première utilisation : maskSource (COLOR_0, cvmesh ou masks RGBA), spanCm sauf pour cvmesh. "
        "Alpha = racine de l’épaisseur relative. Scale est uniforme. Les cartes de cuisson Paint 3D n’ont pas ce profil.",
        Schema({{"maskSource",Enum({"COLOR_0","cvmesh","masks"})},{"companion",T("string")},{"enabled",T("boolean")},
                {"overlapPolicy",Enum({"reject","first"})},{"repairRoundoff",T("boolean","Borne les seuls écarts de 1e-6 ou moins sur une copie en mémoire")},
                {"diffusionSource",Enum({"auto","ice","finish"})},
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
                    auto& validation=profile["validation"];
                    if (type == "COLOR_0") {
                        if (mesh.colorComponents!=4 || mesh.color0.size()!=mesh.vertices.size())
                            return AiResult::Fail("MissingMask","COLOR_0 RGBA absent ou incomplet. Indiquez un compagnon .cvmesh ou une carte masks RGBA.");
                        data = mesh.color0;
                        validation["indexBasis"]="COLOR_0";
                        if (!iceqa::Validate(data,validation,p["repairRoundoff"].B()))
                            return AiResult::Fail(validation["code"].S(),validation["message"].S());
                    } else {
                        float measured = 0;
                        if (!iceqa::Companion(p["companion"].S(),&mesh,data,measured,validation,p["repairRoundoff"].B()))
                            return AiResult::Fail(validation["code"].S(),validation["message"].S());
                        if (span && std::abs(span-measured)>.001f*measured) return Invalid("spanCm ne correspond pas au compagnon");
                        span = measured;
                    }
                    if (!span) return Invalid("spanCm est requis pour COLOR_0");
                    profile["constantAlpha"] = std::ranges::all_of(data,[&](float4 m){return m.w==data.front().w;});
                    next.masks = RasterData(mesh,data,int(d.Width()),profile,p["overlapPolicy"].S()=="first");
                    if (!next.masks && profile["conflictingTexels"].I() && p["overlapPolicy"].S()!="first")
                        return AiResult::Fail("UVConflict",std::to_string(profile["conflictingTexels"].I())+" texels en conflit sur "+
                            std::to_string(profile["coveredTexels"].I())+". Corrigez les UV ou choisissez overlapPolicy=first.");
                    if (!next.masks) return AiResult::Fail(profile["code"].S(),profile["message"].S());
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
            for (auto k : {"ScatterStrength","DepthCm","Scale","TransmissionTint","enabled","mipBias","diffusionSource"})
                if (p.Has(k)) ice[k] = p[k];
            if (ice["enabled"].B() && (d.S().pom.enabled || (d.pbrChannels & (1u << int(Channel::Opacity)))))
                return Invalid("Ce profil opaque requiert un projet sans découpe et sans POM actif");
            if (std::as_const(ice)["diffusionSource"].S()=="finish" && !std::as_const(next.sources)["finish"].Has("scatter"))
                return Invalid("La finition doit définir scatter avant de sélectionner finish");
            ice["sourceSize"] = d.Width();
            ice["targetSize"] = d.Width() >> ice["mipBias"].I();
            ice["allowedMips"] = int(std::log2(d.Width())) + 1 - ice["mipBias"].I();
            ice["preview"] = "opaque_ice_raster_approximation";
            Edit change(d,v->history,"Diffusion de la glace");
            d.S().inputs = std::move(next);
            change.Commit();
            Json result = DescribeInputs(d.S().inputs);
            result["ice"] = d.S().inputs.ice;
            result["effectiveDiffusion"]=iceqa::Effective(d.S().inputs);
            return AiResult::Ok(std::move(result));
        }});

    bridge.Register({"shaderixel.paint3d_mask",
        "Corrections PBR réversibles par canal du masque. delta = rugosité. baseColorDelta et emissiveDelta = trois écarts sRGB. Les autres écarts sont linéaires. "
        "Source masks linéaire de paint3d.import_maps. Relire les identifiants dans paint3d.info.",
        Schema({{"action", Enum({"add","update","delete","move"})}, {"id", Range("integer",1,1073741823)},
                {"name", T("string")}, {"channel", Enum({"r","g","b","a"})}, {"index", Range("integer",0,31)},
                {"udim",Range("integer",1001,1004)},
                {"enabled", T("boolean")}, {"invert", T("boolean")}, {"low", Range("number",0,1)}, {"high", Range("number",0,1)},
                {"opacity", Range("number",0,1)}, {"blur", Range("integer",0,64)}, {"delta", Range("number",-1,1)},
                {"baseColorDelta",T("array")},{"emissiveDelta",T("array")},{"normalStrength",Range("number",0,4)},
                {"metallicDelta",Range("number",-1,1)},{"heightDelta",Range("number",-1,1)},{"aoDelta",Range("number",-1,1)},
                {"coatDelta",Range("number",-1,1)},{"transmissionDelta",Range("number",-1,1)},{"scatterDelta",Range("number",-1,1)}}, {"action"}),
        true, {}, [this,active](const Json& p, const std::string&) {
            auto* v = active();
            if (!v) return AiResult::Fail("NoMesh", "Projet Paint 3D requis");
            auto& d = *v->doc;
            auto& inputs = d.S().inputs;
            if (p.Has("udim") && !CharacterAtlas(v->mesh->data)) return Invalid("Atlas canonique requis pour udim");
            if (!inputs.masks || inputs.profile.IsObject()) return Invalid("Carte masks libre requise");
            for (auto key:{"baseColorDelta","emissiveDelta"}) if (p.Has(key)) {
                if (!p[key].IsArray() || p[key].Size()!=3) return Invalid("Trois écarts RGB requis");
                for (auto& x:p[key].Elements()) if (x.GetType()!=Json::Type::Number || std::abs(x.F())>1)
                    return Invalid("Écart RGB hors limites");
            }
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
                for (auto key : {"name","enabled","channel","udim","delta","opacity","low","high","blur","invert","baseColorDelta","emissiveDelta","normalStrength","metallicDelta","aoDelta","heightDelta","coatDelta","transmissionDelta","scatterDelta"})
                    if (p.Has(key)) (*it)[key] = p[key];
                if ((*it)["name"].S().empty() || (*it)["low"].F() >= (*it)["high"].F(1))
                    return Invalid("Nom requis et seuil bas strictement inférieur au seuil haut");
            }
            // Metadata-only changes (in particular the three initial neutral
            // corrections) must not duplicate a 4K GPU surface in history.
            auto activeStack = [](const auto& items) {
                Json signature=Json::Array();
                for (auto mask:items) if (mask["enabled"].B(true)) {
                    bool edits=false;
                    for (auto key:{"delta","metallicDelta","aoDelta","heightDelta","coatDelta","transmissionDelta","scatterDelta"})
                        edits|=mask[key].F()!=0;
                    for (auto key:{"baseColorDelta","emissiveDelta"}) for (auto& x:mask[key].Elements()) edits|=x.F()!=0;
                    if (!edits && mask["normalStrength"].F(1)==1) continue;
                    mask.Erase("name"); signature.Push(std::move(mask));
                }
                return signature;
            };
            auto previous=activeStack(inputs.corrections), activeMasks=activeStack(masks);
            auto changes=[&](const char* key) {
                auto extract=[&](const Json& list) {
                    Json sig=Json::Array();
                    for (auto& m:list.Elements()) if (m.Has(key) && !m[key].IsNull() &&
                        (m[key].IsArray() || m[key].F()!=(std::string_view(key)=="normalStrength"?1:0))) {
                        Json item=Json::Object();
                        for (auto k:{"channel","udim","invert","low","high","blur","opacity",key}) if (m.Has(k)) item[k]=m[k];
                        sig.Push(item);
                    }
                    return sig.Dump(0);
                };
                return extract(previous)!=extract(activeMasks);
            };
            Image source;
            if (!source.Load(inputs.masks) || source.w!=int(d.Width()) || source.h!=int(d.Height()))
                return Invalid("Source de masques absente ou dimensions modifiées");
            for (auto& m:masks) if (m["channel"].S()=="a" && source.channels!=4 && source.channels!=2)
                return Invalid("La source ne possède pas de canal alpha");
            size_t count=size_t(source.w)*source.h;
            auto encode=[&](const Bytes& data)->PngMap {
                auto png=std::make_shared<Bytes>();
                auto append=[](void* dst,void* src,int n) {
                    auto& bytes=*static_cast<Bytes*>(dst);
                    bytes.insert(bytes.end(),static_cast<u8*>(src),static_cast<u8*>(src)+n);
                };
                if (!stbi_write_png_to_func(append,png.get(),source.w,source.h,4,data.data(),source.w*4) ||
                    png->size()>32u*1024*1024) return {};
                return png;
            };
            std::map<Id,gpu::TexturePtr> prepared;
            auto newHeight=d.S().pom.heightMap;
            struct Target { const char *key,*role; Channel channel; int component; };
            const Target targets[]={{"delta","roughness",Channel::Roughness,1},{"aoDelta","ao",Channel::Occlusion,0},
                {"metallicDelta","metallic",Channel::Metallic,2},{"baseColorDelta","baseColor",Channel::BaseColor,-1},
                {"emissiveDelta","emissive",Channel::Emissive,-1},{"normalStrength","normal",Channel::Normal,-1},
                {"heightDelta","height",Channel::Height,0}};
            for (auto [key,role,channel,component]:targets) {
                if (!changes(key)) continue;
                auto get=[&](const char* name)->PngMap {
                    auto pos=inputs.originals.find(name);
                    return pos==inputs.originals.end()?nullptr:pos->second;
                };
                auto original=get(role);
                if (original) component=std::min(component,0);
                else if (channel==Channel::Roughness) {
                    original=inputs.roughness;
                    if (inputs.sources.Has("roughness")) component=0;
                } else if (channel==Channel::Occlusion || channel==Channel::Metallic) {
                    original=get("orm");
                    if (!original && channel==Channel::Metallic) original=get("metalRough");
                }
                Image image;
                if (!image.Load(original) || image.w!=source.w || image.h!=source.h)
                    return Invalid(std::string("Carte d’origine requise pour ")+role);
                auto rgba=std::shared_ptr<u8>(new u8[count*4],std::default_delete<u8[]>());
                std::memcpy(rgba.get(),image.rgba.get(),count*4);
                const bool normal=channel==Channel::Normal, rgb=component<0 && !normal;
                // Keep scalar stacks in float until the final rounding, just like legacy roughness.
                std::vector<float> scalar(count,1);
                if (!normal && !rgb) for (size_t i=0;i<count;++i) scalar[i]=image.Pixel(i)[component]/255.f;
                for (auto& m:activeMasks.Elements()) {
                    if (!m.Has(key) || m[key].IsNull()) continue;
                    const auto weights=Weights(source,m);
                    if (weights.size()!=count) return Invalid("Masque invalide");
                    float delta=m[key].F();
                    float offsets[3]{};
                    if (rgb) for (int c=0;c<3;c++) offsets[c]=m[key].At(c).F();
                    for (size_t i=0;i<count;i++) {
                        if (rgb) {
                            for (int c=0;c<3;c++) rgba.get()[4*i+c]=Quantize(rgba.get()[4*i+c]/255.f+weights[i]*offsets[c]);
                        } else if (normal) scalar[i]*=1+(delta-1)*weights[i];
                        else scalar[i]=std::clamp(scalar[i]+delta*weights[i],0.f,1.f);
                    }
                }
                if (!rgb) for (size_t i=0;i<count;i++) {
                    auto* dst=rgba.get()+4*i;
                    if (normal) {
                        if (scalar[i]==1) continue;
                        const auto n=Normalize({(dst[0]-127.5f)*scalar[i],(dst[1]-127.5f)*scalar[i],dst[2]-127.5f});
                        dst[0]=Quantize(.5f+.5f*n.x);dst[1]=Quantize(.5f+.5f*n.y);dst[2]=Quantize(.5f+.5f*n.z);
                    } else dst[component]=Quantize(scalar[i]);
                }
                image.rgba=rgba;
                if (channel==Channel::Height) {
                    newHeight=encode(Bytes(rgba.get(),rgba.get()+count*4));
                    if (!newHeight) return Invalid("Échec d’encodage de hauteur");
                    continue;
                }
                auto* layer=MaterialChannelLayer(d,inputs.material,channel);
                if (!layer || !layer->locked || !d.GetSurface(layer->surface)) return Invalid("Calque source verrouillé requis");
                auto tex=UploadMap(d,*ctx,image,component,normal && std::as_const(inputs.sources)["normal"]["input"].S()=="OpenGL");
                if (!tex) return AiResult::Fail("NotReady","Mémoire vidéo insuffisante");
                prepared[layer->surface]=std::move(tex);
            }
            auto optics=inputs.optics;
            auto flags=inputs.opticsFlags;
            if (changes("coatDelta") || changes("transmissionDelta") || changes("scatterDelta")) {
                Bytes data(count*4,128);
                flags=0;
                int component=0;
                for (auto key:{"coatDelta","transmissionDelta","scatterDelta"}) {
                    std::vector<float> sum;
                    for (auto& m:activeMasks.Elements()) if (m[key].F()!=0) {
                        if (sum.empty()) sum.resize(count);
                        const auto weights=Weights(source,m);
                        if (weights.size()!=count) return Invalid("Masque optique invalide");
                        float delta=m[key].F();
                        for (size_t i=0;i<count;++i) sum[i]+=delta*weights[i];
                    }
                    if (!sum.empty()) {
                        flags|=1u<<component;
                        for (size_t i=0;i<count;++i) data[4*i+component]=u8(128+std::lround(127*std::clamp(sum[i],-1.f,1.f)));
                    }
                    ++component;
                }
                optics=flags?encode(data):nullptr;
                if (flags && !optics) return Invalid("Échec d’encodage optique");
            }
            Edit change(d,v->history,"Corrections PBR");
            if (action=="add") d.NewId();
            inputs.corrections=std::move(masks);
            inputs.optics=optics; inputs.opticsFlags=flags;
            d.S().pom.heightMap=newHeight;
            for (auto& [surface,tex]:prepared) {
                d.GetSurface(surface)->tex=std::move(tex);
                d.TouchSurface(surface);
            }
            change.Commit();
            return AiResult::Ok(DescribeInputs(inputs));
        }});

    bridge.Register({"shaderixel.paint3d_smart_material",
        "Bibliothèque de piles de remplissages et de masques. list résume les références et les sources indexées depuis zéro. describe renvoie la pile complète par nom ou preset. apply ajoute les couches en une opération annulable. save enregistre les remplissages sans pixels peints. Morphologie avec seed et frequency. Sur living_rock, growth et moisture règlent la colonisation.",
        Schema({{"action",Enum({"list","describe","apply","save"})},{"name",T("string")},{"description",T("string")},{"dna",character::DnaSchema()},
                {"seed",Range("integer",0,65535)},{"frequency",Range("number",.1,10)},
                {"growth",Range("number",0,1)},{"moisture",Range("number",0,1)}},{"action"}),
        true,{},[this,active](const Json& p,const std::string&) {
            const auto action=p["action"].S(), name=p["name"].S();
            auto* v=active();
            Json out=Json::Object();
            if (action=="list") {
                out["library"]=Json::Array();
                for (auto& m:SmartMaterials()) {
                    if (m["external"].B()) out["library"].Push(m);
                    else {
                        Json item=Json::Object();
                        for (auto k:{"name","preset","family","description"}) if (m.Has(k)) item[k]=m[k];
                        item["layerCount"]=int(m["layers"].Size());
                        out["library"].Push(item);
                    }
                }
                if (v) {
                    const auto& mesh=v->mesh->data;
                    out["vertexChannels"]=mesh.colorComponents;
                    out["parts"]=Json::Array(); out["slots"]=Json::Array();
                    for (auto& n:mesh.partNames) out["parts"].Push(n);
                    for (auto& m:mesh.materials) out["slots"].Push(m.name);
                }
                return AiResult::Ok(out);
            }
            if (action=="describe") {
                for (auto& m:SmartMaterials()) if (!name.empty() && (m["name"].S()==name || m["preset"].S()==name))
                    return AiResult::Ok(m);
                return Invalid("Matériau inconnu");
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
            for (auto& m:SmartMaterials()) if (m["name"].S()==name || m["preset"].S()==name) {
                if (m["family"].S()=="morphology" && std::max(v->doc->Width(),v->doc->Height())>16384)
                    return Invalid("Les masques morphologiques nécessitent un projet de 16384 px maximum");
                auto stack=MorphologyStack(m,p);
                if (m["family"].S()=="character") {
                    if (!Effects().Find(m["layers"].At(0)["characterEffect"].S())) return Invalid("Effet personnage introuvable");
                    if (p.Has("seed")) stack["dna"]["seed"]=p["seed"];
                    auto dna=character::MaterialParams(p["dna"]);
                    for (auto& [key,value]:dna.Items()) {
                        if (!m["dna"].Has(key) && key!="seed") return Invalid("Paramètre DNA inconnu : "+key);
                        stack["dna"][key]=value;
                    }
                }
                auto& d=*v->doc;
                if (!v->renderer.MeshPrepare(d,*ctx,*v->mesh)) return AiResult::Fail("NotReady","Maillage en préparation");
                auto first=d.S().nextId;
                ApplySmartMaterial(*v,stack);
                v->renderer.Prepare(d,*ctx);
                UpdateProjections(*v);
                UpdateSmartMasks(*v,true);
                std::set<Id> made;
                for (auto& layer:d.S().layers) if (layer.material>=first) made.insert(layer.material);
                for (auto id:made) out["materials"].Push(id);
                out["baking"]=mapsBake.running;
                out["layers"]=(int)made.size();
                return AiResult::Ok(out);
            }
            return Invalid("Matériau intelligent inconnu");
        },{},true});

    bridge.Register({"shaderixel.paint3d_generator",
        "Affecte un masque intelligent natif à un calque de remplissage. Les arêtes, creux, zones occultées et parties fines "
        "nécessitent paint3d.bake avec kind=smart_masks. Abrasion prend widthCm et unitToCm. Pour vertex, part ou slot, voir les indices de smart_material list. Les masques moss, lichen et fungi utilisent smart_masks, moisture et growth.",
        Schema({{"material", Range("integer",1,1073741823)},
                {"type", Enum({"edge","cavity","dust","gradient","occlusion","noise","thin","full","anchor","streaks","vertex","part","slot","deposit","rust","corrosion","curvature","rain","abrasion","runoff","moisture","polish","flake","weld","joint","assembly","panels","technical","pores","scales","veins","tissue","fibers","moss","lichen","fungi","semantic","functional","hatch","hatch_seam","vent","vascular","roots","ribs","eco_moss","eco_lichen","eco_fungi","membrane","tendons","shell"})},
                {"amount", Range("number",0,1)}, {"contrast", Range("number",.5,20)}, {"noise", Range("number",0,1)},
                {"detailScale", Range("number",.01,2000)}, {"detailMix",Range("number",0,1)}, {"streakLength",Range("number",1,100)},
                {"widthCm",Range("number",.0001,1e6)},{"unitToCm",Range("number",.00001,1e5)}, {"index",Range("integer",0,65535)},
                {"source",Range("integer",1,1073741823)}, {"channel",Range("integer",-1,11)}, {"anchor",Range("integer",0,3)}, {"radius",Range("number",0,64)},
                {"scale", Range("number",.01,1000)}, {"seed", Range("integer",0,65535)}, {"invert", T("boolean")},
                {"growth",Range("number",0,1)},{"moisture",Range("number",0,1)},
                {"role",T("string")},{"wearClass",Range("integer",1,5)},{"years",Range("number",0,120)},
                {"light",Range("number",0,1)},{"temperature",Range("number",-40,70)},
                {"direction", Enum({"+Y","-Y","+X","-X","+Z","-Z"})}}, {"material","type"}),
        true, {}, [this,active](const Json& p, const std::string&) {
            auto* v = active();
            if (!v) return AiResult::Fail("NoMesh", "Projet Paint 3D requis");
            auto& d = *v->doc;
            Id id = p["material"].U();
            auto* layer = AnyMaterialLayer(d,id);
            if (!layer || !layer->mask || IsFolder3D(d,id) || IsPaintLayer3D(d,id)) return Invalid("Remplissage avec masque requis");
            const char* types[] = {"edge","cavity","dust","gradient","occlusion","noise","thin","full","anchor","streaks","vertex","part","slot","deposit","rust","corrosion","curvature","rain","abrasion","runoff","moisture","polish","flake","weld","joint","assembly","panels","technical","pores","scales","veins","tissue","fibers","moss","lichen","fungi","semantic","functional","hatch","hatch_seam","vent","vascular","roots","ribs","eco_moss","eco_lichen","eco_fungi","membrane","tendons","shell"};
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
            if (type==40 && studio::Lookup(p["role"].S())<0) return Invalid("Rôle requis. Voir paint3d.semantics");
            if (type<37 && (p.Has("growth")||p.Has("moisture"))) return Invalid("Croissance réservée à moss, lichen et fungi");
            if (type>=14 && std::max(d.Width(),d.Height())>16384) return Invalid("Résolution maximale de 16384 pour ce masque");
            if ((type == 0 || type == 1 || type == 4 || type == 6 || (type>=18 && type<=20) || type==25 || type==26 || (type>=37 && type<=39)) &&
                (!mesh.maps || mesh.mapsForRevision != mesh.revision))
                return AiResult::Fail("NotReady", "Cuisez d’abord les cartes smart_masks du modèle actif");
            if (!v->renderer.MeshPrepare(d,*ctx,mesh)) return AiResult::Fail("NotReady", "Maillage en préparation");
            Json g = p;
            g.Erase("material"); g.Erase("direction");
            g["type"] = type; g["dir"] = dir;
            if (type==40 || type==41) {
                const auto& saved=std::as_const(d.S()).inputs.sources["semantics"];
                if (saved.IsObject()) for (auto k:{"fingerprint","planes","assignments","threshold"}) if (saved.Has(k)) g[k]=saved[k];
            }
            if (type>=14 && !p.Has("noise")) g["noise"]=0;
            if (type==14 && !p.Has("contrast")) g["contrast"]=1;
            const auto text = g.Dump(0);
            Edit edit(d,v->history,"Masque intelligent");
            for (auto& l : d.S().layers) if (l.material == id) l.generator = text;
            v->renderer.Prepare(d,*ctx);
            UpdateSmartMasks(*v,true);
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

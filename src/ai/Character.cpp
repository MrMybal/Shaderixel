#include "ai/Character.h"
#include "ai/CharacterPhoto.h"
#include "ai/Net.h"
#include "core/Deflate.h"
#include "doc/UnrealMaterialScript.h"
#include "mesh/Mesh.h"
#include "ui/AiSchema.h"
#include <stb_image.h>
#include <array>
#include <fstream>
#include <future>
#include <stdexcept>

namespace sx::character {
namespace fs = std::filesystem;
using namespace ai;

// Material subset of cydna::DnaDocument, without a runtime dependency on the
// binary codec. Flat names are identical to the interactive effect parameters.
constexpr struct { const char *group, *field, *param; } fields[] = {
    {"skin","melanin","melanin"},
    {"skin","hemoglobin","hemoglobin"},
    {"skin","age","age"},
    {"skin","freckles","freckles"},
    {"skin","poreScale","pore_scale"},
    {"skin","poreDepth","pore_depth"},
    {"skin","oilinessTZone","oiliness_tzone"},
    {"skin","subsurfaceWeight","subsurface_mask"},
    {"skin","baseTone","base_tone"},
    {"skin","warmSssTint","warm_sss_tint"},
    {"skin","aoTint","ao_tint"},
    {"skin","brushVariation","brush_variation"},
    {"skin","cheekBlush","cheek_blush"},
    {"skin","specularSoftness","specular_softness"},
    {"eyes","irisPrimary","primary_color"},
    {"eyes","irisSecondary","secondary_color"},
    {"eyes","limbalRing","limbal_ring"},
    {"eyes","pupilScale","pupil_scale"},
    {"eyes","scleraVeins","scleral_veins"},
};

Json MaterialParams(const Json& dna) {
    auto params=dna;
    for (auto& f:fields) {
        if (!dna[f.group].Has(f.field)) continue;
        if (dna.Has(f.param)) throw std::invalid_argument(std::string("Duplicate parameter ")+f.param);
        params[f.param]=dna[f.group][f.field];
    }
    params.Erase("skin");
    params.Erase("eyes");
    return params;
}

Json DnaSchema() {
    Json rgb = T("array","Linear RGB");
    rgb["items"] = Range("number",0,1);
    rgb["minItems"] = rgb["maxItems"] = 3;
    auto schema = Schema({
        {"melanin", Range("number",0,1)},
        {"hemoglobin", Range("number",0,1)},
        {"age", Range("number",0,1)},
        {"freckles", Range("number",0,1)},
        {"pore_scale", Range("number",.25,4)},
        {"pore_depth", Range("number",0,1)},
        {"oiliness_tzone", Range("number",0,1)},
        {"subsurface_mask", Range("number",0,1)},
        {"base_tone", rgb},
        {"warm_sss_tint", rgb},
        {"ao_tint", rgb},
        {"brush_variation", Range("number",0,1)},
        {"cheek_blush", Range("number",0,1)},
        {"specular_softness", Range("number",0,1)},
        {"primary_color", rgb},
        {"secondary_color", rgb},
        {"limbal_ring", Range("number",0,1)},
        {"pupil_scale", Range("number",.05,.9)},
        {"radial_fibers", Range("number",0,1)},
        {"scleral_veins", Range("number",0,1)},
        {"calibration_uv",T("boolean","CyDNA calibration humanoid v1, forward at U=0/1")},
        {"seed", Range("integer",0,65535)}, {"stylized",T("boolean")}});
    auto& props=schema["properties"];
    props["skin"]=Schema({{"styleMode",Range("integer",0,3)},{"stylizeBlend",Range("number",0,1)}});
    props["eyes"]=Schema({{"corneaIor",Range("number",1,3)}});
    for (auto& f:fields) props[f.group]["properties"][f.field]=props[f.param];
    for (auto group:{"skin","eyes"}) props[group]["additionalProperties"]=false;
    schema["additionalProperties"]=false;
    return schema;
}

const std::vector<Operation>& Operations() {
    static const auto list=[] {
        const auto output=T("string","New absolute output directory");
        auto resolution=T("integer","Pixels per UDIM (default 2048)");
        for (int n : {128,256,512,1024,2048,4096,8192}) resolution["enum"].Push(n);
        auto skin=Schema({{"output",output},{"resolution",resolution},{"dna",DnaSchema()},
                          {"style",Enum({"realistic","stylized"})}},{"output"});
        auto photo=Schema({{"output",output},{"photo",T("string","Projected Head PNG")},
                           {"visibility",T("string","White visible, black missing")},
                           {"modelId",T("string")},{"checkpoint",T("string")},{"endpoint",T("string")},
                           {"stylize",T("boolean")},{"dna",DnaSchema()}},{"output","photo","visibility"});
        auto pack=Schema({{"output",output},{"source",T("string","Four-tile skin pack directory")},
                          {"head",T("string","Optional photo pack")},{"eyes",T("string","Optional iris pack")},
                          {"profile",Enum({"skin_sss_wrinkles","skin_stylized"})},
                          {"unrealFolder",T("string")},{"subsurfaceProfile",T("string")}},{"output","source"});
        for (auto* schema : {&skin,&photo,&pack}) (*schema)["additionalProperties"]=false;
        return std::vector<Operation>{
            {"shaderixel.character.generate_skin","Generate all four canonical UDIMs and facial wrinkles",skin},
            {"shaderixel.character.generate_iris","Generate the 1003 eye pack",skin},
            {"shaderixel.character.delight_photo_uv","Character Photo → Canonical PBR Skin via local ComfyUI",photo},
            {"shaderixel.character.export_cychar_textures","Compose .cychar textures and a standalone Unreal material",pack}};
    }();
    return list;
}

namespace {
using uint = u32;
using std::abs;
using std::floor;
using std::cos;
using std::sin;
using std::sqrt;
using std::atan2;
using std::lerp;
float saturate(float t) { return std::clamp(t,0.f,1.f); }
float3 lerp(float3 a, float3 b, float t) { return a+(b-a)*t; }
#include "../../shaders/character.hlsli"

CharacterDNA Dna(const Json& p) {
    auto d = DefaultDNA();
    auto color = [&](const char* key, float3 fallback) {
        const auto& c=p[key];
        if (!p.Has(key)) return fallback;
        if (c.Size()!=3) throw std::runtime_error("Expected three linear RGB components");
        return float3(c.At(0).F(),c.At(1).F(),c.At(2).F());
    };
    d.melanin = p["melanin"].F(d.melanin);
    d.hemoglobin = p["hemoglobin"].F(d.hemoglobin);
    d.age = p["age"].F(d.age);
    d.freckles = p["freckles"].F(d.freckles);
    d.poreScale = p["pore_scale"].F(d.poreScale);
    d.poreDepth = p["pore_depth"].F(d.poreDepth);
    d.oil = p["oiliness_tzone"].F(d.oil);
    d.sss = p["subsurface_mask"].F(d.sss);
    d.tone = color("base_tone",d.tone);
    d.warm = color("warm_sss_tint",d.warm);
    d.ao = color("ao_tint",d.ao);
    d.brush = p["brush_variation"].F(d.brush);
    d.blush = p["cheek_blush"].F(d.blush);
    d.softness = p["specular_softness"].F(d.softness);
    d.primary = color("primary_color",d.primary);
    d.secondary = color("secondary_color",d.secondary);
    d.limbal = p["limbal_ring"].F(d.limbal);
    d.pupil = p["pupil_scale"].F(d.pupil);
    d.fibers = p["radial_fibers"].F(d.fibers);
    d.veins = p["scleral_veins"].F(d.veins);
    d.seed = p["seed"].I(d.seed);
    d.calibration = p["calibration_uv"].B();
    return d;
}

struct Map { const char* name; int channels; };
constexpr Map baseMaps[] = {{"Albedo",3},{"Normal",3},{"ORM",3},{"Roughness",1},{"Cavity",1},{"Height",1},{"SSS",1}};
constexpr Map wrinkleMaps[] = {{"Regions0",4},{"Regions1",4},
    {"CompressionNormal",3},{"CompressionCR",3},{"StretchNormal",3},{"StretchCR",3},{"CyDNARegions1",4}};
using Bytes = std::vector<u8>;
u8 Byte(float x) { return u8(saturate(x)*255.f+.5f); }
void Put(u8* p, float3 c) { p[0]=Byte(c.x); p[1]=Byte(c.y); p[2]=Byte(c.z); }
void Put(u8* p, float4 c) { p[0]=Byte(c.x); p[1]=Byte(c.y); p[2]=Byte(c.z); p[3]=Byte(c.w); }

// Encode one map at a time using Shaderixel's portable zlib. Explicit PNG
// chunks avoid relying on file extensions or an importer's default transfer.
void WritePng(const fs::path& file, Bytes& bytes, int n, int channels, bool color) {
    std::ofstream out;
    out.exceptions(std::ios::failbit|std::ios::badbit);
    out.open(file,std::ios::binary);
    out.write("\x89PNG\r\n\x1a\n",8);
    auto word=[&](u32 value) {
        for (int shift=24;shift>=0;shift-=8) out.put(char(value>>shift));
    };
    auto chunk=[&](const char* id,const Bytes& data) {
        static constexpr auto table=[] {
            std::array<u32,256> entries{};
            for (u32 i=0;i<256;++i) {
                u32 v=i;
                for (int j=0;j<8;++j) v=(v>>1)^((v&1)?0xedb88320u:0);
                entries[i]=v;
            }
            return entries;
        }();
        u32 crc=~0u;
        auto write=[&](const char* p,size_t size) {
            if (size) out.write(p,size);
            for (size_t i=0;i<size;++i) crc=table[(crc^u8(p[i]))&255]^(crc>>8);
        };
        word(u32(data.size()));
        write(id,4);
        write(reinterpret_cast<const char*>(data.data()),data.size());
        word(~crc);
    };
    chunk("IHDR",{0,0,u8(n>>8),u8(n),0,0,u8(n>>8),u8(n),8,u8(channels==1?0:channels==3?2:6),0,0,0});
    if (color) chunk("sRGB",{0});
    else chunk("gAMA",{0,1,134,160}); // 100000 = linear
    for (int y=0;y<n;++y) {
        u8* row=bytes.data()+size_t(y)*(n*channels+1);
        row[0]=1; // Sub, performed backwards in place.
        for (int x=n*channels;x>channels;--x) row[x]-=row[x-channels];
    }
    chunk("IDAT",deflate::ZlibCompress(bytes.data(),bytes.size(),1));
    chunk("IEND",{});
    out.close();
}

void PhotoDetail(CharacterSample& s, const Photo& photo, int x, int y, bool stylized) {
    const auto& rgb=photo.rgb;
    int n=photo.size;
    size_t i=(size_t(y)*n+x)*3;
    s.albedo={SrgbToLinear(rgb[i]/255.f),SrgbToLinear(rgb[i+1]/255.f),SrgbToLinear(rgb[i+2]/255.f)};
    auto luma=[&](int a,int b) {
        size_t k=(size_t(std::clamp(b,0,n-1))*n+std::clamp(a,0,n-1))*3;
        return (rgb[k]+2.f*rgb[k+1]+rgb[k+2])/1020.f;
    };
    float l=luma(x-1,y), r=luma(x+1,y), t=luma(x,y-1), b=luma(x,y+1);
    float detail=luma(x,y)-.25f*(l+r+t+b);
    float gain=stylized?.16f:1.f;
    s.height += gain*detail*.3f;
    s.slope = s.slope + float2(l-r,t-b)*(.45f*gain);
    s.rough += gain*(abs(detail)*.6f-.04f);
    s.cavity += gain*std::min(0.f,detail)*.7f;
    s.thickness *= .85f+.35f*saturate(s.albedo.x-s.albedo.z);
}

template<size_t Count,typename Render>
void RenderMaps(const fs::path& dir, int n, const Map (&maps)[Count], Render render) {
    std::array<Bytes,Count> data;
    for (size_t k=0;k<Count;++k) data[k].resize(size_t(n)*(n*maps[k].channels+1));
    {
        std::atomic<int> next{0};
        std::vector<std::jthread> workers;
        for (unsigned w=0;w<std::clamp(std::thread::hardware_concurrency(),1u,12u);++w) {
            workers.emplace_back([&] {
                for (int y=next++;y<n;y=next++) {
                    std::array<u8*,Count> pixel;
                    for (size_t k=0;k<Count;++k) pixel[k]=data[k].data()+size_t(y)*(n*maps[k].channels+1)+1;
                    for (int x=0;x<n;++x) {
                        render(pixel,x,y,(x+.5f)/n,(y+.5f)/n);
                        for (size_t k=0;k<Count;++k) pixel[k]+=maps[k].channels;
                    }
                }
            });
        }
    }
    // Keep peak memory bounded on 8K jobs.
    std::vector<std::future<void>> writers;
    for (size_t k=0;k<Count;++k) {
        writers.push_back(std::async(std::launch::async,[&,k] {
            std::string name=maps[k].name;
            WritePng(dir/(name+".png"),data[k],n,maps[k].channels,name=="Albedo");
            Bytes().swap(data[k]);
        }));
        if (writers.size()==(n>=8192?1u:4u)) {
            for (auto& f:writers) f.get();
            writers.clear();
        }
    }
    for (auto& f:writers) f.get();
}

void Generate(const fs::path& dir,int zone,int n,const CharacterDNA& dna,float blend,const Photo& photo) {
    RenderMaps(dir,n,baseMaps,[&](auto& p,int x,int y,float u,float v) {
        auto uv=ChUv(u,v,1001+zone,dna.calibration);
        auto s=ChSkin(uv.x,uv.y,1001+zone,dna,blend==1);
        if (blend>0 && blend<1) {
            auto t=ChSkin(uv.x,uv.y,1001+zone,dna,true);
            s.albedo=lerp(s.albedo,t.albedo,blend);
            s.slope=s.slope+(t.slope-s.slope)*blend;
            s.cavity=lerp(s.cavity,t.cavity,blend);
            s.height=lerp(s.height,t.height,blend);
            s.rough=lerp(s.rough,t.rough,blend);
            s.thickness=lerp(s.thickness,t.thickness,blend);
        }
        if (dna.calibration && (zone==0 || zone==2)) s.slope.x=-s.slope.x;
        if (!photo.rgb.empty()) PhotoDetail(s,photo,x,y,blend==1);
        Put(p[0],float3(LinearToSrgb(s.albedo.x),LinearToSrgb(s.albedo.y),LinearToSrgb(s.albedo.z)));
        Put(p[1],ChNormal(s.slope));
        Put(p[2],float3(s.cavity,s.rough,0));
        *p[3]=Byte(s.rough); *p[4]=Byte(s.cavity); *p[5]=Byte(s.height); *p[6]=Byte(s.thickness);
    });
    if (zone!=0) return;
    RenderMaps(dir,n,wrinkleMaps,[&](auto& p,int,int,float u,float v) {
        auto uv=ChUv(u,v,1001,dna.calibration);
        auto regions=ChRegions(uv.x,uv.y);
        Put(p[0],regions.a); Put(p[1],regions.b);
        Put(p[6],float4(regions.b.x,regions.b.y,regions.b.w,regions.b.z));
        for (int k=0;k<2;++k) {
            auto f=ChFold(uv.x,uv.y,regions,k!=0);
            if (dna.calibration) f.slope.x=-f.slope.x;
            float strength=1.f-.6f*blend;
            Put(p[2+2*k],ChNormal(f.slope*strength));
            Put(p[3+2*k],float3(1.f-.56f*f.groove*strength,.5f+(k?-.35f:.35f)*f.groove*strength,0));
        }
    });
}

void WriteText(const fs::path& path,const std::string& data) {
    std::ofstream out(path,std::ios::binary);
    out<<data;
    out.close();
    if (!out) throw std::runtime_error("Cannot write "+PathUtf8(path));
}

constexpr char format[] = "shaderixel.cychar.textures.v1";
Json ReadPack(const fs::path& dir) {
    Json pack;
    std::string text;
    auto path=dir/"textures.cychar";
    if (!dir.is_absolute() || fs::file_size(path)>1024*1024 || !ReadTextFile(PathUtf8(path),text)
        || !Json::Parse(text,pack) || pack["format"].S()!=format)
        throw std::runtime_error("Expected a Shaderixel .cychar texture pack");
    return pack;
}

// Accept only fixed canonical paths, never filenames supplied by an input manifest.
void CopyMap(const fs::path& src,const fs::path& dst,int n,Map map) {
    const auto length=fs::file_size(src);
    if (length<64 || length>320*1024*1024) throw std::runtime_error("Invalid character texture size");
    std::ifstream in(src,std::ios::binary);
    Bytes fileBytes(static_cast<size_t>(length));
    in.read(reinterpret_cast<char*>(fileBytes.data()),fileBytes.size());
    const auto* header=fileBytes.data();
    const bool color=std::string_view(map.name)=="Albedo";
    int w,h,c;
    if (!in || header[24]!=8 || !stbi_info_from_memory(header,int(fileBytes.size()),&w,&h,&c)
        || w!=n || h!=n || c!=map.channels ||
        (!color && (header[41]!=0 || header[42]!=1 || header[43]!=134 || header[44]!=160)) ||
        std::string_view(reinterpret_cast<const char*>(header+37),4)!=(color?"sRGB":"gAMA"))
        throw std::runtime_error("Incompatible character texture "+PathUtf8(src));
    std::unique_ptr<u8,decltype(&stbi_image_free)> pixels(
        stbi_load_from_memory(header,int(fileBytes.size()),&w,&h,&c,0),stbi_image_free);
    if (!pixels) throw std::runtime_error("Corrupt character texture "+PathUtf8(src));
    std::ofstream out(dst,std::ios::binary);
    out.write(reinterpret_cast<const char*>(header),fileBytes.size());
    out.close();
    if (!out) throw std::runtime_error("Cannot copy "+PathUtf8(dst));
}

void DescribeMaps(Json& tile, int zone, const fs::path& dir, int n, const fs::path& source) {
    tile["udim"]=1001+zone;
    tile["name"]=zones[zone];
    auto describe=[&](Map map) {
        std::string name=map.name;
        std::string relative=std::string(zones[zone])+"/"+name+".png";
        if (!source.empty()) CopyMap(source/relative,dir/relative,n,map);
        auto& m=tile["maps"][name];
        m["path"]=relative;
        m["format"]=map.channels==1?"R8":map.channels==3?"RGB8":"RGBA8";
        m["colorSpace"]=name=="Albedo"?"sRGB":"linear";
        if (name.ends_with("Normal")) m["convention"]="DirectX";
        if (name=="ORM") m["channels"]="occlusion,roughness,metallic";
        if (name.ends_with("CR")) m["channels"]="cavity,roughnessBias+0.5,unused";
    };
    for (auto map:baseMaps) describe(map);
    if (!zone) for (auto map:wrinkleMaps) describe(map);
}
} // namespace

Json Run(const std::string& name, const Json& args, const std::string& hubService) {
    const bool photo=name=="shaderixel.character.delight_photo_uv";
    const bool iris=name=="shaderixel.character.generate_iris";
    const bool compose=name=="shaderixel.character.export_cychar_textures";
    if (!photo && !iris && !compose && name!="shaderixel.character.generate_skin")
        throw std::runtime_error("Unknown character operation");
    auto output=Utf8Path(args["output"].S()).lexically_normal();
    if (output.filename().empty()) output=output.parent_path();
    if (!output.is_absolute() || fs::exists(output)) throw std::runtime_error("Choose a new absolute output directory");
    const auto dna=Dna(MaterialParams(args["dna"]));
    Photo input;
    if (photo) input=Delight(args,hubService);
    const auto source=Utf8Path(args["source"].S());
    const auto original=compose?ReadPack(source):Json();
    const int size=photo?input.size:compose?original["resolution"].I():args["resolution"].I(2048);
    if (size<64 || size>8192 || size%8) throw std::runtime_error("Unsupported pack resolution");
    const auto& skin=args["dna"]["skin"];
    const int mode=skin["styleMode"].I(args["dna"]["stylized"].B()?1:0);
    float blend=mode==3 ? skin["stylizeBlend"].F() : mode==0 ? 0.f : 1.f;
    if (args.Has("style")) blend=args["style"].S()=="stylized"?1.f:0.f;
    if (photo) blend=args["stylize"].B()?1.f:0.f;
    if (compose) blend=original["stylizeBlend"].F();
    const bool stylized=blend>=.5f;
    const std::string profile=args["profile"].S(stylized?"skin_stylized":"skin_sss_wrinkles");
    Json pack=Json::Object();
    pack["format"]=format;
    pack["resolution"]=size;
    pack["style"]=stylized?"stylized":"realistic";
    pack["stylizeBlend"]=blend;
    if (!photo) {
        const auto eyeSource = compose && args.Has("eyes") ? ReadPack(Utf8Path(args["eyes"].S())) : original;
        pack["corneaIor"]=compose?eyeSource["corneaIor"].F(1.376f):args["dna"]["eyes"]["corneaIor"].F(1.376f);
    }
    pack["normalConvention"]="DirectX";
    pack["uvOrigin"]="top-left";
    pack["uvLayout"]=compose ? original["uvLayout"].S("centered") :
        dna.calibration ? "cydna_calibration_humanoid_v1" : "centered";
    if (!iris) {
        pack["materialProfile"]=profile;
        pack["WrinkleRegionWeights"]=WrinkleBindings();
        pack["GpuDnaWrinkleWeights"]=WrinkleBindings(true);
    }
    const auto stage=output.parent_path()/(".sx-character-"+net::RandomToken(12));
    if (!fs::create_directories(stage)) throw std::runtime_error("Cannot create character staging directory");
    try {
        for (int zone=0;zone<4;++zone) {
            if ((iris && zone!=2) || (photo && zone!=0)) continue;
            Json tile;
            fs::create_directory(stage/zones[zone]);
            fs::path src;
            if (compose) {
                src=zone==0 && args.Has("head")?Utf8Path(args["head"].S()):
                    zone==2 && args.Has("eyes")?Utf8Path(args["eyes"].S()):source;
                const auto& meta=src==source?original:ReadPack(src);
                if (meta["resolution"].I()!=size || meta["normalConvention"].S()!="DirectX" ||
                    meta["uvLayout"].S("centered")!=pack["uvLayout"].S())
                    throw std::runtime_error("Mismatched pack resolution, UV layout or normal convention");
                tile["style"]=meta["style"];
            } else {
                Generate(stage/zones[zone],zone,size,dna,blend,input);
                tile["style"]=pack["style"];
            }
            DescribeMaps(tile,zone,stage,size,src);
            pack["tiles"].Push(std::move(tile));
        }
        if (!iris) {
            const auto folder=args["unrealFolder"].S("/Game/Shaderixel/Character");
            pack["unrealScript"]="Skin.py";
            WriteText(stage/"Skin.py",SkinMaterialScript(profile,folder,"M_Character","MI_Character",
                      args["subsurfaceProfile"].S(),true));
        }
        WriteText(stage/"textures.cychar",pack.Dump(2));
        fs::rename(stage,output);
    } catch (...) {
        std::error_code ec;
        fs::remove_all(stage,ec);
        throw;
    }
    Json reply=Json::Object();
    reply["manifest"]=PathUtf8(output/"textures.cychar");
    reply["resolution"]=size;
    reply["tiles"]=int(pack["tiles"].Size());
    if (!iris) reply["unrealScript"]=PathUtf8(output/"Skin.py");
    return reply;
}
} // namespace sx::character

#include "ui/App.h"
#include "ui/AiSchema.h"
#include "ui/DecalPackage.h"
#include "ui/SurfaceRecipes.h"
#include "mesh/HybridRecognition.h"
#include "render/MeshPaint.h"
#include <imgui_stdlib.h>
#include <stb_image.h>
#include <stb_image_write.h>
#include <future>
#include <cymcp/http.hpp>
#include <numeric>
#include <set>
#include <sstream>

namespace sx {
namespace {
using namespace ai;
using namespace studio;
AiResult Bad(const std::string& s) {return AiResult::Fail("InvalidParameters",s);}
std::string Model(const Json& p) {return "qwen3-vl:"+p["variant"].S("8b");}
std::string PngBytes(const Bitmap& b) {
    std::string data;
    auto write=[](void* target,void* bytes,int n){static_cast<std::string*>(target)->append(static_cast<char*>(bytes),n);};
    if (!stbi_write_png_to_func(write,&data,b.w,b.h,4,b.rgba.data(),b.w*4)) return {};
    return data;
}
struct TransferProgress {
    cymcp::Cancellation cancel;
    std::atomic<u64> completed=0,total=0;
};
struct VisionJob {
    std::shared_ptr<TransferProgress> progress;
    ~VisionJob() {if (progress) progress->cancel.cancel();}
    std::shared_future<AiResult> future;
    std::string action,model;
};
AiResult Ollama(std::string action,std::string model,Json request,std::string fingerprint,bool planes,std::vector<u32> visible,
                const std::shared_ptr<TransferProgress>& progress,const HybridPlan& hybrid) {
    // Only the local Ollama daemon. An offline test fixture can use its own loopback port.
    int port=11434;
    char value[16]{};
    if (auto len=GetEnvironmentVariableA("SHADERIXEL_OLLAMA_PORT",value,sizeof(value));len && len<sizeof(value)) {
        int n=std::atoi(value); if (n>=1024 && n<=65535) port=n;
    }
    const auto base="http://127.0.0.1:"+std::to_string(port)+"/api/";
    auto send=[&](const std::string& op,const Json& data,int ms) {
        cymcp::HttpRequest http;
        http.url=base+op;http.timeout=std::chrono::milliseconds(ms);
        http.headers["Content-Type"]="application/json";
        http.max_response_bytes=op=="pull"?64*1024*1024:8*1024*1024;
        if (op!="tags") {http.method="POST";http.body=data.Dump(0);}
        cymcp::HttpClient client;
        if (op!="pull") return client.perform(http,progress->cancel);
        std::string partial,last;
        auto consume=[&](std::string line) {
            if (line.empty()) return;
            Json r;
            if (Json::Parse(line,r) && r["total"].Num()>0 && r["total"].Num()<1e13) {
                progress->total=u64(r["total"].Num());
                progress->completed=u64(std::clamp(r["completed"].Num(),0.,r["total"].Num()));
            }
            last=std::move(line);
        };
        auto response=client.perform(http,progress->cancel,[&](const char* chunk,size_t n) {
            partial.append(chunk,n);
            size_t end;
            while ((end=partial.find('\n'))!=std::string::npos) {
                consume(partial.substr(0,end));partial.erase(0,end+1);
            }
            return partial.size()<1024*1024;
        });
        consume(partial);response.body=std::move(last);
        return response;
    };
    Json result=Json::Object();
    result["model"]=model;result["running"]=false;result["action"]=action;
    auto tags=[&](){
        auto r=send("tags",{},4000);
        Json body;
        if (r.status!=200 || !Json::Parse(r.body,body) || !body["models"].IsArray()) return false;
        result["installed"]=false;
        for (auto& m:body["models"].Elements()) if (m["name"].S()==model || m["model"].S()==model) {
            result["installed"]=true;result["bytes"]=m["size"];result["digest"]=m["digest"];break;
        }
        return true;
    };
    if (!tags()) return AiResult::Fail("OllamaUnavailable","Démarrez Ollama en local sur "+base);
    if (action=="check" || (action=="pull" && result["installed"].B())) return AiResult::Ok(result);
    request["model"]=model;request["stream"]=action=="pull";
    if (action=="classify" && !result["installed"].B()) return AiResult::Fail("ModelMissing","Téléchargez "+model+" depuis le panneau Vision");
    auto endpoint=action=="pull"?"pull":hybrid.context.empty()?"chat":"generate";
    auto response=send(endpoint,request,action=="pull"?3600000:240000);
    Json data;
    if (response.status!=200 || !Json::Parse(response.body,data) || data.Has("error"))
        return AiResult::Fail("OllamaError","Échec Ollama "+std::to_string(response.status)+" "+data["error"].S().substr(0,320));
    if (action=="pull") {
        if (data["status"].S()!="success" || !tags() || !result["installed"].B())
            return AiResult::Fail("DownloadIncomplete","Modèle absent après téléchargement");
        return AiResult::Ok(result);
    }
    Json proposal;
    if (!hybrid.context.empty()) {
        result["fingerprint"]=fingerprint;result["planes"]=planes;
        if (data["done_reason"].S()=="length")
            return AiResult::Fail("VisionTruncated","Réponse incomplète. Réduisez le nombre de régions.");
        auto& content=data["response"].S();
        // Keys are decimal IDs and values are enumerated names. Count separators too,
        // since a JSON DOM alone silently collapses duplicate object keys.
        if (!data["done"].B() || std::count(content.begin(),content.end(),':')!=int(hybrid.groups.Size()) ||
            !Json::Parse(content,proposal) || !ResolveHybrid(hybrid,proposal,result))
            return AiResult::Fail("VisionFormat","Groupes ou rôles hybrides invalides");
        return AiResult::Ok(result);
    }
    if (!Json::Parse(data["message"]["content"].S(),proposal) || !proposal["regions"].IsArray())
        return AiResult::Fail("VisionFormat","Réponse visuelle invalide");
    result["fingerprint"]=fingerprint; result["planes"]=planes; result["assignments"]=Json::Array();
    result["uncertain"]=Json::Array();
    std::set<u32> seen;
    for (auto& item:proposal["regions"].Elements()) {
        auto id=item["id"].Num(-1);
        auto conf=item["confidence"].Num(-1);
        int k=Lookup(item["role"].S());
        if (id<1 || id>1e8 || id!=std::floor(id) || std::ranges::find(visible,u32(id))==visible.end() ||
            !seen.insert(u32(id)).second || k<0 || k>=classicRoleCount || conf<0 || conf>1) return AiResult::Fail("VisionFormat","Région ou rôle non valide");
        Json row=Json::Object();row["id"]=id;row["role"]=roles[k].name;row["confidence"]=conf;row["source"]="qwen";
        result[(k && conf>=.6)?"assignments":"uncertain"].Push(row);
    }
    for (auto id:visible) if (!seen.count(id)) {
        Json row=Json::Object();row["id"]=id;row["role"]="unknown";row["confidence"]=0;result["uncertain"].Push(row);
    }
    return AiResult::Ok(result);
}
AiResult StartVision(VisionJob& job,DocView* view,const Json& p) {
    auto action=p["action"].S();
    bool busy=job.future.valid() && job.future.wait_for(std::chrono::seconds(0))!=std::future_status::ready;
    if (action=="cancel" && busy) job.progress->cancel.cancel();
    if (action=="poll" || action=="cancel") {
        if (!job.future.valid()) return Bad("Aucune tâche de vision");
        if (!busy) return job.future.get();
    } else {
        if (busy) return AiResult::Fail("Busy","Une tâche de vision est déjà en cours");
        std::string fingerprint;
        bool planes=p["planes"].B();
        std::vector<u32> visible;
        Json req=Json::Object();
        HybridPlan hybrid;
        if (action=="classify") {
            if (!view) return Bad("Projet Paint 3D requis");
            auto& scene=*view->mesh;
            auto layout=Partition(scene.data,scene.Forms(),planes);
            fingerprint=layout.fingerprint;
            u32 offset=p["offset"].U(),count=p["limit"].U(12);
            Json message=Json::Object();
            message["role"]="user";
            if (p["hybrid"].B()) {
                const auto& saved=std::as_const(view->doc->S()).inputs.sources["semantics"];
                if (saved["fingerprint"].S()==fingerprint) Assign(layout,saved["assignments"]);
                hybrid=PrepareHybrid(scene.data,layout,offset,count,p["context"].S("auto"));
                if (hybrid.groups.Size()==0) return Bad("Aucune région visible à analyser dans cette plage");
                // Use the Qwen image placeholders and constrain the generation from
                // its first token. Some local chat templates ignore think=false.
                std::string prompt="<|im_start|>user\n";
                for (auto& board:hybrid.boards) {
                    auto png=PngBytes(board);
                    auto encoded=net::Base64Encode(png.data(),png.size());
                    if (encoded.empty()) return Bad("Encodage des vues impossible");
                    prompt+="[img-"+std::to_string(req["images"].Size())+"]\n";
                    req["images"].Push(std::move(encoded));
                }
                hybrid.boards.clear();
                req["raw"]=true;
                req["prompt"]=prompt+HybridPrompt(hybrid)+"<|im_end|>\n<|im_start|>assistant\n";
                auto role=T("string");
                for (auto& r:roles) role["enum"].Push(r.name);
                auto format=Schema({});
                format["additionalProperties"]=false;
                for (auto& group:hybrid.groups.Elements()) {
                    auto key=std::to_string(group["id"].U());
                    format["properties"][key]=role;
                    format["required"].Push(key);
                }
                req["format"]=std::move(format);
                req["options"]["temperature"]=0;req["options"]["seed"]=42;
                req["options"]["repeat_penalty"]=1.08;
                req["options"]["num_ctx"]=hybrid.groups.Size()>8?16384:8192;
                req["options"]["num_predict"]=512;
            } else {
                for (int i=0;i<4;++i) {
                    auto img=View(scene.data,layout,i,offset,count,visible);
                    auto png=PngBytes(img);
                    auto encoded=net::Base64Encode(png.data(),png.size());
                    if (encoded.empty()) return Bad("Encodage des vues impossible");
                    message["images"].Push(encoded);
                }
                std::sort(visible.begin(),visible.end());visible.erase(std::unique(visible.begin(),visible.end()),visible.end());
                if (visible.empty()) return Bad("Aucune région visible dans cette plage");
                std::string labels;
                auto role=T("string"),identifier=T("integer");
                for (int i=0;i<classicRoleCount;++i) {
                    role["enum"].Push(roles[i].name);labels+=std::string(roles[i].name)+" ";
                }
                std::string ids;
                for (auto id:visible) {identifier["enum"].Push(id);ids+=std::to_string(id)+" ";}
                message["content"]="These four views show one asset. For each yellow numeric ID, infer its physical role using all views. IDs: "+
                    ids+". Allowed roles: "+labels+". Return JSON {regions:[{id,role,confidence}]}. Confidence from 0 to 1. Use unknown for ambiguous or hidden parts.";
                auto rows=T("array");rows["items"]=Schema({{"id",identifier},{"role",role},{"confidence",Range("number",0,1)}},{"id","role","confidence"});
                req["format"]=Schema({{"regions",rows}},{"regions"});
                req["options"]["temperature"]=0;req["options"]["num_ctx"]=8192;
                req["options"]["num_predict"]=1600;
                req["messages"].Push(std::move(message));
            }
            req["keep_alive"]="2m";req["think"]=false;
        }
        job.model=Model(p);job.action=action;
        job.progress=std::make_shared<TransferProgress>();
        job.future=std::async(std::launch::async,[progress=job.progress,action,model=job.model,req=std::move(req),fingerprint,planes,visible,hybrid=std::move(hybrid)]() mutable {
            try {
                auto result=Ollama(action,model,std::move(req),fingerprint,planes,visible,progress,hybrid);
                if (progress->cancel.cancelled()) return AiResult::Fail("Cancelled","Tâche de vision annulée");
                return result;
            }
            catch (...) {
                if (progress->cancel.cancelled()) return AiResult::Fail("Cancelled","Tâche de vision annulée");
                return AiResult::Fail("OllamaUnavailable","Vérifiez que le service local Ollama est lancé et à jour");
            }
        }).share();
    }
    Json result=Json::Object();result["running"]=true;result["action"]=job.action;result["model"]=job.model;
    result["total"]=job.progress->total.load();result["completed"]=job.progress->completed.load();
    return AiResult::Ok(result);
}

float Luma(float3 c){return .2126f*c.x+.7152f*c.y+.0722f*c.z;}
void Color(Json& v,float3 c) { v=Json::Array();for (float x:{c.x,c.y,c.z}) v.Push(std::clamp(x,0.f,1.f)); }
float3 Read(const Json& v,float3 d) {return v.Size()==3?float3{v.At(0).F(),v.At(1).F(),v.At(2).F()}:d;}
bool StyleValid(const Json& s) {
    if (!s.IsObject()) return false;
    for (auto k:{"low","high","accent"}) if (s.Has(k) && (s[k].Size()!=3 || !s[k].IsArray() ||
        !std::ranges::all_of(s[k].Elements(),[](auto& v){return v.Num(-1)>=0 && v.Num()<=1;}))) return false;
    for (auto k:{"roughness","metallic","variation","grain"}) if (s.Has(k) && (s[k].Num(-1)<0 || s[k].Num()>1)) return false;
    return (!s.Has("detailCm") || (s["detailCm"].Num()>=.001 && s["detailCm"].Num()<=1e6)) &&
        (!s.Has("pattern") || (s["pattern"].Num(-1)>=0 && s["pattern"].Num()<=15)) &&
        (!s.Has("angle") || (s["angle"].Num(-100)>=-90 && s["angle"].Num()<=90)) &&
        (!s.Has("tiles") || (s["tiles"].Num()>=1 && s["tiles"].Num()<=128));
}
AiResult Reference(const Json& paths) {
    if (!paths.IsArray() || !paths.Size() || paths.Size()>8) return Bad("Sélectionnez une à huit références");
    std::vector<float3> colors;
    float dx=0,dy=0;
    for (auto& item:paths.Elements()) {
        auto path=Utf8Path(item.S());
        if (!path.is_absolute()) return Bad("Chemin de référence absolu requis");
        std::ifstream in(path,std::ios::binary|std::ios::ate);
        if (!in || in.tellg()<16 || in.tellg()>64*1024*1024) return Bad("Référence absente ou supérieure à 64 Mo");
        std::vector<u8> bytes(size_t(in.tellg()));
        if (!in.seekg(0).read(reinterpret_cast<char*>(bytes.data()),bytes.size())) return Bad("Lecture de la référence impossible");
        int w,h,n;
        if (!stbi_info_from_memory(bytes.data(),int(bytes.size()),&w,&h,&n) || w<4 || h<4 || w>8192 || h>8192) return Bad("Dimensions de référence invalides");
        std::unique_ptr<u8,decltype(&stbi_image_free)> pixels(stbi_load_from_memory(bytes.data(),int(bytes.size()),&w,&h,&n,4),stbi_image_free);
        if (!pixels) return Bad("Décodage de la référence impossible");
        auto sample=[&](int i,int j) {
            auto p=pixels.get()+4*((j*(h-1)/127)*w+i*(w-1)/127);
            auto lin=[](u8 v){return std::pow(v/255.f,2.2f);};
            return float3{lin(p[0]),lin(p[1]),lin(p[2])};
        };
        auto before=colors.size();
        for (int j=1;j<128;++j) for (int i=1;i<128;++i) {
            if (pixels.get()[4*((j*(h-1)/127)*w+i*(w-1)/127)+3]<128) continue;
            auto c=sample(i,j);colors.push_back(c);
            dx+=std::abs(Luma(c-sample(i-1,j)));dy+=std::abs(Luma(c-sample(i,j-1)));
        }
        if (before==colors.size()) return Bad("Référence entièrement transparente");
    }
    std::sort(colors.begin(),colors.end(),[](float3 a,float3 b){return Luma(a)<Luma(b);});
    auto band=[&](int start,int end) {
        float3 c{};int n=0;
        for (size_t i=colors.size()*start/100;i<colors.size()*end/100;++i) {c=c+colors[i];++n;}
        return n?c*(1.f/n):colors[0];
    };
    float grain=std::clamp((dx+dy)*3/colors.size(),.02f,.85f);
    Json profile=Json::Object();
    Color(profile["low"],band(5,32));Color(profile["high"],band(68,95));Color(profile["accent"],band(95,100));
    profile["grain"]=grain;profile["angle"]=dx>dy?90:0;
    profile["pattern"]=std::max(dx,dy)>1.65f*std::min(dx,dy)?3:grain>.41f?10:12;
    profile["tiles"]=int(4+60*grain);profile["roughness"]=.55;profile["metallic"]=0;
    profile["variation"]=.06;
    Json result=Json::Object();result["profile"]=profile;result["images"]=u32(paths.Size());
    result["assumed"]=Json::Array();result["assumed"].Push("roughness");result["assumed"].Push("metallic");
    return AiResult::Ok(result);
}
Json BuildStack(const MeshData& m,const Json& p,const Layout* layout) {
    Json stack=Json::Object(),settings=Json::Object();
    auto mode=p["mode"].S();
    int seed=p["seed"].I(42);
    float years=p["age"].F(mode=="ecosystem"?12.f:mode=="semantic"?6.f:0.f);
    float age=1-std::exp(-years/13.f);
    float wet=p["moisture"].F(.7f),light=p["light"].F(.65f);
    const auto& profile=p["profile"];
    stack["name"]=mode;settings["mode"]=mode;settings["seed"]=seed;settings["age"]=years;
    if (profile.IsObject()) settings["profile"]=profile;
    auto low=Read(profile["low"],{.065f,.099f,.12f}),high=Read(profile["high"],{.31f,.42f,.44f});
    auto accent=Read(profile["accent"],{.56f,.29f,.07f});
    float frequency=p["frequency"].F(1);
    Json assignments=Json::Array();
    if (layout) {
        for (u32 i=0;i<layout->regions.size();++i) {
            auto& r=layout->regions[i];
            if (r.source=="review" || r.source=="qwen" || r.source=="hybrid") {
                Json row=Json::Object();row["id"]=i+1;row["role"]=roles[r.role].name;
                row["confidence"]=r.confidence;row["source"]=r.source;assignments.Push(row);
            }
        }
        auto& tag=settings["semantics"];
        tag["threshold"]=p["threshold"].F(.45f);tag["fingerprint"]=layout->fingerprint;tag["planes"]=layout->planes;tag["assignments"]=assignments;
    }
    auto layer=[&](const char* name,int type,float3 rgb,float rough,float metal,float depth,float amount,float scale,int role=0) {
        Json l=Json::Object();l["name"]=name;Color(l["color"],rgb);
        l["rough"]=rough;l["metal"]=metal;l["height"]=depth;
        auto& g=l["mask"];g["type"]=type;g["scale"]=scale*frequency;g["amount"]=amount;g["contrast"]=2;
        g["seed"]=seed;g["noise"]=0;
        if (type==40 || type==41) {
            g["assignments"]=assignments;g["planes"]=layout->planes;g["fingerprint"]=layout->fingerprint;
            g["threshold"]=p["threshold"].F(.45f);
            if (type==40) g["role"]=roles[role].name;else g["wearClass"]=role;
        }
        if (type>=48 && type<=50) {
            g["years"]=years;g["light"]=light;g["moisture"]=wet;g["temperature"]=p["temperature"].F(18);
        }
        stack["layers"].Push(l);
    };
    if (mode=="collection") {
        u32 code=seed;for (unsigned char c:m.name) code=code*16777619u^c;
        float variance=(2*(code%997)/996.f-1)*profile["variation"].F(.05f);
        float tiles=profile["tiles"].F(14);
        if (profile.Has("detailCm")) {
            double uv=0,area=0;
            for (size_t i=0;i+2<m.indices.size();i+=3) {
                auto& a=m.vertices[m.indices[i]];auto& b=m.vertices[m.indices[i+1]];auto& c=m.vertices[m.indices[i+2]];
                auto e=b.uv-a.uv,f=c.uv-a.uv;
                uv+=std::abs(e.x*f.y-e.y*f.x);area+=Length(Cross(b.pos-a.pos,c.pos-a.pos));
            }
            if (uv>0) tiles=float(std::sqrt(area/uv))*p["unitToCm"].F(100)/std::max(1e-8f,m.srcScale)/profile["detailCm"].F();
        }
        surface::Recipe recipe={"collection","Collection","studio",profile["pattern"].I(5),std::clamp(int(std::round(std::min(129.f,tiles*frequency))),1,128),
            profile["roughness"].F(.5f),profile["metallic"].F(),.85f,low,high};
        auto l=surface::Definition(recipe,int(code%4097))["layers"].At(0);
        auto& graph=l["procedural"];
        Color(graph["pbr"]["low"],low*(1+variance));Color(graph["pbr"]["high"],high*(1+variance));
        Json nodes=Json::Array();
        for (auto n:graph["nodes"].Elements()) {
            if (n["id"].S()=="structure") {n["params"]["grain"]=profile["grain"].F(.12f);n["params"]["angle"]=profile["angle"].F();}
            nodes.Push(n);
        }
        graph["nodes"]=nodes;
        stack["layers"].Push(l);settings["tiles"]=recipe.frequency;settings["assetVariation"]=variance;
    }
    if (layout) {
        std::set<int> used,wear;
        for (auto& r:layout->regions) if (r.role && r.confidence>=p["threshold"].F(.45f)) used.insert(r.role);
        for (auto k:used) {
            auto& role=roles[k];auto col=role.color;
            if (profile.IsObject() && role.metal>.15f) col=col*.4f+(role.metal>.7f?high:low)*.6f;
            layer(role.name,40,col,role.rough,role.metal,.5f,.5f,6,k);
            if (role.wear) wear.insert(role.wear);
        }
        if (years>0 && p["functional"].B(true)) {
            const char* labels[]={"","Contacts polis","Pistes de glissement","Graisse","Chaleur","Frottement"};
            float3 colors[]={{},{.27f,.26f,.22f},{.51f,.53f,.55f},{.018f,.012f,.008f},{.18f,.077f,.043f},accent};
            for (int k:wear) layer(labels[k],41,colors[k],k==4?.71f:.21f,k==3?0:.73f,.496f,.11f+.54f*age,12,k);
        }
    }
    if (mode=="hatches") {
        layer("Façade",7,low,.34f,.45f,.86f,1,1);
        layer("Trappes",42,high,.39f,.66f,.59f,.71f,3.8f);
        layer("Feuillures",43,{.014f,.02f,.023f},.56f,.28f,.29f,.52f,3.8f);
        layer("Grilles et verrous",44,{.004f,.008f,.009f},.71f,.64f,.08f,.48f,3.8f);
        settings["hatchPitch"]=3.8f*frequency;
        settings["pomScale"]=p["pomScale"].F(.034f);
    }
    if (mode=="vascular") {
        auto kind=p["network"].S("veins");
        layer("Tissu",7,Read(profile["low"],{.31f,.082f,.063f}),.51f,0,.49f,1,1);
        layer(kind.c_str(),kind=="roots"?46:kind=="ribs"?47:45,Read(profile["high"],{.093f,.016f,.038f}),.38f,0,.516f,.53f,51);
    }
    if (mode=="biomech") {
        layer("Alliage",7,low,.34f,.95f,.48f,1,1);
        layer("Membrane",51,{.29f,.059f,.064f},.42f,0,.51f,.5f,4);
        layer("Tendons",52,{.37f,.14f,.086f},.34f,0,.54f,.56f,9);
        layer("Carapace",53,{.038f,.118f,.097f},.27f,.31f,.57f,.44f,14);
        layer("Excroissances",33,{.112f,.22f,.13f},.41f,.15f,.59f,.19f,19);
    }
    if (mode=="ecosystem") layer("Substrat",7,low,.86f,0,.49f,1,1);
    if (age>0 && (mode=="collection" || mode=="hatches" || mode=="biomech")) {
        layer("Peinture dégradée",26,high,.52f,.8f,.48f,.05f+.48f*age,24);
        layer("Corrosion",19,{.24f,.071f,.026f},.83f,.07f,.53f,.025f+.49f*age*wet,17);
        layer("Dépôts",17,{.23f,.22f,.195f},.88f,0,.53f,.04f+.43f*age,10);
    }
    if (mode=="ecosystem" || (years>0 && wet>.32f && p["colonize"].B(mode!="semantic"))) {
        layer("Mousse",48,{.052f,.129f,.018f},.88f,0,.54f,.48f,8);
        layer("Lichen",49,{.28f,.31f,.084f},.79f,0,.538f,.47f,9);
        layer("Fructifications",50,{.52f,.15f,.046f},.54f,0,.58f,.52f,9);
    }
    stack["studio"]=settings;
    return stack;
}

void Finding(Json& j,const std::string& code,const std::string& advice,u32 id=0) {
    if (j["findings"].Size()>=96) {j["truncated"]=true;return;}
    Json issue=Json::Object();issue["code"]=code;issue["suggestion"]=advice;
    if (id) issue["id"]=id;
    j["findings"].Push(issue);
}
Json InspectGeometry(MeshScene& scene,Document& doc) {
    Json j=Json::Object();j["findings"]=Json::Array();
    const auto& m=scene.data;
    const auto& state=doc.S();
    u32 proxies=0;
    for (auto& name:m.partNames) if (CollisionProxy(name)) ++proxies;
    j["collisionParts"]=proxies;
    if (proxies) Finding(j,"collision_proxy","Isoler les volumes de collision avant de texturer le mesh visible");
    std::set<Id> done;
    for (auto& layer:state.layers) if (layer.material && done.insert(layer.material).second) {
        Json g;
        if (Json::Parse(layer.generator,g) && g["scale"].F()*5>doc.Width())
            Finding(j,"detail_density","Réduire scale ou augmenter la résolution",layer.material);
        if (g["type"].I()==40 && Lookup(g["role"].S())<0)
            Finding(j,"unknown_role","Réaffecter le rôle sémantique",layer.material);
    }
    const auto& meta=state.inputs.sources["studio"];
    if (meta["tiles"].F()*8>doc.Width() || meta["tiles"].I()>=128)
        Finding(j,"detail_scale","Vérifier la taille physique et la limite de 128 répétitions");
    auto& rays=scene.Rays();
    u32 checked=0;
    for (auto& d:state.decals) if (d.enabled) {
        auto axes=DecalAxes(d);
        int hit=0;
        for (int i=-1;i<=1;++i) for (int k=-1;k<=1;++k) {
            float3 p=d.center+axes.right*(i*d.width*.49f)+axes.up*(k*d.height*.49f);
            float3 n;
            if (rays.Ray(p+axes.normal*(d.depth*.5f),axes.normal*(-1.f),d.depth,nullptr,&n) && Dot(n,axes.normal)>.55f) ++hit;
        }
        if (hit<9) Finding(j,"decal_bounds","Repositionner avec decal.scatter ou réduire la taille",d.id);
        for (auto& b:state.decals) if (b.enabled && b.id<d.id && Dot(d.normal,b.normal)>.85f &&
            Length(b.center-d.center)<.35f*(std::min(d.width,d.height)+std::min(b.width,b.height))) {
            Finding(j,"decal_overlap","Écarter les décalques superposés",d.id);break;
        }
        ++checked;
    }
    j["decalsChecked"]=checked;
    j["triangles"]=u32(m.indices.size()/3);
    return j;
}
float Pixel(const gpu::Readback& rb,float2 uv,int c) {
    int x=int(std::clamp(uv.x,0.f,.999999f)*rb.width),y=int(std::clamp(uv.y,0.f,.999999f)*rb.height);
    size_t i=(size_t(y)*rb.width+x)*4+c;
    if (rb.format==gpu::Format::RGBA16F) return HalfToFloat(reinterpret_cast<const u16*>(rb.data.data())[i]);
    if (rb.format==gpu::Format::RGBA32F) return reinterpret_cast<const float*>(rb.data.data())[i];
    return rb.data[i]*(1.f/255.f);
}
Json InspectPixels(const MeshData& m,const form::Analysis& a,const gpu::Readback& rb,const gpu::Readback* metal,const Json& semantic,Json j) {
    auto luma=[&](float2 uv){return Luma({Pixel(rb,uv,0),Pixel(rb,uv,1),Pixel(rb,uv,2)});};
    auto uv=[&](u32 corner){return m.vertices[m.indices[corner]].uv;};
    std::unordered_map<u64,u32> edges;
    int pairs=0,broken=0;
    auto next=[](u32 i,int offset){return i/3*3+(i%3+offset)%3;};
    for (u32 i=0;i<a.corners.size();++i) {
        u32 k=next(i,1),u=a.corners[i],v=a.corners[k];
        if (u==v) continue;
        auto [it,added]=edges.emplace((u64(std::min(u,v))<<32)|std::max(u,v),i);
        if (added) continue;
        auto x=it->second,y=next(x,1),inside=next(x,2);
        if (a.corners[x]!=u) std::swap(x,y);
        if (Length(uv(i)-uv(x))+Length(uv(k)-uv(y))<1e-4f) continue;
        if (m.triMaterial.size()==a.patchOf.size() && m.triMaterial[x/3]!=m.triMaterial[i/3]) continue;
        auto sample=[&](u32 c,u32 b,u32 p,float t) {
            float2 mid=uv(c)*(1-t)+uv(b)*t,dir=uv(p)-mid;
            return luma(mid+dir*std::min(.2f,1.4f/(rb.width*std::max(Length(dir),1e-6f))));
        };
        float diff=0;
        for (float f:{.25f,.5f,.75f}) diff+=std::abs(sample(i,k,next(i,2),f)-sample(x,y,inside,f));
        if (diff/3>.12f) ++broken;
        ++pairs;
    }
    j["seamEdges"]=pairs;j["contrastEdges"]=broken;
    if (broken>0) Finding(j,"uv_seam","Inspecter les arêtes UV contrastées. Vérifier la marge et la projection objet.");
    float best=0;int period=0;
    for (int offset=4;offset<=64;++offset) for (int axis=0;axis<2;++axis) {
        double x=0,y=0,xx=0,yy=0,xy=0;int n=0;
        for (int i=0;i<128;i+=2) for (int k=0;k<128;k+=2) {
            float2 p{(i+.5f)/128,(k+.5f)/128},q=p+(axis?float2{offset/128.f,0}:float2{0,offset/128.f});
            if (q.x>=1 || q.y>=1 || Pixel(rb,p,3)<.8f || Pixel(rb,q,3)<.8f) continue;
            float b=luma(p),c=luma(q);
            x+=b;y+=c;xx+=b*b;yy+=c*c;xy+=b*c;++n;
        }
        if (n<128 || xx-x*x/n<.0001*n || yy-y*y/n<.0001*n) continue;
        float corr=float((xy-x*y/n)/std::sqrt((xx-x*x/n)*(yy-y*y/n)));
        if (corr>best) {best=corr;period=offset;}
    }
    j["repeatCorrelation"]=best;j["periodPx"]=period*rb.width/128;
    if (best>.94f) Finding(j,"repetition","Varier la graine et casser la répétition du motif dans le graphe");
    if (metal && !a.corners.empty()) {
        auto l=Partition(m,a,semantic["planes"].B());
        if (semantic["fingerprint"].S()==l.fingerprint && semantic.Has("assignments")) Assign(l,semantic["assignments"]);
        int checked=0;
        for (u32 i=0;i<std::min<size_t>(l.regions.size(),1024);++i) {
            auto& r=l.regions[i];
            if (r.confidence<std::max(.6f,semantic["threshold"].F()) || !r.role) continue;
            u32 k=r.first*3;
            float value=Pixel(*metal,(uv(k)+uv(k+1)+uv(k+2))*(1.f/3),0);
            if ((roles[r.role].metal>.74f && value<.18f) || (roles[r.role].metal<.1f && value>.55f))
                Finding(j,"material_role","Vérifier la métallisation pour "+std::string(roles[r.role].name),i+1);
            ++checked;
        }
        j["rolesChecked"]=checked;
    }
    j["ok"]=j["findings"].Size()==0;
    return j;
}
} // namespace

void App::RegisterSurfaceStudio() {
    using namespace ai;
    auto active=[this]()->DocView* {
        auto* v=Active();
        return v && v->mesh && v->doc->kind==1 && v->doc->Mode()==DocMode::Layers?v:nullptr;
    };
    auto job=std::make_shared<VisionJob>();
    bridge.Register({"shaderixel.paint3d_vision",
        "Qwen3-VL via Ollama local. check vérifie les poids, pull les télécharge explicitement. classify envoie quatre vues locales annotées. L’option hybrid regroupe les copies, recadre les pièces et vérifie les rôles selon le contexte. Lire poll tant que running. Vérifier assignments avant paint3d.studio.",
        Schema({{"action",Enum({"check","pull","classify","poll","cancel"})},{"variant",Enum({"2b","4b","8b","32b"})},
            {"hybrid",T("boolean","Mode hybride facultatif, désactivé par défaut")},{"context",Enum({"auto","industrial","organic","mixed"})},
            {"offset",Range("integer",0,10000000)},{"limit",Range("integer",1,24)},{"planes",T("boolean")}},{"action"}),
        true,{},[active,job](const Json& p,const std::string&) {return StartVision(*job,active(),p);},{},true});
    bridge.Register({"shaderixel.paint3d_semantic_views",
        "Exporte quatre vues sans étiquettes et leurs cartes de régions (ID = R*65536 + G*256 + B, fond 0) pour une segmentation externe. Nouveau dossier absolu requis.",
        Schema({{"folder",T("string")},{"planes",T("boolean")}},{"folder"}),true,{"folder"},
        [active](const Json& p,const std::string&) {
            auto* v=active();if (!v) return Bad("Projet Paint 3D requis");
            const auto& state=v->doc->S();
            auto& m=v->mesh->data;
            auto layout=Partition(m,v->mesh->Forms(),p["planes"].B(state.inputs.sources["semantics"]["planes"].B()));
            if (layout.regions.size()>0xffffff) return Bad("Trop de régions pour un identifiant RGB");
            decalio::Package pack(Utf8Path(p["folder"].S()));
            if (!pack.Begin()) return AiResult::Fail(pack.code,pack.message);
            auto result=Describe(layout,0,0);
            for (auto& role:roles) result["roles"].Push(role.name);
            auto write=[&](const Bitmap& pixels,std::string name) {
                auto data=PngBytes(pixels);
                return !data.empty() && decalio::Write(pack.scratch/name,data.data(),data.size());
            };
            for (int i=0;i<4;++i) {
                std::vector<u32> visible;
                Bitmap ids(0,0);
                auto img=View(m,layout,i,0,0,visible,&ids);
                auto suffix=std::to_string(i)+".png";
                if (!write(img,"view-"+suffix) || !write(ids,"ids-"+suffix))
                    return AiResult::Fail("WriteFailed","Écriture des vues impossible");
            }
            if (!decalio::WriteJson(pack.scratch/"regions.json",result)) return AiResult::Fail("WriteFailed","Écriture des régions impossible");
            if (!pack.Publish()) return AiResult::Fail(pack.code,pack.message);
            result["folder"]=PathUtf8(pack.dest);
            return AiResult::Ok(result);
        }});
    bridge.Register({"shaderixel.paint3d_semantics",
        "Identifie les composants soudés par pièce et slot, ou par plan avec planes. IDs à partir de 1. Les scores de nom et forme sont indicatifs. Renvoie aussi les corrections du projet.",
        Schema({{"offset",Range("integer",0,10000000)},{"limit",Range("integer",1,128)},{"planes",T("boolean")}}),
        false,{},[active](const Json& p,const std::string&){
            auto* v=active();if (!v) return Bad("Projet Paint 3D requis");
            const auto& state=v->doc->S();
            const auto& saved=state.inputs.sources["semantics"];
            auto layout=Partition(v->mesh->data,v->mesh->Forms(),p["planes"].B(saved["planes"].B()));
            if (layout.fingerprint==saved["fingerprint"].S()) Assign(layout,saved["assignments"]);
            auto result=Describe(layout,p["offset"].U(),p["limit"].U(64));
            for (auto& role:roles) result["roles"].Push(role.name);
            return AiResult::Ok(result);
        }});
    bridge.Register({"shaderixel.paint3d_reference",
        "Extrait un profil de collection à partir de 1 à 8 images locales. Les couleurs, le grain, la fréquence et l’orientation sont estimés. Ajustez la rugosité et le métal avant application.",
        Schema({{"images",T("array","Chemins absolus PNG ou JPEG")}},{"images"}),false,{},
        [](const Json& p,const std::string&){return Reference(p["images"]);},{},true});
    bridge.Register({"shaderixel.paint3d_studio",
        "Plan ou création des matériaux par fonction, trappes POM, réseau vasculaire, écosystème, biomécanique ou collection. age en années de 0 à 120. Fournir fingerprint avec les éventuelles corrections assignments [{id,role}]. profile vient de paint3d.reference. dryRun pour inspecter les calques.",
        Schema({{"mode",Enum({"semantic","hatches","vascular","ecosystem","biomech","collection"})},
            {"seed",Range("integer",0,65535)},{"age",Range("number",0,120)},{"moisture",Range("number",0,1)},
            {"light",Range("number",0,1)},{"temperature",Range("number",-40,70)},{"frequency",Range("number",.1,10)},
            {"threshold",Range("number",0,1)},{"planes",T("boolean")},{"assignments",T("array")},{"fingerprint",T("string")},
            {"profile",T("object")},{"unitToCm",Range("number",.0001,1e5)},{"functional",T("boolean")},
            {"network",Enum({"veins","roots","ribs"})},{"pomScale",Range("number",.001,.15)},
            {"colonize",T("boolean")},{"dryRun",T("boolean")}},{"mode"}),
        true,{},[this,active](const Json& p,const std::string&) {
            auto* v=active();if (!v) return Bad("Projet Paint 3D requis");
            auto& doc=*v->doc;auto& scene=*v->mesh;
            auto mode=p["mode"].S();
            const auto& state=std::as_const(doc.S());
            if (doc.Width()!=doc.Height() || doc.Width()>4096) return Bad("Atlas carré de 4096 px maximum");
            if (p.Has("profile") && !StyleValid(p["profile"])) return Bad("Profil de collection invalide");
            if (mode=="hatches" && (!(doc.pbrChannels&(1u<<int(PbrChannel::Height))) || state.inputs.ice["enabled"].B()))
                return Bad("Activez Hauteur et désactivez la glace avant les trappes POM");
            Layout layout;
            if (mode=="semantic") {
                const auto& saved=state.inputs.sources["semantics"];
                layout=Partition(scene.data,scene.Forms(),p["planes"].B(saved["planes"].B()));
                if (saved["fingerprint"].S()==layout.fingerprint) Assign(layout,saved["assignments"]);
                if (p.Has("assignments") && (p["fingerprint"].S()!=layout.fingerprint || !Assign(layout,p["assignments"])))
                    return Bad("Empreinte, identifiants, rôles ou confiances invalides");
            } else if (p.Has("assignments")) return Bad("Les affectations requièrent le mode semantic");
            auto stack=BuildStack(scene.data,p,mode=="semantic"?&layout:nullptr);
            if (layout.regions.size() && stack["studio"]["semantics"]["assignments"].Size()>4096)
                return Bad("Limite de 4096 affectations par projet");
            Json result=stack["studio"];result["layers"]=int(stack["layers"].Size());
            if (mode=="semantic") result["analysis"]=Describe(layout,0,24);
            if (p["dryRun"].B()) {
                result["recipe"]=stack;
                return AiResult::Ok(result);
            }
            if (!stack["layers"].Size()) return Bad("Aucun rôle reconnu. Affectez les régions avec paint3d.semantics et assignments.");
            if (!v->renderer.MeshPrepare(doc,*ctx,scene)) return AiResult::Fail("NotReady","Maillage en préparation");
            auto first=state.nextId;
            ApplySmartMaterial(*v,stack);
            v->renderer.Prepare(doc,*ctx);UpdateProjections(*v);UpdateSmartMasks(*v);
            std::set<Id> made;
            for (auto& l:doc.S().layers) if (l.material>=first) made.insert(l.material);
            for (auto id:made) result["materials"].Push(id);
            if (made.size()!=stack["layers"].Size()) return AiResult::Fail("Incomplete","Calques incomplets. Annulez le groupe et vérifiez les canaux.");
            result["baking"]=mapsBake.running;result["pomEnabled"]=doc.S().pom.enabled;
            return AiResult::Ok(result);
        }});
    bridge.Register({"shaderixel.paint3d_growth",
        "Génère un OBJ et un MTL séparés dans le repère du mesh. Racines, nervures et veines suivent la topologie. Les autres espèces poussent sur les triangles. size est normalisée, growth règle le développement.",
        Schema({{"kind",Enum({"roots","veins","ribs","crystals","coral","spines","nodules","filaments"})},
            {"count",Range("integer",1,256)},{"seed",Range("integer",0,65535)},{"size",Range("number",.001,.4)},
            {"growth",Range("number",0,1)},{"folder",T("string")},{"dryRun",T("boolean")}},{"kind"}),
        true,{"folder"},[active](const Json& p,const std::string&){
            auto* v=active();if (!v) return Bad("Projet Paint 3D requis");
            std::ofstream obj;decalio::Package pack(Utf8Path(p["folder"].S()));
            bool dry=p["dryRun"].B();
            if (!dry) {
                if (!pack.Begin()) return AiResult::Fail(pack.code,pack.message);
                obj.open(pack.scratch/"Growth.obj");obj.imbue(std::locale::classic());obj.precision(9);
                obj<<"mtllib Growth.mtl\n";
            }
            auto kind=p["kind"].S();
            auto count=Grow(v->mesh->data,v->mesh->Forms(),kind,p["seed"].U(42),p["count"].I(32),p["size"].F(.055f),p["growth"].F(1),obj);
            Json result=Json::Object();result["count"]=count;result["kind"]=kind;result["dryRun"]=dry;
            if (!count || dry) return AiResult::Ok(result);
            obj.close();
            std::string mtl="newmtl Growth\nKd "+std::string(kind=="crystals"?"0.22 0.62 0.7":kind=="coral"?"0.86 0.29 0.19":"0.32 0.11 0.064")+"\n";
            if (!obj || !decalio::Write(pack.scratch/"Growth.mtl",mtl.data(),mtl.size())) return AiResult::Fail("WriteFailed","Écriture OBJ ou MTL impossible");
            if (!pack.Publish()) return AiResult::Fail(pack.code,pack.message);
            result["mesh"]=PathUtf8(pack.dest/"Growth.obj");return AiResult::Ok(result);
        }});
    bridge.Register({"shaderixel.paint3d_review",
        "Contrôle en lecture seule de la couleur, des raccords UV, répétitions, fréquences, décalques et écarts de métallisation. Seuils indicatifs, suggestions dans findings.",
        Schema({}),false,{},[this,active](const Json&,const std::string&) {
            auto* v=active();if (!v) return Bad("Projet Paint 3D requis");
            if (mapsBake.running) return AiResult::Fail("NotReady","Attendez la cuisson des cartes");
            v->renderer.Prepare(*v->doc,*ctx);UpdateProjections(*v);UpdateSmartMasks(*v);
            auto* tex=ChannelTexture(*v,PbrChannel::BaseColor);
            if (!tex) return Bad("Canal de couleur indisponible");
            auto color=ctx->ReadbackTexture(tex);
            auto* metalTex=ChannelTexture(*v,PbrChannel::Metallic);
            auto metal=metalTex?ctx->ReadbackTexture(metalTex):nullptr;
            if (!color) return AiResult::Fail("NotReady","Lecture GPU impossible");
            auto report=InspectGeometry(*v->mesh,*v->doc);
            v->mesh->Forms();
            auto geometry=std::make_shared<MeshData>(v->mesh->data);
            auto forms=v->mesh->forms;
            const auto& state=v->doc->S();
            AiResult job;job.done=false;
            job.poll=[color,metal,geometry,forms,report,semantic=state.inputs.sources["semantics"]](AiResult& result) {
                if (!color->ready || (metal && !metal->ready)) return false;
                for (auto& rb:{color,metal}) if (rb) {
                    int stride=rb->format==gpu::Format::RGBA16F?8:rb->format==gpu::Format::RGBA32F?16:rb->format==gpu::Format::RGBA8?4:0;
                    if (!stride || !rb->width || !rb->height || rb->data.size()!=size_t(rb->width)*rb->height*stride) {
                        result=AiResult::Fail("CaptureFailed","Format de lecture GPU invalide");return true;
                    }
                }
                result=AiResult::Ok(InspectPixels(*geometry,*forms,*color,metal.get(),semantic,report));return true;
            };
            return job;
        }});
}

void App::DrawSurfaceStudio(DocView& view) {
    if (!ImGui::TreeNode("Atelier de surfaces")) return;
    ImGui::PushID("SurfaceStudio");
    static Json vision,parts,profile,review,corrections,plan;
    static const Document* current=nullptr;
    static AiResult pending;
    static int variant=2,mode=0,seed=42,kind=0,sign=0,qty=4,network=0,offset=0;
    static float years=6,temperature=18,wet=.7f,light=.65f,frequency=1,depth=.034f,size=.062f,threshold=.45f;
    static bool planes=false,colonize=true,wear=true;
    static std::string folder,label,viewsFolder;
    static std::vector<std::string> paths;
    if (current!=view.doc.get()) {
        current=view.doc.get();parts={};corrections={};plan={};review={};offset=0;
        planes=std::as_const(view.doc->S()).inputs.sources["semantics"]["planes"].B();
    }
    auto run=[&](const char* op,const Json& q) {
        auto result=bridge.Invoke(op,q,{},true);
        if (!result.errorCode.empty()) Status(result.errorMessage);
        return result;
    };
    if (vision["running"].B()) {
        Json q=Json::Object();q["action"]="poll";auto r=run("paint3d.vision",q);
        vision=r.result;
        if (!r.errorCode.empty()) vision["message"]=r.errorMessage;
    }
    if (!pending.done && pending.poll) {
        AiResult result;
        if (pending.poll(result)) {
            pending={};review=result.result;
            if (!result.errorCode.empty()) Status(result.errorMessage);
        }
    }
    ImGui::SliderInt("Graine",&seed,0,65535);
    ImGui::SliderFloat("Âge (ans)",&years,0,120,"%.1f");
    ImGui::SliderFloat("Fréquence",&frequency,.1f,5.f,"%.2f");
    ImGui::SliderFloat("Humidité",&wet,0,1);
    ImGui::SliderFloat("Lumière",&light,0,1);
    ImGui::SliderFloat("Température",&temperature,-40,70,"%.1f");
    auto page=[&]() {
        Json q=Json::Object();q["planes"]=planes;q["offset"]=offset;q["limit"]=12;
        auto next=run("paint3d.semantics",q).result;
        if (next["fingerprint"].S()!=parts["fingerprint"].S()) corrections=Json::Array();
        parts=std::move(next);
    };
    if (ImGui::TreeNode("Pièces et vision locale")) {
        if (ImGui::Checkbox("Séparer par plans",&planes)) {offset=0;page();}
        if (ImGui::Button("Identifier les pièces")) {offset=0;page();}
        if (offset>0 && ImGui::Button("Page précédente")) {offset=std::max(0,offset-12);page();}
        if (offset+12<parts["total"].I() && ImGui::Button("Page suivante")) {offset+=12;page();}
        ImGui::TextWrapped("Qwen3-VL facultatif. Lancez Ollama sur cette machine. Le téléchargement reste dans le stockage Ollama.");
        ImGui::BeginDisabled(vision["running"].B());
        const char* models[]={"2b","4b","8b","32b"};
        if (ImGui::Combo("Modèle",&variant,"2B  ~1.9 Go\0" "4B  ~3.3 Go\0" "8B  ~6.2 Go\0" "32B  ~21 Go\0")) vision=Json::Object();
        static bool hybrid=false;
        static int context=0;
        const char* contexts[]={"auto","industrial","organic","mixed"};
        if (ImGui::Checkbox("Reconnaissance hybride",&hybrid)) vision=Json::Object();
        if (hybrid && ImGui::Combo("Contexte",&context,"Automatique\0Industriel\0Organique\0Mixte\0")) vision=Json::Object();
        auto request=[&](const char* action) {
            Json q=Json::Object();q["action"]=action;q["variant"]=models[variant];q["planes"]=planes;q["offset"]=offset;
            if (hybrid && std::string_view(action)=="classify") {q["hybrid"]=true;q["context"]=contexts[context];}
            auto r=run("paint3d.vision",q);vision=r.result;
            if (!r.errorCode.empty()) vision["message"]=r.errorMessage;
        };
        if (ImGui::Button("Vérifier Ollama")) request("check");
        if (ImGui::Button("Télécharger Qwen3-VL")) request("pull");
        if (ImGui::Button(hybrid?"Analyser les pièces et les détails":"Analyser quatre vues")) {page();request("classify");}
        ImGui::EndDisabled();
        if (vision["running"].B()) {
            if (vision["total"].Num()>0) ImGui::ProgressBar(vision["completed"].F()/vision["total"].F());
            else ImGui::TextDisabled("Opération en cours…");
            if (ImGui::Button("Annuler l’opération")) request("cancel");
        }
        if (vision.Has("message")) ImGui::TextWrapped("%s",vision["message"].S().c_str());
        if (vision.Has("installed")) ImGui::TextUnformatted(vision["installed"].B()?"Modèle disponible":"Modèle absent");
        if (vision.Has("assignments") && vision["fingerprint"].S()==parts["fingerprint"].S()) {
            ImGui::Text("%d suggestions, %d incertaines",int(vision["assignments"].Size()),int(vision["uncertain"].Size()));
            if (vision["hybrid"].B() && ImGui::TreeNode("Détail des décisions")) {
                ImGui::TextUnformatted(vision["context"].S().c_str());
                for (auto& g:vision["groups"].Elements()) {
                    std::string ids;
                    for (auto& member:g["members"].Elements()) ids+=(ids.empty()?"":", ")+std::to_string(member.U());
                    ImGui::TextWrapped("%s  •  %s  •  Qwen %s  →  %s  (%s)",ids.c_str(),g["shape"].S().c_str(),
                        g["visualRole"].S().c_str(),g["role"].S().c_str(),g["reason"].S().c_str());
                }
                ImGui::TreePop();
            }
            if (vision["assignments"].Size() && ImGui::Button("Reprendre les suggestions")) {
                Json updated=Json::Array();
                for (auto& old:corrections.Elements()) {
                    auto& proposals=vision["assignments"].Elements();
                    if (old["source"].S().empty() || std::ranges::none_of(proposals,[&](auto& r){return r["id"].U()==old["id"].U();})) updated.Push(old);
                }
                for (auto& suggestion:vision["assignments"].Elements())
                    if (std::ranges::none_of(updated.Elements(),[&](auto& r){return r["id"].U()==suggestion["id"].U();})) updated.Push(suggestion);
                corrections=std::move(updated);
            }
        }
        if (corrections.Size() && ImGui::Button("Effacer les corrections en attente")) corrections=Json::Array();
        if (ImGui::TreeNode("Segmentation externe")) {
            ImGui::InputText("Nouveau dossier",&viewsFolder);
            if (ImGui::Button("Exporter les vues et les identifiants")) {
                Json q=Json::Object();q["folder"]=viewsFolder;q["planes"]=planes;
                auto result=run("paint3d.semantic_views",q);
                if (result.errorCode.empty()) Status(result.result["folder"].S());
            }
            ImGui::TreePop();
        }
        for (auto& row:parts["regions"].Elements()) {
            int id=row["id"].I();std::string selected=row["role"].S();
            float confidence=row["confidence"].F();
            for (auto& item:corrections.Elements()) if (item["id"].I()==id) {
                selected=item["role"].S();confidence=item["confidence"].F(1);
            }
            ImGui::PushID(id);
            ImGui::TextWrapped("%d  %s  (%.0f%%)",id,row["name"].S().c_str(),confidence*100);
            if (ImGui::BeginCombo("Rôle",selected.c_str())) {
                for (auto& role:roles) if (ImGui::Selectable(role.name,selected==role.name)) {
                    Json next=Json::Array();
                    for (auto& item:corrections.Elements()) if (item["id"].I()!=id) next.Push(item);
                    Json change=Json::Object();change["id"]=id;change["role"]=role.name;
                    next.Push(change);corrections=next;
                }
                ImGui::EndCombo();
            }
            ImGui::PopID();
        }
        ImGui::TreePop();
    }
    if (ImGui::TreeNode("Références et collection")) {
        if (paths.size()<8 && ImGui::Button("Ajouter une référence")) {
            auto path=platform::OpenFileDialog(hwnd,L"Images\0*.jpg;*.jpeg;*.png\0");
            if (!path.empty()) paths.push_back(path);
        }
        for (auto& path:paths) ImGui::TextWrapped("%s",path.c_str());
        if (!paths.empty() && ImGui::Button("Extraire la palette")) {
            Json q=Json::Object();for (auto& path:paths) q["images"].Push(path);
            auto result=run("paint3d.reference",q);
            if (result.errorCode.empty()) {profile=result.result["profile"];mode=5;}
        }
        if (ImGui::Button("Effacer les références")) {paths.clear();profile=Json::Object();}
        if (profile.Size()) {
            for (auto key:{"low","high","accent"}) {
                auto c=Read(profile[key],{});
                float rgb[]={c.x,c.y,c.z};
                if (ImGui::ColorEdit3(key,rgb)) Color(profile[key],{rgb[0],rgb[1],rgb[2]});
            }
            for (auto key:{"metallic","roughness","variation"}) {
                float x=profile[key].F();
                if (ImGui::SliderFloat(key,&x,0,1)) profile[key]=x;
            }
            float cm=std::as_const(profile)["detailCm"].F();
            if (ImGui::InputFloat("Détail (cm)",&cm,.1f,1.f)) {
                if (cm>0) profile["detailCm"]=std::clamp(cm,.001f,1e6f);
                else profile.Erase("detailCm");
            }
        }
        ImGui::TreePop();
    }
    const char* modes[]={"semantic","hatches","vascular","ecosystem","biomech","collection"};
    ImGui::Combo("Traitement",&mode,"Fonction des pièces\0Découpes POM\0Réseaux ramifiés\0Écosystème\0Biomécanique\0Collection\0");
    if (mode==0) {
        ImGui::SliderFloat("Seuil de confiance",&threshold,0,1);
        ImGui::Checkbox("Usure fonctionnelle",&wear);
    } else if (mode!=3) ImGui::Checkbox("Colonisation avec l’âge",&colonize);
    if (mode==1) ImGui::SliderFloat("Profondeur POM",&depth,.001f,.15f);
    if (mode==2) ImGui::Combo("Réseau",&network,"Veines\0Racines\0Nervures\0");
    bool dry=ImGui::Button("Simuler les calques");
    if (ImGui::Button("Appliquer les matériaux") || dry) {
        Json q=Json::Object();q["mode"]=modes[mode];q["seed"]=seed;q["age"]=years;q["moisture"]=wet;q["light"]=light;
        q["temperature"]=temperature;q["frequency"]=frequency;q["dryRun"]=dry;q["threshold"]=threshold;
        q["network"]=network==0?"veins":network==1?"roots":"ribs";q["pomScale"]=depth;
        q["functional"]=wear;q["colonize"]=mode!=0 && colonize;
        if (profile.Size()) q["profile"]=profile;
        if (!mode) {
            q["planes"]=planes;
            if (corrections.Size()) {q["assignments"]=corrections;q["fingerprint"]=parts["fingerprint"];}
        }
        auto r=run("paint3d.studio",q);plan=r.result;
    }
    if (plan.Has("layers")) ImGui::Text("%d calques",plan["layers"].I());
    for (auto& layer:plan["recipe"]["layers"].Elements()) ImGui::BulletText("%s",layer["name"].S().c_str());
    if (ImGui::TreeNode("Marquages industriels")) {
        ImGui::Combo("Type",&sign,"Numéro de série\0Avertissement\0Flèche\0Code technique\0");
        ImGui::InputText("Texte ASCII",&label);
        ImGui::SliderInt("Quantité",&qty,1,32);
        if (ImGui::Button("Placer les marquages")) {
            Json q=Json::Object();q["sign"]=sign==0?"serial":sign==1?"warning":sign==2?"arrow":"code";
            q["text"]=label;q["seed"]=seed;q["count"]=qty;
            auto r=run("decal.scatter",q);
            if (r.errorCode.empty()) Status(std::to_string(r.result["count"].I())+" marquages posés");
        }
        ImGui::TreePop();
    }
    if (ImGui::TreeNode("Croissance géométrique")) {
        const char* kinds[]={"roots","veins","ribs","crystals","coral","spines","nodules","filaments"};
        ImGui::Combo("Espèce",&kind,"Racines\0Veines\0Nervures\0Cristaux\0Coraux\0Épines\0Excroissances\0Filaments\0");
        ImGui::SliderFloat("Taille",&size,.002f,.4f);
        ImGui::InputText("Nouveau dossier",&folder);
        if (ImGui::Button("Exporter la croissance")) {
            Json q=Json::Object();q["kind"]=kinds[kind];q["seed"]=seed;q["size"]=size;q["folder"]=folder;
            auto r=run("paint3d.growth",q);
            if (r.errorCode.empty()) Status(r.result["mesh"].S("Aucun emplacement"));
        }
        ImGui::TreePop();
    }
    if (pending.done && ImGui::Button("Contrôler la qualité")) pending=run("paint3d.review",Json::Object());
    if (review.Has("ok")) ImGui::Text("%d points à vérifier",int(review["findings"].Size()));
    for (auto& item:review["findings"].Elements()) ImGui::TextWrapped("%s",item["suggestion"].S().c_str());
    ImGui::PopID();ImGui::TreePop();
}
} // namespace sx

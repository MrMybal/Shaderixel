#include "mesh/IceData.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <numeric>
#include <unordered_map>

namespace sx::iceqa {
namespace {
std::string Exact(float value) {
    if (!std::isfinite(value)) return std::isnan(value)?"NaN":value>0?"+Infinity":"-Infinity";
    char s[48];
    std::snprintf(s,sizeof(s),"%.17g",double(value));
    return s;
}
}
bool Error(Json& result,const char* code,const std::string& reason) {
    result["valid"]=false;
    result["code"]=code;
    result["message"]=reason;
    return false;
}

// Stable change detector. This is not a cryptographic signature.
std::string Fingerprint(const void* ptr,size_t count) {
    auto p=static_cast<const u8*>(ptr);
    u64 h=14695981039346656037ull;
    for (size_t i=0;i<count;++i) h=(h^p[i])*1099511628211ull;
    char text[32];
    std::snprintf(text,sizeof(text),"fnv1a64:%016llx",static_cast<unsigned long long>(h));
    return text;
}

bool Validate(std::vector<float4>& values,Json& r,bool repair) {
    if (values.empty()) return Error(r,"MissingMask","Masque RGBA vide");
    static constexpr const char* names[]={"curvature","normalZ","height","thicknessRoot"};
    int invalid=0, fixable=0, nonfinite=0;
    std::string first,hard,notFinite;
    r["valueFingerprint"]=Fingerprint(values.data(),values.size()*sizeof(float4));
    r["vertices"]=u32(values.size());
    r["tolerance"]=repair?Tolerance:0.;
    r["roundoffLimit"]=Tolerance;
    r["repairRoundoff"]=repair;
    for (int k=0;k<4;++k) {
        const std::string channel(1,"RGBA"[k]);
        auto& stats=r["channels"][channel];
        stats["name"]=names[k];
        int bad=0,rounded=0,nonfiniteCount=0;
        float lo=INFINITY,hi=-INFINITY;
        for (u32 j=0;j<values.size();++j) {
            float value=values[j][k];
            const bool finite=std::isfinite(value);
            if (finite) {
                lo=std::min(lo,value); hi=std::max(hi,value);
                if (value>=0 && value<=1) continue;
            }
            const bool rounding=finite && value>=-Tolerance && value<=1.+Tolerance;
            if (bad==0) {
                stats["firstVertex"]=j;
                stats["firstValue"]=Exact(value);
                if (finite) stats["firstNumber"]=value;
            }
            if (first.empty() || (!finite && notFinite.empty()) || (!rounding && finite && hard.empty())) {
                std::string label=channel+" ("+names[k]+"), sommet "+std::to_string(j)+", valeur "+Exact(value);
                if (first.empty()) first=label;
                if (!finite) notFinite=label;
                else if (!rounding) hard=label;
            }
            ++bad;
            if (rounding) ++rounded;
            if (!finite) ++nonfiniteCount;
        }
        if (std::isfinite(lo)) { stats["min"]=lo; stats["max"]=hi; }
        stats["invalid"]=bad; stats["roundoff"]=rounded; stats["nonFinite"]=nonfiniteCount;
        invalid+=bad;fixable+=rounded;nonfinite+=nonfiniteCount;
    }
    r["invalid"]=invalid; r["roundoff"]=fixable; r["nonFinite"]=nonfinite;
    r["repaired"]=0;
    const auto prefix=r["file"].S("COLOR_0")+" — ";
    if (nonfinite) return Error(r,"MaskNonFinite",prefix+notFinite);
    if (invalid!=fixable) return Error(r,"MaskOutOfRange",prefix+hard+" hors de [0,1] au-delà de 1e-6");
    if (invalid && !repair) return Error(r,"MaskRoundoff",prefix+first+" hors de [0,1]. repairRoundoff=true borne uniquement les écarts ≤ 1e-6 en mémoire.");
    if (invalid) {
        for (auto& v:values) for (int i=0;i<4;i++) v[i]=std::clamp(v[i],0.f,1.f);
        r["repaired"]=invalid;
        r["correctedFingerprint"]=Fingerprint(values.data(),values.size()*sizeof(float4));
    }
    r["valid"]=true;
    return true;
}

bool Companion(const std::string& path,const MeshData* mesh,std::vector<float4>& values,float& span,Json& r,bool repair) {
    r["file"]=path; r["indexBasis"]="cvmesh"; r["unit"]="cm";r["geometryChecked"]=false;
    auto file=Utf8Path(path);
    if (!file.is_absolute() || file.extension()!=".cvmesh") return Error(r,"CompanionPath","Chemin .cvmesh absolu requis");
    std::ifstream input(file,std::ios::binary|std::ios::ate);
    if (!input) return Error(r,"CompanionMissing","Compagnon illisible "+path);
    const auto length=input.tellg();
    input.seekg(0);
    u32 header[4];
    if (!input.read(reinterpret_cast<char*>(header),sizeof(header)) || header[0]!=0x135295e ||
        !header[1] || !header[2] || header[3]) return Error(r,"CompanionHeader","En-tête CV2 invalide "+path);
    if (header[1]>8000000 || header[2]>16000000 || length<std::streamoff(16ull+40ull*header[1]+12ull*header[2]))
        return Error(r,"CompanionSize","Compagnon incomplet ou trop grand "+path);
    if (mesh && (header[1]>mesh->vertices.size() || size_t(header[2])*3!=mesh->indices.size()))
        return Error(r,"MeshMismatch","Nombre de sommets ou de triangles incompatible "+path);
    std::vector<float3> positions(header[1]);
    std::vector<float4> data(header[1]);
    std::vector<u32> indices(size_t(header[2])*3);
    auto read=[&](auto& vec) {return bool(input.read(reinterpret_cast<char*>(vec.data()),vec.size()*sizeof(vec[0])));};
    if (!read(positions) || !input.seekg(positions.size()*sizeof(float3),std::ios::cur) || !read(data) || !read(indices))
        return Error(r,"CompanionSize","Compagnon tronqué "+path);
    r["positionFingerprint"]=Fingerprint(positions.data(),positions.size()*sizeof(float3));
    r["topologyFingerprint"]=Fingerprint(indices.data(),indices.size()*sizeof(u32));
    r["triangles"]=header[2];
    float3 lo=positions[0],hi=lo;
    for (u32 i=0;i<positions.size();++i) {
        auto p=positions[i];
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z))
            return Error(r,"PositionNonFinite","Position non finie au sommet "+std::to_string(i));
        lo={std::min(lo.x,p.x),std::min(lo.y,p.y),std::min(lo.z,p.z)};
        hi={std::max(hi.x,p.x),std::max(hi.y,p.y),std::max(hi.z,p.z)};
    }
    for (auto j:indices) if (j>=header[1]) return Error(r,"CompanionIndex","Indice de sommet invalide "+std::to_string(j));
    span=std::max({hi.x-lo.x,hi.y-lo.y,hi.z-lo.z});
    if (!(span>0) || !std::isfinite(span)) return Error(r,"InvalidSpan","Dimensions CV2 invalides");
    r["spanCm"]=span;
    if (!Validate(data,r,repair)) return false;
    if (!mesh) return true;
    const float tolerance=std::max(1e-4f,span*1e-6f);
    r["geometryToleranceCm"]=tolerance;
    std::multimap<float,u32> order;
    for (u32 j=0;j<positions.size();++j) order.emplace(positions[j].x,j);
    std::vector<u32> original;
    original.reserve(mesh->vertices.size());values.reserve(mesh->vertices.size());
    for (const auto& vertex:mesh->vertices) {
        const auto g=vertex.pos*(100.f/mesh->srcScale)+mesh->srcCenter*100.f;
        const float3 p{g.x,g.z,g.y};
        u32 found=header[1];
        for (auto it=order.lower_bound(p.x-tolerance);it!=order.end() && it->first<=p.x+tolerance;++it) {
            if (Length(positions[it->second]-p)>tolerance) continue;
            if (found!=header[1]) return Error(r,"MeshMismatch","Correspondance ambiguë au sommet GLB "+std::to_string(original.size()));
            found=it->second;
        }
        if (found==header[1]) return Error(r,"MeshMismatch","Sommet GLB absent du compagnon "+std::to_string(original.size()));
        original.push_back(found);values.push_back(data[found]);
    }
    auto faces=[&](const std::vector<u32>& list,bool convert) {
        std::vector<std::array<u32,3>> result;
        result.reserve(list.size()/3);
        for (size_t j=0;j<list.size();j+=3) {
            std::array<u32,3> tri={list[j],list[j+1],list[j+2]};
            if (convert) for (auto& i:tri) i=original[i];
            std::sort(tri.begin(),tri.end());result.push_back(tri);
        }
        std::sort(result.begin(),result.end());
        return result;
    };
    if (faces(indices,false)!=faces(mesh->indices,true)) return Error(r,"MeshMismatch","Triangles différents "+path);
    r["geometryChecked"]=true;
    return true;
}

bool CheckUV(const MeshData& mesh,Json& r) {
    if (!mesh.hasUvs) return Error(r,"MissingUV","UV0 absent");
    for (size_t j=0;j<mesh.indices.size();++j) {
        const auto i=mesh.indices[j];
        auto uv=mesh.vertices[i].uv;
        if (!(uv.x>=-1e-5f && uv.x<=1.00001f && uv.y>=-1e-5f && uv.y<=1.00001f)) {
            r["uvVertex"]=i;r["uvTriangle"]=u32(j/3);
            r["uv"].Push(Exact(uv.x));r["uv"].Push(Exact(uv.y));
            return Error(r,"UVOutOfRange","UV0 hors domaine au sommet "+std::to_string(i)+", face "+std::to_string(j/3));
        }
    }
    return true;
}

// Triangle components connected by shared indexed UV edges. Seams remain separate.
std::vector<u32> Islands(const MeshData& mesh) {
    std::vector<u32> parent(mesh.indices.size()/3);
    std::iota(parent.begin(),parent.end(),0u);
    std::unordered_map<u64,u32> edges;
    auto root=[&](u32 x) {
        while (parent[x]!=x) {parent[x]=parent[parent[x]];x=parent[x];}
        return x;
    };
    for (u32 i=0;i<parent.size();++i) {
        for (int k=0;k<3;++k) {
            u32 a=mesh.indices[3*i+k],b=mesh.indices[3*i+(k+1)%3];
            if (a>b) std::swap(a,b);
            auto [it,added]=edges.emplace((u64(a)<<32)|b,i);
            if (!added) {
                u32 x=root(it->second),y=root(i);
                parent[std::max(x,y)]=std::min(x,y);
            }
        }
    }
    for (auto& p:parent) p=root(p);
    return parent;
}
} // namespace sx::iceqa

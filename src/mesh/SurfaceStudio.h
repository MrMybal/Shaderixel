#pragma once
#include "mesh/SurfaceAnalysis.h"
#include "core/Json.h"
#include <array>
#include <string_view>

namespace sx::studio {
// Numeric IDs are stable across document saves, GPU masks and model answers.
struct Role { const char *name,*terms; float3 color; float rough,metal; int wear; };
extern const std::vector<Role> roles;
inline constexpr int classicRoleCount=17;
int Lookup(const std::string& name);
bool CollisionProxy(std::string_view name);
struct Region {
    u32 part=0,slot=0,first=0,count=0;
    float area=0,low=1e9f,high=-1e9f;
    float3 lo{1e9f,1e9f,1e9f},hi{-1e9f,-1e9f,-1e9f},axis;
    int role=0;
    std::string name,source="unknown";
    float confidence=0;
};
struct Layout {
    std::vector<u32> face;
    std::vector<Region> regions;
    std::string fingerprint;
    bool planes=false;
};
Layout Partition(const MeshData& m,const form::Analysis& a,bool planes);
Json Describe(const Layout& l,u32 offset=0,u32 limit=64);
bool Assign(Layout& layout,const Json& items,bool model=false);
struct Branch {float3 a,b;float radius;u32 order;};
std::vector<Branch> Network(const MeshData& m,const form::Analysis& a,int kind,u32 seed,int tips,float width);
struct Field {
    int group=0;
    Layout layout;
    std::vector<float3> species;
    std::vector<Branch> lines;
    std::vector<std::vector<u32>> cells;
    float scale=1;
    u32 seed=0;
    Field(const MeshData& m,const form::Analysis& a,int group,const Json& config);
    float4 Sample(const form::Analysis& a,u32 t,float3 pos,float3 weights) const;
};
std::vector<u8> Bake(const MeshData& m,const form::Analysis& a,int size,int group,const Json& config,int height=0);
int Grow(const MeshData& m,const form::Analysis& a,const std::string& kind,u32 seed,int count,float size,float age,std::ostream& out);
struct Bitmap {
    int w,h;
    std::vector<u8> rgba;
    Bitmap(int w,int h);
    void Rect(int x,int y,int width,int height,u32 rgb);
    void Text(const std::string& s,int x,int y,int scale,u32 rgb);
};
Bitmap Sign(const std::string& type,const std::string& label,u32 seed);
Bitmap View(const MeshData& m,const Layout& l,int angle,u32 offset,u32 count,std::vector<u32>& visible,Bitmap* idMap=nullptr,u32 focus=0);
} // namespace sx::studio

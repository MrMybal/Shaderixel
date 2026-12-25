#pragma once
#include "mesh/Mesh.h"
#include <iosfwd>

namespace sx::form {
enum Feature : u8 { Weld=1, Joint=2, Assembly=4 };
struct Line {
    float3 a,b;
    u32 first,second;
    u8 flags;
    bool concave, interfaceEdge, proximity=false;
};
struct Patch {
    float3 n, right, up, center;
    float x0=1e9f,y0=1e9f,x1=-1e9f,y1=-1e9f,area=0;
    u32 first=0;
    std::vector<std::pair<float3,float3>> border;
    std::vector<u32> faces;
};
struct Analysis {
    std::vector<Line> lines;
    std::vector<Patch> patches;
    std::vector<u32> patchOf, corners;
    std::vector<u8> tags;
    std::vector<float3> fibers;
    std::vector<float> bend;
    u32 directional=0;
};
struct Site { float3 pos,normal,up; float radius; u32 patch; };
Analysis Analyze(const MeshData& m);
void Classify(const MeshData& m, const std::vector<float3>& pos, const std::vector<float3>& normals, Analysis& a, std::vector<Line>& probes);
// RGBA8 sources: distances to feature lines, patch details, or the tangent line field.
std::vector<u8> Bake(const MeshData& mesh, const Analysis& a, int size, int group, float scale, u32 seed, int height = 0);
float2 Panels(const Patch& p, float3 pos, float scale, u32 seed);
float HatchVariant(u32 seed,u32 first,int x,int y);
std::vector<Site> Place(const MeshData& m,const Analysis& a,float width,float height,float margin,
                        int count,int part,float3 facing,float minDot,const std::vector<Site>& taken,
                        float3 eye={},bool preferVisible=false,float hatchPitch=0,u32 hatchSeed=0);
struct Sprout { float3 root,axis; float size; };
std::vector<Sprout> Colonize(const MeshData& m,const Analysis& a,u32 seed,int count,float size,float moisture,float age,float3 up);
bool WriteFungi(const MeshData& m,const std::vector<Sprout>& roots,std::ostream& out);
} // namespace sx::form

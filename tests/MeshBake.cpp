#include "mesh/MeshBake.h"
#include "mesh/MaterialTransfer.h"
#include <cstdio>

using namespace sx;

namespace {
void Triangle(MeshData& mesh, const std::string& name, float z) {
    const u32 first = (u32)mesh.vertices.size();
    mesh.triPart.push_back((u32)mesh.partNames.size());
    mesh.partNames.push_back(name);
    for (const auto& uv : {float2{0,0}, float2{1,0}, float2{0,1}})
        mesh.vertices.push_back({{uv.x, uv.y, z}, {0,0,1}, uv});
    mesh.indices.insert(mesh.indices.end(), {first, first+1, first+2});
    mesh.boundsMax = {1,1,z};
}
}

int main() {
    int failures = 0;
    auto check = [&](bool ok, const char* label) {
        if (!ok) { std::fprintf(stderr, "FAIL %s\n", label); ++failures; }
    };
    MeshData low, high, cage;
    Triangle(low, "Door_low", 0);
    Triangle(high, "handle_high", 0.2f);
    Triangle(high, "DOOR_high", 0.1f);
    Triangle(cage, "door_cage", 0.15f);
    MeshRaycaster rays;
    rays.Build(high);
    float3 normal, weights, hit;
    u32 triangle = ~0u;
    check(rays.Ray({0.25f,0.25f,1}, {0,0,-1}, 2, &hit, &normal, nullptr, &triangle, &weights), "hit both parts");
    check(triangle == 0 && std::abs(hit.z-0.2f)<1e-5f && normal.z>0.99f, "nearest face");
    check(std::abs(weights.x-0.5f)<1e-5f && std::abs(weights.y-0.25f)<1e-5f && std::abs(weights.z-0.25f)<1e-5f, "barycentric UV");
    check(!rays.Ray({2,2,1},{0,0,-1},2,nullptr,nullptr), "ray outside mesh");
    BakeOptions opt;
    opt.size=64; opt.aoRays=4; opt.padding=0; opt.front=0.25f; opt.back=0.25f;
    const size_t pixel = (size_t)8*64+8;
    {
        MeshData sheltered=low;
        Triangle(sheltered,"Roof",.25f);
        sheltered.triMaterial={1,0};
        sheltered.colorComponents=4;
        for (auto& vertex:sheltered.vertices) {
            sheltered.color0.push_back({0,0,0,vertex.uv.x});
            vertex.uv.x=vertex.uv.x*.5f+(vertex.pos.z>0?.5f:0);
        }
        auto mask=[&](int kind,int index){return BakeSelection(sheltered,64,kind,index,{0,0,1});};
        auto alpha=mask(14,3), part=mask(15,1), slot=mask(16,1), rain=mask(17,0);
        const size_t a=pixel*4,b=(pixel+32)*4;
        check(alpha.size()==64*64*4 && std::abs(int(alpha[a])-68)<=1,"vertex alpha interpolation");
        check(part[a]==0 && part[b]==255 && slot[a]==255 && slot[b]==0,"independent part and slot masks");
        check(rain[a]==0 && rain[b]==255,"roof occludes incoming rain");
    }
    {
        MeshData fold=low;
        // A 90 degree fold with its convex edge along the x axis.
        fold.vertices.push_back({{0,0,-1},{0,-1,0},{0,0}});
        fold.indices.insert(fold.indices.end(),{1,0,3});
        auto narrow=BakeSelection(fold,64,22,0,{},.1f);
        auto wide=BakeSelection(fold,64,22,0,{},.2f);
        check(narrow[4*pixel]==0 && wide[4*pixel]>70 && wide[4*pixel]<100,"metric wear radius");
    }
    auto run = [&](const MeshData* custom) {
        const auto result = BakeMeshes(low, &high, opt, nullptr, nullptr, custom);
        return result.ok && result.misses == 0 ? result.height[pixel] : -1.0f;
    };
    check(std::abs(run(nullptr)-0.9f)<1e-4f, "overlapping high pieces");
    opt.matchByName=true;
    check(std::abs(run(nullptr)-0.7f)<1e-4f, "case-insensitive low/high name matching");
    opt.matchByName=false;
    check(std::abs(run(&cage)-0.7f)<1e-4f, "custom cage excludes outside piece");
    TransferSettings transfer;
    transfer.size=64; transfer.matchByName=true; transfer.front=.25f;
    TransferMap masks{"masks",2,1,{30,40,50,60, 120,130,140,150}};
    // The wrong part is closer and points to the right half of the source map.
    for (int i=0;i<6;++i) {
        high.vertices[i].uv.x = i<3 ? .75f : .25f;
        if (i<3) high.vertices[i].pos.z=.03f;
    }
    const auto matched=TransferMaterial(low,&high,&cage,{masks},transfer);
    check(matched.error.empty() && matched.covered>0 && matched.missed==0 && matched.maps[0].rgba[4*pixel+3]==60,
          "transfer matches named parts and preserves data alpha");
    transfer.matchByName=false;
    const auto unfiltered=TransferMaterial(low,&high,nullptr,{masks},transfer);
    check(unfiltered.error.empty() && unfiltered.maps[0].rgba[4*pixel+3]==150,"nearest transfer hit");
    const auto uv=TransferMaterial(high,nullptr,nullptr,{},transfer);
    check(uv.degenerate==2 && !uv.covered,"degenerate UVs");
    MeshData duplicate=low;
    Triangle(duplicate,"UV duplicate",1);
    auto overlap=TransferMaterial(duplicate,nullptr,nullptr,{},transfer);
    check(overlap.overlaps>1000 && overlap.diagnostic[4*pixel+2]==255,"overlap diagnostics");
    cage.indices.pop_back();
    check(!TransferMaterial(low,&high,&cage,{masks},transfer).error.empty(),"transfer rejects incompatible cage");
    check(!BakeMeshes(low, &high, opt, nullptr, nullptr, &cage).ok, "incompatible cage rejected");
    return failures ? 1 : 0;
}

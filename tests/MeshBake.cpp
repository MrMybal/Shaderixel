#include "mesh/MeshBake.h"
#include "mesh/SurfaceAnalysis.h"
#include "mesh/HybridRecognition.h"
#include "core/Memory.h"
#include "mesh/MaterialTransfer.h"
#include <set>
#include <algorithm>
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
    {
        MeshData sheet;
        auto face=[&](float3 a,float3 b,float3 c,float3 n) {
            for (float3 p:{a,b,c}) {
                sheet.indices.push_back(u32(sheet.vertices.size()));
                sheet.vertices.push_back({p,n,{p.x,p.y}});
            }
        };
        face({0,0,0},{1,0,0},{0,1,0},{0,0,1});
        face({1,1,0},{0,1,0},{1,0,0},{0,0,1});
        auto flat=form::Analyze(sheet);
        check(flat.lines.empty() && flat.patches.size()==1,"UV splits do not create mechanical edges");
        auto marks=form::Place(sheet,flat,.55f,.5f,.05f,2,-1,{0,0,1},.9f,{});
        check(marks.size()==1 && Length(marks.front().pos-float3{.5f,.5f,0})<1e-5f,"center across triangulation");
        check(form::Place(sheet,flat,.55f,.5f,.05f,1,-1,{},-1,marks).empty(),"avoid existing decals");
        check(form::Place(sheet,flat,.55f,.5f,.05f,1,-1,{0,0,-1},.9f,{}).empty(),"normal filter");
        auto atlas=form::Bake(sheet,flat,128,30,4,91);
        bool continuous=true;
        for (int y=0;y<128;++y) for (int x=0;x<128;++x) {
            auto f=form::Panels(flat.patches[0],{(x+.5f)/128,(y+.5f)/128,0},4,91);
            for (int k=0;k<2;++k) if (std::abs(atlas[4*(128*y+x)+k]-255*(k?f.y:f.x))>1) continuous=false;
        }
        check(continuous,"no diagonal drift on non-indexed triangles");
        // Perforated sheet. A centered footprint would enclose an entire
        // hole, so checking just the four corners would give a false hit.
        MeshData original=sheet;
        sheet={};
        auto rect=[&](float x,float y,float x1,float y1) {
            face({x,y,0},{x1,y,0},{x,y1,0},{0,0,1});
            face({x1,y1,0},{x,y1,0},{x1,y,0},{0,0,1});
        };
        float v[]={0,.4f,.6f,1};
        for (int i=0;i<3;++i) for (int j=0;j<3;++j) if (i!=1 || j!=1)
            rect(v[i],v[j],v[i+1],v[j+1]);
        auto ring=form::Analyze(sheet);
        auto open=sheet;
        auto widen=[](float x){return x==.4f?.25f:x==.6f?.75f:x;};
        for (auto& vertex:open.vertices) {
            vertex.pos.x=widen(vertex.pos.x)-.5f;
            vertex.pos.y=widen(vertex.pos.y)-.5f;
        }
        auto perforated=studio::Partition(open,form::Analyze(open),false);
        auto frame=studio::PrepareHybrid(open,perforated,0,1,"industrial");
        check(frame.groups.At(0)["shape"].S()=="open frame","recognize through opening on isolated geometry");
        check(ring.patches.size()==1 && form::Place(sheet,ring,.7f,.7f,0,1,-1,{},-1,{}).empty(),"decal spanning a hole");
        check(!form::Place(sheet,ring,.16f,.16f,.01f,1,-1,{},-1,{}).empty(),"fit beside a hole");
        sheet=std::move(original);
        sheet.triMaterial={0,1};
        auto split=form::Analyze(sheet);
        check(split.patches.size()==2 && split.lines.size()==1 && (split.lines.front().flags&form::Assembly),
            "slot interface splits patch and identifies assembly");
        sheet.triMaterial.clear();
        face({.2f,.3f,.0003f},{.8f,.3f,.0003f},{.5f,.3f,.5f},{0,1,0});
        auto junction=form::Analyze(sheet);
        check(std::any_of(junction.lines.begin(),junction.lines.end(),[](auto& l) {
            return l.proximity && (l.flags&form::Weld) && (l.flags&form::Assembly);
        }),"near T junction without shared vertices");
        for (int i=6;i<9;++i) sheet.vertices[i].pos.z+=.02f;
        check(form::Analyze(sheet).lines.empty(),"separated plates are not weld candidates");
        sheet.vertices.resize(6); sheet.indices.resize(6);
        face({0,0,0},{1,0,0},{0,0,1},{0,1,0});
        auto valley=form::Analyze(sheet);
        check(valley.lines.size()==1 && valley.lines.front().concave && (valley.lines.front().flags&form::Weld),
            "concave welded seam");
        auto roots=form::Colonize(sheet,valley,53,24,.05f,.85f,.95f,{0,1,0});
        auto again=form::Colonize(sheet,valley,53,24,.05f,.85f,.95f,{0,1,0});
        check(!roots.empty() && roots.size()==again.size() && Length(roots[0].root-again[0].root)==0,"seeded colonization");
        check(form::Colonize(sheet,valley,53,24,.05f,0,.95f,{0,1,0}).empty(),"no fungal growth without moisture");
    }
    {
        // Anonymous translated plates must form one group. Change a single slot or name
        // and the repeated shape alone must no longer propagate a material.
        MeshData repeated;
        for (int i=0;i<3;++i) {
            float x=-.75f+i*.55f;
            auto v=u32(repeated.vertices.size());
            for (float3 p: {float3{x,-.14f,0},float3{x+.34f,-.14f,0},float3{x+.34f,.14f,0},float3{x,.14f,0}})
                repeated.vertices.push_back({p,{0,0,1},{}});
            repeated.indices.insert(repeated.indices.end(),{v,v+1,v+2,v,v+2,v+3});
            repeated.triPart.insert(repeated.triPart.end(),2,i);
            repeated.partNames.push_back("Part_"+std::to_string(i));
        }
        auto layout=studio::Partition(repeated,form::Analyze(repeated),false);
        auto hybrid=studio::PrepareHybrid(repeated,layout,0,3,"auto");
        check(hybrid.context=="industrial" && hybrid.groups.Size()==1 && hybrid.boards.size()==1,"group translated plates");
        auto& group=hybrid.groups.At(0);
        check(group["shape"].S()=="plate" && group["copies"].I()==3 && group["members"].Size()==3,"measure visible plates");
        check(!hybrid.boards.empty() && hybrid.boards.front().w>640 && group["pixels"].I()>64,"hybrid close-up");
        auto id=std::to_string(group["id"].U());
        Json answer=Json::Object(),result;
        check(!studio::ResolveHybrid(hybrid,answer,result),"reject missing group");
        answer[id]="panel";
        check(studio::ResolveHybrid(hybrid,answer,result) && result["assignments"].Size()==3,"propagate only to visible copies");
        check(studio::Assign(layout,result["assignments"]) && layout.regions[0].source=="hybrid","retain hybrid origin");
        answer["500"]="bolt";
        check(!studio::ResolveHybrid(hybrid,answer,result),"reject invented id");
        answer.Erase("500");answer[id]="unlisted";
        check(!studio::ResolveHybrid(hybrid,answer,result),"reject invented role");
        answer[id]="skin";
        check(studio::ResolveHybrid(hybrid,answer,result) && result["uncertain"].Size()==3,"industrial context veto");
        auto page=studio::PrepareHybrid(repeated,layout,1,1,"mixed");
        check(page.groups.At(0)["members"].Size()==1 && page.groups.At(0)["copies"].I()==3,"copies beyond page are read only");
        layout.regions[0].source="review";
        layout.regions[1].source="collision";
        auto protectedPage=studio::PrepareHybrid(repeated,layout,0,3,"mixed");
        check(protectedPage.groups.At(0)["members"].Size()==1 && protectedPage.groups.At(0)["id"].U()==3,"protect corrections and collision");
        layout=studio::Partition(repeated,form::Analyze(repeated),false);
        repeated.partNames[0]="Vantail";
        layout.regions[layout.face[2]].slot=1;
        auto separate=studio::PrepareHybrid(repeated,layout,0,3,"organic");
        check(separate.context=="organic" && separate.groups.Size()==3,"explicit context, name and slot split");
        repeated.partNames.assign(3,"Peau");
        repeated.materials.resize(2);repeated.materials[0].name="Skin";
        auto living=studio::PrepareHybrid(repeated,layout,0,1,"organic");
        Json label=Json::Object();
        label["1"]="skin";
        check(studio::ResolveHybrid(living,label,result) && result["assignments"].At(0)["role"].S()=="skin",
            "organic material agreement");
        repeated.materials[0].metallic=1;
        auto conflict=studio::PrepareHybrid(repeated,layout,0,1,"auto");
        check(conflict.context=="mixed" && studio::ResolveHybrid(conflict,label,result) && result["uncertain"].Size()==1,
            "metal and tissue conflict");
        auto mechanical=hybrid;
        Json fixture=group;
        fixture["shape"]="round fastener";fixture["small"]=true;
        mechanical.groups=Json::Array();mechanical.groups.Push(fixture);
        answer[id]="handle";
        check(studio::ResolveHybrid(mechanical,answer,result) && result["assignments"].At(0)["role"].S()=="bolt",
            "repeated fasteners override implausible handle");
        fixture["shape"]="assembly block";fixture["dominant"]=true;fixture["small"]=false;
        mechanical.groups=Json::Array();mechanical.groups.Push(fixture);
        answer[id]="base";
        check(studio::ResolveHybrid(mechanical,answer,result) && result["assignments"].At(0)["role"].S()=="frame",
            "structural volumes are not ground supports");
        fixture["shape"]="footing";
        mechanical.groups=Json::Array();mechanical.groups.Push(fixture);
        answer[id]="rail";
        check(studio::ResolveHybrid(mechanical,answer,result) && result["assignments"].At(0)["role"].S()=="base",
            "geometric footing supports the assembly");
    }
    {
        MeshData pipe;
        constexpr int sides=32;
        for (int y=0;y<5;++y) for (int x=0;x<sides;++x) {
            float angle=x*6.2831853f/sides;
            float3 n{std::cos(angle),0,std::sin(angle)};
            pipe.vertices.push_back({n+float3{0,y*.25f,0},n,{}});
            u32 i=y*sides+x,j=y*sides+(x+1)%sides;
            if (y<4) pipe.indices.insert(pipe.indices.end(),{i,j,i+sides,j,j+sides,i+sides});
        }
        auto field=form::Analyze(pipe);
        int along=0;
        for (auto v:field.fibers) if (std::abs(v.y)>.96f) ++along;
        check(along>=sides*3 && field.directional>=sides*3,"fibers follow cylinder axis");
        check(field.lines.empty(),"smooth pipe has no joints");
        auto scaled=pipe;
        for (auto& vertex:scaled.vertices) {
            auto p=vertex.pos;
            vertex.pos={p.x*.1f,p.y-.5f,p.z*.1f};
        }
        scaled.partNames={"Conduite"};
        auto tube=studio::Partition(scaled,form::Analyze(scaled),false);
        auto hybrid=studio::PrepareHybrid(scaled,tube,0,1,"auto");
        check(hybrid.groups.At(0)["shape"].S()=="cylinder","detect cylindrical wall");
        Json vision=Json::Object(),decision;
        vision["1"]="rail";
        check(studio::ResolveHybrid(hybrid,vision,decision) && decision["assignments"].At(0)["role"].S()=="pipe" &&
              decision["groups"].At(0)["visualRole"].S()=="rail","geometry plus name override model");
        auto veins=studio::Network(pipe,field,0,42,18,.006f);
        check(std::any_of(veins.begin(),veins.end(),[](auto& v){return v.order>1 && v.radius>.006f;}),"branched vascular hierarchy");
    }
    {
        MeshData parts;
        for (auto name:{"Door","Poignee","Boulon","Piston","Tuyau","Structure","Blindage","Peau"})
            Triangle(parts,name,.1f*float(parts.triPart.size()));
        auto a=form::Analyze(parts);
        auto l=studio::Partition(parts,a,false);
        check(l.regions.size()==8,"disjoint semantic regions");
        int t=0;
        for (auto role:{"door","handle","bolt","piston","pipe","frame","armor","skin"}) {
            auto& r=l.regions[l.face[t++]];
            check(r.role==studio::Lookup(role) && r.source=="name","bilingual semantic classification");
        }
        Json overrides=Json::Array(),row=Json::Object();
        row["role"]="door";row["id"]=l.face[1]+1;row["confidence"]=.3;
        overrides.Push(row);
        Json cfg=Json::Object();
        cfg["assignments"]=overrides;cfg["threshold"]=.6;
        studio::Field mask(parts,a,40,cfg);
        check(mask.Sample(a,0,{},{}).x>0 && mask.Sample(a,1,{},{}).x==0,"threshold per region with shared role");
        overrides.Push(row);
        check(!studio::Assign(l,overrides),"reject duplicate semantic override");
        cfg["years"]=0;
        studio::Field bare(parts,a,48,cfg);
        check(std::all_of(bare.species.begin(),bare.species.end(),[](float3 v){return Length(v)==0;}),"zero age has no colony");
    }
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
    {
        auto tiled=high;
        tiled.triMaterial={1,0};
        for (int i=0;i<3;i++) tiled.vertices[i].uv.x+=1;
        TransferMap sets;sets.role="masks";
        sets.tiles[0]=std::make_shared<TransferMap>(masks);
        sets.tiles[1001]=std::make_shared<TransferMap>(TransferMap{"masks",1,1,{4,5,6,7}});
        auto projected=TransferMaterial(low,&tiled,nullptr,{sets},transfer);
        check(projected.error.empty() && projected.maps[0].rgba[4*pixel+3]==7,"UDIM 1002 on second slot");
        sets.tiles.erase(1001);
        check(!TransferMaterial(low,&tiled,nullptr,{sets},transfer).error.empty(),"missing tile must not use another slot");
        // The same triangle with its UVs moved across three repeats reads the same texels, scaled by the factors of its slot.
        auto still=low,moved=low;  // seen by itself
        for (auto& v:moved.vertices) { v.uv.x=v.uv.x*3-1.4f; v.uv.y=v.uv.y*3-1.4f; }
        for (auto& v:still.vertices) { v.uv.x=v.uv.x*3+.6f; v.uv.y=v.uv.y*3+1.6f; }
        TransferMap pattern{"orm",16,16,{}};
        for (int i=0;i<256;++i) for (int k=0;k<4;++k) pattern.rgba.push_back(u8(k==3?255:(i*(37+k*20))&255));
        TransferMap repeated;repeated.role="orm";
        repeated.tiles[kRepeatTile]=std::make_shared<TransferMap>(pattern);
        auto wrapped=[&](const MeshData& source) {
            auto options=transfer;
            const auto keys=MaterialTiles(source,{true});
            options.tiles=&keys;
            return TransferMaterial(low,&source,nullptr,{repeated},options);
        };
        const auto a=wrapped(moved),b=wrapped(still);
        check(a.sameGeometry && !unfiltered.sameGeometry,"same geometry is matched triangle by triangle");
        int apart=0;
        for (size_t i=0;i<a.maps[0].rgba.size();++i) apart=std::max(apart,std::abs(int(a.maps[0].rgba[i])-b.maps[0].rgba[i]));
        check(a.error.empty() && a.missed==0 && apart<=2,"repeated UVs keep the pattern in every tile");
        repeated.uses[kRepeatTile].gain={1,.5f,0,1};
        const auto scaled=wrapped(moved);
        check(std::abs(int(scaled.maps[0].rgba[4*pixel+1])-a.maps[0].rgba[4*pixel+1]/2)<=1 && scaled.maps[0].rgba[4*pixel+2]==0,
              "material factors of a source set");
        // A texture transform is the same as moving the UVs.
        repeated.uses[kRepeatTile]={{1,1,1,1},{3,3},{-1.4f,-1.4f}};
        const auto transformed=wrapped(low);
        apart=0;
        for (size_t i=0;i<a.maps[0].rgba.size();++i) apart=std::max(apart,std::abs(int(a.maps[0].rgba[i])-transformed.maps[0].rgba[i]));
        check(transformed.error.empty() && apart<=2,"texture scale and offset");
        const auto slots=DescribeSlots(moved);
        check(slots.size()==1 && slots[0].triangles==1 && slots[0].crossing==1 && slots[0].outside==1 &&
              !DescribeSlots(low)[0].crossing && !DescribeSlots(low)[0].outside,"slot report");
        // A map far finer than the atlas is averaged, not sampled at random.
        TransferMap checker{"orm",1024,1024,{}};
        for (int y=0;y<1024;++y) for (int x=0;x<1024;++x) checker.rgba.insert(checker.rgba.end(),4,u8((x^y)&1?255:0));
        repeated.uses.clear();
        repeated.tiles[kRepeatTile]=std::make_shared<TransferMap>(checker);
        const auto fine=wrapped(moved);
        check(fine.reduced>0 && std::abs(int(fine.maps[0].rgba[4*pixel])-128)<=2,"minified repeats stay smooth");
        auto wet=BakeSelection(low,64,24,0,{0,0,1});
        auto dry=BakeSelection(low,64,24,0,{0,0,-1});
        check(wet[4*pixel]>180 && dry[4*pixel]==0,"rain respects orientation");
    }
    const auto uv=TransferMaterial(high,nullptr,nullptr,{},transfer);
    check(uv.degenerate==2 && !uv.covered,"degenerate UVs");
    {
        auto after=low;
        after.vertices[1].pos.x=2;
        TransferSettings compare=transfer;
        compare.previous=&low;
        auto measured=TransferMaterial(after,nullptr,nullptr,{},compare);
        check(measured.error.empty() && measured.densityRatio.size()==1 &&
              std::abs(measured.densityRatio[0]-.70710678f)<1e-5f &&
              std::abs(measured.stretchRatio[0]-2)<1e-5f, "directional change with unchanged UVs");
        after.vertices[2].pos.y=.5f;
        measured=TransferMaterial(after,nullptr,nullptr,{},compare);
        check(measured.error.empty() && measured.densityRatio[0]==1 && measured.stretchRatio[0]==4,
              "area-preserving stretch is not uniform density loss");
        after.vertices[2].uv.y=.5f;
        check(!TransferMaterial(after,nullptr,nullptr,{},compare).error.empty(), "refuse unrelated UV correspondence");
    }
    MeshData duplicate=low;
    Triangle(duplicate,"UV duplicate",1);
    auto overlap=TransferMaterial(duplicate,nullptr,nullptr,{},transfer);
    check(overlap.overlaps>1000 && overlap.diagnostic[4*pixel+2]==255,"overlap diagnostics");
    for (size_t i=3;i<6;++i) {
        auto& uv=duplicate.vertices[i].uv;
        uv={1-uv.x,1-uv.y};
    }
    auto adjacent=TransferMaterial(duplicate,nullptr,nullptr,{},transfer);
    check(adjacent.covered==4096 && !adjacent.overlaps,"a shared diagonal is not an overlap");
    std::swap_ranges(duplicate.indices.begin(),duplicate.indices.begin()+3,duplicate.indices.begin()+3);
    check(!TransferMaterial(duplicate,nullptr,nullptr,{},transfer).overlaps,"shared edges independent of order");
    cage.indices.pop_back();
    check(!TransferMaterial(low,&high,&cage,{masks},transfer).error.empty(),"transfer rejects incompatible cage");
    check(!BakeMeshes(low, &high, opt, nullptr, nullptr, &cage).ok, "incompatible cage rejected");
    {
        // Rectangles, higher than one band of rows: a sheet over the middle of the UVs, its source a ramp along U.
        MeshData sheet; sheet.hasUvs=true; sheet.srcScale=1;
        for (int k=0;k<4;++k) {
            const float x=float(k&1), y=float(k>>1);
            MeshVertex v{}; v.pos={x-.5f,y-.5f,0}; v.normal={0,0,1}; v.uv={.125f+.75f*x,.125f+.75f*y};
            sheet.vertices.push_back(v);
        }
        sheet.indices={0,1,2,1,3,2};
        TransferMap ramp{"masks",256,1,{}};
        for (int i=0;i<256;++i) for (int k=0;k<4;++k) ramp.rgba.push_back(u8(i));
        for (auto [w,h]:{std::pair{640,1200},{1600,720},{2048,64}}) {
            TransferSettings o; o.size=w; o.height=h; o.padding=4;
            const auto r=TransferMaterial(sheet,&sheet,nullptr,{ramp},o);
            check(r.error.empty() && r.maps[0].w==w && r.maps[0].h==h && r.covered==w*3/4*(h*3/4) && !r.missed,"rectangular transfer covers its island");
            int off=0,padded=0;
            for (int y=0;y<h;++y) for (int x=0;x<w;++x) {
                const auto* p=&r.maps[0].rgba[4*(size_t(y)*w+x)];
                const bool in=x>=w/8 && x<w*7/8 && y>=h/8 && y<h*7/8;
                if (in) off+=std::abs(p[0]-((x+.5f)/w*256-.5f))>1;
                else padded+=p[3]!=0;
            }
            check(!off,"rectangular transfer keeps the proportions of the UVs");
            check(padded==(w*3/4+8)*(h*3/4+8)-w*3/4*(h*3/4),"padding is the same across the bands");
            const auto part=BakeSelection(sheet,w,16,0,{},0,h);
            size_t white=0;
            for (size_t i=0;i<part.size();i+=4) white+=part[i]==255;
            check(part.size()==size_t(w)*h*4 && white>=size_t(w*3/4)*(h*3/4) && white<size_t(w*3/4)*(h*3/4)*11/10,"rectangular selection mask");  // with its margin
        }
        TransferSettings wrong; wrong.size=16385; wrong.height=64;
        check(!TransferMaterial(sheet,&sheet,nullptr,{ramp},wrong).error.empty(),"refuse a side over 16384");
        check(MissingMemory(1).empty() && !MissingMemory(1e18).empty(),"refuse what the memory cannot hold");
        // A 16 bit reference is not reduced to 8.
        TransferMap fine{"baseColor",512,512,{}};
        for (int y=0;y<512;++y) for (int x=0;x<512;++x) for (int k=0;k<4;++k) fine.deep.push_back(u16(k==3?65535:30000+x*4));
        TransferSettings o; o.size=1024; o.height=512; o.padding=0; o.reference=true; o.eye={0,0,2}; o.fov=1.2f;
        const auto deep=TransferMaterial(sheet,nullptr,nullptr,{fine},o);
        std::set<u16> levels;
        for (size_t i=0;i<deep.maps[0].deep.size();i+=4) if (deep.maps[0].deep[i]) levels.insert(deep.maps[0].deep[i]);
        check(deep.error.empty() && deep.maps[0].rgba.empty() && levels.size()>150 && *levels.rbegin()-*levels.begin()<2100,"16 bit projection");
    }
    return failures ? 1 : 0;
}

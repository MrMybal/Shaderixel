#include "mesh/SurfaceStudio.h"
#include <algorithm>
#include <bit>
#include <cctype>
#include <numeric>
#include <queue>
#include <sstream>
#include <unordered_map>

namespace sx::studio {
// Wear classes: manipulation, sliding, grease, heat, exposed edges.
const std::vector<Role> roles={
    {"unknown","",{.22f,.24f,.26f},.6f,0,0},
    {"handle","handle grip poignee poignée latch lever levier",{.12f,.14f,.155f},.45f,.8f,1},
    {"bolt","bolt boulon rivet screw nut ecrou vis",{.4f,.42f,.43f},.31f,.96f,3},
    {"piston","piston ram actuator verin vérin",{.55f,.59f,.61f},.21f,1,2},
    {"rail","rail slide gliss slider runner",{.29f,.31f,.34f},.38f,.94f,2},
    {"hinge","hinge charniere charnière pivot articulation joint bearing",{.16f,.14f,.12f},.48f,.78f,3},
    {"exhaust","exhaust nozzle echapp échapp thruster tuyere tuyère",{.125f,.137f,.15f},.53f,.84f,4},
    {"pipe","pipe piping tube tuyau conduit canalisation",{.24f,.19f,.15f},.41f,.84f,5},
    {"armor","armor armour blindage plate plaque bouclier",{.072f,.096f,.11f},.53f,.36f,5},
    {"frame","frame beam girder support strut structure chassis châssis poutre montant",{.079f,.102f,.12f},.55f,.61f,5},
    {"door","door hatch porte trappe sas gate",{.15f,.23f,.25f},.45f,.21f,5},
    {"seal","seal gasket rubber caoutchouc",{.016f,.018f,.019f},.8f,0,0},
    {"shell","chitin carapace shell scale",{.061f,.19f,.108f},.29f,.07f,0},
    {"muscle","muscle tendon flesh chair",{.31f,.046f,.031f},.38f,0,0},
    {"skin","skin peau membrane",{.41f,.171f,.112f},.52f,0,0},
    {"horn","horn corne keratin",{.35f,.254f,.16f},.52f,0,0},
    {"root","root racine bark",{.12f,.068f,.032f},.78f,0,0},
    // Appended roles stay out of the classic recognizer and its Ollama schema.
    {"clip","",{.31f,.34f,.35f},.39f,.88f,5},
    {"panel","",{.18f,.21f,.24f},.46f,.48f,5},
    {"base","",{.11f,.125f,.14f},.61f,.52f,5}
};
bool CollisionProxy(std::string_view name) {
    if (name.size()<4 || name[3]!='_') return false;
    auto prefix=std::string(name.substr(0,3));
    for (auto& c:prefix) c=char(std::toupper(static_cast<unsigned char>(c)));
    return prefix=="UCX" || prefix=="UBX" || prefix=="USP" || prefix=="UCP";
}
int Lookup(const std::string& name) {
    for (int i=0;i<int(roles.size());++i) if (name==roles[i].name) return i;
    return -1;
}
namespace {
float3 Point(const MeshData& m,u32 t,int k) {return m.vertices[m.indices[t*3+k]].pos;}
float Hash(u32 x) {
    x^=x>>16; x*=0x7feb352du; x^=x>>15; x*=0x846ca68bu; x^=x>>16;
    return (x & 0xFFFFFF)/16777216.f;
}
float Sat(float v){return std::clamp(v,0.f,1.f);}
float3 Min(float3 a,float3 b){return {std::min(a.x,b.x),std::min(a.y,b.y),std::min(a.z,b.z)};}
float3 Max(float3 a,float3 b){return {std::max(a.x,b.x),std::max(a.y,b.y),std::max(a.z,b.z)};}
int NamedRole(std::string label) {
    for (auto& c:label) {
        if (std::isalnum((unsigned char)c)) c=char(std::tolower((unsigned char)c));
        else if ((unsigned char)c<128) c=' ';
    }
    for (int i=1;i<classicRoleCount;++i) {
        std::istringstream terms(roles[i].terms);
        std::string term;
        while (terms>>term) {
            if (term.size()<=3 ? (" "+label+" ").find(" "+term+" ")==std::string::npos : label.find(term)==std::string::npos) continue;
            return i;
        }
    }
    return 0;
}
void Recognize(Region& r,std::unordered_map<std::string,int>& names) {
    if (CollisionProxy(r.name)) {r.source="collision";return;}
    auto [it,added]=names.try_emplace(r.name,0);
    if (added) it->second=NamedRole(r.name);
    if (it->second) { r.role=it->second; r.source="name"; r.confidence=.94f; return; }
    auto size=r.hi-r.lo;
    std::array<float,3> d={size.x,size.y,size.z};
    std::sort(d.begin(),d.end());
    if (d[2]<.064f && d[0]>.25f*d[2] && r.count>=12) r.role=Lookup("bolt");
    else if (d[2]>5*d[1] && d[1]>.0001f) r.role=Lookup(d[0]>.68f*d[1] && r.count>20?"pipe":"frame");
    else if (d[0]<d[1]*.13f && d[1]>.18f && r.count>=2) r.role=Lookup("armor");
    if (r.role) { r.source="shape";r.confidence=.48f; }
}
struct Graph {
    std::vector<float3> p;
    std::vector<std::vector<u32>> links;
    Graph(const MeshData& m,const form::Analysis& a) {
        p.resize(a.fibers.size());links.resize(p.size());
        for (u32 t=0;t<a.patchOf.size();++t) for (int k=0;k<3;++k) {
            auto i=a.corners[3*t+k],j=a.corners[3*t+(k+1)%3];
            p[i]=Point(m,t,k);
            if (i!=j) { links[i].push_back(j); links[j].push_back(i); }
        }
        for (auto& adj:links) {
            std::sort(adj.begin(),adj.end());adj.erase(std::unique(adj.begin(),adj.end()),adj.end());
        }
    }
};
}
Layout Partition(const MeshData& m,const form::Analysis& a,bool planes) {
    Layout l;
    l.planes=planes;
    const auto nt=u32(a.patchOf.size());
    std::vector<u32> parent(nt);
    std::iota(parent.begin(),parent.end(),0);
    auto root=[&](u32 x) {
        while (x!=parent[x]) {parent[x]=parent[parent[x]];x=parent[x];}
        return x;
    };
    auto part=[&](u32 i){return i<m.triPart.size()?m.triPart[i]:0u;};
    auto slot=[&](u32 i){return i<m.triMaterial.size()?u32(m.triMaterial[i]):0u;};
    std::unordered_map<u64,u32> edges;
    u64 digest=14695981039346656037ull;
    auto mix=[&](u32 x){digest=(digest^x)*1099511628211ull;};
    mix(planes);
    for (u32 t=0;t<nt;++t) {
        mix(part(t));mix(slot(t));
        for (int k=0;k<3;++k) {
            auto p=Point(m,t,k);
            mix(std::bit_cast<u32>(p.x));mix(std::bit_cast<u32>(p.y));mix(std::bit_cast<u32>(p.z));
            if (planes) continue;
            auto i=a.corners[t*3+k],j=a.corners[t*3+(k+1)%3];
            if (i==j) continue;
            auto [it,added]=edges.emplace((u64(std::min(i,j))<<32)|std::max(i,j),t);
            u32 b=it->second;
            if (!added && part(t)==part(b) && slot(t)==slot(b)) parent[root(t)]=root(b);
        }
    }
    l.fingerprint=std::to_string(digest);
    l.face.resize(nt);
    std::unordered_map<u32,u32> ids;
    for (u32 t=0;t<nt;++t) {
        u32 index=planes?a.patchOf[t]:root(t);
        auto [it,added]=ids.emplace(index,u32(ids.size()));
        if (added) {
            Region r;
            r.first=t;r.part=part(t);r.slot=slot(t);
            if (r.part<m.partNames.size()) r.name=m.partNames[r.part];
            if (r.slot<m.materials.size()) r.name+=" "+m.materials[r.slot].name;
            if (r.name.empty()) r.name=m.name;
            l.regions.push_back(r);
        }
        auto& r=l.regions[l.face[t]=it->second];
        for (int k=0;k<3;++k) {
            auto p=Point(m,t,k);r.lo=Min(r.lo,p);r.hi=Max(r.hi,p);
        }
        r.area+=Length(Cross(Point(m,t,1)-Point(m,t,0),Point(m,t,2)-Point(m,t,0)))*.5f;
        ++r.count;
    }
    std::vector<u32> order(l.regions.size()),remap(order.size());
    std::iota(order.begin(),order.end(),0);
    std::stable_sort(order.begin(),order.end(),[&](u32 i,u32 j){return l.regions[i].area>l.regions[j].area;});
    std::vector<Region> sorted;
    std::unordered_map<std::string,int> names;
    for (auto i:order) {
        remap[i]=u32(sorted.size());
        auto& r=l.regions[i];
        auto d=r.hi-r.lo;
        r.axis=d.x>=std::max(d.y,d.z)?float3{1,0,0}:d.y>=d.z?float3{0,1,0}:float3{0,0,1};
        Recognize(r,names);
        sorted.push_back(std::move(r));
    }
    l.regions=std::move(sorted);
    for (auto& i:l.face) i=remap[i];
    // Power iteration aligns the friction coordinate with rotated parts.
    std::vector<float3> sums(order.size());
    for (int iter=0;iter<4;++iter) {
        std::fill(sums.begin(),sums.end(),float3{});
        for (u32 t=0;t<nt;++t) {
            auto i=l.face[t]; auto& r=l.regions[i];
            for (int k=0;k<3;++k) {
                auto p=Point(m,t,k)-(r.lo+r.hi)*.5f;
                sums[i]=sums[i]+p*Dot(p,r.axis);
            }
        }
        for (u32 i=0;i<sums.size();++i) if (Length(sums[i])>1e-8f) l.regions[i].axis=Normalize(sums[i]);
    }
    for (u32 t=0;t<nt;++t) {
        auto& r=l.regions[l.face[t]];
        for (int k=0;k<3;++k) {
            float v=Dot(Point(m,t,k),r.axis);
            r.low=std::min(r.low,v);r.high=std::max(r.high,v);
        }
    }
    return l;
}
Json Describe(const Layout& l,u32 offset,u32 limit) {
    Json j=Json::Object();
    j["fingerprint"]=l.fingerprint;j["planes"]=l.planes;j["total"]=u32(l.regions.size());
    j["regions"]=Json::Array();
    for (u32 i=offset;i<l.regions.size() && i-offset<limit;++i) {
        const auto& r=l.regions[i];
        Json row=Json::Object();row["id"]=i+1;row["name"]=r.name.substr(0,128);
        row["role"]=roles[r.role].name;row["confidence"]=r.confidence;row["source"]=r.source;
        row["area"]=r.area;row["triangles"]=r.count;row["firstTriangle"]=r.first;row["part"]=r.part;row["slot"]=r.slot;
        row["roughness"]=roles[r.role].rough;row["metallic"]=roles[r.role].metal;
        j["regions"].Push(row);
    }
    return j;
}
bool Assign(Layout& layout,const Json& items,bool model) {
    if (!items.IsArray() || items.Size()>4096) return false;
    std::vector<bool> used(layout.regions.size());
    for (auto& item:items.Elements()) {
        double n=item["id"].Num(-1);
        int k=Lookup(item["role"].S());
        if (n<1 || n>layout.regions.size() || n!=std::floor(n) || k<0 || used[size_t(n)-1]) return false;
        used[size_t(n)-1]=true;
        auto& r=layout.regions[size_t(n)-1];
        float conf=item["confidence"].F(model?0.f:1.f);
        if (!std::isfinite(conf) || conf<0 || conf>1) return false;
        if (model && (!k || conf<.6f)) continue;
        r.role=k;r.confidence=conf;r.source=model || item["source"].S()=="qwen"?"qwen":
            item["source"].S()=="hybrid"?"hybrid":"review";
    }
    return true;
}

// Shortest paths on the welded surface form a forest. Accumulated
// downstream demand sets the caliber, not the order of mesh vertices.
std::vector<Branch> Network(const MeshData& m,const form::Analysis& a,int kind,u32 seed,int tips,float width) {
    Graph graph(m,a);
    auto& p=graph.p;
    const u32 n=u32(p.size());
    if (!n) return {};
    std::vector<float> d(n,1e30f);
    std::vector<u32> parent(n,~0u),order,tree(n),candidates;
    for (u32 i=0;i<n;++i) if (!graph.links[i].empty()) candidates.push_back(i);
    std::sort(candidates.begin(),candidates.end(),[&](u32 x,u32 y) {
        return kind==1?p[x].y>p[y].y:p[x].y<p[y].y;
    });
    using Node=std::pair<float,u32>;
    std::priority_queue<Node,std::vector<Node>,std::greater<Node>> q;
    for (u32 root:candidates) if (parent[root]==~0u) {
        d[root]=0;parent[root]=root;q.emplace(0.f,root);
        while (!q.empty()) {
            auto [dist,i]=q.top();q.pop();
            if (dist>d[i]) continue;
            order.push_back(i);
            for (auto j:graph.links[i]) {
                float3 e=p[j]-p[i];
                float alignment=std::abs(Dot(Normalize(e),a.fibers[i]));
                float cost=Length(e)*(1+.29f*Hash(j+seed*79)+(.85f-.7f*alignment)*(kind==2?2.f:.5f));
                if (dist+cost<d[j]) {
                    parent[j]=i;d[j]=dist+cost;q.emplace(d[j],j);
                }
            }
        }
    }
    std::sort(candidates.begin(),candidates.end(),[&](u32 x,u32 y){
        return Hash(x+seed*7)>Hash(y+seed*7);
    });
    // Start at the most distant tip, then distribute terminals over the
    // whole surface. Sorting every tip by distance clusters them at one pole.
    if (!candidates.empty()) std::iter_swap(candidates.begin(),std::max_element(candidates.begin(),candidates.end(),
        [&](u32 x,u32 y) { return d[x]<d[y]; }));
    // Grow the main vessel first. Each subsequent terminal finds the
    // cheapest junction with the existing tree instead of retracing an
    // independent route to the pole on a regular cylinder or sphere.
    std::vector<float3> ends;
    std::vector<u32> stem(n,~0u),prev(n),visited;
    for (auto v:order) if (parent[v]==v) stem[v]=v;
    std::fill(d.begin(),d.end(),1e30f);
    for (auto tip:candidates) {
        if (stem[tip]!=~0u) continue;
        bool close=false;
        for (auto v:ends) if (Length(v-p[tip])<1.28f/std::sqrt(float(tips))) {close=true;break;}
        if (close) continue;
        std::priority_queue<Node,std::vector<Node>,std::greater<Node>> open;
        d[tip]=0;open.emplace(0.f,tip);visited.push_back(tip);
        while (!open.empty()) {
            auto [dist,i]=open.top();open.pop();
            if (dist>d[i]) continue;
            if (stem[i]!=~0u) {
                while (i!=tip) {stem[prev[i]]=i;i=prev[i];}
                break;
            }
            for (auto j:graph.links[i]) {
                auto e=p[j]-p[i];
                float alignment=std::abs(Dot(Normalize(e),a.fibers[i]));
                float cost=Length(e)*(1+.83f*Hash(j+seed*7919)+(1-alignment)*(kind==2?1.8f:.44f));
                if (dist+cost<d[j]) {
                    if (d[j]==1e30f) visited.push_back(j);
                    d[j]=dist+cost;prev[j]=i;open.emplace(d[j],j);
                }
            }
        }
        for (auto v:visited) d[v]=1e30f;
        visited.clear();
        if (stem[tip]==~0u) continue;
        for (auto j=tip;stem[j]!=j;j=stem[j]) ++tree[j];
        ends.push_back(p[tip]);
        if (int(ends.size())>=tips) break;
    }
    std::vector<Branch> result;
    std::vector<u32> children(n);
    for (auto i:order) if (tree[i]) ++children[stem[i]];
    // Relax the centerline in the local tangent plane. A heavier child
    // keeps the trunk aligned through each fork. Preserve tips and roots.
    std::vector<float3> normal(n),sum(n),origin=p;
    std::vector<float> weight(n);
    for (size_t j=0;j<a.corners.size();++j)
        normal[a.corners[j]]=normal[a.corners[j]]+m.vertices[m.indices[j]].normal;
    for (u32 i=0;i<n;++i) normal[i]=Normalize(normal[i]);
    for (int iter=0;iter<5;++iter) {
        std::fill(sum.begin(),sum.end(),float3{});
        std::fill(weight.begin(),weight.end(),0.f);
        for (auto i:order) if (tree[i]) {
            auto j=stem[i];
            float w=std::sqrt(float(tree[i]));
            sum[j]=sum[j]+p[i]*w;weight[j]+=w;
        }
        auto next=p;
        for (auto i:order) if (tree[i] && children[i]) {
            u32 j=stem[i];
            if (Dot(normal[i],normal[j])<.9f) continue;
            float3 target=p[i]*.32f+(p[j]+sum[i]*(1/weight[i]))*.34f;
            float3 shift=target-origin[i];
            shift=shift-normal[i]*Dot(shift,normal[i]);
            next[i]=origin[i]+shift*std::min(1.f,.055f/std::max(.00001f,Length(shift)));
        }
        p.swap(next);
    }
    // Trim both ends of straight runs, then round their bends. Never
    // split a branch junction when inserting intermediate points.
    auto edge=[](float3 v,float3 w) {return v*.59f+w*.41f;};
    for (auto i:order) if (tree[i]) {
        auto j=stem[i];
        float radius=width*std::min(3.2f,std::pow(float(tree[i]),.36f));
        auto from=children[i]==1?edge(p[i],p[j]):p[i];
        auto to=children[j]==1 && tree[j]?edge(p[j],p[i]):p[j];
        result.push_back({from,to,radius,tree[i]});
        if (children[j]==1 && tree[j]) {
            auto end=edge(p[j],p[stem[j]]);
            auto mid=(to+end+p[j]*2)*.25f;
            result.push_back({to,mid,radius,tree[i]});
            result.push_back({mid,end,radius,tree[i]});
        }
    }
    return result;
}
namespace {
int Grid(float s) {return std::clamp(int((s+1)*20),0,39);}
int Index(int x,int y,int z) { return x+40*(y+40*z); }
float Distance(float3 p,float3 x,float3 y) {
    auto v=y-x;
    return Length(p-x-v*Sat(Dot(p-x,v)/std::max(1e-12f,Dot(v,v))));
}
std::vector<float3> Colonies(const MeshData& m,const form::Analysis& a,const Json& config) {
    Graph graph(m,a);
    const auto n=graph.p.size();
    std::vector<float3> pop(n),capacity(n),normals(n);
    for (size_t i=0;i<a.corners.size();++i) {
        auto k=a.corners[i];
        normals[k]=normals[k]+m.vertices[m.indices[i]].normal;
    }
    const float water=Sat(config["moisture"].F(.7f)),sun=Sat(config["light"].F(.65f)),temp=config["temperature"].F(18);
    const u32 seed=config["seed"].U();
    const float years=std::clamp(config["years"].F(12),0.f,120.f);
    auto climate=[&](float ideal,float span){float t=(temp-ideal)/span;return std::exp(-t*t);};
    for (u32 i=0;i<n;++i) {
        float e=Sat(sun*(.65f+.35f*Dot(Normalize(normals[i]),Normalize({.3f,1,.4f})))+.15f*a.bend[i]);
        float wet=Sat(water*(1-.38f*e)-.24f*a.bend[i]);
        capacity[i]={wet*(1-.5f*e)*climate(16,16),(.32f+.68f*e)*(.48f+.52f*wet)*climate(10,26),
                     wet*(1-e*.85f)*climate(23,12)};
        pop[i]=float3{Hash(i+seed),Hash(2*i+seed+8),Hash(i*17+seed)}*(.018f*std::min(1.f,years));
    }
    int steps=std::clamp(int(std::ceil(years*1.5f)),0,64);
    auto next=pop;
    for (int step=0;step<steps;++step) {
        for (u32 i=0;i<n;++i) {
            float3 avg{};
            for (u32 j:graph.links[i]) avg=avg+pop[j];
            avg=avg*(1.f/std::max<size_t>(1,graph.links[i].size()));
            float3 v=pop[i],c=capacity[i];
            float free=Sat(1-v.x-v.y-v.z);
            auto spread=[&](float x,float nearby,float env,float rate) {
                return Sat(x+(x+.35f*nearby)*env*free*rate-.085f*(1-env)*x);
            };
            auto r=float3{spread(v.x,avg.x,c.x,.78f),spread(v.y,avg.y,c.y,.52f),spread(v.z,avg.z,c.z,.86f)};
            next[i]=r*(1/std::max(1.f,r.x+r.y+r.z));
        }
        next.swap(pop);
    }
    return pop;
}
}
Field::Field(const MeshData& m,const form::Analysis& a,int g,const Json& config):group(g) {
    seed=config["seed"].U();scale=std::clamp(config["scale"].F(5),.01f,1000.f);
    if (g==40) {
        layout=Partition(m,a,config["planes"].B());
        if (config.Has("fingerprint") && layout.fingerprint!=config["fingerprint"].S()) layout={};
        else if (config["assignments"].IsArray() && !Assign(layout,config["assignments"])) layout={};
        for (auto& region:layout.regions) if (region.confidence<config["threshold"].F()) region.role=0;
    } else if (g>=45 && g<=47) {
        lines=Network(m,a,g-45,seed,std::clamp(int(scale*4),4,256),g==46?.013f:.0095f);
        cells.resize(40*40*40);
        for (u32 k=0;k<lines.size();++k) {
            auto& e=lines[k];
            auto r=float3{1,1,1}*(e.radius+.012f);
            auto lo=Min(e.a,e.b)-r,hi=Max(e.a,e.b)+r;
            for (int z=Grid(lo.z);z<=Grid(hi.z);++z) for (int y=Grid(lo.y);y<=Grid(hi.y);++y)
                for (int x=Grid(lo.x);x<=Grid(hi.x);++x) cells[Index(x,y,z)].push_back(k);
        }
    } else if (g==48) species=Colonies(m,a,config);
}
float4 Field::Sample(const form::Analysis& a,u32 t,float3 pos,float3 weights) const {
    if (group==40) {
        if (t>=layout.face.size()) return {};
        auto& r=layout.regions[layout.face[t]];
        float u=Sat((Dot(pos,r.axis)-r.low)/std::max(1e-6f,r.high-r.low));
        float3 v=pos-(r.hi+r.lo)*.5f;
        float radial=Length(v-r.axis*Dot(v,r.axis))/std::max(.0001f,Length(r.hi-r.lo));
        return {r.role/255.f,u,Sat(radial*4),roles[r.role].wear/255.f};
    }
    if (group==42) {
        if (a.patchOf[t]==~0u) return {};
        const auto& p=a.patches[a.patchOf[t]];
        float w=p.x1-p.x0,h=p.y1-p.y0;
        if (std::min(w,h)<.04f || p.area<.005f) return {};
        float x=(Dot(pos,p.right)-p.x0)/w*std::clamp(std::round(scale*w),1.f,16.f);
        float y=(Dot(pos,p.up)-p.y0)/h*std::clamp(std::round(scale*h),1.f,16.f);
        float variation=form::HatchVariant(seed,p.first,int(std::floor(x)),int(std::floor(y)));
        float u=std::abs(x-std::floor(x)-.5f),v=std::abs(y-std::floor(y)-.5f);
        float d=std::max({u-.432f,v-.426f,(u+v-.756f)*.7071f});
        float lip=Sat(1.35f-42*std::abs(d));
        float cut=Sat(-d*21)*(.37f+.14f*variation);
        float vents=variation<.53f && u<.27f && v<.26f ? Sat(2-69*std::abs(v-std::round(v*12)/12)):0;
        float latch=Sat(1.5f-45*std::max(u-.096f,std::abs(v-.32f)-.02f));
        return {cut,lip,std::max(vents,latch),0};
    }
    if (group==48) {
        auto c=species[a.corners[3*t]]*weights.x+species[a.corners[3*t+1]]*weights.y+species[a.corners[3*t+2]]*weights.z;
        return {c.x,c.y,c.z,0};
    }
    float mask=0;
    for (auto k:cells[Index(Grid(pos.x),Grid(pos.y),Grid(pos.z))]) {
        auto& e=lines[k];
        mask=std::max(mask,Sat(1-Distance(pos,e.a,e.b)/e.radius));
    }
    return {mask,0,0,0};
}

int Grow(const MeshData& m,const form::Analysis& a,const std::string& kind,u32 seed,int count,float size,float age,std::ostream& out) {
    u32 index=1;
    auto tube=[&](float3 start,float3 end,float r0,float r1,int sides) {
        if (!out || Length(end-start)<1e-8f) return;
        float3 n=Normalize(end-start);
        float3 x=Normalize(Cross(n,std::abs(n.y)<.9f?float3{0,1,0}:float3{1,0,0})),y=Cross(n,x);
        for (int j=0;j<2;++j) for (int i=0;i<=sides;++i) {
            float u=float(i)/sides,angle=u*6.2831853f;
            float3 p=(j?end:start)+(x*std::cos(angle)+y*std::sin(angle))*(j?r1:r0);
            p=m.srcCenter+p*(1/std::max(m.srcScale,1e-8f));
            out<<"v "<<p.x<<" "<<p.y<<" "<<p.z<<"\nvt "<<u<<" "<<j<<"\n";
        }
        auto vertex=[&](u32 i){out<<" "<<i<<"/"<<i;};
        for (int i=0;i<sides;++i) {
            u32 lo=index+i,hi=lo+sides+1;
            out<<"f";vertex(lo);vertex(lo+1);vertex(hi+1);vertex(hi);out<<"\n";
        }
        out<<"f";for (int i=sides-1;i>=0;--i) vertex(index+i);
        out<<"\nf";for (int i=0;i<sides;++i) vertex(index+sides+1+i);
        out<<"\n";index+=2*(sides+1);
    };
    if (age<=0) return 0;
    out<<"o "<<kind<<"\nusemtl Growth\n";
    if (kind=="roots" || kind=="veins" || kind=="ribs") {
        auto tree=Network(m,a,kind=="roots"?1:kind=="ribs"?2:0,seed,count,size*.08f*age);
        for (auto& b:tree) tube(b.a,b.b,b.radius,b.radius*.88f,7);
        return int(tree.size());
    }
    auto bases=form::Colonize(m,a,seed,count,size,.92f,age,{0,1,0});
    u32 s=seed;
    for (auto& b:bases) {
        float3 x=Normalize(Cross(b.axis,std::abs(b.axis.z)<.9f?float3{0,0,1}:float3{1,0,0}));
        float3 y=Cross(b.axis,x);
        float h=b.size;
        if (kind=="crystals") {
            auto mid=b.root+b.axis*(h*.76f);
            tube(b.root,mid,h*.16f,h*.19f,6);
            tube(mid,b.root+b.axis*h,h*.19f,h*.002f,6);
        } else if (kind=="spines") {
            tube(b.root,b.root+b.axis*h,h*.13f,h*.002f,8);
        } else if (kind=="coral") {
            auto fork=[&](auto&& self,float3 p,float3 axis,float len,int level)->void {
                float3 q=p+axis*len;
                tube(p,q,len*.17f,len*.11f,7);
                if (level==3) return;
                float theta=Hash(++s)*6.2831853f;
                float3 v=x*std::sin(theta)+y*std::cos(theta);
                for (float sign:{-1.f,1.f}) self(self,q,Normalize(axis+v*(.65f*sign)+b.axis*.22f),len*.70f,level+1);
            };
            fork(fork,b.root,b.axis,h*.41f,0);
        } else {
            auto prev=b.root;
            float phase=Hash(++s)*6.2831853f;
            for (int i=1;i<=9;++i) {
                float t=i/9.f;
                bool thin=kind=="filaments";
                float3 next=b.root+b.axis*(h*t)+(x*std::sin(phase+6*t)+y*std::cos(phase+4*t))*(t*h*(thin?.22f:.05f));
                auto radius=[&](float u){return h*(thin?.026f*(1-.75f*u):.09f+.21f*std::sin(u*3.1f));};
                tube(prev,next,radius(t-1/9.f),radius(t),thin?5:10);
                prev=next;
            }
        }
    }
    return int(bases.size());
}
} // namespace sx::studio

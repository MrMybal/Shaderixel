#include "mesh/SurfaceAnalysis.h"
#include "mesh/MeshBake.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <ostream>

namespace sx::form {
namespace {
constexpr u32 none=~0u;
float3 Project(float3 v,float3 n) { return v-n*Dot(v,n); }
float3 Up(float3 n) {
    return Normalize(Project(std::abs(n.y)<.96f?float3{0,1,0}:float3{0,0,-1},n));
}
float3 Align(float3 x,float3 ref) { return Dot(x,ref)<0 ? x*(-1.f):x; }
float3 Point(const MeshData& m,u32 t,int k) { return m.vertices[m.indices[3*t+k]].pos; }
u32 Part(const MeshData& m,u32 t) { return t<m.triPart.size()?m.triPart[t]:0; }
u32 Slot(const MeshData& m,u32 t) { return t<m.triMaterial.size()?m.triMaterial[t]:0; }
u8 Tag(std::string name) {
    for (auto& c:name) c=char(std::tolower((unsigned char)c));
    auto has=[&](std::initializer_list<const char*> words) {
        for (auto s:words) if (name.find(s)!=std::string::npos) return true;
        return false;
    };
    return (has({"soudur","weld","cordon"})?Weld:0) |
           (has({"joint","gasket","seal","seam"})?Joint:0) |
           (has({"bolt","boulon","screw","rivet","fastener","hinge","charni","assembly","assemblage"})?Assembly:0);
}
float Random(u32 x) {
    x^=x>>16; x*=0x7feb352du; x^=x>>15; x*=0x846ca68bu; x^=x>>16;
    return (x&0xffffff)/16777216.f;
}

// Least squares fit dN = S dP in a local tangent plane. The eigenvector
// with least absolute normal variation runs along folds and cylinder axes.
void Field(Analysis& a,const std::vector<float3>& pos,std::vector<float3>& normals,
           const std::vector<std::vector<u32>>& adj) {
    a.fibers.resize(pos.size()); a.bend.resize(pos.size());
    for (auto& n:normals) n=Normalize(n);
    for (u32 i=0;i<pos.size();++i) {
        float3 n=normals[i],u=Up(n),v=Cross(n,u);
        float xx=0,xy=0,yy=0,ax=0,ay=0,bx=0,by=0;
        for (auto j:adj[i]) {
            float3 e=pos[j]-pos[i],dn=normals[j]-n;
            float x=Dot(e,u),y=Dot(e,v),r=x*x+y*y;
            if (r<1e-12f || Dot(normals[j],n)<.2f) continue;
            float du=Dot(dn,u)/r,dv=Dot(dn,v)/r;
            xx+=x*x/r; xy+=x*y/r; yy+=y*y/r;
            ax+=du*x; ay+=du*y; bx+=dv*x; by+=dv*y;
        }
        float det=xx*yy-xy*xy;
        a.fibers[i]=u;
        if (det<1e-5f) continue;
        float A=(ax*yy-ay*xy)/det,C=(by*xx-bx*xy)/det;
        float B=(ay*xx-ax*xy+bx*yy-by*xy)*.5f/det;
        float delta=std::hypot(A-C,2*B);
        a.bend[i]=std::clamp((A+C)*.07f,-1.f,1.f);
        if (delta<.04f*(1+std::abs(A+C))) continue;
        float angle=.5f*std::atan2(2*B,A-C)+(A+C>=0?1.57079633f:0.f);
        a.fibers[i]=u*std::cos(angle)+v*std::sin(angle);
        ++a.directional;
    }
    // Smooth a line field, never an oriented vector field (v and -v agree).
    for (int pass=0;pass<2;++pass) {
        auto smooth=a.fibers;
        for (u32 i=0;i<pos.size();++i) {
            float3 sum=a.fibers[i]*2.f;
            for (auto j:adj[i]) if (Dot(normals[i],normals[j])>.65f)
                sum=sum+Align(Project(a.fibers[j],normals[i]),a.fibers[i]);
            smooth[i]=Normalize(sum);
        }
        a.fibers.swap(smooth);
    }
}
} // namespace

void Classify(const MeshData& m,const std::vector<float3>& pos,const std::vector<float3>& normals,Analysis& a,std::vector<Line>& probes) {
    struct Edge { u32 lo,hi,corner; };
    const auto& w=a.corners;
    u32 nt=u32(normals.size());
    std::vector<float3> vn(pos.size());
    std::vector<float> area(nt);
    std::vector<Edge> edges; edges.reserve(w.size());
    std::vector<u32> other(w.size(),none);
    std::vector<std::vector<u32>> adj(pos.size());
    std::vector<u8> parts,slots;
    for (auto& part:m.partNames) parts.push_back(Tag(part));
    for (auto& mat:m.materials) slots.push_back(Tag(mat.name));
    a.tags.resize(nt);
    for (u32 t=0;t<nt;++t) {
        if (Part(m,t)<parts.size()) a.tags[t]|=parts[Part(m,t)];
        if (Slot(m,t)<slots.size()) a.tags[t]|=slots[Slot(m,t)];
        float3 p=Point(m,t,0);
        area[t]=.5f*Length(Cross(Point(m,t,1)-p,Point(m,t,2)-p));
        if (area[t]<1e-12f || w[3*t]==w[3*t+1] || w[3*t+1]==w[3*t+2] || w[3*t+2]==w[3*t]) {
            area[t]=0;
            continue;
        }
        for (int k=0;k<3;++k) {
            u32 i=w[3*t+k],j=w[3*t+(k+1)%3];
            vn[i]=vn[i]+normals[t]*area[t];
            if (i!=j) edges.push_back({std::min(i,j),std::max(i,j),3*t+k});
        }
    }
    std::sort(edges.begin(),edges.end(),[](Edge x,Edge y) {
        return x.lo!=y.lo?x.lo<y.lo:x.hi!=y.hi?x.hi<y.hi:x.corner<y.corner;
    });
    for (size_t i=0,end;i<edges.size();i=end) {
        auto e=edges[i];
        end=i+1;
        while (end<edges.size() && edges[end].lo==e.lo && edges[end].hi==e.hi) ++end;
        adj[e.lo].push_back(e.hi); adj[e.hi].push_back(e.lo);
        u32 t=e.corner/3;
        bool manifold=end==i+2;
        if (end==i+1) probes.push_back({pos[e.lo],pos[e.hi],t,t,0,false,false});
        if (manifold) {
            other[e.corner]=edges[i+1].corner/3;
            other[edges[i+1].corner]=t;
        }
        for (size_t k=i+1;k<end;++k) {
            u32 b=edges[k].corner/3;
            float cosine=Dot(normals[t],normals[b]);
            bool contact=Part(m,t)!=Part(m,b)||Slot(m,t)!=Slot(m,b)||!manifold;
            bool crease=cosine<.8660254f && cosine>-.97f;
            bool inside=crease && Dot(Point(m,b,(edges[k].corner%3+2)%3)-pos[e.lo],normals[t])>1e-6f;
            if (manifold && crease && !contact && !inside) {
                probes.push_back({pos[e.lo],pos[e.hi],t,t,0,false,false});
                probes.push_back({pos[e.lo],pos[e.hi],b,b,0,false,false});
            }
            u8 named=a.tags[t]|a.tags[b];
            if (!crease && !contact && !named) continue;
            u8 flags=named | (contact?Assembly:0) | (contact||crease?Joint:0) | (inside?Weld:0);
            if (flags) a.lines.push_back({pos[e.lo],pos[e.hi],t,b,flags,inside,contact});
        }
    }
    Field(a,pos,vn,adj);
    // Compare every face with the seed plane to avoid walking all the way around a cylinder.
    a.patchOf.assign(nt,none);
    for (u32 t=0;t<nt;++t) {
        if (a.patchOf[t]!=none || area[t]<1e-12f) continue;
        u32 id=u32(a.patches.size());
        Patch patch;
        patch.first=t; patch.n=normals[t]; patch.up=Up(patch.n); patch.right=Cross(patch.up,patch.n);
        a.patchOf[t]=id; patch.faces.push_back(t);
        for (size_t f=0;f<patch.faces.size();++f) {
            u32 b=patch.faces[f];
            patch.area+=area[b];
            for (int k=0;k<3;++k) {
                float3 p=Point(m,b,k);
                patch.center=patch.center+p*(area[b]/3);
                u32 j=other[3*b+k];
                if (j!=none && a.patchOf[j]==none && Part(m,j)==Part(m,t) && Slot(m,j)==Slot(m,t) &&
                    Dot(patch.n,normals[j])>.9986f) {
                    float d=0;
                    for (int l=0;l<3;++l) d=std::max(d,std::abs(Dot(Point(m,j,l)-Point(m,t,0),patch.n)));
                    if (d<.0015f) { a.patchOf[j]=id; patch.faces.push_back(j); }
                }
                if (j==none || a.patchOf[j]!=id) patch.border.emplace_back(p,Point(m,b,(k+1)%3));
            }
        }
        patch.center=patch.center*(1.f/patch.area);
        // Fit panel axes to the longest boundary, keeping text upright.
        float longest=0;
        float3 vertical=patch.up;
        for (auto& [p,q]:patch.border) {
            float3 e=Project(q-p,patch.n);
            if (Dot(e,e)<=longest) continue;
            longest=Dot(e,e);
            e=Normalize(e);
            if (std::abs(Dot(e,vertical))<.7071f) e=Cross(e,patch.n);
            patch.up=Align(e,vertical);
        }
        patch.right=Cross(patch.up,patch.n);
        for (auto b:patch.faces) for (int k=0;k<3;++k) {
            auto p=Point(m,b,k);
            float x=Dot(p,patch.right),y=Dot(p,patch.up);
            patch.x0=std::min(patch.x0,x); patch.x1=std::max(patch.x1,x);
            patch.y0=std::min(patch.y0,y); patch.y1=std::max(patch.y1,y);
        }
        a.patches.push_back(std::move(patch));
    }
}

// Grid pitch is snapped to whole modules per patch. Both channels share
// one frame even across UV islands and triangulation splits.
float2 Panels(const Patch& p,float3 pos,float scale,u32 seed) {
    float w=p.x1-p.x0,h=p.y1-p.y0;
    if (std::min(w,h)<.035f || p.area<.003f) return {};
    float cols=std::clamp(std::round(w*scale*.72f),1.f,48.f),rows=std::clamp(std::round(h*scale),1.f,48.f);
    float x=(Dot(pos,p.right)-p.x0)/w*cols,y=(Dot(pos,p.up)-p.y0)/h*rows;
    float cell=Random(u32(std::max(0.f,std::floor(x)))+73*u32(std::max(0.f,std::floor(y)))+seed*3571+p.first);
    float u=std::abs(x-std::floor(x)-.5f),v=std::abs(y-std::floor(y)-.5f);
    float dx=w/cols,dy=h/rows,r=std::min(dx,dy);
    float d=std::min((.5f-u)*dx,(.5f-v)*dy)/r;
    float seam=std::clamp(1.2f-24*d,0.f,1.f);
    float stud=std::clamp(1.55f-37*std::hypot((.5f-u)*dx/r-.096f,(.5f-v)*dy/r-.096f),0.f,1.f);
    float detail=stud;
    if (cell<.48f && u<.27f && v<.23f)
        detail=std::max(stud,std::clamp(1.5f-45*std::abs(v-std::round(v*10)*.1f),0.f,1.f));
    return {seam,detail};
}

float HatchVariant(u32 seed,u32 first,int x,int y) {
    u32 h=seed+u32(x+1)+773*u32(y+1)+first;
    h^=h>>16; h*=0x7feb352du; h^=h>>15; h*=0x846ca68bu; h^=h>>16;
    return (h&0xffffff)/16777216.f;
}
std::vector<Site> Place(const MeshData& m,const Analysis& a,float width,float height,float margin,
                       int count,int part,float3 facing,float minDot,const std::vector<Site>& taken,float3 eye,bool preferVisible,float hatchPitch,u32 hatchSeed) {
    struct Choice { Site site; float score; };
    std::vector<Choice> choices;
    float hw=width*.5f+margin,hh=height*.5f+margin,r=.5f*std::hypot(width,height);
    for (u32 id=0;id<a.patches.size();++id) {
        const auto& p=a.patches[id];
        if (p.area<4*hw*hh || p.x1-p.x0<2*hw || p.y1-p.y0<2*hh ||
            (part>=0 && Part(m,p.first)!=u32(part)) || Dot(p.n,facing)<minDot || p.border.empty()) continue;
        auto fit=[&](float3 c) {
            float clearance=1e9f;
            for (auto& [s,e]:p.border) {
                // In the rectangle's local coordinates, test its axes and the
                // segment normal. This also catches holes entirely inside it.
                float x=Dot(s-c,p.right)/hw,y=Dot(s-c,p.up)/hh;
                float z=Dot(e-c,p.right)/hw,w=Dot(e-c,p.up)/hh;
                float d=std::max({std::min(x,z),-std::max(x,z),std::min(y,w),-std::max(y,w),
                    std::abs(x*w-y*z)/std::max(1e-8f,std::abs(w-y)+std::abs(z-x))});
                if (d<1) return;
                clearance=std::min(clearance,d);
            }
            choices.push_back({{c,p.n,p.up,r,id},std::min(clearance,2.4f)+.35f*std::sqrt(p.area)+1.55f*Dot(p.n,facing)});
        };
        // On a virtual panel, only accept the flat center of an unvented
        // door. Test the original triangle as well as the entire perimeter.
        if (hatchPitch>0) {
            float w=p.x1-p.x0,h=p.y1-p.y0;
            int nx=std::clamp(int(std::round(hatchPitch*w)),1,16),ny=std::clamp(int(std::round(hatchPitch*h)),1,16);
            float dx=w/nx,dy=h/ny;
            if (width>.78f*dx || height>.52f*dy) continue;
            for (int j=0;j<ny;++j) for (int i=0;i<nx;++i) {
                if (HatchVariant(hatchSeed,p.first,i,j)<.53f) continue;
                auto c=p.center+p.right*(p.x0+(i+.5f)*dx-Dot(p.center,p.right))
                               +p.up*(p.y0+(j+.5f)*dy-Dot(p.center,p.up));
                for (auto t:p.faces) {
                    auto x=Point(m,t,0),e=Point(m,t,1)-x,f=Point(m,t,2)-x;
                    float d=Dot(Cross(e,f),p.n);
                    if (std::abs(d)<1e-12f) continue;
                    float u=Dot(Cross(c-x,f),p.n)/d,v=Dot(Cross(e,c-x),p.n)/d;
                    if (u>=-1e-5f && v>=-1e-5f && u+v<=1.00001f) {fit(x+e*u+f*v);break;}
                }
            }
            continue;
        }
        for (auto t:p.faces) {
            auto x=Point(m,t,0),e=Point(m,t,1)-x,f=Point(m,t,2)-x;
            float d=Dot(Cross(e,f),p.n);
            if (std::abs(d)<1e-12f) continue;
            float u=Dot(Cross(p.center-x,f),p.n)/d,v=Dot(Cross(e,p.center-x),p.n)/d;
            if (u>=-1e-5f && v>=-1e-5f && u+v<=1.00001f) {
                fit(x+e*u+f*v); break;
            }
        }
        // Bounded sampling for concave and perforated regions.
        size_t samples=std::min<size_t>(128,std::max<size_t>(8,80000/p.border.size()));
        for (size_t j=0;j<samples;++j) {
            u32 t=p.faces[j*p.faces.size()/samples];
            float u=Random(u32(j+1)*7919),v=Random(u32(j+1)*3571);
            if (u+v>1) { u=1-u; v=1-v; }
            fit(Point(m,t,0)*(1-u-v)+Point(m,t,1)*u+Point(m,t,2)*v);
        }
    }
    std::stable_sort(choices.begin(),choices.end(),[](auto& x,auto& y){return x.score>y.score;});
    std::vector<Site> out;
    if (choices.empty() || count<1) return out;
    MeshRaycaster rays;
    rays.Build(m);
    std::vector<u8> used(a.patches.size());
    // Prefer a first mark on distinct visible panels, then fill the
    // requested budget with other visible sites and finally other sides.
    for (int pass=preferVisible?0:2;pass<4;++pass) for (auto& c:choices) {
        if (pass%2==0 && used[c.site.patch]) continue;
        auto overlaps=[&](const Site& s) { return Length(s.pos-c.site.pos)<s.radius+r+margin; };
        if (std::any_of(taken.begin(),taken.end(),overlaps)||std::any_of(out.begin(),out.end(),overlaps)) continue;
        // A separate shell can cover a valid patch. Check the center
        // and four corners for nearby blockers on the receiving side.
        const auto& patch=a.patches[c.site.patch];
        if (pass<2) {
            float3 toEye=eye-c.site.pos;
            if (Dot(patch.n,toEye)<.1f*Length(toEye) ||
                rays.Ray(c.site.pos+patch.n*.002f,Normalize(toEye),Length(toEye),nullptr,nullptr)) continue;
        }
        auto blocked=[&](float x,float y) {
            float3 p=c.site.pos+patch.right*x+patch.up*y;
            return rays.Ray(p+patch.n*.002f,patch.n,std::clamp(r,.02f,.25f),nullptr,nullptr);
        };
        if (blocked(0,0)||blocked(hw,hh)||blocked(hw,-hh)||blocked(-hw,hh)||blocked(-hw,-hh)) continue;
        out.push_back(c.site);
        used[c.site.patch]=1;
        if (int(out.size())==count) return out;
    }
    return out;
}

std::vector<Sprout> Colonize(const MeshData& m,const Analysis& a,u32 seed,int count,float size,float moisture,float age,float3 up) {
    std::vector<Sprout> out;
    if (age<=0 || moisture<=0) return out;
    std::vector<double> cdf;
    double total=0;
    for (u32 t=0;t<a.patchOf.size();++t) {
        if (a.patchOf[t]!=none) {
            float3 p=Point(m,t,0),n=a.patches[a.patchOf[t]].n;
            float bend=0;
            for (u32 k=0;k<3;++k) bend+=a.bend[a.corners[3*t+k]]/3;
            float exposure=std::clamp(.48f+.52f*Dot(n,up)-.28f*bend,0.f,1.f);
            total+=Length(Cross(Point(m,t,1)-p,Point(m,t,2)-p))*exposure*exposure;
        }
        cdf.push_back(total);
    }
    if (!total) return out;
    MeshRaycaster rays;
    rays.Build(m);
    auto grow=[&](float3 root,float3 axis,float h) {
        if (rays.Ray(root+axis*.0001f,axis,h,nullptr,nullptr)) return false;
        for (auto& b:out) if (Length(root-b.root)<(h+b.size)*.45f ||
            Length(root+axis*h-(b.root+b.axis*b.size))<(h+b.size)*.52f) return false;
        out.push_back({root,axis,h});
        return true;
    };
    for (int i=0;i<count*16 && int(out.size())<count;++i) {
        u32 s=seed*3253+i*11;
        u32 t=u32(std::upper_bound(cdf.begin(),cdf.end(),total*Random(s+1))-cdf.begin());
        if (t>=cdf.size()) continue;
        float u=Random(s+2),v=Random(s+3);
        if (u+v>1) { u=1-u; v=1-v; }
        float3 root=Point(m,t,0)*(1-u-v)+Point(m,t,1)*u+Point(m,t,2)*v;
        float3 n=a.patches[a.patchOf[t]].n;
        float patch=.5f+.25f*std::sin(15*root.x+9*root.y+seed)+.25f*std::cos(24*root.z-12*root.y+seed);
        if (Random(s+4)>patch*moisture*age || patch<.66f-.4f*moisture) continue;
        float h=size*(.35f+.65f*Random(s+5))*age;
        float3 axis=Normalize(n+up*.65f+a.fibers[a.corners[3*t]]*((Random(s+6)-.5f)*.38f));
        if (!grow(root,axis,h)) continue;
        // Nearby fruiting bodies grow from the same colony. Reproject
        // every foot onto the actual surface, including on curved hosts.
        float3 x=Up(n),y=Cross(n,x);
        int neighbors=int(6*age*moisture);
        for (int j=0;j<neighbors && int(out.size())<count;++j) {
            float angle=Random(s+7)*6.2831853f+2.3999632f*j;
            float3 radial=x*std::cos(angle)+y*std::sin(angle);
            float3 p=root+radial*(h*(1.1f+.2f*j)),base,normal;
            if (!rays.Ray(p+n*(.45f*h),n*(-1.f),.9f*h,&base,&normal) || Dot(n,normal)<.8f) continue;
            grow(base,Normalize(normal+up*.7f+radial*.19f),h*(.43f+.41f*Random(13*s+j)));
        }
    }
    return out;
}

bool WriteFungi(const MeshData& m,const std::vector<Sprout>& roots,std::ostream& out) {
    constexpr int sides=16;
    const float2 rings[]={{0,0},{.11f,0},{.076f,.38f},{.104f,.72f},{.48f,.68f},{.49f,.73f},{.32f,.92f},{.16f,.99f},{0,1.02f}};
    size_t base=1;
    for (auto& sprout:roots) {
        float3 axis=sprout.axis,x=Up(axis),y=Cross(axis,x);
        out<<"o Colony_"<<base<<"\n";
        for (int j=0;j<9;++j) for (int k=0;k<=sides;++k) {
            float u=float(k)/sides,angle=u*6.2831853f;
            float3 radial=x*std::cos(angle)+y*std::sin(angle);
            float flare=j>=4?.74f+.26f*Random(u32(base)):1.f;
            float bend=std::sin(rings[j].y*3.1f)*.1f*(Random(u32(base)+42)-.5f);
            float3 p=axis*rings[j].y+radial*(flare*rings[j].x*(1+.04f*std::sin(angle*3)))+x*bend;
            p=m.srcCenter+(sprout.root+p*sprout.size)*(1/std::max(m.srcScale,1e-8f));
            out<<"v "<<p.x<<" "<<p.y<<" "<<p.z<<"\nvt "<<u<<" "<<float(j)/8<<"\n";
        }
        for (int j=0;j<8;++j) {
            if (j==0 || j==3 || j==4) out<<"usemtl "<<(j==0?"Stipe":j==3?"Gills":"Cap")<<"\n";
            for (int k=0;k<sides;++k) {
                size_t l=base+j*(sides+1)+k,h=l+sides+1;
                auto tri=[&](size_t i,size_t b,size_t c) {
                    out<<"f "<<i<<"/"<<i<<" "<<b<<"/"<<b<<" "<<c<<"/"<<c<<"\n";
                };
                if (j) tri(l,l+1,h);
                if (j!=7) tri(l+1,h+1,h);
            }
        }
        base+=9*(sides+1);
    }
    return bool(out);
}
} // namespace sx::form

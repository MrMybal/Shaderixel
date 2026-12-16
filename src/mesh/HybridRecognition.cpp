#include "mesh/HybridRecognition.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <sstream>

namespace sx::studio {
namespace {
std::string Words(std::string s) {
    for (auto& ch:s) {
        auto c=static_cast<unsigned char>(ch);
        if (c<128) ch=std::isalnum(c)?char(std::tolower(c)):' ';
    }
    return " "+s+" ";
}
bool Any(const std::string& words,const char* terms) {
    std::istringstream input(terms);
    for (std::string term;input>>term;) if (words.find(" "+term+" ")!=std::string::npos) return true;
    return false;
}
std::string Hint(const std::string& words) {
    if (Any(words,"dalle base socle footing plinth slab pedestal")) return "base";
    if (Any(words,"clip clamp retaining agrafe agrafes collier bride")) return "clip";
    if (Any(words,"panel panneau cover capot casing housing coffrage")) return "panel";
    if (Any(words,"leaf vantail battant")) return "door";
    if (Any(words,"conduite tubing hose durite")) return "pipe";
    if (Any(words,"guardrail railing garde balustrade")) return "frame";
    for (int i=1;i<classicRoleCount;++i) if (Any(words,roles[i].terms)) return roles[i].name;
    return "";
}
bool Organic(const std::string& s) {
    return s=="shell" || s=="skin" || s=="muscle" || s=="horn" || s=="root";
}
bool Metal(const std::string& words) {
    return Any(words,"metal métal acier steel bronze laiton brass chrome aluminium aluminum iron fonte cuivre copper argent silver inox");
}
struct Shape {
    std::string kind,part,material;
    bool metal=false;
    float length=0,width=0,depth=0;
    double edge=0,edge2=0,radius2=0,volume=0;
    int copies=0;
};
bool Close(double x,double y) {return std::abs(x-y)<=.002*std::max(std::abs(x),std::abs(y))+1e-10;}
bool Same(const Region& a,const Shape& x,const Region& b,const Shape& y) {
    // Translation / rotation invariant moments. Never merge across a material seam or two named functions.
    return a.slot==b.slot && a.count==b.count && x.part==y.part && x.kind==y.kind &&
        Close(a.area,b.area) && Close(x.edge,y.edge) && Close(x.edge2,y.edge2) &&
        Close(x.radius2,y.radius2) && Close(x.volume,y.volume);
}
Shape Measure(const MeshData& m,const Region& r,const std::vector<u32>& faces,float largest,bool planes) {
    Shape s;
    auto part=Words(r.part<m.partNames.size()?m.partNames[r.part]:m.name);
    s.part=Hint(part);
    if (r.slot<m.materials.size()) {
        auto& mat=m.materials[r.slot];
        auto words=Words(mat.name);
        s.material=Hint(words);
        s.metal=Metal(words) || mat.metallic>=.55f;
    }
    auto point=[&](u32 t,int k){return m.vertices[m.indices[3*t+k]].pos;};
    auto origin=point(r.first,0);
    double sum[3]={};
    float biggest=0;
    float3 normal={0,1,0};
    for (auto t:faces) {
        auto a=point(t,0),b=point(t,1),c=point(t,2);
        auto n=Cross(b-a,c-a);
        float area=Length(n);
        if (area>biggest) {biggest=area;normal=Normalize(n);}
        s.volume+=Dot(a-origin,n);
        for (int j=0;j<3;++j) {
            auto p=point(t,j)-origin,d=point(t,j)-point(t,(j+1)%3);
            sum[0]+=p.x;sum[1]+=p.y;sum[2]+=p.z;
            s.radius2+=Dot(p,p);
            double edge=Dot(d,d);
            s.edge+=edge;s.edge2+=edge*edge;
        }
    }
    s.volume=std::abs(s.volume);
    for (double v:sum) s.radius2-=v*v/(3.*faces.size());
    // Resolve the other two axes even for near-planar plates rotated away from the world axes.
    auto axis=r.axis;
    auto side=Cross(axis,normal);
    if (Length(side)<.01f) side=Cross(axis,std::abs(axis.y)<.8f?float3{0,1,0}:float3{1,0,0});
    side=Normalize(side);
    auto up=Normalize(Cross(side,axis));
    float3 axes[]={axis,side,up};
    float low[]={1e9f,1e9f,1e9f},high[]={-1e9f,-1e9f,-1e9f};
    float flat=0,lateral=0;
    float bins[16]={};
    for (auto t:faces) {
        auto a=point(t,0),b=point(t,1),c=point(t,2);
        for (auto p:{a,b,c}) for (int i=0;i<3;++i) {
            float v=Dot(p,axes[i]);low[i]=std::min(low[i],v);high[i]=std::max(high[i],v);
        }
        auto n=Cross(b-a,c-a);
        float area=Length(n)*.5f;
        if (area<1e-13f) continue;
        n=Normalize(n);
        if (std::abs(Dot(n,normal))>.985f) flat+=area;
        if (std::abs(Dot(n,axis))<.32f) {
            lateral+=area;
            int bin=int((std::atan2(Dot(n,up),Dot(n,side))+3.141593f)*2.546479f)&15;
            bins[bin]+=area;
        }
    }
    int sectors=0;
    for (auto area:bins) if (area>.023f*lateral) ++sectors;
    float d[]={high[0]-low[0],high[1]-low[1],high[2]-low[2]};
    std::sort(d,d+3);
    s.length=d[2];s.width=d[1];s.depth=d[0];
    // Rounded outlines also have a wide normal distribution. A shaft needs side
    // normals perpendicular to its axis and radial about a common centre.
    bool round=sectors>=6 && lateral>.48f*r.area && d[0]>.58f*d[1];
    bool stepped=false;
    if (round) {
        float radial=0;
        double radius=0,radiusSq=0;
        for (auto t:faces) {
            auto a=point(t,0),b=point(t,1),c=point(t,2);
            auto n=Cross(b-a,c-a);
            float area=Length(n)*.5f;
            if (area<1e-13f) continue;
            n=Normalize(n);
            if (std::abs(Dot(n,axis))>=.32f) continue;
            auto p=(a+b+c)*(1.f/3);
            auto v=side*(Dot(p,side)-.5f*(low[1]+high[1]))+up*(Dot(p,up)-.5f*(low[2]+high[2]));
            float distance=Length(v);
            if (std::abs(Dot(n,v))>.9f*distance) radial+=area;
            radius+=area*distance;
            radiusSq+=area*distance*distance;
        }
        round=radial>.75f*lateral;
        stepped=radiusSq*lateral>1.04*radius*radius;
    }
    if (planes) s.kind="surface";
    else if (round && d[2]>1.45f*d[1]) s.kind=stepped?"turned shaft":"cylinder";
    else if (round && r.area<.025f*largest) s.kind="round fastener";
    else if (d[0]<.21f*d[1] && flat>.4f*r.area) s.kind="plate";
    else if (d[2]>3.2f*d[1] && flat>.12f*r.area) s.kind="beam";
    else if (flat>.23f*r.area) s.kind="block";
    else if (r.count>250 && sectors>=6) s.kind="curved";
    else s.kind="compound";
    return s;
}
struct Projection {
    Bitmap view{0,0},map{0,0};
    u32 Id(int k) const {
        auto p=map.rgba.data()+4*k;
        return (u32(p[0])<<16)|(u32(p[1])<<8)|p[2];
    }
};
// Each strip pairs the highlighted assembly with a newly rasterized close-up.
// The identifier lives in a separate gutter, never on a small fastener.
bool Strip(Bitmap& board,int row,const MeshData& m,const Layout& l,const Projection& p,u32 id,int angle) {
    int y0=328*row;
    board.Rect(0,y0,board.w,328,0x151820);
    board.Text(std::to_string(id),8,y0+148,3,0xffcb65);
    std::vector<u32> unused;
    auto detail=View(m,l,angle,0,0,unused,nullptr,id);
    for (int y=0;y<320;++y) for (int x=0;x<320;++x) {
        int base=(2*y)*640+2*x;
        int g=0,total[3]={},amber=0;
        for (int k:{base,base+1,base+640,base+641}) {
            if (p.Id(k)==id) amber=std::max(amber,int(p.view.rgba[k*4]));
            g+=p.view.rgba[k*4];
            for (int j=0;j<3;++j) total[j]+=detail.rgba[k*4+j];
        }
        u32 rgb=amber?0xff8010:0x010101*(g/5);
        board.Rect(156+x,y0+y+4,1,1,rgb);
        board.Rect(480+x,y0+y+4,1,1,(total[0]/4<<16)|(total[1]/4<<8)|(total[2]/4));
    }
    // Flood the empty border of the isolated image. A genuine through-opening
    // stays enclosed, unlike a notch or space behind an unrelated part.
    constexpr int size=320;
    std::vector<u8> mask(size*size);
    int solid=0;
    for (int i=0;i<size*size;++i) {
        mask[i]=board.rgba[4*((y0+4+i/size)*board.w+480+i%size)]>60;
        solid+=mask[i];
    }
    std::vector<int> queue{0};
    mask[0]=1;
    auto visit=[&](int i) {
        if (!mask[i]) {mask[i]=1;queue.push_back(i);}
    };
    for (size_t j=0;j<queue.size();++j) {
        int i=queue[j];
        if (i>=size) visit(i-size);
        if (i<size*(size-1)) visit(i+size);
        if (i%size) visit(i-1);
        if (i%size<size-1) visit(i+1);
    }
    return int(size*size-queue.size())-solid>std::max(800,solid/8);
}
} // namespace

HybridPlan PrepareHybrid(const MeshData& m,const Layout& l,u32 offset,u32 count,const std::string& context) {
    HybridPlan plan;
    if (offset>=l.regions.size() || !count || l.regions.size()>0xffffff) return plan;
    count=std::min({count,24u,u32(l.regions.size())-offset});
    Projection views[4];
    std::vector<u32> visible;
    for (int i=0;i<4;++i) views[i].view=View(m,l,i,offset,count,visible,&views[i].map);
    std::sort(visible.begin(),visible.end());
    visible.erase(std::unique(visible.begin(),visible.end()),visible.end());
    std::erase_if(visible,[&](u32 id){return l.regions[id-1].source=="review";});
    if (visible.empty()) return plan;
    float largest=0,bottom=1e9f,top=-1e9f;
    u32 parts=0;
    for (auto& r:l.regions) if (r.source!="collision") {
        largest=std::max(largest,r.area);
        bottom=std::min(bottom,r.lo.y);top=std::max(top,r.hi.y);
        ++parts;
    }
    // Context is mesh-wide, independent of pagination. Do not send imported text to the model.
    bool industrial=false,organic=false;
    auto inspect=[&](const std::string& name){
        auto words=Words(name),role=Hint(words);
        if (Organic(role)) organic=true;
        else if (!role.empty() || Metal(words) || Any(words,"factory industrial chantier mechanical machine")) industrial=true;
    };
    inspect(m.name);
    for (auto& n:m.partNames) if (!CollisionProxy(n)) inspect(n);
    for (auto& mat:m.materials) {inspect(mat.name);industrial|=mat.metallic>=.55f;}
    std::vector<int> candidate(l.regions.size(),-1);
    std::vector<std::vector<u32>> triangles;
    for (u32 i=0;i<l.regions.size();++i) {
        auto& r=l.regions[i];
        if (r.source=="collision" || !std::ranges::any_of(visible,[&](u32 id){
            auto& target=l.regions[id-1];
            return r.slot==target.slot && r.count==target.count && Close(r.area,target.area);
        })) continue;
        candidate[i]=int(triangles.size());
        triangles.emplace_back();
    }
    double aligned=0,area=0;
    for (u32 t=0;t<l.face.size();++t) {
        auto i=l.face[t];
        if (candidate[i]>=0) triangles[candidate[i]].push_back(t);
        if (l.regions[i].source=="collision") continue;
        auto point=[&](int j){return m.vertices[m.indices[3*t+j]].pos;};
        auto n=Cross(point(1)-point(0),point(2)-point(0));
        float a=Length(n);area+=a;
        if (std::max({std::abs(n.x),std::abs(n.y),std::abs(n.z)})>.998f*a) aligned+=a;
    }
    industrial|=aligned>.54*area;
    plan.context=context=="auto"?(industrial?(organic?"mixed":"industrial"):(organic || aligned<.04*area?"organic":"mixed")):context;
    std::vector<Shape> shapes(triangles.size());
    for (u32 i=0;i<candidate.size();++i) if (candidate[i]>=0) {
        int k=candidate[i];
        auto& r=l.regions[i];
        auto& s=shapes[k];
        s=Measure(m,r,triangles[k],largest,l.planes);
        // Keep a footing separate from a matching upper crossbar. Mesh coordinates are Y-up.
        if (parts>=3 && !l.planes && r.area>=largest*.5f) {
            bool support=s.length>.45f && top>bottom && r.lo.y<=bottom+.035f*(top-bottom) &&
                r.hi.y<bottom+.32f*(top-bottom);
            if (support && (s.kind=="beam" || s.kind=="block" || s.kind=="plate")) s.kind="footing";
            else if (s.kind=="block") s.kind="assembly block";
        }
    }
    u32 hits[4][24]={};
    for (int i=0;i<4;++i) for (int k=0;k<640*640;++k) {
        u32 local=views[i].Id(k)-1-offset;
        if (local<count) ++hits[i][local];
    }
    std::vector<u32> grouped;
    for (auto id:visible) {
        if (std::ranges::find(grouped,id)!=grouped.end()) continue;
        auto& r=l.regions[id-1];
        auto& s=shapes[candidate[id-1]];
        Json group=Json::Object();
        std::vector<u32> members;
        for (u32 i=0;i<candidate.size();++i) if (candidate[i]>=0 && Same(r,s,l.regions[i],shapes[candidate[i]])) {
            ++s.copies;
            if (std::binary_search(visible.begin(),visible.end(),i+1) &&
                std::ranges::find(grouped,i+1)==grouped.end()) {
                members.push_back(i+1);grouped.push_back(i+1);group["members"].Push(i+1);
            }
        }
        int best=0,pixels=0;
        u32 representative=id;
        for (int i=0;i<4;++i) {
            for (auto member:members) if (int(hits[i][member-1-offset])>pixels) {
                pixels=int(hits[i][member-1-offset]);best=i;representative=member;
            }
        }
        auto kind=s.kind;
        bool isSmall=r.area<largest*.025f;
        if (!l.planes && isSmall && s.copies>=3 && s.length>1.45f*s.width && s.length<.28f &&
            (kind=="curved" || kind=="compound" || kind=="beam" || kind=="plate") &&
            s.depth<.32f*s.length && r.count>=36) kind="retaining strip";
        group["id"]=representative;group["copies"]=s.copies;group["shape"]=kind;
        group["view"]=best;group["pixels"]=pixels;group["metal"]=s.metal;
        group["partRole"]=s.part;group["materialRole"]=s.material;
        group["dominant"]=r.area>=largest*.5f;
        group["thin"]=s.depth<.23f*s.width;
        group["small"]=isSmall;
        plan.groups.Push(std::move(group));
    }
    Json measured=Json::Array();
    for (int i=0;i<int(plan.groups.Size());++i) {
        if (i%6==0) plan.boards.emplace_back(804,328*std::min(6,int(plan.groups.Size())-i));
        auto group=plan.groups.At(i);
        int angle=group["view"].I();
        if (Strip(plan.boards.back(),i%6,m,l,views[angle],group["id"].U(),angle) &&
            group["dominant"].B() && !l.planes && group["shape"].S()!="cylinder")
            group["shape"]="open frame";
        measured.Push(std::move(group));
    }
    plan.groups=std::move(measured);
    return plan;
}

std::string HybridPrompt(const HybridPlan& plan) {
    std::ostringstream s;
    s<<"Classify the orange parts in this "<<plan.context<<" asset. Each row: ID, assembly, isolated detail. "
        "Label only the highlighted piece, not the whole assembly. Use these measured clues:\n";
    for (auto& g:plan.groups.Elements()) {
        s<<g["id"].U()<<" "<<g["shape"].S()<<", "<<g["copies"].U()<<" copies";
        if (g["small"].B()) s<<", small";
        if (g["metal"].B()) s<<", metal";
        if (!g["partRole"].S().empty()) s<<", parent hint "<<g["partRole"].S();
        if (!g["materialRole"].S().empty()) s<<", material hint "<<g["materialRole"].S();
        s<<"\n";
    }
    s<<"Choices: ";
    for (auto& role:roles) s<<role.name<<" ";
    s<<". Frame includes structural beams and guardrails. Base means supporting slab. "
       "Shell is organic chitin only. Rail guides a sliding object. Pipe carries fluid. "
       "Clip is a small retaining strap or clamp. Use unknown if unclear. Return JSON ID to role, no explanation.";
    return s.str();
}

bool ResolveHybrid(const HybridPlan& plan,const Json& answers,Json& result) {
    if (!answers.IsObject() || answers.Size()!=plan.groups.Size()) return false;
    Json groups=Json::Array(),accepted=Json::Array(),uncertain=Json::Array();
    for (auto group:plan.groups.Elements()) {
        auto visual=answers[std::to_string(group["id"].U())].S();
        if (Lookup(visual)<0) return false;
        auto part=group["partRole"].S(),mat=group["materialRole"].S(),kind=group["shape"].S();
        bool main=group["dominant"].B(),metal=group["metal"].B(),isSmall=group["small"].B();
        bool repeated=group["copies"].U()>=3,industrial=plan.context=="industrial";
        bool hard=industrial || metal || (plan.context=="mixed" && !Organic(part) && !Organic(mat));
        std::string shape;
        if (hard && kind=="footing") shape="base";
        else if (hard && kind=="assembly block") shape="frame";
        else if (hard && kind=="retaining strip") shape="clip";
        else if (hard && kind=="round fastener" && repeated) shape="bolt";
        else if (hard && (kind=="beam" || kind=="open frame")) shape="frame";
        else if (hard && kind=="plate") shape="panel";
        else if (hard && kind=="cylinder" && !isSmall) shape="pipe";
        // A part name shared by the entire asset is weaker than a local material slot.
        // Never allow an organic coating on explicit metal based on vision alone.
        std::string chosen="unknown",reason="ambiguous";
        double score=0;
        auto choose=[&](std::string role,double confidence,std::string why) {
            chosen=role;score=confidence;reason=why;
        };
        bool conflict=(metal || industrial) && Organic(visual);
        bool named=!part.empty() && (main || part==visual || part==shape);
        if (!mat.empty() && (mat==visual || mat==shape || mat==part) && !(Organic(mat) && metal))
            choose(mat,.93,"material agreement");
        else if (metal && Organic(mat)) reason="material conflict";
        else if (kind!="surface" && mat=="base" && (kind=="block" || kind=="plate" || main))
            choose(mat,.83,"support material");
        else if (shape=="bolt" || shape=="clip") {
            if (!mat.empty() && mat!=shape && mat!=visual) reason="fastener conflict";
            else choose(shape,shape==visual?.92:.74,"repeated fastener");
        } else if (named && part=="piston" && (kind=="turned shaft" || kind=="cylinder" || kind=="curved" || visual==part))
            choose(part,.9,"actuator geometry");
        else if (named && part=="door" && (group["thin"].B() || kind=="plate" || visual==part) && mat.empty())
            choose(part,.86,"door evidence");
        else if (named && part=="pipe" && (kind=="cylinder" || kind=="curved" || visual==part))
            choose(part,.87,"tube evidence");
        else if (named && part==visual && !conflict) choose(part,.91,"part agreement");
        else if (!shape.empty() && shape==visual) choose(shape,.85,"geometry agreement");
        else if (shape=="base" && mat.empty() && !named)
            choose(shape,.8,"lower support");
        else if (shape=="frame" && kind=="assembly block" && mat.empty() && !named && visual!="armor")
            choose(shape,.7,"structural volume");
        else if (shape=="frame" && kind=="open frame" && mat.empty() && !named)
            choose(shape,.77,"through opening");
        else if (shape=="frame" && group["copies"].U()>=2 && mat.empty() && !named)
            choose(shape,.78,"repeated structure");
        else if (!mat.empty() && mat!=visual) reason="material conflict";
        else if (conflict || (plan.context=="organic" && !Organic(visual) && !metal && !named))
            reason="context conflict";
        else if (visual!="unknown" && (visual=="door" || visual=="handle") && repeated && isSmall)
            reason="scale conflict";
        else if (visual!="unknown" && (visual=="bolt" || visual=="clip") && !isSmall && !named)
            reason="scale conflict";
        else if (visual!="unknown" && (!named || visual==part || kind=="surface"))
            choose(visual,.63,"vision compatible");
        else if (shape=="panel" && industrial && !named) choose(shape,.62,"flat geometry");
        group["geometryRole"]=shape;group["visualRole"]=visual;group["role"]=chosen;group["reason"]=reason;
        for (auto& member:group["members"].Elements()) {
            Json row=Json::Object();row["id"]=member;row["source"]="hybrid";
            row["confidence"]=score;row["role"]=chosen;
            (score>=.6?accepted:uncertain).Push(std::move(row));
        }
        groups.Push(std::move(group));
    }
    result["hybrid"]=true;result["context"]=plan.context;result["groups"]=std::move(groups);
    result["assignments"]=std::move(accepted);result["uncertain"]=std::move(uncertain);
    return true;
}
} // namespace sx::studio

#include "mesh/SurfaceStudio.h"
#include <algorithm>
#include <cstdio>

namespace sx::studio {
Bitmap::Bitmap(int width,int height):w(width),h(height),rgba(size_t(w)*h*4) {}
void Bitmap::Rect(int x,int y,int width,int height,u32 rgb) {
    for (int j=std::max(0,y);j<std::min(h,y+height);++j) for (int i=std::max(0,x);i<std::min(w,x+width);++i) {
        auto dst=rgba.data()+(w*j+i)*4;
        dst[0]=u8(rgb>>16);dst[1]=u8(rgb>>8);dst[2]=u8(rgb);dst[3]=255;
    }
}
void Bitmap::Text(const std::string& s,int x,int y,int scale,u32 rgb) {
    // Five columns per glyph, least significant bit at the top.
    static constexpr u8 alphabet[][5]={
        {62,81,73,69,62},{0,66,127,64,0},{66,97,81,73,70},{33,65,69,75,49},{24,20,18,127,16},
        {39,69,69,69,57},{60,74,73,73,48},{1,113,9,5,3},{54,73,73,73,54},{6,73,73,41,30},
        {126,17,17,17,126},{127,73,73,73,54},{62,65,65,65,34},{127,65,65,34,28},{127,73,73,73,65},
        {127,9,9,9,1},{62,65,73,73,122},{127,8,8,8,127},{0,65,127,65,0},{32,64,65,63,1},
        {127,8,20,34,65},{127,64,64,64,64},{127,2,12,2,127},{127,4,8,16,127},{62,65,65,65,62},
        {127,9,9,9,6},{62,65,81,33,94},{127,9,25,41,70},{70,73,73,73,49},{1,1,127,1,1},
        {63,64,64,64,63},{31,32,64,32,31},{127,32,24,32,127},{99,20,8,20,99},{7,8,112,8,7},
        {97,81,73,69,67},{8,8,8,8,8},{0,0,95,0,0},{0,0,0,0,0}
    };
    for (char c:s) {
        int k=c>='0'&&c<='9'?c-'0':c>='A'&&c<='Z'?c-'A'+10:c=='-'?36:c=='!'?37:38;
        for (int i=0;i<5;++i) for (int j=0;j<7;++j) if (alphabet[k][i]&(1<<j))
            Rect(x+i*scale,y+j*scale,scale,scale,rgb);
        x+=6*scale;
    }
}
Bitmap Sign(const std::string& type,const std::string& label,u32 seed) {
    Bitmap b(768,256);
    const u32 dark=0x14191c,accent=type=="warning"?0xffbd37:type=="arrow"?0x6eedcd:0xe9e9d8;
    b.Rect(6,6,756,244,accent);b.Rect(12,12,744,232,dark);
    if (type=="warning") {
        for (int j=0;j<155;++j) {
            int r=int(j*.55);
            b.Rect(120-r,40+j,2*r+1,1,accent);
        }
        b.Text("!",100,103,8,dark);
    } else if (type=="arrow") {
        b.Rect(36,105,110,46,accent);
        for (int i=0;i<85;++i) b.Rect(126+i,43+i,1,170-i*2,accent);
    } else {
        for (int j=0;j<13;++j) for (int i=0;i<13;++i) {
            seed=seed*1664525u+1013904223u;
            if ((seed>>31)||!i||j==12) b.Rect(37+i*13,43+j*13,13,13,accent);
        }
    }
    int unit=std::clamp(490/std::max(6,int(label.size())*6),3,13);
    b.Text(label,233,128-unit*7/2,unit,accent);
    for (int j=0;j<2;++j) for (int k=0;k<15;++k) b.Rect(233+33*k,j?205:43,28,8,accent);
    return b;
}

Bitmap View(const MeshData& m,const Layout& l,int angle,u32 offset,u32 count,std::vector<u32>& visible,Bitmap* idMap,u32 focus) {
    constexpr int side=640;
    Bitmap image(side,side);image.Rect(0,0,side,side,0x1e222b);
    float phi=.58f+angle*1.57079633f;
    auto front=Normalize(float3{std::sin(phi),angle%2?-.46f:.46f,-std::cos(phi)});
    auto right=Normalize(Cross(front,{0,1,0})),up=Cross(right,front);
    // Fit a single part in projection, retaining its original depth and fine geometry.
    float sx=0,sy=0,scale=302;
    if (focus) {
        float xmin=1e9f,ymin=1e9f,xmax=-1e9f,ymax=-1e9f;
        for (u32 t=0;t<l.face.size();++t) if (l.face[t]+1==focus) for (int j=0;j<3;++j) {
            auto p=m.vertices[m.indices[3*t+j]].pos;
            float x=Dot(p,right),y=Dot(p,up);
            xmin=std::min(xmin,x);xmax=std::max(xmax,x);
            ymin=std::min(ymin,y);ymax=std::max(ymax,y);
        }
        sx=(xmin+xmax)*.5f;sy=(ymin+ymax)*.5f;
        scale=572/std::max({xmax-xmin,ymax-ymin,1e-6f});
    }
    auto screen=[&](float3 p){return float3{320+scale*(Dot(p,right)-sx),320-scale*(Dot(p,up)-sy),Dot(p,front)};};
    std::vector<float> z(side*side,-5);
    std::vector<u32> ids(side*side,~0u);
    for (u32 t=0;t<l.face.size();++t) {
        u32 id=l.face[t];
        if ((focus && id+1!=focus) || l.regions[id].source=="collision") continue;
        auto point=[&](int k){return m.vertices[m.indices[3*t+k]].pos;};
        auto p=point(0),q=point(1),r=point(2);
        auto a=screen(p),b=screen(q),c=screen(r);
        auto e=b-a,f=c-a;
        float det=e.x*f.y-e.y*f.x;
        if (std::abs(det)<1e-8f) continue;
        auto n=Normalize(Cross(q-p,r-p));
        float shade=.42f+.58f*std::abs(Dot(n,Normalize(front+up*.7f-right*.54f)));
        u32 color=id>=offset && id-offset<count?0x7394a9:0x57595c;
        if (id>=offset && id-offset<count) color=0x868686u|((id*2654435761u)&0x796969u);
        if (idMap) color=0xd6d6d6;
        if (focus) color=0xffbd55;
        int x0=std::max(0,int(std::min({a.x,b.x,c.x}))),x1=std::min(side-1,int(std::max({a.x,b.x,c.x})));
        int y0=std::max(0,int(std::min({a.y,b.y,c.y}))),y1=std::min(side-1,int(std::max({a.y,b.y,c.y})));
        for (int y=y0;y<=y1;++y) for (int x=x0;x<=x1;++x) {
            float u=((x+.5f-a.x)*f.y-(y+.5f-a.y)*f.x)/det,v=(e.x*(y+.5f-a.y)-e.y*(x+.5f-a.x))/det;
            float depth=a.z+u*e.z+v*f.z;
            int k=y*side+x;
            if (u<0 || v<0 || u+v>1 || depth<=z[k]) continue;
            ids[k]=id;z[k]=depth;
            for (int j=0;j<3;++j) image.rgba[4*k+j]=u8(((color>>(16-8*j))&255)*shade);
        }
    }
    if (idMap) {
        *idMap=Bitmap(side,side);
        for (size_t i=0;i<ids.size();++i) {
            u32 id=ids[i]+1; // background wraps to zero
            for (int j=0;j<3;++j) idMap->rgba[4*i+j]=u8(id>>(16-8*j));
            idMap->rgba[4*i+3]=255;
        }
    }
    if (!count) return image;
    std::vector<u8> occupied(ids.size());
    for (u32 id=offset;id<l.regions.size() && id-offset<count;++id) {
        float cx=0,cy=0;
        int n=0;
        for (int k=0;k<side*side;++k) if (ids[k]==id) {cx+=k%side;cy+=k/side;++n;}
        if (n<64) continue;
        cx/=n;cy/=n;
        float best=1e9f;
        int x=-1,y=0;
        for (int k=0;k<side*side;++k) if (ids[k]==id && !occupied[k]) {
            float d=std::abs(k%side-cx)+std::abs(k/side-cy);
            if (d<best) {best=d;x=k%side;y=k/side;}
        }
        if (x<0) continue;
        visible.push_back(id+1);
        auto label=std::to_string(id+1);int w=int(label.size())*18+6;
        if (!idMap) {
            image.Rect(x-w/2,y-14,w,28,0x101216);
            image.Text(label,x-w/2+4,y-10,3,0xffdc62);
        }
        for (int j=std::max(y-29,0);j<std::min(y+30,side);++j)
            for (int i=std::max(x-w/2-50,0);i<std::min(x+w/2+51,side);++i) occupied[j*side+i]=1;
    }
    return image;
}
} // namespace sx::studio

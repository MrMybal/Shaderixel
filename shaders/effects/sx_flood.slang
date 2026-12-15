//@category Surfaces PBR
//@name Flood Fill par îlot
//@halo full
//@passes 16
//@premultiplied
//@param threshold float 0.5 0 1 "Seuil"
//@param seed int 9 0 4096 "Graine"
//@param colorMode bool 0 "Couleur par îlot"
// Two bytes per coordinate also survive RGBA8 and half precision intermediates.
float4 encodeSite(int2 p) { return float4(p & 255,p >> 8)/255.0; }
int2 decodeSite(float4 c) { int4 v=int4(round(c*255)); return v.xy+(v.zw<<8); }
bool isSolid(int2 p) { return Input(0,p).r>=threshold; }
int2 earlier(int2 a,int2 b) { return a.y<b.y || (a.y==b.y && a.x<b.x) ? a : b; }
float4 Effect(EffectContext ctx)
{
    int2 p=ctx.px;
    if (!isSolid(p)) return ctx.pass==15 ? float4(0,0,0,1):float4(1);
    if (ctx.pass==0) return encodeSite(p);
    int2 root=decodeSite(Prev(p));
    if (ctx.pass==15) {
        float2 k=float2(root)+seed*1.83;
        float3 v=float3(Hash12(k),Hash12(k+5.73),Hash12(k+11.17));
        return float4(.1+.9*(colorMode?v:v.xxx),1);
    }
    // Link four-connected neighbours, then compress a chain of parent links.
    for (int i=0;i<4;i++) {
        int2 dir=i==0?int2(-1,0):i==1?int2(0,-1):i==2?int2(1,0):int2(0,1);
        int2 q=p;
        for (int j=0;j<8;++j) {
            q+=dir;
            if (any(q<0)||any(q>=int2(ctx.size))) break;
            int2 r=decodeSite(Prev(q));
            if (r.x==65535) break;
            root=earlier(root,r);
        }
    }
    for (int k=0;k<4;k++) {
        int2 r=decodeSite(Prev(root));
        if (all(r==root)) break;
        root=earlier(root,r);
    }
    return encodeSite(root);
}

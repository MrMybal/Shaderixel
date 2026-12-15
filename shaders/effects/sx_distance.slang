//@category Surfaces PBR
//@name Champ de distance signé
//@halo full
//@passes 16
//@premultiplied
//@param threshold float 0.5 0 1 "Seuil"
//@param spread float 24 1 1024 "Étendue (px)"
// Two bytes per coordinate also survive RGBA8 and half precision intermediates.
float4 encodeSite(int2 p) { return float4(p & 255,p >> 8)/255.0; }
int2 decodeSite(float4 c) { int4 v=int4(round(c*255)); return v.xy+(v.zw<<8); }
bool isSolid(int2 p) { return Input(0,p).r>=threshold; }
float4 Effect(EffectContext ctx)
{
    int2 p=ctx.px;
    if (ctx.pass==0) {
        bool s=isSolid(p);
        bool boundary=s!=isSolid(p+int2(1,0)) || s!=isSolid(p-int2(1,0)) ||
                      s!=isSolid(p+int2(0,1)) || s!=isSolid(p-int2(0,1));
        return boundary ? encodeSite(p) : float4(1);
    }
    int2 best=decodeSite(Prev(p));
    float d=distance(float2(best),float2(p));
    if (ctx.pass==15) {
        float v=saturate(.5+(isSolid(p)?1:-1)*.5*(d+.5)/spread);
        return float4(v.xxx,1);
    }
    int jump=1<<(14-int(ctx.pass));
    if (jump>=max(ctx.size.x,ctx.size.y)) return Prev(p);
    for (int j=-1;j<=1;++j) for (int i=-1;i<=1;++i) {
        int2 t=p+int2(i,j)*jump;
        if (any(t<0)||any(t>=int2(ctx.size))) continue;
        int2 q=decodeSite(Prev(t));
        float r=distance(float2(q),float2(p));
        if (r<d) { d=r; best=q; }
    }
    return encodeSite(best);
}

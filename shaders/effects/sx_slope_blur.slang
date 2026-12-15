//@category Surfaces PBR
//@name Slope Blur
//@input Source
//@input Pente
//@halo full
//@param radius float 8 -128 128 "Distance (px)"
//@param samples int 12 1 32 "Échantillons"
//@param mode enum 0 "Moyenne|Érosion|Dilatation" "Mode"
//@param wrap bool 1 "Répéter"
float2 sxEdge(float2 uv) { return wrap?frac(uv):saturate(uv); }
float slopeAt(float2 uv) { return InputUV(1,sxEdge(uv)).r; }
float4 Effect(EffectContext ctx)
{
    float2 uv=ctx.uv;
    float4 c=Input(0,ctx.px);
    for (int k=0;k<samples;++k) {
        float2 d=float2(slopeAt(uv+ctx.texel.xy*float2(1,0))-slopeAt(uv-ctx.texel.xy*float2(1,0)),
                        slopeAt(uv+ctx.texel.xy*float2(0,1))-slopeAt(uv-ctx.texel.xy*float2(0,1)));
        uv=sxEdge(uv-ctx.texel*(radius/samples)*d/max(.09,length(d)));
        float4 t=InputUV(0,uv);
        c=mode==0?lerp(c,t,1.0/(k+2)):mode==1?min(c,t):max(c,t);
    }
    return c;
}

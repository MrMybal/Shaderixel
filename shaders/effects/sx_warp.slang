//@category Surfaces PBR
//@name Warp directionnel
//@input Source
//@input Hauteur
//@halo full
//@param strength float 12 -256 256 "Amplitude (px)"
//@param angle float 0 -180 180 "Direction"
//@param wrap bool 1 "Répéter"
float4 Effect(EffectContext ctx)
{
    float a=radians(angle);
    float2 uv=ctx.uv+ctx.texel*float2(cos(a),sin(a))*strength*(2*Input(1,ctx.px).r-1);
    return InputUV(0,wrap?frac(uv):saturate(uv));
}

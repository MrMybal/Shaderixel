//@category Surfaces PBR
//@name Mélange par hauteur
//@input Fond
//@input Couche
//@param balance float 0.5 0 1 "Couverture"
//@param softness float 0.25 0.001 1 "Transition"
//@param depth float 0.5 0 1 "Contraste de hauteur"
float4 Effect(EffectContext ctx) {
    float4 a=Input(0,ctx.px),b=Input(1,ctx.px);
    float h=(balance-.5)*2+(b.r-a.r)*depth;
    float t=balance<=0?0:balance>=1?1:smoothstep(-softness,softness,h);
    return lerp(a,b,t);
}

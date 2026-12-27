//@category Surfaces PBR
//@name Hauteur vers cartes PBR
//@halo full
//@param channel enum 0 "BaseColor|Roughness|Metallic|Normal DX|Émissif|Occlusion|Height" "Canal"
//@param low color 0.035 0.042 0.05 1 "Fond"
//@param high color 0.42 0.48 0.54 1 "Sommets"
//@param roughness float 0.32 0 1 "Rugosité"
//@param metallic float 0.82 0 1 "Métallique"
//@param intensity float 3 0 32 "Relief"
//@param cavity float 0.75 0 1 "Occlusion"
//@param heightRange float 1 0 1 "Amplitude de hauteur"
//@param wrap bool 1 "Répéter"
//@param roughnessVariation float 0.42 0 1 "Rugosité liée au creux"
//@param metallicFromHeight bool 1 "Métal selon la hauteur"
float ht(int2 p,int2 size) { return saturate(Input(0,wrap?((p%size+size)%size):clamp(p,0,size-1)).r); }
float4 Effect(EffectContext ctx)
{
    int2 p=ctx.px,s=int2(ctx.size);
    float h=ht(p,s);
    if (channel==0) return float4(lerp(low.rgb,high.rgb,h),1);
    float3 c=h.xxx;
    if (channel==1) c=saturate(roughness+roughnessVariation*(1-h)).xxx;
    if (channel==2) c=(metallicFromHeight?metallic*smoothstep(.03,.52,h):metallic).xxx;
    if (channel==3) {
        float dx=ht(p+int2(1,0),s)-ht(p-int2(1,0),s);
        float dy=ht(p+int2(0,1),s)-ht(p-int2(0,1),s);
        c=normalize(float3(-dx*intensity,-dy*intensity,2))*.5+.5;
    }
    if (channel==4) c=0;
    if (channel==6) c=(.5+(h-.5)*heightRange).xxx;
    if (channel==5) {
        float occ=0;
        for (int i=1;i<=8;i*=2) {
            int2 d=int2(i,0);
            occ+=max(0.0,ht(p+d,s)+ht(p-d,s)+ht(p+d.yx,s)+ht(p-d.yx,s)-4*h);
        }
        c=(1-saturate(occ*cavity*.18)).xxx;
    }
    return float4(SrgbToLinear(c),1);
}

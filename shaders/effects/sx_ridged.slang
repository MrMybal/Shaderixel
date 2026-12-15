//@category Surfaces PBR
//@name Bruit multifractal périodique
//@generator
//@param tiles int 6 1 128 "Fréquence"
//@param octaves int 6 1 10 "Octaves"
//@param gain float 0.52 0.05 0.95 "Persistance"
//@param ridge float 0.8 0 1 "Crêtes"
//@param seed int 12 0 4096 "Graine"
float sxValue(float2 p, float period)
{
    return Hash12(p-period*floor(p/period)+float2(7.21,3.8)*seed);
}
float4 Effect(EffectContext ctx)
{
    float freq=tiles, a=1, total=0, sum=0, weight=1;
    for (int k=0;k<octaves;++k)
    {
        float2 p=ctx.uv*freq+float(k)*13.17;
        float2 i=floor(p), f=frac(p);
        f=f*f*f*(f*(f*6-15)+10);
        float n=lerp(lerp(sxValue(i,freq),sxValue(i+float2(1,0),freq),f.x),
                     lerp(sxValue(i+float2(0,1),freq),sxValue(i+1,freq),f.x),f.y);
        float r=1-abs(2*n-1);
        sum+=a*lerp(n,r*r*weight,ridge);
        total+=a;
        weight=saturate(r*1.65);
        freq*=2; a*=gain;
        if (freq>max(ctx.size.x,ctx.size.y)) break;
    }
    return float4((sum/total).xxx,1);
}

//@category Surfaces PBR
//@name Répétition stochastique
//@input Source
//@halo full
//@param tiles int 4 1 64 "Répétitions"
//@param seed int 5 0 4096 "Graine"
//@param amount float 0.9 0 1 "Variation"
// Blend overlapping, independently offset copies on a toroidal lattice.
float4 Effect(EffectContext ctx) {
    float2 p=ctx.uv*tiles,i=floor(p),f=frac(p);
    f=f*f*(3-2*f);
    float4 outValue=0;
    [unroll] for(int y=0;y<=1;y++) [unroll] for(int x=0;x<=1;x++){
        float2 k=i+float2(x,y);
        k=k-tiles*floor(k/tiles)+seed*.786;
        float2 shift=float2(Hash12(k),Hash12(k+5.73))*amount;
        outValue+=InputUV(0,frac(p+shift))*(x==0?1-f.x:f.x)*(y==0?1-f.y:f.y);
    }
    return outValue;
}

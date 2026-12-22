// Reduced copy of a material channel for a part where its motif repeats: one level, box filtered over the whole footprint.
#include "common.slang"
cbuffer Root : register(b0) { uint2 gSize; uint2 gSource; uint gFactor; uint gMode; }; // 0 color, 1 data, 2 normal, 3 raw
Texture2D<float4> gImage : register(t0);
RWTexture2D<float4> gOut : register(u0);

[numthreads(8,8,1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy>=gSize)) return;
    float4 sum=0;
    for (uint j=0;j<gFactor;j++) for (uint i=0;i<gFactor;i++) {
        float4 p=gImage.Load(int3(min(id.xy*gFactor+uint2(i,j),gSource-1),0));
        // Data channels hold the linear value of what is painted: average the painted value, not its square.
        if (gMode==1 || gMode==2) p.rgb=LinearToSrgb(saturate(Unpremultiply(p).rgb))*p.a;
        sum+=p;
    }
    sum/=float(gFactor*gFactor);
    if (gMode==1 || gMode==2) {
        float3 v=sum.rgb/max(sum.a,1e-6);
        if (gMode==2) {
            float3 n=v*2-1;
            v=dot(n,n)>1e-8 ? normalize(n)*.5+.5 : float3(.5,.5,1);
        }
        sum.rgb=SrgbToLinear(v)*sum.a;
    }
    gOut[id.xy]=sum;
}

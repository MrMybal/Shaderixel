// Resolve the post-processed preview in linear light. The raster buffer is sRGB.
#include "common.slang"
cbuffer Root : register(b0) { uint2 gSize; uint gFactor, gPad; uint2 gOrigin; };
Texture2D<float4> gImage : register(t0);
RWTexture2D<float4> gOut : register(u0);

[numthreads(8,8,1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy>=gSize)) return;
    float4 sum=0;
    for (uint j=0;j<gFactor;j++) for (uint i=0;i<gFactor;i++) {
        float4 p=gImage.Load(int3(id.xy*gFactor+uint2(i,j),0));
        sum+=float4(SrgbToLinear(p.rgb),p.a);
    }
    sum/=float(gFactor*gFactor);
    gOut[gOrigin+id.xy]=float4(LinearToSrgb(sum.rgb),sum.a);
}

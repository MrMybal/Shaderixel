// Smart masks (Paint 3D): a material's mask generated from the mesh maps
// (baked AO, convexity, concavity, thickness), the world position / normal of
// each texel and a 3D noise (seamless across UV seams).
#include "common.slang"

cbuffer Root : register(b0)
{
    uint2 gSize;
    uint gType;      // 0 edge wear, 1 cavity dirt, 2 dust on top, 3 gradient, 4 occlusion, 5 noise, 6 thin parts, 7 full, 8 follows a layer,
                     // 9 world normal (color), 10 position (color), 11 curvature (gray around 0.5), 12 edges (convex and concave)
    uint gFlags;     // 1 invert, 2 mesh maps bound, 4 source coverage in alpha (paint layer; else red: mask), 8 painted corrections (t4),
                     // 16 raw map: the value itself (a layer's color), no coverage threshold nor noise
    float gAmount;   // 0..1: how much of the surface is covered
    float gContrast; // edge sharpness (1 soft .. 20 hard)
    float gNoise;    // noise breaking the mask (0..1)
    float gNoiseScale;
    float gSeed;
    float gStreakLength;
    float gDetailScale, gDetailMix;
};

cbuffer Gen : register(b1)
{
    float4 gDir;        // dust / gradient direction (object space)
    float4 gBoundsMin;
    float4 gBoundsMax;
    float4 gAnchor;     // follows a layer: mode (0 inside, 1 border, 2 around, 3 outside), radius (texels)
};

Texture2D<float4> gPos : register(t0);
Texture2D<float4> gNrm : register(t1);
Texture2D<float4> gMaps : register(t2);
Texture2D<float4> gSource : register(t3);  // layer followed (type 8), same UV space
Texture2D<float4> gEdit : register(t4);    // painted corrections: premultiplied gray, alpha = how much they override
RWTexture2D<float4> gOut : register(u0);

float H3(float3 p)
{
    p = frac(p * 0.3183099 + 0.1);
    p *= 17.0;
    return frac(p.x * p.y * p.z * (p.x + p.y + p.z));
}
float N3(float3 x)
{
    float3 i = floor(x), f = frac(x);
    f = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(lerp(H3(i), H3(i + float3(1, 0, 0)), f.x), lerp(H3(i + float3(0, 1, 0)), H3(i + float3(1, 1, 0)), f.x), f.y),
                lerp(lerp(H3(i + float3(0, 0, 1)), H3(i + float3(1, 0, 1)), f.x), lerp(H3(i + float3(0, 1, 1)), H3(i + float3(1, 1, 1)), f.x), f.y), f.z);
}
float Fbm3(float3 p)
{
    float s = 0.0, a = 0.5;
    for (int i = 0; i < 5; ++i) { s += N3(p) * a; p = p * 2.02 + 7.3; a *= 0.5; }
    return s / 0.97;
}

float Src(float2 uv)
{
    float4 c = gSource.SampleLevel(sLinearClamp, uv, 0);
    if (gFlags & 32) return saturate(dot(LinearToSrgb(saturate(Unpremultiply(c).rgb)), float3(0.2126, 0.7152, 0.0722)) * c.a);
    return saturate((gFlags & 4) ? c.a : c.r);
}

// Layer followed (Substance anchor-like): its coverage blurred over `radius` texels.
float Anchor(float2 uv, float noise)
{
    const float c = Src(uv);
    float b = c;
    const float r = gAnchor.y;
    if (r > 0.5)
    {
        float acc = c;
        const int N = 32;
        for (int i = 1; i <= N; ++i)
        {
            float a = i * 2.3999632, rr = sqrt(i / (float)N) * r;
            acc += Src(uv + float2(cos(a), sin(a)) * rr / float2(gSize));
        }
        b = acc / (N + 1);
    }
    const int mode = (int)(gAnchor.x + 0.5);
    if (mode == 1) return saturate(1.0 - abs(b * 2.0 - 1.0));  // band across the edge of the paint
    if (mode == 2) return saturate(b * 2.0) * (1.0 - c);       // halo around it (not on it)
    if (mode == 3) return 1.0 - b;                             // everywhere else
    return b;                                                  // on it (softened)
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= gSize)) return;
    int2 px = int2(id.xy);
    float4 pos = gPos.Load(int3(px, 0));
    if (pos.a <= 0.0) { gOut[px] = (gFlags & 16) ? float4(0, 0, 0, 0) : float4(0, 0, 0, 1); return; }
    float3 n = normalize(gNrm.Load(int3(px, 0)).xyz);
    float2 uv = (float2(px) + 0.5) / float2(gSize);
    float4 maps = (gFlags & 2) ? gMaps.SampleLevel(sLinearClamp, uv, 0) : float4(1, 0, 0, 1);
    float noise = Fbm3(pos.xyz * gNoiseScale + gSeed * 13.17);
    if (gDetailMix > 0) noise = lerp(noise, Fbm3(pos.xyz*gDetailScale - gSeed*1.717 + 9.2), gDetailMix);
    float base = 0.0;
    switch (gType)
    {
    case 0: base = maps.g; break;                                         // convex edges
    case 1: base = max(maps.b, (1.0 - maps.r) * 0.8); break;              // creases and occluded areas
    case 2: base = saturate(dot(n, normalize(gDir.xyz)) * 0.5 + 0.5); base = base * base; break;  // facing up
    case 3:
    {
        float3 d = normalize(gDir.xyz);
        float3 c = (gBoundsMin.xyz + gBoundsMax.xyz) * 0.5;
        float ext = max(dot(abs(gBoundsMax.xyz - gBoundsMin.xyz), abs(d)) * 0.5, 1e-4);
        base = saturate(dot(pos.xyz - c, d) / ext * 0.5 + 0.5);
        break;
    }
    case 4: base = 1.0 - maps.r; break;
    case 5: base = noise; break;
    case 6: base = 1.0 - maps.a; break;
    case 8: base = Anchor(uv, noise); break;
    case 14: case 15: case 16: case 22: base=Src(uv); break;
    case 17: base=saturate(dot(n,gDir.xyz)); break;
    case 18: case 19: {
        float pits=Fbm3(pos.xyz*gNoiseScale*6.37+noise*1.6-gSeed);
        float wet=saturate(0.65*(1-maps.r)+0.7*maps.b+0.12*(1-n.y));
        base=gType==18 ? noise*.58+pits*.15+wet*.45+maps.g*.13 :
            smoothstep(.32,.85,pits)*.53+noise*.34+wet*.37;
        break;
    }
    case 20: base=saturate(.5+.5*(maps.g-maps.b)); break;
    case 21:
    case 13: {
        float3 gravity = normalize(gDir.xyz);
        float h = dot(pos.xyz,gravity);
        float3 lateral = pos.xyz - gravity*h;
        float3 q = (lateral + gravity*h/max(1.0,gStreakLength))*gNoiseScale + gSeed*3.17;
        float flow = Fbm3(q + 0.06*noise);
        float limit = Fbm3(lateral*gNoiseScale*0.35 + gSeed*5.7);
        float span = max(0.001,dot(abs(gravity),gBoundsMax.xyz-gBoundsMin.xyz));
        float distance = 0.5 + (h-dot(gravity,(gBoundsMax.xyz+gBoundsMin.xyz)*0.5))/span;
        base = flow*(1-abs(dot(gravity,n)))*smoothstep(-0.2,0.12,limit-distance+0.22);
        break;
    }
    case 11: base = saturate(0.5 + (maps.g - maps.b) * 0.5); break;
    case 12: base = max(maps.g, maps.b); break;
    default: base = 1.0; break;
    }
    if (gFlags & 16)
    {
        // Raw mesh map (a layer of its own): colors for the normal and the position, gray for the others.
        float3 c = base.xxx;
        if (gType == 9) c = n * 0.5 + 0.5;
        else if (gType == 10) c = saturate((pos.xyz - gBoundsMin.xyz) / max(gBoundsMax.xyz - gBoundsMin.xyz, 1e-4));
        else if (gType == 5) c = noise.xxx;
        if (gFlags & 1) c = 1.0 - c;
        gOut[px] = float4(SrgbToLinear(c), 1.0);
        return;
    }
    float v = base + (noise - 0.5) * 2.0 * gNoise;
    float t = 1.0 - gAmount;
    float w = 0.5 / max(gContrast, 0.5);
    float m = (gType == 7 && gNoise <= 0.0) ? 1.0 : smoothstep(t - w, t + w, v);
    if (gType==17 || gType==21) m*=Src(uv);
    if (gType==14 && gContrast<=1.0) m=saturate(v+gAmount-.5);
    if (gFlags & 1) m = 1.0 - m;
    if (gFlags & 8)
    {
        float4 e = gEdit.Load(int3(px, 0));
        m = saturate(m * (1.0 - e.a) + e.r);
    }
    gOut[px] = float4(m, m, m, 1.0);
}

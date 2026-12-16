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

// The first two atlases encode line proximity and panel features. Organic
// masks use a line field in RGB and signed mean curvature in alpha.
float2 CellPair(float3 q,float3 tangent,float stretch)
{
    float3 cell=floor(q);
    float d1=9,d2=9;
    [loop] for (int z=-1;z<=1;++z)
    [loop] for (int y=-1;y<=1;++y)
    [loop] for (int x=-1;x<=1;++x) {
        float3 c=cell+float3(x,y,z);
        float3 v=c+.18+.64*float3(H3(c),H3(c+7.61),H3(c-3.63))-q;
        float a=dot(v,tangent);
        float d=dot(v,v)-stretch*a*a;
        d2=min(d2,max(d1,d)); d1=min(d1,d);
    }
    return sqrt(max(0,float2(d1,d2)));
}

float Bundles(float3 p,float3 axis)
{
    // Symmetric convolution is invariant under tangent sign changes.
    float s=0;
    [unroll] for (int i=-5;i<=5;++i)
        s+=N3(p+axis*(i*.48))*(6-abs(i));
    return s/36;
}

float FormMask(float3 p,float3 n,float4 src,float4 maps,float noise)
{
    if (gType<=29) {
        float proximity=gType==27?src.r:(gType==28?src.g:src.b);
        float width=clamp(6/max(.1,gNoiseScale),.05,1.8);
        float bead=N3(p*110+fmod(gSeed,83.0));
        return saturate(1-(1-proximity)/width)*(gType==27?.72+.54*bead:1);
    }
    if (gType<=31) return gType==30?src.r:src.g;

    float bend=src.a*2-1;
    float3 f=src.rgb*2-1;
    f-=n*dot(f,n);
    f=dot(f,f)<.001?normalize(cross(n,abs(n.y)<.8?float3(0,1,0):float3(1,0,0))):normalize(f);
    float3 q=p*gNoiseScale+frac(gSeed*float3(.01713,.13957,.06511))*103.0;
    float3 warp=float3(N3(q*.35),N3(q*.35+4.3),N3(q*.35-7.9))-.5;
    q+=warp*.62;
    if (gType==32) {
        float pore=CellPair(q,f,.46).x;
        return 1-smoothstep(.08,.38,pore+.06*bend);
    }
    if (gType==33) {
        float2 shell=CellPair(q,f,.64);
        float ridge=smoothstep(.006,.16,shell.y-shell.x);
        return ridge*(.95-.4*shell.x+.1*bend);
    }
    if (gType==34) {
        // A warped, continuous vascular field with tapered branches.
        // Each daughter starts on its parent, then separates downstream.
        float3 v=q+1.15*warp;
        float trunk=Bundles(v*1.21,f)-.5;
        float flow=N3(v*.82+5.23);
        float split=smoothstep(.38,.72,flow);
        float branch=trunk+split*(N3(v*2.1-9.17)-.48)*.53;
        float tip=smoothstep(.18,.56,N3(v*.64+14.7));
        float r=.013*tip+.004;
        float mainVessel=1-smoothstep(r*.16,r,abs(trunk));
        float fork=(1-smoothstep(0,r*.58,abs(branch)))*smoothstep(.01,.25,split)*(1-.6*split);
        return max(mainVessel,fork)*saturate(.32+.68*tip-.12*bend);
    }
    if (gType==35 || gType==36) {
        float fibers=Bundles(q,f);
        float crosswise=Bundles(q*1.7,cross(n,f));
        float bundle=gType==35?lerp(fibers,crosswise,.32):fibers;
        return saturate(.5+(bundle-.5)*2.65-.1*bend);
    }

    float age=saturate(gStreakLength),moisture=saturate(gDir.w);
    float facing=dot(n,gDir.xyz);
    float wet=saturate(moisture*.65+.43*(1-maps.r)+.35*maps.b-.22*bend+.17*facing);
    float field=Fbm3(q*.52+warp);
    float grit=Fbm3(q*6.8+field*1.7);
    float canopy=field*.59+wet*.39+.19*age+.17*grit-.18;
    if (gType==37) return canopy+.09*facing;
    if (gType==38) {
        float border=abs(field+.11*grit-(.82-.21*age-.13*wet));
        return saturate(.84-3.5*border-.11*facing+.34*(grit-.5));
    }
    float d=CellPair(q*2,f,.34).x;
    float colonies=smoothstep(.33,.63,canopy);
    return colonies*(1-smoothstep(.16,.42,d))*(.78+.22*saturate(facing));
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
    case 40: case 41:
    {
        float4 c=gSource.Load(int3(px,0));
        int role=(int)round(c.r*255);
        int wear=(int)round(c.a*255);
        if (gType==40) { base=role==(int)gDir.w ? 1:0;break; }
        if (wear!=(int)gDir.w) {base=0;break;}
        float endZone=abs(c.g-.5)*2;
        float grit=Fbm3(pos.xyz*85+noise);
        if (wear==1) base=(1-smoothstep(.35,.91,endZone))*(.33+.65*grit+.18*noise);
        else if (wear==2) base=(1-smoothstep(.75,.99,endZone))*(.53+.22*sin(190*c.b)+.25*grit);
        else if (wear==3) base=saturate(smoothstep(.28,.99,endZone)+.38*noise+.23*(1-c.b));
        else if (wear==4) base=saturate(pow(endZone,2)*.92+.19*grit+.14*noise);
        else base=saturate(.67*endZone+.32*grit+.15*noise);
        break;
    }
    case 42: case 43: case 44: {
        float3 c=gSource.Load(int3(px,0)).rgb;
        base=gType==42?c.r:gType==43?c.g:c.b;
        break;
    }
    case 45: case 46: case 47: base=gSource.Load(int3(px,0)).r; break;
    case 48: case 49: case 50: {
        float3 c=gSource.Load(int3(px,0)).rgb;
        float colony=gType==48?c.r:gType==49?c.g:c.b;
        float detail=Fbm3(pos.xyz*gNoiseScale*7.7+noise*2);
        base=saturate(colony*2.35)*(.06+noise*.65+detail*.36);
        if (gType==50) base*=smoothstep(.42,.64,detail);
        break;
    }
    case 51: case 52: case 53: {
        float4 c=gSource.Load(int3(px,0));
        float region=Fbm3(pos.xyz*2.15+gSeed*.71+noise*.58)+.17*(c.a-.5);
        float3 axis=c.rgb*2-1;
        float filaments=Bundles(pos.xyz*gNoiseScale*4,axis);
        float transition=1-smoothstep(.024,.146,abs(region-.5));
        base=gType==51?region:gType==52?transition*(.34+filaments*.78):
            smoothstep(.47,.67,region)*(.44+.68*filaments);
        break;
    }
    case 27: case 28: case 29: case 30: case 31: case 32: case 33:
    case 34: case 35: case 36: case 37: case 38: case 39:
        base=FormMask(pos.xyz,n,gSource.Load(int3(px,0)),maps,noise); break;
    case 20: base=saturate(.5+.5*(maps.g-maps.b)); break;
    case 24: base=Src(uv)*(.72+.28*noise); break;
    case 25: base=saturate((.27+maps.g*.8)*maps.r+noise*.24); break;
    case 26: {
        float grit=Fbm3(pos.xyz*gNoiseScale*4.8+noise*1.35+gSeed);
        // A narrow core keeps small bevels intact. Only isolated chips reach full exposure.
        float core=smoothstep(.35,1.0,maps.g);
        float chips=smoothstep(.38,.73,.60*grit+.40*noise);
        base=saturate(core*(.46+.47*chips)+smoothstep(.62,.85,noise)*.48+grit*.075);
        break;
    }
    case 23:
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
        if (gType==23) { base=Src(uv)*(.54+.84*flow); break; }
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
    if (gType>=40 && gType<=50) m*=saturate(base*7);
    if (gType>=27 && gType<=31) m*=saturate(base*6);
    if (gType>=37 && gType<=39) m*=saturate(gStreakLength*6)*saturate(gDir.w*5);
    if (gType==17 || gType==21) m*=Src(uv);
    if (gType==23 || gType==24) m*=saturate(Src(uv)*16);
    if (gType==14 && gContrast<=1.0) m=saturate(v+gAmount-.5);
    if (gFlags & 1) m = 1.0 - m;
    if (gFlags & 8)
    {
        float4 e = gEdit.Load(int3(px, 0));
        m = saturate(m * (1.0 - e.a) + e.r);
    }
    gOut[px] = float4(m, m, m, 1.0);
}

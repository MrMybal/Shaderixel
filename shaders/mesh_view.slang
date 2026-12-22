// 3D viewport: PBR preview of the document's material channels on the mesh.
// Channels (t0..t5): base color, roughness, metallic, normal (tangent space,
// DirectX/Unreal convention), emissive, ambient occlusion. Data channels are
// read as their visual (sRGB-encoded) value so a 50% gray means 0.5.
#include "env_common.slang"
#include "mesh_opacity.slang"
#include "mesh_skin.slang"

cbuffer View : register(b1)
{
    row_major float4x4 gViewProj;
    float4 gCamPos;
    float4 gLightDir;
    uint gFlags;       // bit i: channel i present, bit 7: HDRI environment
    float gEnvIntensity;
    float gEnvRotation; // radians around the vertical axis
    float gViewMode;    // 0 PBR, k > 0: show channel k-1 alone (visual values), 8..11 baked mesh maps (in t5)
    float gExposure;    // EV
    uint gTonemap;      // 0 soft, 1 ACES (filmic)
    float gBumpScale;   // 1, or reduced / original texels when the height channel is a reduced copy
    float _pad;
    row_major float4x4 gLightVP;  // shadow map
    float4 gLightCol;             // key light color x intensity
    float4 gShadow;               // x strength, y bias, z 1 / map size
    uint4 gOpts;                  // x: 1 shadows, 2 baked occlusion, 4 HDR output (post-process after); y: occlusion strength (x1000); z: extra lights
    float4 gXDir[4];              // extra lights (fill, rim...): direction toward the light
    float4 gXCol[4];              // color x intensity
    float4 gPom;
    float4 gDecals[32 * 7];
    float4 gIceParams, gIceTint, gFinish, gRelief, gScatter, gOptics, gAbsorption, gSkin;
};

float3 Aces(float3 x)
{
    // Narkowicz fit of the ACES filmic curve.
    return saturate((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14));
}

Texture2D<float4> gBase : register(t0);
Texture2D<float4> gRough : register(t1);
Texture2D<float4> gMetal : register(t2);
Texture2D<float4> gNormal : register(t3);
Texture2D<float4> gEmissive : register(t4);
Texture2D<float4> gAO : register(t5);
Texture2D<float4> gHeight : register(t6);

// HDRI: equirectangular environment prefiltered into 6 blur levels stacked
// vertically (level k is (W>>k) x (H>>k), H = W/2), sampled by roughness.
Texture2D<float4> gEnv : register(t7);
Texture2D<float4> gMaps : register(t8);      // baked mesh maps (R occlusion)
Texture2D<float4> gSurfaceOptics : register(t12);
Texture2D<float4> gExtra : register(t10);
Texture2D<float4> gDecalAtlas : register(t11);
Texture2D<float> gShadowMap : register(t9);

float ShadowAt(float3 world, float3 n)
{
    // 3x3 PCF in the orthographic light view.
    float4 c = mul(gLightVP, float4(world + n * 0.004, 1.0));
    float2 uv = float2(c.x * 0.5 + 0.5, 0.5 - c.y * 0.5);
    if (any(uv < 0.0) || any(uv > 1.0)) return 1.0;
    uint sw, sh;
    gShadowMap.GetDimensions(sw, sh);
    float lit = 0.0;
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x)
        {
            int2 p = clamp(int2(uv * float2(sw, sh)) + int2(x, y), int2(0, 0), int2(sw, sh) - 1);
            lit += c.z - gShadow.y <= gShadowMap.Load(int3(p, 0)) ? 1.0 : 0.0;
        }
    return lerp(1.0, lit / 9.0, gShadow.x);
}

static const float kBumpStrength = 32.0;  // tangent tilt per unit of height change per texel (same as bake_normal)

struct VSIn
{
    float3 pos : POSITION;
    float3 nrm : NORMAL;
    float2 uv : TEXCOORD0;
};
struct VSOut
{
    float4 clip : SV_Position;
    float3 world : TEXCOORD0;
    float3 nrm : TEXCOORD1;
    float2 uv : TEXCOORD2;
};

VSOut vsMain(VSIn i)
{
    VSOut o;
    o.clip = mul(gViewProj, float4(i.pos, 1.0));
    o.world = i.pos;
    o.nrm = i.nrm;
    o.uv = i.uv;
    return o;
}

// Visual value of a data channel (straight sRGB) blended over a default by coverage.
float3 Data(Texture2D<float4> t, float2 uv, float3 def)
{
    float4 c = t.SampleLevel(sLinearWrap, uv, 0);
    float4 s = Unpremultiply(c);
    return lerp(def, LinearToSrgb(saturate(s.rgb)), saturate(c.a));
}

static const float PI = 3.14159265;

float3 Shade(float3 n, float3 v, float3 l, float3 lightCol, float3 diffColor, float3 f0, float rough, float3 fiber)
{
    float NdotL = saturate(dot(n, l));
    if (NdotL <= 0) return 0;
    float3 h = normalize(l + v);
    float NdotV = max(dot(n, v), 1e-3), NdotH = saturate(dot(n, h)), VdotH = saturate(dot(v, h));
    float a = max(rough * rough, 0.002);
    float a2 = a * a;
    float d = NdotH * NdotH * (a2 - 1.0) + 1.0;
    float D = a2 / (PI * d * d);
    if (abs(gFinish.z)>0 && dot(fiber,fiber)>0.5) {
        float aspect = sqrt(1.0 - 0.9*abs(gFinish.z));
        float2 axes = max(float2(a/aspect,a*aspect),0.002);
        if (gFinish.z<0) axes=axes.yx;
        float2 q = float2(dot(h,fiber),dot(h,cross(n,fiber)))/axes;
        float denom = max(dot(q,q)+NdotH*NdotH,1e-5);
        D = rcp(PI*axes.x*axes.y*denom*denom);
    }
    float k = (rough + 1.0) * (rough + 1.0) / 8.0;
    float G = (NdotV / (NdotV * (1 - k) + k)) * (NdotL / (NdotL * (1 - k) + k));
    float3 F = f0 + (1.0 - f0) * pow(1.0 - VdotH, 5.0);
    float3 spec = D * G * F / (4.0 * NdotV * NdotL + 1e-4);
    float3 diff = (1.0 - F) * diffColor / PI;
    return (diff + spec) * lightCol * NdotL * PI;
}

float3 Sky(float3 d)
{
    float t = d.y * 0.5 + 0.5;
    return lerp(float3(0.20, 0.19, 0.18), float3(0.55, 0.60, 0.70), t);
}

float3 Env(float3 d, float lod)
{
    return EnvSample(gEnv, d, lod, gEnvRotation) * gEnvIntensity;
}

#include "mesh_relief.slang"

float4 psMain(VSOut i, bool front : SV_IsFrontFace, out float outDepth : SV_Depth) : SV_Target0
{
    outDepth=i.clip.z;
    float3 n = normalize(i.nrm);
    float3 v = normalize(gCamPos.xyz - i.world);
    if (dot(n, v) < 0) n = -n;

    float3 base = float3(0.55, 0.55, 0.58);
    int inspection = (int)(gViewMode + 0.5);
    if (inspection==17) {
        float a=(gFlags&4096) ? gExtra.SampleLevel(sLinearClamp,i.uv,0).a : 0;
        return float4((a*a).xxx,1);
    }
    if (inspection==20) {
        float2 p=i.uv*32;
        float2 width=max(fwidth(p),.00001);
        float2 d=min(frac(p),1-frac(p));
        float lines=saturate(min(d.x/width.x,d.y/width.y));
        float check=abs(frac(floor(p.x)*.5)*2-frac(floor(p.y)*.5)*2);
        float shade=lerp(lerp(.18,.85,check),.5,saturate(max(width.x,width.y)-.25));
        return float4(lerp(float3(.025,.065,.09),shade.xxx,lines),1);
    }
    if (inspection>=12 && inspection<=16) {
        float fallback = inspection == 12 ? 1.0 : 0.0;
        float value = (gFlags & 256) ? Data(gExtra, i.uv, fallback.xxx).r : fallback;
        return float4(value.xxx, 1);
    }
    float3 dp1 = ddx(i.world), dp2 = ddy(i.world);
    float2 duv1 = ddx(i.uv), duv2 = ddy(i.uv);
    // Remove the flat triangle's normal component before reconstructing
    // the frame so neighbouring triangles share the smooth shading normal.
    float3 px = dp1 - n * dot(n, dp1);
    float3 py = dp2 - n * dot(n, dp2);
    float2 uv = i.uv;
    float reliefVisibility = 1, travel = 0;
    if (inspection == 0 && !(gFlags & 2048) && (gFlags & 64) && gPom.x > 0.0)
        uv = PomUV(uv, v, duv1, duv2, px, py, gPom, 1.0, 0.0, 1.0, reliefVisibility, travel);
    if (inspection == 0 && (gFlags & 256) && MeshOpacity(gExtra, uv) < 0.5) discard;
    if (gFlags & 1)
    {
        float4 c = gBase.SampleLevel(sLinearWrap, uv, 0);
        base = lerp(base, Unpremultiply(c).rgb, saturate(c.a));
    }
    float rough = (gFlags & 2) ? Data(gRough, uv, 0.5).r : 0.5;
    float metal = (gFlags & 4) ? Data(gMetal, uv, 0.0).r : 0.0;

    float ao = (gFlags & 32) ? Data(gAO, uv, 1.0).r : 1.0;
    float3 emissive = 0;
    if (gFlags & 16)
    {
        float4 c = gEmissive.SampleLevel(sLinearWrap, uv, 0);
        emissive = c.rgb;  // premultiplied linear = color * coverage
    }
    if (gFlags & (8 | 64))
    {
        // Tangent frame from screen-space derivatives (no vertex tangents needed).
        float3 tn = (gFlags & 8) ? Data(gNormal, uv, float3(0.5, 0.5, 1.0)) * 2.0 - 1.0 : float3(0, 0, 1);
        if (gFlags & 64)
        {
            // Height: central differences one texel apart, added to the normal's slope.
            uint hw, hh;
            gHeight.GetDimensions(hw, hh);
            float2 t = 1.0 / float2(hw, hh);
            float dhdu = (MaterialHeight(uv + float2(t.x, 0)) - MaterialHeight(uv - float2(t.x, 0))) * 0.5;
            float dhdv = (MaterialHeight(uv + float2(0, t.y)) - MaterialHeight(uv - float2(0, t.y))) * 0.5;
            float2 strength = (gFlags & 512) ? gPom.x * float2(hw, hh) : (kBumpStrength * gBumpScale).xx;
            tn = normalize(float3(tn.xy - float2(dhdu, dhdv) * strength * tn.z, tn.z));
        }
        float3 dp2perp = cross(dp2, n), dp1perp = cross(n, dp1);
        float3 T = dp2perp * duv1.x + dp1perp * duv2.x;
        float3 B = dp2perp * duv1.y + dp1perp * duv2.y;
        float inv = rsqrt(max(max(dot(T, T), dot(B, B)), 1e-20));
        n = normalize(T * (inv * tn.x) + B * (inv * tn.y) + n * tn.z);
    }
    // Both modes use the clipping volume in object space. No receiver UVs
    // are modified. Mesh exports use this same frame to cut each triangle.
    for (uint slot = 0; slot < gOpts.w; ++slot) {
        uint j = 7 * slot;
        float4 center = gDecals[j], axis = gDecals[j + 1];
        float3 delta = i.world - center.xyz;
        if (abs(dot(delta, axis.xyz)) > center.w || dot(i.nrm, axis.xyz) <= 0.001) continue;
        float4 u = gDecals[j + 2], vAxis = gDecals[j + 3];
        float2 local = float2(dot(delta, u.xyz), dot(delta, vAxis.xyz)) + 0.5;
        if (any(local < 0.0) || any(local > 1.0)) continue;
        float4 relief = gDecals[j + 6];
        float4 tiles = gDecals[j + 5];
        float2 span = gDecals[j + 4].zw;
        float extent = vAxis.w;
        float2 dx = float2(dot(dp1, u.xyz), dot(dp1, vAxis.xyz));
        float2 dy = float2(dot(dp2, u.xyz), dot(dp2, vAxis.xyz));
        float lod = log2(max(1.0, max(length(dx), length(dy)) * extent));
        float decalVisibility = 1, decalTravel = 0;
        if (inspection == 0 && !(gFlags & 2048) && relief.x > 0.0 && relief.w >= 0.0)
            local = PomUV(local, v, dx, dy, px, py, relief, tiles.w, span, extent, decalVisibility, decalTravel);
        float4 pixel = DecalMap(u.w, tiles.w, local, span, extent, lod);
        float coverage = pixel.a * axis.w;
        if (coverage <= 0.0) continue;
        reliefVisibility *= lerp(1.0,decalVisibility,coverage);
        travel += decalTravel*coverage;
        base = lerp(base, SrgbToLinear(pixel.rgb), coverage);
        float3 orm = float3(ao, gDecals[j + 4].xy);
        if (tiles.y >= 0) orm = DecalMap(tiles.y, tiles.w, local, span, extent, lod).rgb;
        ao = lerp(ao, orm.r, coverage);
        rough = lerp(rough, orm.g, coverage);
        metal = lerp(metal, orm.b, coverage);
        if (tiles.z >= 0) emissive += SrgbToLinear(DecalMap(tiles.z, tiles.w, local, span, extent, lod).rgb) * coverage;
        if (tiles.x >= 0) {
            float3 tn = DecalMap(tiles.x, tiles.w, local, span, extent, lod).rgb * 2.0 - 1.0;
            float3 geo = normalize(i.nrm);
            float3 tangent = normalize(u.xyz - geo * dot(geo, u.xyz));
            float3 up = cross(tangent, geo);
            float3 mapped = tangent * tn.x + up * tn.y + geo * tn.z;
            n = normalize(lerp(n, mapped, coverage));
        }
    }
    float3 fiber = px*duv2.y-py*duv1.y;
    fiber -= n*dot(fiber,n);
    fiber *= rsqrt(max(dot(fiber,fiber),1e-24));
    if (gOptics.z>0 && abs(travel)>1e-8) {
        float4 clip=mul(gViewProj,float4(i.world-v*travel,1));
        if (clip.w>1e-6) outDepth=saturate(clip.z/clip.w);
    }
    float frostView=0;
    if ((inspection==0 || inspection==18) && (gRelief.y>0 || gRelief.z>0)) {
        float3 p = i.world*192;
        float amp = exp2(-max(length(dp1),length(dp2))*192);
        float3 grain = sin(p.zxy+sin(p.yzx*1.72))*amp;
        n=normalize(n + (grain-n*dot(n,grain))*gRelief.y*.35);
        float frost = saturate(gRelief.z*(.8+.2*grain.x));
        frostView=frost;
        base=lerp(base,float3(.75,.85,.96),frost);
        rough=lerp(rough,.84,frost);
        metal*=1-frost;
    }
    rough = clamp(rough, 0.03, 1.0);
    if (gSkin.x>0) base*=lerp(1.0,SkinTint(gSkin),1-metal);
    float3 diffColor = base * (1.0 - metal);
    float3 f0 = lerp(float3(0.04, 0.04, 0.04), base, metal);

    if (gFinish.w>0) {
        float cosine = saturate(dot(n,v));
        float path = 2*gRelief.x*sqrt(1.46*1.46-1+cosine*cosine);
        float3 film = 0.5+0.5*cos(2*PI*path/float3(650,510,475));
        f0 = lerp(f0, saturate(f0*(0.6+film)+0.16*film),gFinish.w);
    }
    float3 col = 0;
    if (gOpts.x & 2)
    {
        // Baked occlusion of the model (Cuisson / smart mask maps) on the ambient light.
        float bao = gMaps.SampleLevel(sLinearWrap, i.uv, 0).r;
        ao *= lerp(1.0, bao, gOpts.y / 1000.0);
    }
    float shadow = reliefVisibility * ((gOpts.x & 1) ? ShadowAt(i.world, normalize(i.nrm)) : 1.0);
    float NdotV = saturate(dot(n, v));
    float3 Fenv = f0 + (max(1.0 - rough, f0) - f0) * pow(1.0 - NdotV, 5.0);
    float3 r = reflect(-v, n);
    if (gFlags & 128)
    {
        // Image-based lighting: blurred environment for diffuse, roughness-selected level for specular.
        col += diffColor * Env(n, 5.0) * ao;
        col += Fenv * Env(r, sqrt(rough) * 5.0) * ao;
        // Sun (optional with an HDRI): the key light, with its shadow.
        if (any(gLightCol.rgb > 0.0)) col += Shade(n, v, normalize(gLightDir.xyz), gLightCol.rgb, diffColor, f0, rough, fiber) * shadow;
    }
    else
    {
        col += Shade(n, v, normalize(gLightDir.xyz), gLightCol.rgb, diffColor, f0, rough, fiber) * shadow;
        col += Shade(n, v, normalize(float3(-0.6, 0.3, -0.4)), float3(0.45, 0.5, 0.6) * 0.5, diffColor, f0, rough, fiber);
        // Ambient: hemisphere diffuse + rough-aware reflection.
        col += diffColor * Sky(n) * 0.6 * ao;
        col += Fenv * lerp(Sky(r), Sky(n) * 0.6, rough) * ao;
    }
    for (uint xi = 0; xi < min(gOpts.z, 4u); ++xi)
        col += Shade(n, v, normalize(gXDir[xi].xyz), gXCol[xi].rgb, diffColor, f0, rough, fiber);
    float3 localOptics = (gFlags & 8192) ? (gSurfaceOptics.SampleLevel(sLinearWrap,uv,0).rgb*255-128)/127 : float3(0);
    float coatWeight=saturate(gFinish.x+localOptics.r);
    float transmissionWeight=saturate(gOptics.x+localOptics.g);
    float diffusionWeight=saturate(gIceParams.x+localOptics.b);
    if (coatWeight>0) {
        float cr = clamp(gFinish.y,0.03,1);
        float fresnel = .04+.96*pow(1-NdotV,5);
        float3 reflection = (gFlags&128) ? Env(r,sqrt(cr)*5) : Sky(r);
        float3 coat = Shade(n,v,normalize(gLightDir.xyz),gLightCol.rgb,0.0,0.04,cr,0.0)*shadow;
        col = col*(1-coatWeight*fresnel)+coatWeight*(coat+reflection*fresnel*ao);
    }
    col += emissive;
    int vmode = (int)(gViewMode + 0.5);
    // Opaque transmission approximation for the raster preview only. Alpha
    // encodes sqrt(thickness / span), not coverage or direct transmittance.
    if (transmissionWeight>0 && vmode==0) {
        float eta=clamp(gOptics.y,1.0,2.8);
        float3 ray=refract(-v,n,rcp(eta));
        float distanceCm=gScatter.x/max(abs(dot(ray,n)),.1);
        float3 attenuation=pow(clamp(gAbsorption.rgb,1e-5,1.0),distanceCm/max(.001,gAbsorption.w));
        float edge=(eta-1)/(eta+1);
        float F=lerp(edge*edge,1.0,pow(1-saturate(dot(n,v)),5));
        float3 transmitted=(gFlags&128)?Env(ray,rough*5):lerp(Sky(ray),Sky(-n),rough);
        float3 reflected=(gFlags&128)?Env(r,rough*5):Sky(r);
        col=lerp(col,lerp(transmitted*attenuation,reflected,F),transmissionWeight);
    }
    if (vmode==18) return float4(frostView.xxx,1);
    if ((diffusionWeight>0.0 && vmode==0) || vmode==19)
    {
        float thickness = gScatter.x;
        if (gFlags&4096) {
            float mask = gExtra.SampleLevel(sLinearClamp,i.uv,0).a;
            thickness = mask*mask*gIceParams.z*gIceParams.w;
        }
        float3 scatterTint=clamp(gIceTint.rgb,0.0,1.0);
        float3 penetration=max(.001,gIceParams.y*(.35+.65*scatterTint));
        float3 weight=diffusionWeight*exp(-thickness/penetration)*scatterTint;
        if (gSkin.x>0) weight=diffusionWeight*scatterTint*SkinDiffusion(gSkin,thickness,gIceParams.y);
        if (vmode==19) return float4(weight,1);
        float nl=dot(n,normalize(gLightDir.xyz));
        float wrap=saturate((nl+.42)/1.42)-saturate(nl);
        float back=pow(saturate(-nl),1.5);
        float3 incident=gLightCol.rgb*(.18+back*.67+wrap)*reliefVisibility;
        col=col*(1-.18*weight)+weight*(incident+.12);
    }
    if ((gOpts.x & 4) && vmode == 0) return float4(col, 1.0);  // linear HDR: exposure, tone curve... in the post-process
    col *= exp2(gExposure);
    col = gTonemap == 1 ? Aces(col * 0.8) : col / (1.0 + col * 0.15);  // filmic, or gentle highlight compression
    int vm = (int)(gViewMode + 0.5);
    if (vm >= 8)
    {
        // Baked mesh maps (smart masks): AO, convexity, concavity, thickness.
        float4 m = gAO.SampleLevel(sLinearWrap, i.uv, 0);
        float x = vm == 8 ? m.r : vm == 9 ? m.g : vm == 10 ? m.b : m.a;
        return float4(x, x, x, 1.0);
    }
    if (vm > 0)
    {
        // Single-channel inspection (unlit, as painted).
        float3 o;
        if (vm == 1) o = LinearToSrgb(saturate(base));
        else if (vm == 2) o = float3(rough, rough, rough);
        else if (vm == 3) o = float3(metal, metal, metal);
        else if (vm == 4) o = (gFlags & 8) ? Data(gNormal, i.uv, float3(0.5, 0.5, 1.0)) : float3(0.5, 0.5, 1.0);
        else if (vm == 5) o = LinearToSrgb(saturate(emissive));
        else if (vm == 6) o = float3(ao, ao, ao);
        else o = (gFlags & 64) ? MaterialHeight(i.uv).rrr : float3(0.5, 0.5, 0.5);
        return float4(o, 1.0);
    }
    return float4(LinearToSrgb(saturate(col)), 1.0);
}

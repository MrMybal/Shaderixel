#pragma once
#include "MaterialEditingLibrary.h"
#include "Materials/MaterialExpressionComponentMask.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionCameraVectorWS.h"
#include "Materials/MaterialExpressionCustom.h"
#include "Materials/MaterialExpressionDDX.h"
#include "Materials/MaterialExpressionDDY.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionTextureCoordinate.h"
#include "Materials/MaterialExpressionTextureObjectParameter.h"
#include "Materials/MaterialExpressionTextureSampleParameter2D.h"
#include "Materials/MaterialExpressionWorldPosition.h"

// Construct one UV node per material, shared by every sampled channel. No
// external .ush or plugin runtime is needed by the resulting Unreal assets.
struct FShaderixelPom
{
	UMaterialExpressionCustom* UV = nullptr;
	UMaterialExpressionComponentMask* Coordinates = nullptr;
	UMaterialExpressionComponentMask* Visibility = nullptr;
	UMaterialExpressionDDX* Dx = nullptr;
	UMaterialExpressionDDY* Dy = nullptr;

	void Connect(UMaterialExpressionTextureSampleParameter2D* Sample) const
	{
		if (!UV) return;
		Sample->Coordinates.Connect(0, Coordinates ? static_cast<UMaterialExpression*>(Coordinates) : UV);
		Sample->MipValueMode = TMVM_Derivative;
		Sample->CoordinatesDX.Connect(0, Dx);
		Sample->CoordinatesDY.Connect(0, Dy);
	}

	bool Build(UMaterial* Material, UTexture* Height, bool bTiled = false, bool bShadow = false)
	{
		if (!Height) return true;
		auto Node = [Material](UClass* Class, int32 X, int32 Y) {
			return UMaterialEditingLibrary::CreateMaterialExpression(Material, Class, X, Y);
		};
		auto* Coord = Cast<UMaterialExpressionTextureCoordinate>(Node(UMaterialExpressionTextureCoordinate::StaticClass(), -1740, -450));
		auto* Position = Cast<UMaterialExpressionWorldPosition>(Node(UMaterialExpressionWorldPosition::StaticClass(), -1740, -290));
		auto* Eye = Cast<UMaterialExpressionCameraVectorWS>(Node(UMaterialExpressionCameraVectorWS::StaticClass(), -1740, -100));
		auto* Tex = Cast<UMaterialExpressionTextureObjectParameter>(Node(UMaterialExpressionTextureObjectParameter::StaticClass(), -1740, 60));
		Dx = Cast<UMaterialExpressionDDX>(Node(UMaterialExpressionDDX::StaticClass(), -1220, -640));
		Dy = Cast<UMaterialExpressionDDY>(Node(UMaterialExpressionDDY::StaticClass(), -1000, -640));
		UV = Cast<UMaterialExpressionCustom>(Node(UMaterialExpressionCustom::StaticClass(), -1200, -360));
		if (!Coord || !Position || !Eye || !Tex || !UV || !Dx || !Dy) return false;
		Position->WorldPositionShaderOffset = WPT_CameraRelative;
		Tex->ParameterName = TEXT("Height");
		Tex->Texture = Height;
		Tex->SamplerType = SAMPLERTYPE_Masks;
		Dx->Value.Connect(0, Coord);
		Dy->Value.Connect(0, Coord);
		UV->Description = TEXT("Shaderixel | Adaptive POM");
		UV->OutputType = CMOT_Float2;
		UV->Inputs.Reset();
		auto Add = [this](const TCHAR* Name, UMaterialExpression* Expression) {
			FCustomInput Input;
			Input.InputName = FName(Name);
			Input.Input.Connect(0, Expression);
			UV->Inputs.Add(Input);
		};
		Add(TEXT("BaseUV"), Coord);
		Add(TEXT("RelativeWS"), Position);
		Add(TEXT("ViewDirWS"), Eye);
		Add(TEXT("HeightTex"), Tex);
		auto Scalar = [&](const TCHAR* Name, float Default, int32 Y) {
			auto* Param = Cast<UMaterialExpressionScalarParameter>(Node(UMaterialExpressionScalarParameter::StaticClass(), -1740, Y));
			if (!Param) return false;
			Param->ParameterName = FName(Name);
			Param->Group = TEXT("Shaderixel POM");
			Param->DefaultValue = Default;
			Add(Name, Param);
			return true;
		};
		if (!Scalar(TEXT("POMScale"), .025f, 380) || !Scalar(TEXT("POMMinSteps"), 8, 560) || !Scalar(TEXT("POMMaxSteps"), 48, 740)) return false;
		if (bShadow)
		{
			if (!Scalar(TEXT("POMSelfShadow"),0,930)) return false;
			auto* Direction = Cast<UMaterialExpressionVectorParameter>(Node(UMaterialExpressionVectorParameter::StaticClass(),-1740,1120));
			Coordinates = Cast<UMaterialExpressionComponentMask>(Node(UMaterialExpressionComponentMask::StaticClass(),-910,-360));
			Visibility = Cast<UMaterialExpressionComponentMask>(Node(UMaterialExpressionComponentMask::StaticClass(),-910,-120));
			if (!Direction || !Coordinates || !Visibility) return false;
			Direction->ParameterName=TEXT("POMLightDirectionWS");
			Direction->DefaultValue=FLinearColor(.45f,.35f,.82f);
			Add(TEXT("KeyWS"), Direction);
			UV->OutputType=CMOT_Float3;
			Coordinates->Input.Connect(0,UV);
			Coordinates->R=Coordinates->G=true;
			Coordinates->B=Coordinates->A=false;
			Visibility->Input.Connect(0,UV);
			Visibility->R=Visibility->G=Visibility->A=false;
			Visibility->B=true;
		}
		UV->Code = bTiled ? TEXT("const bool boundRay = false;\n") : TEXT("const bool boundRay = true;\n");
		UV->Code += TEXT(R"SXPOM(
float2 uv = BaseUV;
float2 dx = ddx(uv), dy = ddy(uv);
float3 px = ddx(RelativeWS), py = ddy(RelativeWS);
float3 eye = normalize(ViewDirWS);
float scale = clamp(POMScale, 0.0, 0.25);
float minSteps = clamp(round(POMMinSteps), 2.0, 64.0);
float maxSteps = clamp(round(POMMaxSteps), minSteps, 64.0);
uint sw, sh, levels;
HeightTex.GetDimensions(0, sw, sh, levels);
float2 textureSize = float2(sw, sh);
float lastMip = (float)levels - 1.0;
// The same partial derivatives work for mesh UVs and a decal projector.
// Reconstruct the UV frame before doing any divergent texture fetches.
float det = dx.x * dy.y - dx.y * dy.x;
float3 tangent = (px * dy.y - py * dx.y) * sign(det);
float3 bitangent = (py * dx.x - px * dy.x) * sign(det);
float3 plane = cross(px, py);
float3 lengths = float3(dot(tangent,tangent), dot(bitangent,bitangent), dot(plane,plane));
if (min(lengths.x, min(lengths.y, lengths.z)) < 1e-28 || scale <= 0.0) return uv;
float3 view = float3(dot(tangent, eye), dot(bitangent, eye), abs(dot(plane, eye))) * rsqrt(lengths);
float cosine = saturate(view.z);
float2 ray = view.xy * (scale * smoothstep(0.01, 0.095, cosine) / max(cosine, 0.095));
float excursion = length(ray);
ray *= min(1.0, 0.125 / max(excursion, 1e-6));
float footprint = max(length(dx), length(dy));
float pixels = length(ray) / max(footprint, 1e-6);
if (pixels <= 0.25) return uv;
ray *= smoothstep(0.25, 1.25, pixels);
// Centre the relief on middle grey. Bound the ray before traversal so a
// projected decal cannot sample a neighbouring atlas cell or wrap its UVs.
float2 room = max(min(uv, 1.0 - uv) - footprint * 0.5, 0.0);
float2 guard = room / max(abs(ray) * 0.5, 1e-6);
if (boundRay) ray *= saturate(min(guard.x, guard.y));
// Use the same height footprint for the entire ray. When the budget would
// skip texels, filter the height field rather than skipping narrow crests.
float traceTexels = length(ray * textureSize);
float pixelTexels = max(length(dx * textureSize), length(dy * textureSize));
float filterWidth = max(1.0, max(pixelTexels, 1.5 * traceTexels / maxSteps));
float traceMip = min(lastMip, log2(filterWidth));
int steps = (int)ceil(clamp(1.5 * traceTexels / filterWidth, minSteps, maxSteps));
float invSteps = rcp((float)steps);
float2 start = uv + 0.5 * ray;
float lo = 0.0, hi = 1.0;
float below = 0.0, above = 1.0;
[loop] for (int k = 0; k <= steps; ++k)
{
    float t = (float)k * invSteps;
    float2 at = start - ray * t;
    float h = Texture2DSampleLevel(HeightTex, HeightTexSampler, at, traceMip).r;
    float delta = t + h - 1.0;
    if (delta >= 0.0 || k == steps) { hi = t; above = delta; break; }
    lo = t;
    below = delta;
}
// Safeguarded secant for steep edges, with bisection if the bracket stalls.
// Terminate when either the contact residual or projected interval is tiny.
[loop] for (int r = 0; r < 5; ++r)
{
    if (hi - lo <= 0.04 / max(pixels, 1.0) || min(-below, above) < 1e-5) break;
    float ratio = clamp(-below / max(above - below, 1e-7), 0.15, 0.85);
    float mid = lerp(lo, hi, (r & 1) == 0 ? ratio : 0.5);
    float2 at = start - ray * mid;
    float h = Texture2DSampleLevel(HeightTex, HeightTexSampler, at, traceMip).r;
    float delta = mid + h - 1.0;
    if (delta < 0.0) { lo = mid; below = delta; }
    else { hi = mid; above = delta; }
}
float hit = lerp(lo, hi, saturate(-below / max(above - below, 1e-7)));
return start - ray * hit;
)SXPOM");
		if (bShadow)
		{
			// A surface material has no per-light vector. Use an instance-controlled
			// world direction and modulate only ambient occlusion.
			UV->Code.ReplaceInline(TEXT("return uv;"),TEXT("return float3(uv,1.0);"));
			UV->Code.ReplaceInline(TEXT("return start - ray * hit;"),TEXT(R"SXPOM(
float2 contact = start-ray*hit;
float visibility = 1.0;
float3 L = KeyWS.xyz*rsqrt(max(dot(KeyWS.xyz,KeyWS.xyz),1e-8));
float3 lightTS = float3(dot(tangent,L),dot(bitangent,L),dot(plane,L)*sign(dot(plane,eye))) * rsqrt(lengths);
if (POMSelfShadow > 0.0 && hit>0.001 && lightTS.z>0.05) {
    float2 slope = lightTS.xy*scale/lightTS.z;
    float obstruction = 0.0;
    [loop] for (int j=1;j<=12;++j) {
        float rise = hit*(float(j)/12.0);
        float2 at = contact + slope*rise;
        if (boundRay && (any(at<0.0)||any(at>1.0))) break;
        float h = Texture2DSampleLevel(HeightTex,HeightTexSampler,at,traceMip).r;
        obstruction = max(obstruction,(h-(1.0-hit+rise)-0.012)/(rise+0.02));
    }
    visibility -= saturate(POMSelfShadow)*saturate(obstruction)*smoothstep(0.05,0.18,lightTS.z);
}
return float3(contact,visibility);
)SXPOM"));
		}
		return true;
	}
};

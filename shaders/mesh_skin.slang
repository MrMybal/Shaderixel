// Two diffusion lengths plus a deeper, red-shifted return. Distances
// must use the same units (cm in the viewport, normalized in the tracer).
// Skin.xy are effective layer thicknesses, zw pigment and perfusion.
float3 SkinTint(float4 skin)
{
    float pigment=skin.z*skin.x/max(1e-8,skin.x+.1*skin.y);
    float3 epidermal=exp(-pigment*float3(1.05,2.25,3.8));
    float3 blood=exp(-skin.w*float3(.08,.88,.65));
    return epidermal*lerp(1.0,blood,.55);
}
float3 SkinDiffusion(float4 skin,float distance,float deep)
{
    float3 shallow=exp(-distance/max(1e-8,skin.x*float3(3.2,2.6,2.1)));
    float3 dermal=exp(-distance/max(1e-8,skin.y*float3(1.35,.86,.54)));
    float3 subcutaneous=exp(-distance/max(1e-8,deep*float3(1.24,.77,.48)));
    float3 perfusion=exp(-skin.w*float3(.11,1.26,.78));
    return SkinTint(skin)*(.2*shallow+perfusion*(.48*dermal+.32*subcutaneous));
}

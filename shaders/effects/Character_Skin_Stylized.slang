//@name Character_Skin_Stylized
//@category Characters
//@generator
//@group DNA
//@param base_tone color 0.82 0.64 0.54 1
//@param warm_sss_tint color 0.92 0.38 0.26 1
//@param ao_tint color 0.42 0.25 0.22 1
//@param brush_variation float 0.25 0 1
//@param cheek_blush float 0.2 0 1
//@param specular_softness float 0.55 0 1
//@param primary_color color 0.22 0.42 0.58 1
//@param secondary_color color 0.62 0.48 0.24 1
//@param limbal_ring float 0.45 0 1
//@param pupil_scale float 0.32 0.05 0.9
//@param radial_fibers float 0.8 0 1
//@param scleral_veins float 0.15 0 1
//@param seed int 1 0 65535
//@param calibration_uv bool 0 "CyDNA calibration UV"
//@group Output
//@param zone enum 0 "Head|Body|Eyes|Mouth|Canonical atlas"
//@param map_index enum 0 "Albedo|Normal|Roughness|Cavity|Height|SSS|ORM|Metallic"

#include "character_output.hlsli"

float4 Effect(EffectContext ctx)
{
    CharacterDNA d = DefaultDNA();
    d.calibration = calibration_uv != 0;
    d.tone = base_tone.rgb;
    d.warm = warm_sss_tint.rgb;
    d.ao = ao_tint.rgb;
    d.brush = brush_variation;
    d.blush = cheek_blush;
    d.softness = specular_softness;
    d.primary = primary_color.rgb;
    d.secondary = secondary_color.rgb;
    d.limbal = limbal_ring;
    d.fibers = radial_fibers;
    d.pupil = pupil_scale;
    d.veins = scleral_veins;
    d.seed = seed;
    return CharacterOutput(ctx.uv,zone,map_index,d,true,false);
}

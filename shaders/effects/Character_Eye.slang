//@name Character_Eye
//@category Characters
//@generator
//@group DNA
//@param primary_color color 0.22 0.42 0.58 1
//@param secondary_color color 0.62 0.48 0.24 1
//@param limbal_ring float 0.45 0 1
//@param pupil_scale float 0.32 0.05 0.9
//@param radial_fibers float 0.8 0 1
//@param scleral_veins float 0.15 0 1
//@param stylized bool 0
//@param calibration_uv bool 0 "CyDNA calibration UV"
//@group Output
//@param zone enum 2 "Head|Body|Eyes|Mouth|Canonical atlas"
//@param map_index enum 0 "Albedo|Normal|Roughness|Cavity|Height|SSS|ORM|Metallic"

#include "character_output.hlsli"

float4 Effect(EffectContext ctx)
{
    CharacterDNA d = DefaultDNA();
    d.calibration = calibration_uv != 0;
    d.primary = primary_color.rgb;
    d.secondary = secondary_color.rgb;
    d.limbal = limbal_ring;
    d.fibers = radial_fibers;
    d.pupil = pupil_scale;
    d.veins = scleral_veins;
    return CharacterOutput(ctx.uv,zone,map_index,d,stylized != 0,true);
}

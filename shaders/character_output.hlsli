#include "character.hlsli"

// Paint 3D stores numerical channels as visual gray levels in the linear canvas.
float4 CharacterOutput(float2 uv, int zone, int mapIndex, CharacterDNA d, bool stylized, bool eyeOnly)
{
    if (zone==4) {
        zone = int(uv.x*2)+2*int(uv.y*2);
        uv = frac(uv*2);
        if (eyeOnly && zone!=2) return 0;
    }
    uv = ChUv(uv.x,uv.y,1001+zone,d.calibration);
    CharacterSample s = ChSkin(uv.x,uv.y,1001+zone,d,stylized);
    if (d.calibration && (zone==0 || zone==2)) s.slope.x = -s.slope.x;
    if (mapIndex==0) return float4(s.albedo,1);
    float3 data = mapIndex==1 ? ChNormal(s.slope) :
                  mapIndex==2 ? s.rough.xxx :
                  mapIndex==3 ? s.cavity.xxx :
                  mapIndex==4 ? s.height.xxx :
                  mapIndex==5 ? s.thickness.xxx :
                  mapIndex==6 ? float3(s.cavity,s.rough,0) : float3(0,0,0);
    return float4(SrgbToLinear(saturate(data)),1);
}

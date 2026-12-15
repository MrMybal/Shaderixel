//@category Surfaces PBR
//@name Surfaces industrielles
//@generator
//@param pattern enum 0 "Panneaux|Tôle diamant|Grille perforée|Lames" "Motif"
//@param columns int 5 1 128 "Colonnes"
//@param rows int 4 1 128 "Rangées"
//@param joint float 0.042 0.002 0.23 "Joint"
//@param bevel float 0.045 0.001 0.18 "Chanfrein"
//@param variation float 0.16 0 0.75 "Variation"
//@param seed int 5 0 4096 "Graine"
float4 Effect(EffectContext ctx)
{
    float2 freq=float2(columns,rows), p=ctx.uv*freq;
    float2 f=frac(p)-.5, q=abs(f);
    float aa=max(max(freq.x*ctx.texel.x,freq.y*ctx.texel.y)*.65,.0001);
    float b=max(bevel,aa);
    float v=0;
    if (pattern==0) {
        float2 t=q-(.5-joint-.06);
        float d=.06-length(max(t,0))-min(0.0,max(t.x,t.y));
        float r=length(q-(.5-joint-.098));
        float panel=smoothstep(-aa,b,d);
        v=panel*(.85-.17*smoothstep(.02+aa,.032+aa,r)*(1-smoothstep(.033+aa,.045+aa,r)));
    } else if (pattern==1) {
        float2 z=frac(p*2)-.5;
        float flip=(frac(dot(floor(p*2),float2(.5,.5)))==0)?1:-1;
        float2 axis=float2(z.x+z.y*flip,z.x-z.y*flip);
        v=.15+.82*smoothstep(-aa,b,.15+joint-abs(axis.y)-abs(axis.x)*.32);
    } else if (pattern==2) v=.9*smoothstep(.32-joint-aa,.32-joint+b,length(q));
    else v=(.65+f.y*.5)*smoothstep(joint-aa,joint+b,.5-q.y);
    v*=1-variation*Hash12(floor(p)+seed*4.77);
    return float4(v.xxx,1);
}

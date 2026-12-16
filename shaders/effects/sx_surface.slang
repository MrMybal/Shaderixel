//@category Surfaces PBR
//@name Matière et microstructure
//@generator
//@param pattern enum 0 "Craquelures|Érosion|Piqûres|Rayures|Impacts|Usinage|Soudure|Rivets|Fibre|Cristaux|Roche|Glace|Organique|Écailles|Composite|Sable" "Structure"
//@param tiles int 8 1 128 "Fréquence"
//@param width float 0.045 0.001 0.3 "Largeur"
//@param angle float 0 -90 90 "Orientation"
//@param grain float 0.12 0 1 "Microdétails"
//@param seed int 12 0 4096 "Graine"
// Integer winding vectors preserve periodicity even at oblique angles.
float srHash(float2 cell,float period,float n) {
    return Hash12(cell-period*floor(cell/period)+float2(9.71,3.37)*(seed+n));
}
float srNoise(float2 p,float period) {
    float2 i=floor(p),f=frac(p); f=f*f*(3-2*f);
    return lerp(lerp(srHash(i,period,1),srHash(i+float2(1,0),period,1),f.x),
                lerp(srHash(i+float2(0,1),period,1),srHash(i+1,period,1),f.x),f.y);
}
float4 Effect(EffectContext ctx) {
    float2 uv=ctx.uv,p=uv*tiles;
    float aa=max(.0002,tiles*max(ctx.texel.x,ctx.texel.y));
    float w=max(aa,width);
    float n=srNoise(p,tiles),d=srNoise(p*4,tiles*4),small=srNoise(p*16,tiles*16);
    float2 axis=round(float2(cos(radians(angle)),sin(radians(angle)))*12);
    float2 q=float2(dot(p,axis),dot(p,float2(-axis.y,axis.x)));
    float2 f=frac(p)-.5;
    float2 distorted=p+.13*float2(d,srNoise(p.yx*3,tiles*3));
    float a=9,b=9,id=0,line=0;
    [unroll] for(int y=-1;y<=1;y++) [unroll] for(int x=-1;x<=1;x++){
        float2 k=floor(distorted)+float2(x,y);
        float h=srHash(k,tiles,3);
        float2 t=distorted-k-.1-.8*float2(h,srHash(k,tiles,7));
        float r=dot(t,t);
        if(r<a){b=a;a=r;id=h;} else b=min(b,r);
        float2 local=float2(dot(t,axis),dot(t,float2(-axis.y,axis.x)))/12;
        float dist=abs(local.y+.018*(d-.5))+.06*abs(local.x);
        line=max(line,(1-smoothstep(w*.13,w*.4+aa,dist))*smoothstep(.2,.8,h));
    }
    float r=sqrt(a),edge=sqrt(b)-r;
    float fracture=smoothstep(.15*w,1.3*w+aa,edge);
    float v=.5;
    switch(pattern){
        case 0:v=.22+.58*fracture+.1*d;break;
        case 1:v=smoothstep(.16,.83,n+.32*(d-.5)+.1*(small-.5));break;
        case 2:v=.84-(1-smoothstep(.03,w+.21*id+aa,r))*(.34+.44*d);break;
        case 3:v=.77-.64*line;break;
        case 4:v=.62-.51*(1-smoothstep(.05,.17+w,r))+.25*exp(-pow(abs(r-.18-w)*19,2));break;
        case 5:v=.52+.21*cos(q.y*6.283185+.4*d)*saturate(1-aa*24)+.1*n;break;
        case 6:v=.19+(.55+.16*sin(6.283185*(p.x*6+abs(f.y)*3))+.09*d)*(1-smoothstep(.11,.18+w,abs(f.y+.025*n)));break;
        case 7:v=.3+.49*(1-smoothstep(.12,.17+w,length(f)))+.16*(1-smoothstep(0,.15,length(f)));break;
        case 8:v=.42+.31*sin(6.283185*q.y+3*n)*saturate(1-aa*23)+.2*d;break;
        case 9:v=.15+.44*id+.35*saturate(edge*2.7);break;
        case 10:v=.12+.4*n+.29*d+.17*abs(2*small-1)-.14*(1-fracture);break;
        case 11:v=.36+.24*n+.13*d+.27*(1-fracture);break;
        case 12:v=.12+.58*exp(-5*a)+.17*fracture+.11*d;break;
        case 13:v=.22+.67*smoothstep(.24,.34,n+.17*d-.17*(1-fracture));break;
        case 14:v=.38+.2*abs(sin(p.x*6.283185))+.2*abs(sin(p.y*6.283185))+.12*cos(3.141593*(2*p.x+2*p.y));break;
        case 15:v=.28+.38*small+.18*n+.1*sin(6.283185*p.y+n*4);break;
    }
    v=saturate(v+grain*(small-.5)*saturate(1-aa*24));
    return float4(v.xxx,1);
}

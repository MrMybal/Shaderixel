// Shared by the Slang generators and the CPU-only CLI. All colors are linear.
// UVs are local to the tile, origin at top left. Signed slopes use V down (DX).
struct CharacterDNA {
    float melanin, hemoglobin, age, freckles, poreScale, poreDepth, oil, sss;
    float3 tone, warm, ao;
    float brush, blush, softness;
    float3 primary, secondary;
    float limbal, fibers, veins, pupil;
    int seed;
    bool calibration;
};

CharacterDNA DefaultDNA() {
    CharacterDNA d;
    d.melanin = .35f; d.hemoglobin = .30f; d.age = .20f; d.freckles = .05f;
    d.poreScale = 1.f; d.poreDepth = .50f; d.oil = .35f; d.sss = 1.f;
    d.tone = float3(.82f,.64f,.54f); d.warm = float3(.92f,.38f,.26f);
    d.ao = float3(.42f,.25f,.22f);
    d.brush = .25f; d.blush = .2f; d.softness = .55f;
    d.primary = float3(.22f,.42f,.58f); d.secondary = float3(.62f,.48f,.24f);
    d.limbal = .45f; d.fibers = .8f; d.veins = .15f; d.pupil = .32f; d.seed = 1; d.calibration = false;
    return d;
}

// CyDNA calibration spheres use +X forward at U=0/1 and +Y to the
// subject's right. Keep the frontal masks continuous over that seam.
float2 ChUv(float u, float v, int tile, bool calibration) {
    if (!calibration || (tile!=1001 && tile!=1003)) return float2(u,v);
    float longitude = u-floor(u+.5f);
    if (tile==1003) return float2(.5f-3.f*longitude,.5f+1.5f*(v-.5f));
    return float2(.5f-2.f*longitude,v);
}

struct CharacterSample {
    float3 albedo;
    float2 slope;
    float rough, cavity, height, thickness;
};

float ChHash(int x, int y, int seed) {
    uint n = uint(x)*1597334677u + uint(y)*3812015801u + uint(seed)*747796405u;
    n ^= n >> 16;
    n *= 2246822519u;
    n ^= n >> 13;
    return float(n & 65535u) / 65535.f;
}

float ChSoft(float t) {
    t = saturate(t);
    return t*t*(3.f-2.f*t);
}

float ChNoise(float u, float v, int seed) {
    int x = int(floor(u)), y = int(floor(v));
    float a = ChSoft(u-float(x)), b = ChSoft(v-float(y));
    return lerp(lerp(ChHash(x,y,seed),ChHash(x+1,y,seed),a),
                lerp(ChHash(x,y+1,seed),ChHash(x+1,y+1,seed),a),b);
}

float ChOval(float x, float y, float cx, float cy, float rx, float ry) {
    float a = (x-cx)/rx, b = (y-cy)/ry;
    return ChSoft(1.f-a*a-b*b);
}

// CyKine GpuWrinkleWeights standard slots. CyDNA swaps neck and lips
// in its second vector, so the exporter also supplies a swizzled copy.
// L/R are the subject's left and right, viewed from the front.
struct CharacterRegions { float4 a, b; };
CharacterRegions ChRegions(float u, float v) {
    float x = abs(u-.5f);
    float eyes = ChOval(x,v,.243f,.405f,.115f,.093f);
    float smile = ChOval(x,v,.092f+(v-.545f)*.49f,.622f,.054f,.152f);
    CharacterRegions r;
    r.a = float4(ChOval(x,v,0.f,.224f,.275f,.147f),
                 ChOval(x,v,0.f,.346f,.073f,.09f), u>.5f ? eyes : 0.f, u<=.5f ? eyes : 0.f);
    r.b = float4(u>.5f ? smile : 0.f, u<=.5f ? smile : 0.f,
                 ChOval(x,v,0.f,.913f,.29f,.094f),ChOval(x,v,0.f,.702f,.15f,.077f));
    return r;
}

struct CharacterFold { float2 slope; float groove; };
CharacterFold ChFold(float u, float v, CharacterRegions r, bool stretch) {
    float x = abs(u-.5f), side = u>.5f ? 1.f : -1.f;
    float eyes = r.a.z+r.a.w, smile = r.b.x+r.b.y;
    float horizontal = r.a.x+r.b.z;
    float a = v + .46f*x*x;
    float b = (v-.405f)/(.07f+abs(x-.12f));
    float c = x-.49f*(v-.545f);
    float shift = stretch ? 1.65f : 0.f;
    float phase = shift + .4f*sin(82.f*u+19.f*v);
    float fa = a*183.f+phase, fb = b*19.f+phase, fc = c*267.f+phase, fd = x*388.f+phase;
    float glabella = x*256.f+phase+sin(28.f*v);
    float scale = stretch ? .42f : 1.f;
    CharacterFold f;
    f.groove = saturate(scale*(horizontal*ChSoft(3.f*cos(fa)-1.9f)+eyes*ChSoft(3.f*cos(fb)-1.9f)
             +smile*ChSoft(3.f*cos(fc)-1.9f)+r.b.w*ChSoft(3.f*cos(fd)-1.9f)
             +r.a.y*ChSoft(3.f*cos(glabella)-1.9f)));
    float sy = horizontal*sin(fa), sx = smile*sin(fc), se = eyes*sin(fb);
    f.slope = float2(side*(sx+sy*.92f*x+sin(fd)*r.b.w+sin(glabella)*r.a.y-b*se),sy+se-.49f*sx)*(-.46f*scale);
    return f;
}

float3 ChNormal(float2 slope) {
    float k = .5f/sqrt(1.f+slope.x*slope.x+slope.y*slope.y);
    return float3(.5f+slope.x*k,.5f+slope.y*k,.5f+k);
}

CharacterSample ChEye(float u, float v, CharacterDNA d, bool stylized) {
    float x = u-.5f, y = v-.5f, r = sqrt(x*x+y*y);
    float theta = atan2(y,x);
    float rays = stylized ? 36.f : 214.f;
    float fibers = sin(theta*rays + .8f*sin(theta*17.f+r*31.f));
    if (!stylized) fibers = .5f*fibers+.5f*sin(theta*417.f+9.f*sin(theta*13.f)+r*69.f);
    float rim = ChSoft((r-.21f)*25.f)*d.limbal;
    float iris = ChSoft((.26f-r)*120.f);
    float ring = ChSoft((r-.24f*d.pupil)*110.f);
    float3 pigment = lerp(d.secondary,d.primary,ChSoft((r-.088f)*9.f+.1f*fibers));
    pigment = pigment*((1.f+fibers*d.fibers*(stylized?.13f:.52f))*(1.f-.92f*rim));
    float vein = ChSoft((r-.28f)*4.5f)*ChSoft((sin(19.f*theta+3.f*sin(45.f*r+theta*6.f)+sin(99.f*r))-.973f)*40.f);
    vein *= d.veins*(stylized?.15f:1.f);
    CharacterSample s;
    s.albedo = lerp(lerp(float3(.82f,.79f,.74f),float3(.65f,.13f,.08f),vein),
                    lerp(float3(.003f,.004f,.007f),pigment,ring),iris);
    s.rough = (stylized?.31f:.19f)-.09f*iris;
    s.cavity = 1.f-.22f*rim*iris;
    s.height = .46f+iris*ring*(.09f+.03f*d.fibers*fibers);
    s.slope = float2(-y,x)*(iris*ring*d.fibers*fibers*(stylized?.08f:.36f));
    s.thickness = .34f-.23f*iris;
    return s;
}

CharacterSample ChSkin(float u, float v, int tile, CharacterDNA d, bool stylized) {
    if (tile==1003) return ChEye(u,v,d,stylized);
    float x = abs(u-.5f);
    float face = tile==1001 ? 1.f : 0.f;
    float cheek = face*ChOval(x,v,.189f,.521f,.146f,.134f);
    float nose = face*ChOval(x,v,0.f,.5f,.087f,.142f);
    float ear = face*ChOval(x,v,.432f,.467f,.063f,.18f);
    float lip = tile==1004 ? 1.f : face*ChOval(x,v,0.f,.699f,.13f,.049f);
    float tzone = nose+face*ChOval(x,v,0.f,.29f,.233f,.113f);
    float blush = saturate(cheek+.68f*nose+ear);
    float occlusion = face*(ChOval(x,v,.146f,.38f,.123f,.078f)+ChOval(x,v,0.f,.58f,.083f,.043f));
    float wide = ChNoise(u*8.f,v*11.f,d.seed+tile)-.5f;
    CharacterSample s;
    if (stylized) {
        float stroke = ChNoise(29.f*u,59.f*v+6.f*u,d.seed)-.5f;
        float3 tint = lerp(d.tone,d.warm,saturate(.6f*blush*d.blush+.55f*lip));
        s.albedo = lerp(tint,d.ao,.33f*occlusion+.26f*lip)* (1.f+d.brush*(.13f*stroke+.22f*wide));
        s.slope = float2(.035f*wide,.03f*stroke)*d.brush;
        s.rough = .36f+.38f*d.softness-.11f*tzone-.15f*lip;
        s.cavity = 1.f-.13f*occlusion;
        s.height = .5f+.026f*wide*d.brush;
        s.thickness = .53f+.28f*blush+.1f*lip-.16f*occlusion;
        return s;
    }
    float density = 407.f/d.poreScale;
    float px = u*density, py = v*density;
    int i = int(floor(px)), j = int(floor(py));
    float dx = px-float(i)-.23f-.54f*ChHash(i,j,d.seed);
    float dy = py-float(j)-.23f-.54f*ChHash(i,j,d.seed+1);
    float pore = ChSoft(1.f-19.f*(dx*dx+dy*dy))*d.poreDepth;
    float spot = ChNoise(u*133.f,v*133.f,d.seed+3);
    float freckles = ChSoft((spot-.99f+.31f*d.freckles)*17.f)*saturate(d.freckles*8.f)*(.25f+.75f*blush);
    float pigment = ChSoft((ChNoise(u*41.f,v*41.f,d.seed+2)-.76f)*8.f)*d.age*d.age;
    float3 base = lerp(float3(.85f,.55f,.39f),float3(.065f,.023f,.015f),ChSoft(sqrt(d.melanin)));
    float red = saturate(d.hemoglobin*(.19f+.62f*blush+.16f*wide)+.7f*lip);
    s.albedo = float3(base.x*(1.f+.18f*red),base.y*(1.f-.51f*red),base.z*(1.f-.32f*red))
             *(1.f+.105f*wide-.52f*freckles-.33f*pigment-.065f*pore);
    CharacterFold folds;
    folds.slope = float2(0.f,0.f); folds.groove = 0.f;
    if (tile==1001) folds = ChFold(u,v,ChRegions(u,v),false);
    float rest = .57f*d.age*d.age;
    s.slope = float2(dx,dy)*(-7.f*pore)+folds.slope*rest;
    s.cavity = 1.f-.38f*pore-.32f*rest*folds.groove-.11f*occlusion;
    s.rough = saturate(.47f+.12f*d.age+.08f*wide+.11f*pore+.06f*pigment-.24f*tzone*d.oil-.16f*lip);
    s.height = .5f+.052f*wide-.19f*pore-.2f*rest*folds.groove;
    s.thickness = d.sss*(.55f+.17f*cheek+.42f*ear+.24f*lip-.16f*nose+.08f*wide);
    return s;
}

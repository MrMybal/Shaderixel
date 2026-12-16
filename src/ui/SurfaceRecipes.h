#pragma once
#include "core/Json.h"
#include <algorithm>
#include <string_view>

namespace sx::surface {
inline Json LayeredSkin() {
    Json f=Json::Object();
    f["preset"]="layered_skin"; f["scatter"]=.72; f["depthCm"]=.45; f["thicknessCm"]=.26;
    f["epidermisCm"]=.012; f["dermisCm"]=.16; f["melanin"]=.24; f["blood"]=.36;
    f["microRelief"]=.085; f["coat"]=.08; f["coatRoughness"]=.35;
    for (double c:{1.,.61,.42}) f["tint"].Push(c);
    return f;
}

// Values under low/high are linear reflectances, converted to editable shader parameters.
struct Recipe {
    const char *id,*label,*family;
    int pattern,frequency;
    float rough,metal,depth;
    float3 low,high;
};
inline constexpr Recipe library[]={
    {"painted_steel","Acier émaillé","industrial_sci_fi",13,18,.38f,0,.68f,{.027f,.069f,.084f},{.067f,.137f,.151f}},
    {"galvanized","Acier galvanisé","industrial",9,28,.46f,.95f,.6f,{.19f,.22f,.24f},{.61f,.65f,.67f}},
    {"aluminium","Aluminium usiné","industrial",5,15,.29f,1,.46f,{.35f,.38f,.4f},{.82f,.86f,.91f}},
    {"copper","Cuivre brossé","industrial",3,16,.33f,1,.65f,{.46f,.16f,.06f},{.98f,.54f,.31f}},
    {"weld","Cordons de soudure","industrial",6,4,.43f,.93f,6,{.12f,.15f,.19f},{.51f,.46f,.4f}},
    {"ceramic","Céramique technique","sci_fi",2,30,.21f,0,.33f,{.34f,.38f,.43f},{.82f,.86f,.91f}},
    {"composite","Composite tissé","sci_fi",14,23,.31f,.14f,1.8f,{.006f,.01f,.018f},{.064f,.08f,.1f}},
    {"armor","Blindage riveté","sci_fi",7,5,.44f,.56f,5,{.06f,.08f,.12f},{.29f,.34f,.4f}},
    {"insulation","Isolant thermique","space",13,19,.39f,.94f,3.8f,{.35f,.13f,.02f},{.96f,.66f,.18f}},
    {"burnt_metal","Alliage surchauffé","space",4,12,.64f,.7f,3,{.02f,.009f,.006f},{.28f,.18f,.12f}},
    {"regolith","Régolithe","space",15,23,.92f,0,4,{.08f,.07f,.06f},{.35f,.34f,.32f}},
    {"nacre","Nacre striée","alien",8,5,.24f,0,.74f,{.16f,.28f,.32f},{.83f,.73f,.62f}},
    {"chitin","Chitine","alien",12,12,.35f,0,3.6f,{.009f,.032f,.037f},{.13f,.36f,.25f}},
    {"tissue","Membrane organique","alien",12,7,.54f,0,2.4f,{.08f,.018f,.033f},{.47f,.16f,.14f}},
    {"crystal","Cristal facetté","alien",9,6,.12f,0,6,{.02f,.15f,.22f},{.35f,.84f,.92f}},
    {"basalt","Basalte","nature",10,8,.95f,0,5,{.009f,.013f,.02f},{.12f,.11f,.1f}},
    {"ice","Glace fissurée","nature",11,4,.21f,0,2,{.09f,.25f,.37f},{.73f,.9f,.98f}},
    {"sand","Sable","nature",15,15,.89f,0,2.4f,{.24f,.13f,.049f},{.8f,.59f,.29f}},
    {"concrete","Béton fissuré","architecture",0,6,.84f,0,3.3f,{.051f,.048f,.045f},{.42f,.4f,.35f}},
    {"glass","Verre dépoli","architecture",1,38,.16f,0,.22f,{.48f,.63f,.67f},{.77f,.89f,.92f}},
    {"rubber","Caoutchouc","architecture",2,26,.76f,0,.82f,{.004f,.005f,.006f},{.039f,.044f,.054f}},
    {"polymer","Polymère satiné","architecture",1,23,.43f,0,.31f,{.08f,.105f,.12f},{.23f,.27f,.32f}}
};
inline const Recipe* Find(std::string_view id) {
    for (auto& r:library) if (r.id==id || r.label==id) return &r;
    return nullptr;
}
inline Json Graph(const Recipe& r,int seed) {
    Json graph=Json::Object();
    auto node=[&](const char* id,const char* effect) {
        Json n=Json::Object(); n["id"]=id; n["effect"]=effect; return n;
    };
    auto a=node("structure","sx_surface");
    a["params"]["pattern"]=r.pattern; a["params"]["tiles"]=r.frequency;
    a["params"]["seed"]=seed%4097;
    auto b=node("detail","sx_ridged");
    b["params"]["tiles"]=std::min(128,r.frequency*5);
    b["params"]["seed"]=(seed+197)%4097;
    auto c=node("surface","sx_height_mix");
    c["inputs"].Push("structure"); c["inputs"].Push("detail");
    c["params"]["balance"]=.33f;c["params"]["softness"]=.61f;c["params"]["depth"]=.24f;
    graph["nodes"].Push(a);graph["nodes"].Push(b);graph["nodes"].Push(c);graph["height"]="surface";
    auto& p=graph["pbr"];
    for (auto v:{r.low.x,r.low.y,r.low.z}) p["low"].Push(v);
    for (auto v:{r.high.x,r.high.y,r.high.z}) p["high"].Push(v);
    p["roughness"]=r.rough;p["metallic"]=r.metal;p["intensity"]=r.depth;p["cavity"]=.38f;
    // The paint renderer also derives a slope from height, in addition to the normal map.
    p["heightRange"]=std::clamp(.05f*r.depth,.028f,.42f);
    return graph;
}
inline Json Definition(const Recipe& r,int seed) {
    Json m=Json::Object(),l=Json::Object();
    m["name"]=r.label; m["preset"]=r.id;m["family"]=r.family;
    m["description"]=std::string("Surface procédurale · ")+r.label;
    l["name"]=r.label; l["procedural"]=Graph(r,seed);l["mask"]["type"]=7;
    m["layers"].Push(l);return m;
}
} // namespace sx::surface

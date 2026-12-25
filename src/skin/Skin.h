#pragma once
// Skin textures made from aligned photos. Linear floats, no GPU, same result at every run.

#include "core/Json.h"
#include "skin/Surface.h"

#include <map>

namespace sx::skin {

// ---- Several photos on one texture
struct PhotoInput {
    PhotoView view;
    Image pixels;                 // linear RGB
    Image reject, keep;           // 1 channel, optional: never taken, taken even at a grazing angle
    float weight = 1, minFacing = .3f;
};
// Reads the photo of a view, with its usual priority. Throws.
PhotoInput OpenPhoto(const PhotoView& view);
struct ProjectOptions {
    float depthTolerance = .15f;  // cm
    float edge = 8;               // photo pixels dropped along the silhouette
};
struct ProjectResult {
    Image color, confidence, source;
    Json report;
};
// Usual priority and smallest facing of a photo, from the yaw of its camera.
void ViewDefaults(PhotoInput& input);
ProjectResult ProjectPhotos(const Surface& surface, const PhotoViews& set, std::vector<PhotoInput>& photos, const ProjectOptions& options);

// ---- Parts of the face
// Either an area painted on the texture, or a soft ellipsoid in the face frame.
struct Zone {
    std::string name;
    Image mask;              // 1 channel, any size
    float3 center, radius;   // a radius of 0 ignores that axis
    bool mirrored = false;   // stands on both sides
};
// Built-in areas, usual proportions: "eyes", "brows", "nose", "mouth", "cheeks", "forehead", "ears". Throws for another name.
Zone FaceZone(const Surface& surface, const std::string& name);
Image ZoneMask(const Surface& surface, const std::vector<Zone>& zones);

// ---- Light of the photo taken out of the skin
struct LightOptions {
    float strength = 1;
    std::vector<Zone> features, reference;  // left alone, and where the normal tone is measured
};
struct LightResult {
    Image color, light;  // light: what the skin was divided by, per channel, 1 where nothing changes
    Json report;
};
// Skin worth measuring: well seen, away from the features, close enough to the tone of the reference.
struct SkinSample {
    std::vector<u32> texels;
    float tone = 0;      // log luminance of the reference
    float used = 0;      // share of the well seen skin kept by the thresholds
};
SkinSample MeasureSkin(const Surface& surface, const Image& luma, const Image& confidence, const Image& features, const Image& reference);
// How much of the log luminance follows the direction of the surface, 0 to 1. `range`: brightness it moves, in log.
double LightCorrelation(const Surface& surface, const Image& luma, const std::vector<u32>& texels, double* range = nullptr);
LightResult FlattenShape(const Surface& surface, const Image& color, const Image& confidence, const LightOptions& options);

// ---- Seams of the UVs
struct Seam { float2 a0, a1, b0, b1; float length; };  // the same edge on both sides, in texels; length in cm
std::vector<Seam> FindSeams(const Surface& surface);
// Distance between both sides, in levels of an 8-bit sRGB image. Reads the padding, as a renderer does.
struct SeamGap { double mean = 0, p95 = 0, worst = 0, length = 0; };
SeamGap MeasureSeams(const std::vector<Seam>& seams, const Image& image);
// Brings both sides together over a few millimetres. Pads the image first.
void CloseSeams(const Surface& surface, const std::vector<Seam>& seams, Image& image);

// ---- Skin no photo shows
struct FillOptions {
    bool mirror = true, tone = true, grain = true, inpaint = true;
    bool trim = true;                   // give up the odd tones at the end of a photo
    float fade = .3f, neckFade = 1.5f;  // cm
    float grainStrength = 1;
    u64 seed = 11;
};
struct FillResult {
    Image color, confidence;
    Image origin;                      // red: photo, green: copied from the other side, blue: invented
    Json report;
};
// Small dark spots of the skin, which must not appear twice: moles, isolated hairs.
std::vector<u8> Spots(const Surface& surface, const Image& luma, const Image& seen, const Image& features);
// Where the other side of the face stands, by the symmetry X = 0.
struct Twin { float2 texel; float3 pos; float trust = 0; };
Twin Mirror(const Surface& surface, float3 p, float3 n);
FillResult FillUnseen(const Surface& surface, const Image& color, const Image& confidence, const FillOptions& options);

// ---- Control
struct ReviewInput {
    Image color, confidence;
    Image light;    // optional, 3 channels: what flattening divided the skin by
    Image origin;   // optional: red where a photo showed the skin itself
};
struct ReviewResult {
    Image sheet;    // a row per photo: the photo, the model with its skin, the difference
    Json report;
};
ReviewResult Review(const Surface& surface, const PhotoViews& set, const std::vector<PhotoInput>& photos, const ReviewInput& input);

// ---- Openings of the face
struct Opening {
    std::string name;            // "eye_right", "eye_left" (sides of the subject), "mouth"
    std::string found;           // "edges" of the mesh, "cap" of large triangles, "contact" of closed lips, "painted"
    float3 center{}, size{};     // of the rim, cm
    std::vector<float3> rim;
    std::vector<u32> inside;     // texels behind the rim, when the mesh goes on there
};
// Found on the shape. A mask painted on the UVs, white inside the opening, replaces the search.
std::vector<Opening> FindOpenings(const Surface& surface, bool eyes, bool mouth, const Image& eyeMask = {}, const Image& mouthMask = {});
// Centimetres to the rim, negative inside, never more than reach.
Image RimDistance(const Surface& surface, const Opening& opening, float reach);
Json Describe(const std::vector<Opening>& openings);

// ---- Relief and gloss
struct MapsOptions {
    float relief = 1, roughness = .47f;
    std::vector<Zone> reference;     // plain skin
    std::vector<Opening> openings;
};
struct MapsResult {
    Image normal;  // tangent space, DirectX
    Image gloss;   // red: 1 open, 0 hollow; green: lips; blue: roughness; alpha: thin ears
    Json report;
};
MapsResult DeriveMaps(const Surface& surface, const Image& color, const Image& confidence, const MapsOptions& options);
// 1 on the lips and behind them. contrast tells how far their color stands from the skin around, 0 when alike.
Image LipMask(const Surface& surface, const Image& color, const Opening& mouth, double* contrast = nullptr);

// ---- Lashes and line of the lips
struct LidSquare { std::string name; float u = 0, v = 0, size = 0; };  // left, top, side, in shares of the texture
struct CleanOptions {
    float strength = 1;
    float reach = .5f;     // cm around an open eye
    int lidSize = 512;
    std::vector<Opening> openings;
    std::vector<LidSquare> lidSquares;  // instead of a square measured around each eye
};
struct CleanResult {
    Image color, normal, gloss;
    Image lids;    // closed eyes side by side; alpha: where they replace the skin
    Json report;
};
// normal and gloss may be empty.
CleanResult CleanOpenings(const Surface& surface, const Image& color, const Image& normal, const Image& gloss, const CleanOptions& options);

// ---- One skin from several people sharing the same UVs
struct BlendPerson { Image color, normal, gloss; };  // normal and gloss may be empty
struct BlendDonor {
    int person = 0;
    std::vector<Zone> zones;   // empty: the whole skin
    float weight = 1;
};
struct BlendOptions {
    int toneFrom = 0;          // whose tone covers the whole face
    float fade = .8f;          // cm, border of the zones
};
struct BlendResult {
    Image color, normal, gloss;
    Image weights;             // red, green, blue: the first three donors
    Json report;
};
// people[0] is the base; donors are laid over it in order.
BlendResult BlendZones(const Surface& surface, const std::vector<BlendPerson>& people, const std::vector<BlendDonor>& donors, const BlendOptions& options);

}  // namespace sx::skin

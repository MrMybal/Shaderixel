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
    Image color, light;  // light: what the skin was divided by, 1 where nothing changes
    Json report;
};
// Skin worth measuring: well seen, away from the features, close enough to the tone of the reference.
struct SkinSample {
    std::vector<u32> texels;
    float tone = 0;      // log luminance of the reference
    float used = 0;      // share of the well seen skin kept by the thresholds
};
SkinSample MeasureSkin(const Surface& surface, const Image& luma, const Image& confidence, const Image& features, const Image& reference);
// How much of the log luminance follows the direction of the surface, 0 to 1.
double LightCorrelation(const Surface& surface, const Image& luma, const std::vector<u32>& texels);
LightResult FlattenShape(const Surface& surface, const Image& color, const Image& confidence, const LightOptions& options);

}  // namespace sx::skin

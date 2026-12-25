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

}  // namespace sx::skin

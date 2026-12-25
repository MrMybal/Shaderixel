#pragma once
// Photos aligned on a model (schema meshshade.photo_views.v1, written by MeshShade).
// The cameras of that file live in centimetres: X to the left of the subject, Y in front, Z up.

#include "mesh/Mesh.h"

#include <string>
#include <vector>

namespace sx {

// How the file of a model reads in that space.
struct ModelFrame {
    double unitToCm = 100;  // glTF and FBX are read in metres
    bool zUp = false;       // true: the file already holds X left, Y front, Z up
    double origin[3] = {};  // position of the face frame in the model, centimetres

    float3 ToCm(const MeshData& mesh, float3 p) const;       // normalized mesh space to face frame
    float3 FromCm(const MeshData& mesh, float3 p) const;
    float3 DirectionToCm(float3 d) const;                    // unit vectors
    float3 DirectionFromCm(float3 d) const;
};

struct PhotoView {
    std::string name, image;  // image: absolute path
    int w = 0, h = 0;
    double pitch = 0, yaw = 0, roll = 0;
    double pxPerCm = 0, centerX = 0, centerY = 0, distance = 0;
};

struct PhotoViews {
    double origin[3] = {}, pivot[3] = {};
    std::vector<PhotoView> views;
    const PhotoView* Find(const std::string& name) const;
};

bool LoadPhotoViews(const std::string& path, PhotoViews& out, std::string& error);

// The camera of a photo. Pixels are continuous: the center of the first one is 0.5.
struct PhotoCamera {
    float3 eye, forward, right, up;
    float2 center;
    float focal = 0;
    int w = 0, h = 0;

    // Depth along the view axis, <= 0 behind the camera.
    float Project(float3 p, float2& px) const {
        const float3 ray = p - eye;
        const float z = Dot(ray, forward);
        const float k = z > 0 ? focal / z : 0;
        px = {center.x + k * Dot(ray, right), center.y - k * Dot(ray, up)};
        return z;
    }
};

// In the face frame itself, centimetres.
PhotoCamera FaceCamera(const PhotoViews& set, const PhotoView& view);
// In the normalized space of a mesh.
PhotoCamera CameraOf(const PhotoViews& set, const PhotoView& view, const ModelFrame& frame, const MeshData& mesh);

}  // namespace sx

#include "mesh/PhotoView.h"

#include "core/Json.h"

#include <cmath>
#include <set>

namespace sx {

namespace {
struct Vec { double x = 0, y = 0, z = 0; };

Vec ToSubject(bool zUp, Vec v) { return zUp ? Vec{v.x, v.y, -v.z} : Vec{v.x, -v.z, v.y}; }
Vec FromSubject(bool zUp, Vec v) { return zUp ? Vec{v.x, v.y, -v.z} : Vec{v.x, v.z, -v.y}; }
float3 Single(Vec v) { return {float(v.x), float(v.y), float(v.z)}; }

Vec ToMesh(const ModelFrame& frame, const MeshData& mesh, Vec cm) {
    const Vec p = FromSubject(frame.zUp, {(cm.x + frame.origin[0]) / frame.unitToCm, (cm.y + frame.origin[1]) / frame.unitToCm,
                                          (cm.z + frame.origin[2]) / frame.unitToCm});
    return {(p.x - mesh.srcCenter.x) * mesh.srcScale, (p.y - mesh.srcCenter.y) * mesh.srcScale, (p.z - mesh.srcCenter.z) * mesh.srcScale};
}

bool Numbers(const Json& j, double* out, size_t n) {
    if (!j.IsArray() || j.Size() != n) return false;
    for (size_t i = 0; i < n; ++i) {
        out[i] = j.At(i).Num(NAN);
        if (!std::isfinite(out[i]) || std::abs(out[i]) > 1e6) return false;
    }
    return true;
}
}  // namespace

float3 ModelFrame::ToCm(const MeshData& mesh, float3 p) const {
    const double s = 1.0 / mesh.srcScale;
    const Vec v = ToSubject(zUp, {p.x * s + mesh.srcCenter.x, p.y * s + mesh.srcCenter.y, p.z * s + mesh.srcCenter.z});
    return Single({v.x * unitToCm - origin[0], v.y * unitToCm - origin[1], v.z * unitToCm - origin[2]});
}

float3 ModelFrame::FromCm(const MeshData& mesh, float3 p) const { return Single(ToMesh(*this, mesh, {p.x, p.y, p.z})); }
float3 ModelFrame::DirectionToCm(float3 d) const { return Single(ToSubject(zUp, {d.x, d.y, d.z})); }
float3 ModelFrame::DirectionFromCm(float3 d) const { return Single(FromSubject(zUp, {d.x, d.y, d.z})); }

const PhotoView* PhotoViews::Find(const std::string& name) const {
    for (const auto& view : views) if (view.name == name) return &view;
    return nullptr;
}

bool LoadPhotoViews(const std::string& path, PhotoViews& out, std::string& error) {
    namespace fs = std::filesystem;
    const auto file = Utf8Path(path);
    auto fail = [&](const std::string& text) { error = text; return false; };
    std::error_code ec;
    if (!file.is_absolute() || !fs::is_regular_file(file, ec) || fs::file_size(file, ec) > 64u * 1024 * 1024)
        return fail("Fichier de photos calées introuvable : " + path);
    std::string text;
    Json json;
    if (!ReadTextFile(path, text) || !Json::Parse(text, json, &error)) return fail("Fichier de photos calées illisible : " + error);
    if (json["schema"].S() != "meshshade.photo_views.v1" || json["units"].S("cm") != "cm")
        return fail("Schéma attendu : meshshade.photo_views.v1, en centimètres");
    out = {};
    if ((json.Has("origin") && !Numbers(json["origin"], out.origin, 3)) || !Numbers(json["pivot"], out.pivot, 3))
        return fail("origin et pivot attendent trois nombres");
    std::set<std::string> names;
    for (const auto& row : json["views"].Elements()) {
        PhotoView v;
        double size[2] = {}, center[2] = {};
        v.name = row["name"].S();
        const auto label = "Vue " + (v.name.empty() ? std::to_string(out.views.size() + 1) : v.name) + " : ";
        if (v.name.empty() || !names.insert(v.name).second) return fail(label + "nom absent ou répété");
        if (!Numbers(row["size_px"], size, 2) || size[0] < 1 || size[1] < 1 || size[0] > 16384 || size[1] > 16384 ||
            !Numbers(row["centre_px"], center, 2)) return fail(label + "size_px ou centre_px invalide");
        v.w = int(size[0]); v.h = int(size[1]);
        v.centerX = center[0]; v.centerY = center[1];
        v.pitch = row["pitch"].Num(NAN); v.yaw = row["yaw"].Num(NAN); v.roll = row["roll"].Num(NAN);
        v.pxPerCm = row["px_per_cm"].Num(NAN); v.distance = row["distance_cm"].Num(NAN);
        if (!std::isfinite(v.pitch + v.yaw + v.roll) || !(v.pxPerCm > 0 && v.pxPerCm < 1e5) || !(v.distance > 0 && v.distance < 1e6))
            return fail(label + "caméra incomplète");
        if (row["image"].S().empty()) return fail(label + "image absente");
        const auto image = Utf8Path(row["image"].S());
        v.image = PathUtf8((image.is_absolute() ? image : file.parent_path() / image).lexically_normal());
        out.views.push_back(v);
    }
    if (out.views.empty()) return fail("Aucune vue dans le fichier");
    return true;
}

namespace {
struct Pose { Vec eye, right, up, back; };

Pose PoseOf(const PhotoViews& set, const PhotoView& view) {
    const double cx = std::cos(view.pitch), sx = std::sin(view.pitch), cz = std::cos(view.yaw), sz = std::sin(view.yaw);
    const double cy = std::cos(view.roll), sy = std::sin(view.roll);
    // Rows of Ry(roll) Rx(pitch) Rz(yaw): right, towards the camera, up.
    Pose p;
    p.right = {cy * cz + sy * sx * sz, -cy * sz + sy * sx * cz, sy * cx};
    p.back = {cx * sz, cx * cz, -sx};
    p.up = {-sy * cz + cy * sx * sz, sy * sz + cy * sx * cz, cy * cx};
    p.eye = {set.pivot[0] + view.distance * p.back.x, set.pivot[1] + view.distance * p.back.y, set.pivot[2] + view.distance * p.back.z};
    return p;
}

PhotoCamera Lens(const PhotoView& view) {
    PhotoCamera c;
    c.center = {float(view.centerX), float(view.centerY)};
    c.focal = float(view.pxPerCm * view.distance);
    c.w = view.w; c.h = view.h;
    return c;
}
}  // namespace

PhotoCamera FaceCamera(const PhotoViews& set, const PhotoView& view) {
    const auto p = PoseOf(set, view);
    auto c = Lens(view);
    c.eye = Single(p.eye); c.right = Single(p.right); c.up = Single(p.up);
    c.forward = Single(p.back) * -1;
    return c;
}

PhotoCamera CameraOf(const PhotoViews& set, const PhotoView& view, const ModelFrame& frame, const MeshData& mesh) {
    const auto p = PoseOf(set, view);
    auto c = Lens(view);
    c.eye = Single(ToMesh(frame, mesh, p.eye));
    c.right = Single(FromSubject(frame.zUp, p.right));
    c.up = Single(FromSubject(frame.zUp, p.up));
    c.forward = Single(FromSubject(frame.zUp, p.back)) * -1;
    return c;
}

}  // namespace sx

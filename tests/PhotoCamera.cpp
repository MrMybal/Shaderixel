// The camera of an aligned photo: a target projected on a curved sheet must come back on its own pixels.
#include "mesh/MaterialTransfer.h"
#include "mesh/MeshBake.h"

#include <cstdio>
#include <filesystem>
#include <fstream>

using namespace sx;

namespace {
// 16 x 16 cm, bulging towards Y, around the pivot of the views. Vertices as a loader leaves them: Y up, Z back.
MeshData Sheet(const ModelFrame& frame) {
    MeshData mesh;
    constexpr int n = 96;
    mesh.srcCenter = {.02f, 1.6f, -.03f};
    if (frame.zUp) mesh.srcCenter = {2, 7, -160};
    mesh.srcScale = float(frame.unitToCm / 13);
    auto surface = [](float x, float z) { return 6 - (x*x + 1.4f*z*z) / 24; };
    for (int j = 0; j <= n; ++j) for (int i = 0; i <= n; ++i) {
        const float u = float(i) / n, v = float(j) / n, x = 16*u - 8, z = 8 - 16*v;
        mesh.vertices.push_back({frame.FromCm(mesh, {x, surface(x, z), z}),
                                 Normalize(frame.DirectionFromCm(Normalize({x/12, 1, 1.4f*z/12}))), {u, v}});
    }
    for (int j = 0; j < n; ++j) for (int i = 0; i < n; ++i) {
        const u32 a = u32(j*(n+1) + i), b = a + 1, c = a + n + 1, d = c + 1;
        mesh.indices.insert(mesh.indices.end(), {a, b, c, b, d, c});
    }
    return mesh;
}
}  // namespace

int main() {
    int failures = 0;
    auto check = [&](bool ok, const char* label) { if (!ok) { std::fprintf(stderr, "FAIL %s\n", label); ++failures; } };
    const auto folder = std::filesystem::temp_directory_path() / Utf8Path("shaderixel-caméra");
    std::filesystem::create_directories(folder);
    const auto file = PathUtf8(folder / "vues.json");
    // Off-center images, with pitch and roll: what the orbit camera cannot express.
    std::ofstream(folder / "vues.json", std::ios::binary) << R"({"schema":"meshshade.photo_views.v1","units":"cm",
        "origin":[0.4,-0.7,156.3],"pivot":[0,6,-3],"views":[
        {"name":"face","image":"face.png","size_px":[640,900],"pitch":0.053,"yaw":-0.023,"roll":-0.09,"px_per_cm":31,"centre_px":[371.5,402.25],"distance_cm":165},
        {"name":"trois","image":"trois.png","size_px":[700,620],"pitch":0.036,"yaw":-0.54,"roll":0.12,"px_per_cm":27,"centre_px":[300,361],"distance_cm":120}]})";
    PhotoViews set;
    std::string error;
    check(LoadPhotoViews(file, set, error) && set.views.size() == 2 && !set.Find("dos") &&
          Utf8Path(set.views[0].image) == folder / "face.png", "read the photo views");
    {   // The formula of the shared format, written as it is there: q = (X - pivot) R, R = Rz' Rx' Ry'.
        const auto& v = set.views[1];
        const MeshData mesh = Sheet({});
        ModelFrame frame;
        std::copy_n(set.origin, 3, frame.origin);
        const auto camera = CameraOf(set, v, frame, mesh);
        const double x = 3.2, y = 5.1 - 6, z = -4.4 + 3;  // relative to the pivot
        const double cz = std::cos(v.yaw), sz = std::sin(v.yaw), cx = std::cos(v.pitch), sx = std::sin(v.pitch), cy = std::cos(v.roll), sy = std::sin(v.roll);
        const double ax = cz*x - sz*y, ay = sz*x + cz*y;                 // Rz
        const double bx = ax, by = cx*ay - sx*z, bz = sx*ay + cx*z;      // Rx
        const double qx = cy*bx + sy*bz, qy = by, qz = -sy*bx + cy*bz;   // Ry
        const double k = v.pxPerCm / (1 - qy / v.distance);
        float2 px;
        const float depth = camera.Project(frame.FromCm(mesh, {3.2f, 5.1f, -4.4f}), px);
        check(depth > 0 && std::hypot(px.x - (v.centerX + k*qx), px.y - (v.centerY - k*qz)) < .01, "documented projection formula");
        const auto back = frame.ToCm(mesh, frame.FromCm(mesh, {1, 2, 3}));
        check(Length(back - float3{1, 2, 3}) < 1e-3f, "face frame round trip");
    }
    for (const bool zUp : {false, true}) for (const auto& view : set.views) {
        ModelFrame frame;
        frame.zUp = zUp;
        if (zUp) frame.unitToCm = 1;
        std::copy_n(set.origin, 3, frame.origin);
        const auto mesh = Sheet(frame);
        TransferSettings options;
        options.reference = true; options.size = 2048; options.padding = 0;
        options.camera = CameraOf(set, view, frame, mesh);
        TransferMap target{"baseColor", view.w, view.h, std::vector<u8>(size_t(view.w)*view.h*4, 255)};
        std::vector<float2> dots;  // centers standing on the sheet
        for (int j = -2; j <= 2; ++j) for (int i = -2; i <= 2; ++i) {
            const auto& v = mesh.vertices[(48 + 13*j)*97 + 48 + 13*i];
            float2 px;
            options.camera->Project(v.pos, px);
            dots.push_back(px);
        }
        auto light = [&](int x, int y) {
            float sum = 0;
            for (const auto& d : dots) sum += std::exp(-((x+.5f-d.x)*(x+.5f-d.x) + (y+.5f-d.y)*(y+.5f-d.y)) / 18);
            return u8(255*std::min(sum, 1.f));
        };
        for (int y = 0; y < view.h; ++y) for (int x = 0; x < view.w; ++x)
            for (int c = 0; c < 3; ++c) target.rgba[4*(size_t(y)*view.w + x) + c] = light(x, y);
        const auto result = TransferMaterial(mesh, nullptr, nullptr, {target}, options);
        check(result.error.empty() && result.covered > result.missed*4, "project the photo");
        if (!result.error.empty()) continue;
        MeshRaycaster rays;
        rays.Build(mesh);
        const auto& cam = *options.camera;
        const auto& painted = result.maps[0].rgba;
        float worst = 0;
        for (const auto& d : dots) {
            double sx = 0, sy = 0, sum = 0;
            for (int y = int(d.y) - 14; y <= int(d.y) + 14; ++y) for (int x = int(d.x) - 14; x <= int(d.x) + 14; ++x) {
                const float3 ray = Normalize(cam.forward + cam.right*((x+.5f-cam.center.x)/cam.focal) - cam.up*((y+.5f-cam.center.y)/cam.focal));
                u32 triangle = 0;
                float3 w;
                if (!rays.Ray(cam.eye, ray, 1e4f, nullptr, nullptr, nullptr, &triangle, &w)) continue;
                const auto at = [&](int k) { return mesh.vertices[mesh.indices[3*triangle + k]].uv; };
                const float u = (at(0).x*w.x + at(1).x*w.y + at(2).x*w.z)*2048 - .5f, v = (at(0).y*w.x + at(1).y*w.y + at(2).y*w.z)*2048 - .5f;
                const int i = std::clamp(int(u), 0, 2046), j = std::clamp(int(v), 0, 2046);
                const float a = u - i, b = v - j;
                auto texel = [&](int p, int q) { return float(painted[4*(size_t(q)*2048 + p)]); };
                const double value = (texel(i,j)*(1-a) + texel(i+1,j)*a)*(1-b) + (texel(i,j+1)*(1-a) + texel(i+1,j+1)*a)*b;
                sx += value*(x+.5); sy += value*(y+.5); sum += value;
            }
            worst = std::max(worst, sum > 0 ? float(std::hypot(sx/sum - d.x, sy/sum - d.y)) : 1e9f);
        }
        std::printf("%s, %s up: worst dot %.3f px\n", view.name.c_str(), zUp ? "Z" : "Y", worst);
        check(worst < .3f, "a projected target comes back within 0.3 pixel");
        auto wrong = target;
        --wrong.h;
        wrong.rgba.resize(size_t(wrong.w)*wrong.h*4);
        check(!TransferMaterial(mesh, nullptr, nullptr, {wrong}, options).error.empty(), "refuse an image of another size");
    }
    std::filesystem::remove_all(folder);
    return failures ? 1 : 0;
}

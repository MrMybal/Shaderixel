// The skin tools on a computed head. One argument runs one part: ctest runs them side by side.
#include "SkinHead.h"

#include <cstring>
#include <functional>

using namespace head;

namespace {
int failures = 0;
void Check(bool ok, const char* label) { if (!ok) { std::fprintf(stderr, "FAIL %s\n", label); ++failures; } }

struct Bench {
    std::filesystem::path folder;
    Surface surface;
    explicit Bench(const char* name, int w = 1024, int h = 1024) : folder(Prepare(name)), surface(PathUtf8(folder / Utf8Path("tête.obj")), Options(w, h)) {}
    ~Bench() { std::error_code ec; std::filesystem::remove_all(folder, ec); }
    static std::filesystem::path Prepare(const char* name) {
        auto folder = std::filesystem::temp_directory_path() / Utf8Path(std::string("shaderixel-peau-") + name);
        std::filesystem::create_directories(folder);
        WriteHead(folder / Utf8Path("tête.obj"));
        return folder;
    }
    static SurfaceOptions Options(int w, int h) { SurfaceOptions o; o.unitToCm = 1; o.zUp = true; o.face = true; o.w = w; o.h = h; return o; }
};

const std::vector<Look3> kEven = {{0, .03, .02, {}, {1, 1, 1}}, {-.55, .02, -.03, {}, {.92f, .97f, 1.05f}}, {-1.25, 0, 0, {}, {1.08f, 1, .94f}}};

void Project() {
    Bench b("projection");
    const Skin skin;
    const auto set = Photograph(b.surface, skin, b.folder / "photos", kEven);
    auto photos = Inputs(set);
    const auto result = ProjectPhotos(b.surface, set, photos, {});
    const auto truth = Truth(b.surface, skin);
    const auto& s = b.surface;
    double error = 0, seen = 0, worst = 0;
    size_t lonely = 0, off = 0;
    for (size_t i = 0; i < s.tri.size(); ++i) {
        if (!s.Has(i) || !(result.confidence.v[i] > .5f)) continue;
        double e = 0;
        for (int c = 0; c < 3; ++c) e += std::abs(result.color.At(i)[c] / truth.At(i)[c] - 1) / 3;
        error += e; ++seen; worst = std::max(worst, e); off += e > .08;
        // No isolated texel in the choice of the photo.
        int alike = 0;
        for (const int d : {-1, 1, -s.w, s.w}) for (int c = 0; c < 3; ++c) alike += std::abs(result.source.At(i + d)[c] - result.source.At(i)[c]) < .5f;
        lonely += alike < 6;
    }
    std::printf("projection: %.0f%% seen, mean error %.2f%%, worst %.1f%%, %zu texels over 8%%, %zu lonely\n",
                100 * seen / s.covered, 100 * error / seen, 100 * worst, off, lonely);
    Check(seen > .35 * s.covered && error / seen < .012 && off < seen * .002, "the photos give the skin back");
    Check(!lonely, "no isolated texel in the source map");
    for (int k = 1; k < 3; ++k) for (int c = 0; c < 3; ++c) {
        const float3 g = kEven[k].gain;
        Check(std::abs(result.report["views"].At(k)["gain"].At(c).Num() * (c == 0 ? g.x : c == 1 ? g.y : g.z) - 1) < .01, "photos matched in color");
    }
    // Same file twice, and a masked area comes from no photo.
    const auto again = ProjectPhotos(b.surface, set, photos, {});
    Check(again.color.v == result.color.v && again.confidence.v == result.confidence.v && again.source.v == result.source.v, "same result twice");
    for (auto& p : photos) p.reject = Image(p.view.w, p.view.h, 1, 1);
    const auto none = ProjectPhotos(b.surface, set, photos, {});
    Check(std::ranges::all_of(none.confidence.v, [](float v) { return v == 0; }), "masked photos paint nothing");
}
}  // namespace

int main(int argc, char** argv) {
    const std::pair<const char*, std::function<void()>> parts[] = {{"project", Project}};
    bool any = false;
    for (const auto& [name, run] : parts) if (argc < 2 || !std::strcmp(argv[1], name)) {
        any = true;
        try { run(); } catch (const std::exception& e) { std::fprintf(stderr, "FAIL %s: %s\n", name, e.what()); ++failures; }
    }
    return failures || !any;
}

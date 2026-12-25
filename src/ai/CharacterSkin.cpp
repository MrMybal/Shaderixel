#include "ai/CharacterSkin.h"

#include "skin/Skin.h"
#include "ui/AiSchema.h"

#include <chrono>
#include <fstream>
#include <mutex>
#include <stdexcept>

namespace sx::character {
namespace fs = std::filesystem;
using namespace ai;
using namespace skin;

namespace {
using Fields = std::vector<std::pair<const char*, Json>>;

Json Build(Fields fields, std::initializer_list<const char*> required, bool geometry = true) {
    if (geometry) {
        fields.push_back({"mesh", T("string", "GLB, FBX or OBJ with UVs")});
        fields.push_back({"unit_to_cm", Range("number", .00001, 1e5)});
        fields.push_back({"mesh_up", Enum({"y", "z"})});
        fields.push_back({"origin", T("array", "Point between the eyes in the model, cm: X left of the subject, Y front, Z up. Read from views when given")});
        fields.push_back({"material", T("string", "Name or index of the slot painted by the texture. Default: every slot")});
        fields.push_back({"udim", Range("integer", 1001, 1100)});
    }
    fields.push_back({"output", T("string", "New absolute output directory")});
    fields.push_back({"bits", Json()});
    Json schema = Schema({});
    for (auto& [name, type] : fields) schema["properties"][name] = type;
    auto bits = T("integer", "Bits per channel of the images (default 16)");
    for (int n : {8, 16}) bits["enum"].Push(n);
    schema["properties"]["bits"] = bits;
    for (const auto* name : required) schema["required"].Push(name);
    schema["required"].Push("output");
    schema["additionalProperties"] = false;
    return schema;
}

struct Entry {
    Operation operation;
    Json (*run)(const Json& args, const fs::path& folder);
};

void ReadOrigin(const Json& args, const PhotoViews* views, SurfaceOptions& o) {
    if (args.Has("origin")) {
        const auto& p = args["origin"];
        if (!p.IsArray() || p.Size() != 3) throw std::runtime_error("origin attend trois nombres, en cm");
        for (int i = 0; i < 3; ++i) o.origin[i] = p.At(i).Num();
        o.face = true;
    } else if (views) {
        std::copy_n(views->origin, 3, o.origin);
        o.face = true;
    }
}

Surface OpenSurface(const Json& args, const PhotoViews* views, int w, int h) {
    SurfaceOptions o;
    o.unitToCm = args["unit_to_cm"].Num(0);
    o.zUp = args["mesh_up"].S() == "z";
    o.material = args["material"].S();
    o.tile = args["udim"].I(1001);
    o.w = w; o.h = h;
    ReadOrigin(args, views, o);
    return Surface(args["mesh"].S(), o);
}

PhotoViews OpenViews(const std::string& path) {
    PhotoViews views;
    std::string error;
    if (!LoadPhotoViews(path, views, error)) throw std::runtime_error(error);
    return views;
}

// A number for every photo, or one per name.
void PerView(const Json& value, const PhotoViews& views, const char* key, const std::function<void(const std::string&, const Json&)>& apply) {
    if (value.IsNull()) return;
    if (!value.IsObject()) { for (const auto& v : views.views) apply(v.name, value); return; }
    for (const auto& [name, entry] : value.Items()) {
        if (!views.Find(name)) throw std::runtime_error(std::string(key) + " : vue inconnue " + name);
        apply(name, entry);
    }
}

struct Saver {
    const fs::path& folder;
    int bits;
    Json files = Json::Object();
    std::vector<std::jthread> jobs;
    std::exception_ptr error;
    std::mutex lock;
    void operator()(const char* key, const std::string& name, const Image& image, bool color, int depth = 0) {
        files[key] = name;
        jobs.emplace_back([this, path = folder / Utf8Path(name), &image, color, depth] {
            try { Write(path, image, color, depth ? depth : bits); }
            catch (...) { std::lock_guard hold(lock); error = std::current_exception(); }
        });
    }
    Json Finish() {
        jobs.clear();
        if (error) std::rethrow_exception(error);
        return files;
    }
};

Json RunProject(const Json& args, const fs::path& folder) {
    const auto views = OpenViews(args["views"].S());
    const int w = args["width"].I(4096), h = args["height"].I(4096);
    NeedMemory(double(w) * h * (150 + 8 * views.views.size()));
    std::vector<PhotoInput> photos;
    for (const auto& view : views.views) {
        PhotoInput input;
        input.view = view;
        ViewDefaults(input);
        input.pixels = Read(view.image, {});
        if (input.pixels.w != view.w || input.pixels.h != view.h)
            throw std::runtime_error("La photo " + view.name + " n’a pas la taille annoncée dans le fichier des vues");
        photos.push_back(std::move(input));
    }
    auto find = [&](const std::string& name) -> PhotoInput& {
        for (auto& p : photos) if (p.view.name == name) return p;
        throw std::runtime_error("Vue inconnue : " + name);
    };
    auto masks = [&](const char* key, Image PhotoInput::* field) {
        if (args.Has(key) && !args[key].IsObject()) throw std::runtime_error(std::string(key) + " attend un chemin par nom de photo");
        PerView(args[key], views, key, [&](const std::string& name, const Json& path) {
            auto& photo = find(name);
            photo.*field = Read(path.S(), {false, 1});
            if ((photo.*field).w != photo.view.w || (photo.*field).h != photo.view.h)
                throw std::runtime_error(std::string(key) + " : le masque de " + name + " doit avoir la taille de la photo");
        });
    };
    masks("masks", &PhotoInput::reject);
    masks("keep", &PhotoInput::keep);
    auto number = [&](const char* key, float PhotoInput::* field, double low, double high) {
        PerView(args[key], views, key, [&](const std::string& name, const Json& value) {
            const double x = value.Num(NAN);
            if (!(x >= low && x <= high)) throw std::runtime_error(std::string(key) + " hors limites pour " + name);
            find(name).*field = float(x);
        });
    };
    number("view_weight", &PhotoInput::weight, .001, 1000);
    number("min_facing", &PhotoInput::minFacing, 0, .99);
    const auto surface = OpenSurface(args, &views, w, h);
    ProjectOptions options;
    options.depthTolerance = args["depth_tolerance_cm"].F(.15f);
    options.edge = args["edge_px"].F(8);
    auto result = ProjectPhotos(surface, views, photos, options);
    Saver save{folder, args["bits"].I(16)};
    save("color", "couleur.png", result.color, true);
    save("confidence", "confiance.png", result.confidence, false);
    save("source", "source.png", result.source, false, 8);
    result.report["files"] = save.Finish();
    result.report["px_per_cm"] = surface.pxPerCm;
    if (surface.overlaps) result.report["overlapping_texels"] = surface.overlaps;
    return result.report;
}

const std::vector<Entry>& Entries() {
    static const auto list = [] {
        std::vector<Entry> all;
        const auto side = Range("integer", 64, 16384);
        all.push_back({{"shaderixel.character.project_photos",
            "Project several aligned photos (meshshade.photo_views.v1) on the UVs of a model, matched in color and blended without seams. "
            "Writes couleur.png, confiance.png, source.png and report.json",
            Build({{"views", T("string", "File of the aligned photos")}, {"width", side}, {"height", side},
                   {"masks", T("object", "PNG per photo name, white where the photo must not be used: hair, background, clothes, jewels")},
                   {"keep", T("object", "PNG per photo name, white where skin is used even at a grazing angle: brows, contour of the eyes")},
                   {"view_weight", Json()}, {"min_facing", Json()},
                   {"depth_tolerance_cm", Range("number", .001, 5)}, {"edge_px", Range("number", 0, 200)}}, {"mesh", "views"}),
            {"mesh", "views"}}, RunProject});
        for (auto& e : all) for (const char* key : {"view_weight", "min_facing"})
            if (e.operation.schema["properties"].Has(key)) {
                Json any = Json::Object();
                any["description"] = "One number, or one per photo name";
                e.operation.schema["properties"][key] = any;
            }
        return all;
    }();
    return list;
}
}  // namespace

const std::vector<Operation>& SkinOperations() {
    static const auto list = [] {
        std::vector<Operation> all;
        for (const auto& e : Entries()) all.push_back(e.operation);
        return all;
    }();
    return list;
}

bool IsSkinOperation(const std::string& name) {
    return std::ranges::any_of(Entries(), [&](const Entry& e) { return e.operation.name == name; });
}

Json RunSkin(const std::string& name, const Json& args, const fs::path& folder) {
    const auto start = std::chrono::steady_clock::now();
    for (const auto& e : Entries()) {
        if (e.operation.name != name) continue;
        Json report = e.run(args, folder);
        report["schema"] = "shaderixel.skin.report.v1";
        report["operation"] = name;
        report["seconds"] = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        std::ofstream out(folder / "report.json", std::ios::binary);
        out << report.Dump(2);
        out.close();
        if (!out) throw std::runtime_error("Cannot write report.json");
        return report;
    }
    throw std::runtime_error("Unknown character operation");
}
} // namespace sx::character

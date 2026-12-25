#include "ai/CharacterSkin.h"

#include "ai/CharacterPhoto.h"
#include "doc/UnrealTextureScript.h"
#include "skin/Skin.h"
#include "ui/AiSchema.h"

#include <array>
#include <chrono>
#include <cstring>
#include <fstream>
#include <memory>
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

// The photos of a views file, linear, with one mask per name for each of the given arguments.
std::vector<PhotoInput> OpenPhotos(const Json& args, const PhotoViews& views, std::initializer_list<std::pair<const char*, Image PhotoInput::*>> fields) {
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
    for (const auto& [key, field] : fields) {
        if (args.Has(key) && !args[key].IsObject()) throw std::runtime_error(std::string(key) + " attend un chemin par nom de photo");
        PerView(args[key], views, key, [&](const std::string& name, const Json& path) {
            auto& photo = photos[size_t(views.Find(name) - views.views.data())];
            photo.*field = Read(path.S(), {false, 1});
            if ((photo.*field).w != photo.view.w || (photo.*field).h != photo.view.h)
                throw std::runtime_error(std::string(key) + " : le masque de " + name + " doit avoir la taille de la photo");
        });
    }
    return photos;
}

Json RunProject(const Json& args, const fs::path& folder) {
    const auto views = OpenViews(args["views"].S());
    const int w = args["width"].I(4096), h = args["height"].I(4096);
    NeedMemory(double(w) * h * (150 + 8 * views.views.size()));
    auto photos = OpenPhotos(args, views, {{"masks", &PhotoInput::reject}, {"keep", &PhotoInput::keep}});
    auto find = [&](const std::string& name) -> PhotoInput& { return photos[size_t(views.Find(name) - views.views.data())]; };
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

// ---- Tools working on a texture already made
struct Skin {
    Image color, confidence;
    std::unique_ptr<Surface> surface;
};

// The color gives the size. Without a confidence image, every painted texel counts as seen.
Skin OpenSkin(const Json& args, const PhotoViews* views = nullptr) {
    Skin skin;
    skin.color = Read(args["color"].S(), {});
    NeedMemory(double(skin.color.w) * skin.color.h * 120);
    if (args["mesh"].S().empty()) throw std::runtime_error("mesh requis : le calcul suit la forme du modèle");
    skin.surface = std::make_unique<Surface>(OpenSurface(args, views, skin.color.w, skin.color.h));
    auto& conf = skin.confidence;
    if (args.Has("confidence")) {
        conf = Read(args["confidence"].S(), {false, 1});
        conf = Resize(conf, skin.color.w, skin.color.h);
        for (size_t i = 0; i < conf.v.size(); ++i) if (!skin.surface->Has(i)) conf.v[i] = 0;
    } else {
        conf = Image(skin.color.w, skin.color.h, 1);
        for (size_t i = 0; i < conf.v.size(); ++i)
            conf.v[i] = skin.surface->Has(i) && skin.color.At(i)[0] + skin.color.At(i)[1] + skin.color.At(i)[2] > 0;
    }
    return skin;
}

// "mouth", "C:/mask.png" or {"center":[x,y,z],"radius":[a,b,c]} in centimetres, one of them or a list.
std::vector<Zone> Zones(const Json& value, const Surface& surface, std::initializer_list<const char*> defaults) {
    std::vector<Zone> out;
    auto add = [&](const Json& z) {
        if (z.IsObject()) {
            Zone zone;
            const auto &c = z["center"], &r = z["radius"];
            if (!c.IsArray() || c.Size() != 3) throw std::runtime_error("center attend trois nombres, en cm depuis le point entre les yeux");
            zone.center = {c.At(0).F(), c.At(1).F(), c.At(2).F()};
            zone.radius = r.IsArray() && r.Size() == 3 ? float3{r.At(0).F(), r.At(1).F(), r.At(2).F()} : float3{r.F(), r.F(), r.F()};
            if (!(zone.radius.x > 0 && zone.radius.y > 0 && zone.radius.z > 0)) throw std::runtime_error("radius attend un ou trois nombres positifs, en cm");
            zone.mirrored = z["mirrored"].B();
            out.push_back(std::move(zone));
        } else if (const auto name = z.S(); name.find('.') != std::string::npos) {
            Zone zone;
            zone.name = name;
            zone.mask = Read(name, {false, 1});
            out.push_back(std::move(zone));
        } else out.push_back(FaceZone(surface, name));
    };
    if (value.IsNull()) { if (surface.face) for (const char* name : defaults) out.push_back(FaceZone(surface, name)); }
    else if (value.IsArray()) for (size_t i = 0; i < value.Size(); ++i) add(value.At(i));
    else add(value);
    return out;
}

Json ZoneField(const char* description) {
    Json any = Json::Object();
    any["description"] = std::string(description) + ". A name (eyes, brows, nose, mouth, cheeks, forehead, ears; needs origin), a PNG painted on the UVs, "
        "or {center, radius, mirrored} in cm from the point between the eyes; several in an array";
    return any;
}

Json Person(const char* description) {
    Json any = Json::Object();
    any["description"] = std::string(description) + ". A folder holding couleur.png and, if any, relief.png and brillance.png; or {color, normal, gloss}";
    return any;
}

LightOptions LightSettings(const Json& args, const Surface& surface) {
    LightOptions options;
    options.strength = args["strength"].F(1);
    options.features = Zones(args["features"], surface, {"eyes", "brows", "nose", "mouth"});
    options.reference = Zones(args["reference_zone"], surface, {"cheeks"});
    return options;
}

Json RunFlatten(const Json& args, const fs::path& folder) {
    Json report;
    if (args["method"].S("shape") == "grid") {
        // The light field of delight_photo_uv alone: 8 bits, square, no model needed.
        const Image color = Read(args["color"].S(), {});
        if (color.w != color.h) throw std::runtime_error("La méthode grid attend une texture carrée");
        Image seen = args.Has("confidence") ? Resize(Read(args["confidence"].S(), {false, 1}), color.w, color.h) : Image(color.w, color.h, 1, 1);
        const Image flat = FlattenGrid(color, seen);
        Saver save{folder, 8};
        save("color", "couleur.png", flat, true);
        report["files"] = save.Finish();
        report["method"] = "grid";
        return report;
    }
    auto skin = OpenSkin(args);
    auto result = FlattenShape(*skin.surface, skin.color, skin.confidence, LightSettings(args, *skin.surface));
    report = result.report;
    for (float& v : result.light.v) v *= .5f;  // 0.5 is an unchanged texel, for review too
    Saver save{folder, args["bits"].I(16)};
    save("color", "couleur.png", result.color, true);
    save("light", "lumiere.png", result.light, false);
    report["files"] = save.Finish();
    report["method"] = "shape";
    return report;
}

Json RunFill(const Json& args, const fs::path& folder) {
    const auto skin = OpenSkin(args);
    FillOptions options;
    if (args.Has("steps")) {
        options.mirror = options.tone = options.grain = options.inpaint = false;
        for (size_t i = 0; i < args["steps"].Size(); ++i) {
            const auto step = args["steps"].At(i).S();
            if (step == "mirror") options.mirror = true;
            else if (step == "tone") options.tone = true;
            else if (step == "grain") options.grain = true;
            else if (step == "inpaint") options.inpaint = true;
            else throw std::runtime_error("Étape inconnue : " + step + " (mirror, tone, grain, inpaint)");
        }
    }
    options.trim = args["trim_edges"].B(true);
    options.fade = args["fade_cm"].F(options.fade);
    options.neckFade = args["neck_fade_cm"].F(options.neckFade);
    options.grainStrength = args["grain_strength"].F(1);
    options.seed = u64(args["seed"].I(11));
    if (!skin.surface->face && options.mirror) throw std::runtime_error("La copie en miroir demande origin, le point entre les deux yeux. Sinon retirez mirror de steps");
    auto result = FillUnseen(*skin.surface, skin.color, skin.confidence, options);
    Saver save{folder, args["bits"].I(16)};
    save("color", "couleur.png", result.color, true);
    save("confidence", "confiance.png", result.confidence, false);
    save("origin", "origine.png", result.origin, false, 8);
    result.report["files"] = save.Finish();
    return result.report;
}

Json RunReview(const Json& args, const fs::path& folder) {
    const auto views = OpenViews(args["views"].S());
    auto skin = OpenSkin(args, &views);
    const auto photos = OpenPhotos(args, views, {{"masks", &PhotoInput::reject}});
    ReviewInput input;
    input.color = std::move(skin.color);
    input.confidence = std::move(skin.confidence);
    if (args.Has("light")) { input.light = Read(args["light"].S(), {false, 3}); for (float& v : input.light.v) v *= 2; }
    if (args.Has("origin_mask")) input.origin = Resize(Read(args["origin_mask"].S(), {false, 3}), input.color.w, input.color.h);
    auto result = Review(*skin.surface, views, photos, input);
    Saver save{folder, 8};
    save("sheet", "planche.png", result.sheet, true);
    result.report["files"] = save.Finish();
    return result.report;
}

// Eyes and mouth, from the shape or from the masks of opening_masks.
std::vector<Opening> Openings(const Json& args, const Surface& surface, bool eyes, bool mouth) {
    const auto& painted = args["opening_masks"];
    auto mask = [&](const char* name) { return painted.IsObject() && painted.Has(name) ? Read(painted[name].S(), {false, 1}) : Image(); };
    const Image a = mask("eyes"), b = mask("mouth");
    return FindOpenings(surface, eyes, mouth, a, b);
}

Json RunMaps(const Json& args, const fs::path& folder) {
    const auto skin = OpenSkin(args);
    MapsOptions options;
    options.relief = args["relief"].F(1);
    options.roughness = args["roughness"].F(.47f);
    options.reference = Zones(args["reference_zone"], *skin.surface, {"cheeks"});
    const bool painted = args.Has("opening_masks");
    if (skin.surface->face || painted) options.openings = Openings(args, *skin.surface, skin.surface->face || args["opening_masks"].Has("eyes"), skin.surface->face || args["opening_masks"].Has("mouth"));
    auto result = DeriveMaps(*skin.surface, skin.color, skin.confidence, options);
    Saver save{folder, args["bits"].I(8)};
    save("normal", "relief.png", result.normal, false);
    save("gloss", "brillance.png", result.gloss, false);
    result.report["files"] = save.Finish();
    return result.report;
}

Json RunClean(const Json& args, const fs::path& folder) {
    const auto skin = OpenSkin(args);
    const auto& s = *skin.surface;
    CleanOptions options;
    options.strength = args["strength"].F(1);
    options.reach = args["reach_cm"].F(.5f);
    options.lidSize = args["closed_eye_size"].I(512);
    bool eyes = !args.Has("openings"), mouth = eyes;
    for (size_t i = 0; i < args["openings"].Size(); ++i) {
        const auto name = args["openings"].At(i).S();
        if (name == "eyes") eyes = true;
        else if (name == "mouth") mouth = true;
        else throw std::runtime_error("Ouverture inconnue : " + name + " (eyes, mouth)");
    }
    options.openings = Openings(args, s, eyes, mouth);
    std::string missing;
    for (const char* name : {"eye_right", "eye_left", "mouth"})
        if ((*name == 'e' ? eyes : mouth) && std::ranges::none_of(options.openings, [&](const Opening& o) { return o.name == name; })) missing += std::string(missing.empty() ? "" : ", ") + name;
    if (!missing.empty()) throw std::runtime_error("Ouverture introuvable sur le modèle : " + missing + ". Peignez-la en blanc sur les UV et donnez l’image dans opening_masks {eyes, mouth}, ou limitez openings");
    for (const auto& [name, square] : args["closed_eye_squares"].Items()) {
        if (!square.IsArray() || square.Size() != 3 || (name != "eye_right" && name != "eye_left")) throw std::runtime_error("closed_eye_squares attend {eye_right, eye_left} : [gauche, haut, côté] en part de la texture");
        options.lidSquares.push_back({name, square.At(0).F(), square.At(1).F(), square.At(2).F()});
    }
    auto map = [&](const char* key, int channels) {
        if (!args.Has(key)) return Image();
        Image image = Read(args[key].S(), {false, channels});
        if (image.w != s.w || image.h != s.h) throw std::runtime_error(std::string(key) + " doit avoir la taille de color");
        return image;
    };
    const Image normal = map("normal", 3), gloss = map("gloss", 4);
    auto result = CleanOpenings(s, skin.color, normal, gloss, options);
    Saver save{folder, args["bits"].I(16)};
    save("color", "couleur.png", result.color, true);
    if (normal) save("normal", "relief.png", result.normal, false, args["bits"].I(8));
    if (gloss) save("gloss", "brillance.png", result.gloss, false, args["bits"].I(8));
    if (result.lids) save("closed_eyes", "oeil_ferme.png", result.lids, true, args["bits"].I(8));
    result.report["files"] = save.Finish();
    return result.report;
}

Json RunBlend(const Json& args, const fs::path& folder) {
    std::vector<BlendPerson> people;
    std::vector<std::string> known;
    // A folder written by clean_openings, derive_maps or this function, or the files one by one.
    auto open = [&](const Json& who, const char* what) {
        std::array<std::string, 3> paths;
        const char *keys[] = {"color", "normal", "gloss"}, *files[] = {"couleur.png", "relief.png", "brillance.png"};
        std::error_code ec;
        if (who.IsObject()) for (int k = 0; k < 3; ++k) paths[k] = who[keys[k]].S();
        else for (int k = 0; k < 3; ++k) if (const auto file = Utf8Path(who.S()) / files[k]; fs::is_regular_file(file, ec)) paths[k] = PathUtf8(file);
        if (paths[0].empty()) throw std::runtime_error(std::string(what) + " attend un dossier contenant couleur.png, ou {color, normal, gloss}");
        const auto same = PathUtf8(fs::weakly_canonical(Utf8Path(paths[0]), ec));
        for (size_t k = 0; k < known.size(); ++k) if (known[k] == same) return int(k);
        BlendPerson person;
        person.color = Read(paths[0], {});
        if (people.empty()) NeedMemory(double(person.color.w) * person.color.h * (160 + 100. * (1 + args["donors"].Size())));
        if (!paths[1].empty()) person.normal = Read(paths[1], {false, 3});
        if (!paths[2].empty()) person.gloss = Read(paths[2], {false, 4});
        people.push_back(std::move(person));
        known.push_back(same);
        return int(people.size() - 1);
    };
    open(args["base"], "base");
    if (args["mesh"].S().empty()) throw std::runtime_error("mesh requis : le calcul suit la forme du modèle");
    const auto surface = OpenSurface(args, nullptr, people[0].color.w, people[0].color.h);
    std::vector<BlendDonor> donors;
    for (size_t i = 0; i < args["donors"].Size(); ++i) {
        const auto& d = args["donors"].At(i);
        if (!d.IsObject()) throw std::runtime_error("donors attend une liste de {zone, folder, weight}");
        for (const auto& [key, value] : d.Items()) if (key != "zone" && key != "folder" && key != "weight") throw std::runtime_error("donors : champ inconnu " + key);
        BlendDonor donor;
        donor.weight = d["weight"].F(1);
        if (!(donor.weight >= 0 && donor.weight <= 1)) throw std::runtime_error("weight va de 0 à 1");
        if (d.Has("zone")) donor.zones = Zones(d["zone"], surface, {});
        donor.person = open(d["folder"], "folder");
        donors.push_back(std::move(donor));
    }
    BlendOptions options;
    options.fade = args["fade_cm"].F(.8f);
    if (args.Has("tone_from") && args["tone_from"].S() != "base") options.toneFrom = open(args["tone_from"], "tone_from");
    auto result = BlendZones(surface, people, donors, options);
    Saver save{folder, args["bits"].I(16)};
    save("color", "couleur.png", result.color, true);
    if (result.normal) save("normal", "relief.png", result.normal, false, args["bits"].I(8));
    if (result.gloss) save("gloss", "brillance.png", result.gloss, false, args["bits"].I(8));
    save("weights", "poids.png", result.weights, false, 8);
    result.report["files"] = save.Finish();
    return result.report;
}

// PNG copies named after the textures of a project, with the script that puts them there. Unreal is not started here.
Json RunUnreal(const Json& args, const fs::path& folder) {
    std::string text;
    Json names;
    if (!ReadTextFile(args["names"].S(), text) || !Json::Parse(text, names)) throw std::runtime_error("Fichier de noms illisible : " + args["names"].S());
    if (names["schema"].S() != "shaderixel.unreal_textures.v1") throw std::runtime_error("Le fichier de noms doit suivre shaderixel.unreal_textures.v1");
    auto plain = [](const std::string& name, bool path) {
        return !name.empty() && std::ranges::none_of(name, [&](char c) { return u8(c) <= ' ' || std::strchr("\\\"':*?<>|.,;#%&@!~`^{}[]()=+$", c) || (c == '/' && !path); });
    };
    std::string root = names["folder"].S();
    while (root.size() > 1 && root.back() == '/') root.pop_back();
    if (!plain(root, true) || root[0] != '/' || root.size() < 2 || root.find("//") != std::string::npos) throw std::runtime_error("folder doit être un dossier Unreal, comme /Game/Personnages/Hana");
    if (!args["maps"].IsObject() || !args["maps"].Size()) throw std::runtime_error("maps attend un PNG par carte du fichier de noms");
    Json request = Json::Object(), files = Json::Object(), untouched = Json::Array();
    request["folder"] = root;
    request["allow_resize"] = args["allow_resize"].B();
    fs::create_directory(folder / "textures");
    std::vector<std::string> used;
    for (const auto& [key, value] : args["maps"].Items()) {
        if (!names["maps"].Has(key)) throw std::runtime_error("Carte absente du fichier de noms : " + key);
        const auto& target = names["maps"][key];
        const std::string asset = target["asset"].S(), path = value.IsObject() ? value["file"].S() : value.S();
        if (!plain(asset, false)) throw std::runtime_error("Nom de texture refusé pour " + key + " : " + asset);
        if (std::ranges::any_of(used, [&](const std::string& other) { return !_stricmp(other.c_str(), asset.c_str()); })) throw std::runtime_error("Deux cartes pour la même texture : " + asset);
        used.push_back(asset);
        const bool data = key == "normal" || key == "gloss", color = key == "color" || key == "closed_lid" || key == "body";
        if (target["srgb"].GetType() != Json::Type::Bool) throw std::runtime_error("srgb manque dans le fichier de noms pour " + key);
        const bool srgb = target["srgb"].B();
        if ((data && srgb) || (color && !srgb)) throw std::runtime_error(key + (data ? " est une donnée : srgb doit être false" : " est une couleur : srgb doit être true"));
        std::string bytes;
        if (!ReadTextFile(path, bytes) || bytes.size() < 33 || bytes.compare(0, 8, "\x89PNG\r\n\x1a\n", 8)) throw std::runtime_error("PNG illisible pour " + key + " : " + path);
        // Unreal takes 16-bit files for linear light, whatever sRGB says: they are rounded here, once, at the very end.
        const std::string file = "textures/" + asset + ".png";
        int w, h, channels;
        if (const auto mask = value.IsObject() ? value["alpha"].S() : std::string(); !mask.empty() || bytes[24] != 8 || (bytes[25] != 2 && bytes[25] != 6)) {
            int stored = 0;
            const Image image = Read(path, {false, 4}, &stored);
            Image alpha = image;
            if (!mask.empty()) {
                alpha = Read(mask, {false, 4}, &stored);
                if (alpha.w != image.w || alpha.h != image.h) throw std::runtime_error("alpha doit avoir la taille de la carte pour " + key);
            }
            const bool own = stored == 2 || stored == 4;  // otherwise a mask is read in its gray
            Image full(image.w, image.h, own || !mask.empty() ? 4 : 3);
            for (size_t i = 0; i < full.Count(); ++i) {
                std::copy_n(image.At(i), 3, full.At(i));
                if (full.c == 4) full.At(i)[3] = alpha.At(i)[own ? 3 : 0];
            }
            Write(folder / Utf8Path(file), full, false, 8);
            w = full.w; h = full.h; channels = full.c;
        } else {
            auto number = [&](size_t at) { int n = 0; for (int k = 0; k < 4; ++k) n = n << 8 | u8(bytes[at + k]); return n; };
            w = number(16); h = number(20); channels = bytes[25] == 6 ? 4 : 3;
            std::ofstream out(folder / Utf8Path(file), std::ios::binary);
            out.write(bytes.data(), std::streamsize(bytes.size()));
            out.close();
            if (!out) throw std::runtime_error("Écriture impossible : " + file);
        }
        Json entry = Json::Object();
        entry["asset"] = asset; entry["srgb"] = srgb; entry["file"] = file; entry["channels"] = channels;
        entry["size"].Push(w); entry["size"].Push(h);
        request["maps"][key] = entry;
        files[key] = file;
    }
    for (const auto& [key, value] : names["maps"].Items()) if (!args["maps"].Has(key)) untouched.Push(key);
    auto save = [&](const char* name, const std::string& content) {
        std::ofstream out(folder / name, std::ios::binary);
        out << content;
        out.close();
        if (!out) throw std::runtime_error(std::string("Écriture impossible : ") + name);
    };
    save("cartes.json", request.Dump(2));
    save("Textures.py", kUnrealTextureScript);
    Json report = Json::Object();
    report["files"] = files;
    report["maps"] = request["maps"];
    report["left_alone"] = untouched;
    report["unreal_script"] = "Textures.py";
    const std::string script = PathUtf8(Utf8Path(args["output"].S()) / "Textures.py");
    report["in_editor"] = "py \"" + script + "\"";
    report["without_window"] = "python \"" + script + "\" --project <file.uproject>";
    report["revert"] = "python \"" + script + "\" --revert";
    return report;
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
        const auto color = T("string", "Skin texture, PNG 8 or 16 bits");
        const auto confidence = T("string", "What the photos really show, white where sure. Default: every painted texel");
        all.push_back({{"shaderixel.character.flatten_light",
            "Take the light of the photos out of a skin texture, without AI. shape follows the directions of the model and keeps moles and redness; "
            "grid is the coarse field of delight_photo_uv alone. Writes couleur.png, lumiere.png and report.json",
            Build({{"color", color}, {"confidence", confidence}, {"method", Enum({"shape", "grid"})}, {"strength", Range("number", 0, 1)},
                   {"features", ZoneField("Parts left almost alone (default: eyes, brows, nose, mouth)")},
                   {"reference_zone", ZoneField("Where the normal tone is measured (default: cheeks)")}}, {"color"}),
            {"color", "confidence", "mesh"}}, RunFlatten});
        Json steps = T("array", "Among mirror (needs origin), tone, grain, inpaint. Default: all of them");
        steps["items"] = Enum({"mirror", "tone", "grain", "inpaint"});
        all.push_back({{"shaderixel.character.fill_unseen",
            "Fill the skin no photo shows: the other side of the face, then the tone of its neighbours with the grain of the cheek laid in space, "
            "and small holes from what surrounds them. Closes the UV seams. Writes couleur.png, confiance.png, origine.png "
            "(red photo, green mirrored, blue invented) and report.json",
            Build({{"color", color}, {"confidence", confidence}, {"steps", steps},
                   {"trim_edges", T("boolean", "Give up hair roots and backdrop at the end of the photos (default true)")}, {"fade_cm", Range("number", 0, 5)}, {"neck_fade_cm", Range("number", 0, 10)},
                   {"grain_strength", Range("number", 0, 3)}, {"seed", Range("integer", 0, 2147483647)}}, {"color", "mesh"}),
            {"color", "confidence", "mesh"}}, RunFill});
        all.push_back({{"shaderixel.character.review",
            "Measure a skin against its photos, changing nothing: color difference, offset and unknown details per photo, seams, light left, doubled moles. "
            "Writes planche.png (photo, model, difference, one row per photo) and report.json, where checks lists every value with its limit",
            Build({{"color", color}, {"confidence", confidence}, {"views", T("string", "File of the aligned photos")},
                   {"masks", T("object", "PNG per photo name, white where the photo shows no skin")},
                   {"light", T("string", "lumiere.png of flatten_light, to compare a flattened skin with the photos as they were lit")},
                   {"origin_mask", T("string", "origine.png of fill_unseen")}}, {"color", "mesh", "views"}),
            {"color", "confidence", "mesh", "views", "light", "origin_mask"}}, RunReview});
        Json donors = T("array", "Laid over the base in order");
        donors["minItems"] = 1;
        donors["items"] = T("object", "{zone, folder, weight}. zone: as in features, or absent for the whole skin; folder: as in base; weight: 0 to 1 (default 1)");
        const auto openings = T("object", "PNG painted on the UVs, white inside the openings: {eyes, mouth}. Default: found on the shape of the model");
        all.push_back({{"shaderixel.character.derive_maps",
            "Read the relief (pores and fine wrinkles, tangent normal, DirectX) and the gloss (red hollows, green lips, blue roughness, alpha thin ears) in a skin color. "
            "Hairs, brows and moles are not engraved; the unseen skin is softer. Writes relief.png, brillance.png and report.json",
            Build({{"color", color}, {"confidence", confidence}, {"relief", Range("number", 0, 4)}, {"roughness", Range("number", .05, 1)},
                   {"reference_zone", ZoneField("Plain skin the rest is compared with (default: cheeks)")}, {"opening_masks", openings}}, {"color", "mesh"}),
            {"color", "confidence", "mesh"}}, RunMaps});
        Json which = T("array", "Among eyes, mouth. Default: both");
        which["items"] = Enum({"eyes", "mouth"});
        all.push_back({{"shaderixel.character.clean_openings",
            "Take the painted lashes off the lids and the dark line off the lips, in the color, the relief and the gloss at once. Nothing changes further than reach_cm (default 0.5) from an open eye; "
            "the crease, the pink corner and the hairs of a beard stay. Writes couleur.png, oeil_ferme.png (both closed lids side by side, alpha where they apply), relief.png, brillance.png and report.json",
            Build({{"color", color}, {"normal", T("string", "Relief of the same size, cleaned at the same places")}, {"gloss", T("string", "Gloss of the same size, cleaned at the same places")},
                   {"openings", which}, {"strength", Range("number", 0, 1)}, {"reach_cm", Range("number", .2, 1.4)}, {"opening_masks", openings}, {"closed_eye_size", Range("integer", 64, 4096)},
                   {"closed_eye_squares", T("object", "Place of each closed lid, {eye_right, eye_left}: [left, top, side] in shares of the texture. Default: measured, written in report.json")}}, {"color", "mesh"}),
            {"color", "normal", "gloss", "mesh"}}, RunClean});
        all.push_back({{"shaderixel.character.blend_zones",
            "Skin of a face made of several people whose heads share the same UVs. The tone comes from one person everywhere, the detail (pores, wrinkles, rims of the nostrils, lips) from the donor of each zone. "
            "Brows, beard and moles are never cut in two. Give cleaned skins, then run clean_openings on the result for its closed lids. "
            "Writes couleur.png, relief.png, brillance.png, poids.png (red, green, blue: the first three donors) and report.json",
            Build({{"base", Person("Skin of the face")}, {"donors", donors}, {"tone_from", Person("Whose tone covers the whole face. Default: base")},
                   {"fade_cm", Range("number", .1, 4)}}, {"mesh", "base", "donors"}),
            {"mesh"}}, RunBlend});
        all.push_back({{"shaderixel.character.update_unreal_textures",
            "Prepare new content for textures an Unreal project already uses, keeping their names, links and settings. names is a shaderixel.unreal_textures.v1 file telling which map goes to which texture. "
            "Writes textures/, cartes.json, report.json and Textures.py, to run in the editor or without a window (-nullrhi): it checks every texture first, keeps the files as they were in avant/, "
            "puts the settings back, checks size, alpha and settings, and undoes everything with --revert. Unreal is not started by this call",
            Build({{"names", T("string", "Names file, JSON: schema, folder, maps {key: {asset, srgb}}")},
                   {"maps", T("object", "New PNG for each key of the names file (color, normal, gloss, closed_lid, body...): a path, or {file, alpha} to add the alpha channel of another PNG")},
                   {"allow_resize", T("boolean", "Accept maps of another size than the texture they replace (default false)")}}, {"names", "maps"}, false),
            {"names"}}, RunUnreal});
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

Photo DelightOffline(const Json& args) {
    if (args["stylize"].B()) throw std::runtime_error("stylize demande ai=true");
    Image color = Read(args["photo"].S(), {}), seen = Read(args["visibility"].S(), {false, 1});
    if (color.w != color.h || color.w < 64 || color.w > 8192 || color.w % 8 || seen.w != color.w || seen.h != color.h)
        throw std::runtime_error("Expected matching square UV PNGs, 64..8192, divisible by eight");
    if (std::ranges::all_of(seen.v, [](float v) { return v <= 0; })) throw std::runtime_error("The visibility mask hides the whole face");
    NeedMemory(double(color.w) * color.h * 120);
    if (!args["mesh"].S().empty()) {
        const auto surface = OpenSurface(args, nullptr, color.w, color.h);
        for (size_t i = 0; i < seen.v.size(); ++i) if (!surface.Has(i)) seen.v[i] = 0;
        color = FlattenShape(surface, color, seen, LightSettings(Json::Object(), surface)).color;
        FillOptions fill;
        fill.mirror = surface.face;
        color = FillUnseen(surface, color, seen, fill).color;
    } else {
        // Without a model: the coarse light field, then the tone of the visible skin spread over the rest.
        color = FlattenGrid(color, seen);
        const Image around = Spread(color, seen);
        for (size_t i = 0; i < color.v.size(); ++i) color.v[i] = around.v[i] + (color.v[i] - around.v[i]) * seen.v[i / 3];
    }
    Photo out;
    out.size = color.w;
    out.rgb.resize(color.v.size());
    for (size_t i = 0; i < out.rgb.size(); ++i) out.rgb[i] = u8(std::clamp(LinearToSrgb(color.v[i]) * 255 + .5f, 0.f, 255.f));
    return out;
}
} // namespace sx::character

#include "bot/SkinPreview.h"
#include "core/Json.h"
#include <Windows.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <set>

namespace tsukuyomi::bot::skin {
namespace {
using Json = tsukuyomi::Json;
using Vec = std::array<double, 3>;
constexpr double kPi = 3.14159265358979323846;

struct Mat { std::array<Vec, 3> row{}; };
Mat identity() { Mat m; for (int i = 0; i < 3; ++i) m.row[i][i] = 1; return m; }
Mat mul(const Mat& a, const Mat& b)
{
    Mat m;
    for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) for (int k = 0; k < 3; ++k) m.row[i][j] += a.row[i][k] * b.row[k][j];
    return m;
}
Vec rotate(const Mat& m, const Vec& v)
{
    Vec out{};
    for (int i = 0; i < 3; ++i) out[i] = m.row[i][0] * v[0] + m.row[i][1] * v[1] + m.row[i][2] * v[2];
    return out;
}
Vec add(const Vec& a, const Vec& b) { return {a[0] + b[0], a[1] + b[1], a[2] + b[2]}; }
Vec sub(const Vec& a, const Vec& b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
Mat rotX(double degrees) { const double c = std::cos(degrees * kPi / 180), s = std::sin(degrees * kPi / 180); Mat m; m.row = {{{1, 0, 0}, {0, c, -s}, {0, s, c}}}; return m; }
Mat rotY(double degrees) { const double c = std::cos(degrees * kPi / 180), s = std::sin(degrees * kPi / 180); Mat m; m.row = {{{c, 0, s}, {0, 1, 0}, {-s, 0, c}}}; return m; }
Mat rotZ(double degrees) { const double c = std::cos(degrees * kPi / 180), s = std::sin(degrees * kPi / 180); Mat m; m.row = {{{c, -s, 0}, {s, c, 0}, {0, 0, 1}}}; return m; }
Mat bedrockRotation(const Vec& degrees) { return mul(rotZ(-degrees[2]), mul(rotY(degrees[1]), rotX(-degrees[0]))); }

struct Xform {
    Mat m = identity(); Vec t{};
    Vec operator()(const Vec& p) const { return add(rotate(m, p), t); }
};
Xform about(const Vec& pivot, const Vec& degrees)
{
    Xform x; x.m = bedrockRotation(degrees); x.t = sub(pivot, rotate(x.m, pivot)); return x;
}
Xform compose(const Xform& outer, const Xform& inner)
{
    Xform x; x.m = mul(outer.m, inner.m); x.t = add(rotate(outer.m, inner.t), outer.t); return x;
}

enum Face { North, South, East, West, Up, Down };
constexpr std::array<const char*, 6> kFaceNames{"north", "south", "east", "west", "up", "down"};
struct FaceUv { bool present = false; double u = 0, v = 0, w = 0, h = 0; };
struct Cube {
    Vec origin{}, size{}, pivot{}, rotation{};
    bool hasPivot = false, mirror = false, box = true;
    double inflate = 0, u = 0, v = 0;
    std::array<FaceUv, 6> faces{};
};
struct Mesh {
    bool normalized = false;
    std::vector<Vec> positions;
    std::vector<std::array<double, 2>> uvs;
    std::vector<std::vector<std::pair<std::size_t, std::size_t>>> polys;
};
struct Bone {
    std::string name, parent;
    Vec pivot{}, rotation{};
    bool hidden = false;
    std::vector<Cube> cubes;
    std::vector<Mesh> meshes;
};
struct Model { std::vector<Bone> bones; double textureWidth = 64, textureHeight = 64; };

std::string lower(std::string text)
{
    std::transform(text.begin(), text.end(), text.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
    return text;
}
const Json* field(const Json& object, const char* key)
{
    if (!object.is_object()) return nullptr;
    const auto it = object.find(key);
    return it == object.end() ? nullptr : &*it;
}
double number(const Json* value, double fallback = 0) { return value && value->is_number() ? value->get<double>() : fallback; }
bool flag(const Json* value) { return value && value->is_boolean() && value->get<bool>(); }
std::string text(const Json* value) { return value && value->is_string() ? value->get<std::string>() : std::string{}; }
Vec vec3(const Json& object, const char* key, Vec fallback = {})
{
    const auto* value = field(object, key);
    if (!value || !value->is_array() || value->size() < 3) return fallback;
    return {number(&(*value)[0]), number(&(*value)[1]), number(&(*value)[2])};
}
bool pair(const Json* value, double& a, double& b)
{
    if (!value || !value->is_array() || value->size() < 2 || !(*value)[0].is_number() || !(*value)[1].is_number()) return false;
    a = (*value)[0].get<double>(); b = (*value)[1].get<double>(); return true;
}

Cube readCube(const Json& json, bool boneMirror, double boneInflate)
{
    Cube cube;
    cube.origin = vec3(json, "origin"); cube.size = vec3(json, "size"); cube.rotation = vec3(json, "rotation");
    if (field(json, "pivot")) { cube.pivot = vec3(json, "pivot"); cube.hasPivot = true; }
    const auto* mirror = field(json, "mirror");
    cube.mirror = mirror && mirror->is_boolean() ? mirror->get<bool>() : boneMirror;
    cube.inflate = number(field(json, "inflate"), boneInflate);
    const auto* uv = field(json, "uv");
    if (uv && uv->is_object()) {
        cube.box = false;
        for (std::size_t i = 0; i < kFaceNames.size(); ++i) {
            const auto* face = field(*uv, kFaceNames[i]);
            auto& out = cube.faces[i];
            if (face && pair(field(*face, "uv"), out.u, out.v) && pair(field(*face, "uv_size"), out.w, out.h)) out.present = true;
        }
    } else pair(uv, cube.u, cube.v);
    return cube;
}
Mesh readMesh(const Json& json)
{
    Mesh mesh;
    mesh.normalized = flag(field(json, "normalized_uvs"));
    if (const auto* positions = field(json, "positions"); positions && positions->is_array())
        for (const auto& p : *positions) {
            if (p.is_array() && p.size() >= 3) mesh.positions.push_back({number(&p[0]), number(&p[1]), number(&p[2])});
            else mesh.positions.push_back({});
        }
    if (const auto* uvs = field(json, "uvs"); uvs && uvs->is_array())
        for (const auto& uv : *uvs) { double u = 0, v = 0; pair(&uv, u, v); mesh.uvs.push_back({u, v}); }
    const auto* polys = field(json, "polys");
    if (!polys) return mesh;
    if (polys->is_string()) {
        const std::size_t corners = polys->get<std::string>() == "quad_list" ? 4 : 3;
        const auto count = std::min(mesh.positions.size(), mesh.uvs.size());
        for (std::size_t i = 0; i + corners <= count; i += corners) {
            std::vector<std::pair<std::size_t, std::size_t>> poly;
            for (std::size_t k = 0; k < corners; ++k) poly.push_back({i + k, i + k});
            mesh.polys.push_back(std::move(poly));
        }
        return mesh;
    }
    if (!polys->is_array()) return mesh;
    for (const auto& poly : *polys) {
        if (!poly.is_array()) continue;
        std::vector<std::pair<std::size_t, std::size_t>> corners;
        for (const auto& corner : poly) {
            if (!corner.is_array() || corner.size() < 3 || !corner[0].is_number() || !corner[2].is_number()) { corners.clear(); break; }
            const auto p = corner[0].get<double>(), uv = corner[2].get<double>();
            if (p < 0 || uv < 0 || p >= static_cast<double>(mesh.positions.size()) || uv >= static_cast<double>(mesh.uvs.size())) { corners.clear(); break; }
            corners.push_back({static_cast<std::size_t>(p), static_cast<std::size_t>(uv)});
        }
        if (corners.size() >= 3) mesh.polys.push_back(std::move(corners));
    }
    return mesh;
}
Bone readBone(const Json& json)
{
    Bone bone;
    bone.name = text(field(json, "name")); bone.parent = text(field(json, "parent"));
    bone.pivot = vec3(json, "pivot"); bone.rotation = vec3(json, "rotation");
    bone.hidden = flag(field(json, "neverRender")) || flag(field(json, "never_render"));
    const bool mirror = flag(field(json, "mirror"));
    const double inflate = number(field(json, "inflate"));
    if (const auto* cubes = field(json, "cubes"); cubes && cubes->is_array())
        for (const auto& cube : *cubes) if (cube.is_object()) bone.cubes.push_back(readCube(cube, mirror, inflate));
    if (const auto* mesh = field(json, "poly_mesh"); mesh && mesh->is_object()) bone.meshes.push_back(readMesh(*mesh));
    return bone;
}

bool readModel(const std::string& geometry, const std::string& resourcePatch, Model& model)
{
    if (geometry.empty()) return false;
    Json doc;
    try { doc = Json::parse(geometry, nullptr, true, true); } catch (const std::exception&) { return false; }
    if (!doc.is_object()) return false;
    struct Definition { std::string parent; const Json* value = nullptr; bool modern = false; };
    std::map<std::string, Definition> definitions;
    const auto define = [&](const std::string& key, const Json& value, bool modern) {
        const auto colon = key.find(':');
        definitions[lower(key.substr(0, colon))] = {colon == std::string::npos ? std::string{} : lower(key.substr(colon + 1)), &value, modern};
    };
    if (const auto* modern = field(doc, "minecraft:geometry"); modern && modern->is_array())
        for (const auto& value : *modern) {
            const auto* description = field(value, "description");
            const auto id = description ? text(field(*description, "identifier")) : std::string{};
            if (!id.empty()) define(id, value, true);
        }
    for (const auto& [key, value] : doc.items()) if (key.starts_with("geometry.") && value.is_object()) define(key, value, false);
    if (definitions.empty()) return false;

    std::string wanted;
    try {
        const auto patch = Json::parse(resourcePatch, nullptr, true, true);
        if (const auto* g = field(patch, "geometry")) wanted = lower(text(field(*g, "default")));
    } catch (const std::exception&) {}
    wanted = wanted.substr(0, wanted.find(':'));
    if (!definitions.contains(wanted)) {
        if (definitions.size() == 1) wanted = definitions.begin()->first;
        else {
            std::set<std::string> parents;
            for (const auto& [name, definition] : definitions) if (!definition.parent.empty()) parents.insert(definition.parent);
            const auto leaf = std::find_if(definitions.begin(), definitions.end(), [&](const auto& entry) { return !parents.contains(entry.first); });
            if (leaf == definitions.end()) return false;
            wanted = leaf->first;
        }
    }
    std::vector<const Definition*> chain;
    std::set<std::string> visited;
    for (auto name = wanted; !name.empty() && visited.insert(name).second && chain.size() < 16;) {
        const auto it = definitions.find(name);
        if (it == definitions.end()) break;
        chain.push_back(&it->second); name = it->second.parent;
    }
    for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
        const auto& value = *(*it)->value;
        const Json* sizes = (*it)->modern ? field(value, "description") : &value;
        if (sizes) {
            model.textureWidth = number(field(*sizes, (*it)->modern ? "texture_width" : "texturewidth"), model.textureWidth);
            model.textureHeight = number(field(*sizes, (*it)->modern ? "texture_height" : "textureheight"), model.textureHeight);
        }
        const auto* bones = field(value, "bones");
        if (!bones || !bones->is_array()) continue;
        for (const auto& json : *bones) {
            if (!json.is_object()) continue;
            auto bone = readBone(json);
            const auto same = std::find_if(model.bones.begin(), model.bones.end(), [&](const Bone& b) { return lower(b.name) == lower(bone.name); });
            if (same != model.bones.end() && !bone.name.empty()) *same = std::move(bone); else model.bones.push_back(std::move(bone));
        }
    }
    if (model.textureWidth <= 0 || model.textureHeight <= 0) { model.textureWidth = 64; model.textureHeight = 64; }
    return std::any_of(model.bones.begin(), model.bones.end(), [](const Bone& b) { return !b.cubes.empty() || !b.meshes.empty(); });
}

Model builtinModel(bool slim, bool legacy)
{
    Model model;
    model.textureHeight = legacy ? 32 : 64;
    const auto part = [&](const char* name, Vec origin, Vec size, double u, double v, double inflate = 0, bool mirror = false) {
        Bone bone; bone.name = name;
        Cube cube; cube.origin = origin; cube.size = size; cube.u = u; cube.v = v; cube.inflate = inflate; cube.mirror = mirror;
        bone.cubes.push_back(cube); model.bones.push_back(std::move(bone));
    };
    part("body", {-4, 12, -2}, {8, 12, 4}, 16, 16);
    part("head", {-4, 24, -4}, {8, 8, 8}, 0, 0);
    part("hat", {-4, 24, -4}, {8, 8, 8}, 32, 0, 0.5);
    if (legacy) {
        part("rightArm", {-8, 12, -2}, {4, 12, 4}, 40, 16);
        part("leftArm", {4, 12, -2}, {4, 12, 4}, 40, 16, 0, true);
        part("rightLeg", {-3.9, 0, -2}, {4, 12, 4}, 0, 16);
        part("leftLeg", {-0.1, 0, -2}, {4, 12, 4}, 0, 16, 0, true);
        return model;
    }
    const double arm = slim ? 3 : 4, armY = slim ? 11.5 : 12;
    part("rightArm", {-4 - arm, armY, -2}, {arm, 12, 4}, 40, 16);
    part("rightSleeve", {-4 - arm, armY, -2}, {arm, 12, 4}, 40, 32, 0.25);
    part("leftArm", {4, armY, -2}, {arm, 12, 4}, 32, 48);
    part("leftSleeve", {4, armY, -2}, {arm, 12, 4}, 48, 48, 0.25);
    part("rightLeg", {-3.9, 0, -2}, {4, 12, 4}, 0, 16);
    part("rightPants", {-3.9, 0, -2}, {4, 12, 4}, 0, 32, 0.25);
    part("leftLeg", {-0.1, 0, -2}, {4, 12, 4}, 16, 48);
    part("leftPants", {-0.1, 0, -2}, {4, 12, 4}, 0, 48, 0.25);
    part("jacket", {-4, 12, -2}, {8, 12, 4}, 16, 32, 0.25);
    return model;
}

struct Vertex { Vec p; double u = 0, v = 0; };
struct Tri { std::array<Vertex, 3> v; const Image* texture = nullptr; };
struct Texture { const Image* image = nullptr; double scaleU = 1, scaleV = 1; };

void addQuad(std::vector<Tri>& out, const Texture& texture, const std::array<Vec, 4>& corners, const FaceUv& uv)
{
    const std::array<std::array<double, 2>, 4> st{{{uv.u, uv.v}, {uv.u + uv.w, uv.v}, {uv.u + uv.w, uv.v + uv.h}, {uv.u, uv.v + uv.h}}};
    std::array<Vertex, 4> v;
    for (int i = 0; i < 4; ++i) v[i] = {corners[i], st[i][0] * texture.scaleU, st[i][1] * texture.scaleV};
    out.push_back({{v[0], v[1], v[2]}, texture.image});
    out.push_back({{v[0], v[2], v[3]}, texture.image});
}
void addCube(std::vector<Tri>& out, const Texture& texture, const Cube& cube, const Xform& place)
{
    const double g = cube.inflate;
    const double x0 = cube.origin[0] - g, y0 = cube.origin[1] - g, z0 = cube.origin[2] - g;
    const double x1 = cube.origin[0] + cube.size[0] + g, y1 = cube.origin[1] + cube.size[1] + g, z1 = cube.origin[2] + cube.size[2] + g;
    const Vec center{(x0 + x1) / 2, (y0 + y1) / 2, (z0 + z1) / 2};
    const Xform xf = compose(place, about(cube.hasPivot ? cube.pivot : center, cube.rotation));
    std::array<std::array<Vec, 4>, 6> corners{};
    corners[North] = {{{x0, y1, z0}, {x1, y1, z0}, {x1, y0, z0}, {x0, y0, z0}}};
    corners[South] = {{{x1, y1, z1}, {x0, y1, z1}, {x0, y0, z1}, {x1, y0, z1}}};
    corners[East] = {{{x0, y1, z1}, {x0, y1, z0}, {x0, y0, z0}, {x0, y0, z1}}};
    corners[West] = {{{x1, y1, z0}, {x1, y1, z1}, {x1, y0, z1}, {x1, y0, z0}}};
    corners[Up] = {{{x0, y1, z1}, {x1, y1, z1}, {x1, y1, z0}, {x0, y1, z0}}};
    corners[Down] = {{{x0, y0, z0}, {x1, y0, z0}, {x1, y0, z1}, {x0, y0, z1}}};
    std::array<FaceUv, 6> faces = cube.faces;
    if (cube.box) {
        const double w = std::floor(cube.size[0] + 1e-6), h = std::floor(cube.size[1] + 1e-6), d = std::floor(cube.size[2] + 1e-6);
        const double u = cube.u, v = cube.v;
        faces[Up] = {true, u + d, v, w, d};
        faces[Down] = {true, u + d + w, v, w, d};
        faces[East] = {true, u, v + d, d, h};
        faces[North] = {true, u + d, v + d, w, h};
        faces[West] = {true, u + d + w, v + d, d, h};
        faces[South] = {true, u + 2 * d + w, v + d, w, h};
        if (cube.mirror) {
            std::swap(faces[East], faces[West]);
            for (auto& face : faces) { face.u += face.w; face.w = -face.w; }
        }
    } else {
        for (const Face face : {Up, Down}) {
            auto& f = faces[face];
            f.u += f.w; f.w = -f.w; f.v += f.h; f.h = -f.h;
        }
    }
    for (int face = 0; face < 6; ++face) {
        if (!faces[face].present) continue;
        std::array<Vec, 4> placed{};
        for (int i = 0; i < 4; ++i) placed[i] = xf(corners[face][i]);
        addQuad(out, texture, placed, faces[face]);
    }
}
void addMesh(std::vector<Tri>& out, const Texture& texture, const Mesh& mesh, double textureHeight, const Xform& place)
{
    const auto& image = *texture.image;
    for (const auto& poly : mesh.polys) {
        std::vector<Vertex> corners;
        for (const auto& [p, t] : poly) {
            const auto& uv = mesh.uvs[t];
            Vertex vertex{place(mesh.positions[p])};
            if (mesh.normalized) { vertex.u = uv[0] * image.width; vertex.v = (1 - uv[1]) * image.height; }
            else { vertex.u = uv[0] * texture.scaleU; vertex.v = (textureHeight - uv[1]) * texture.scaleV; }
            corners.push_back(vertex);
        }
        for (std::size_t i = 1; i + 1 < corners.size(); ++i) out.push_back({{corners[0], corners[i], corners[i + 1]}, texture.image});
    }
}

bool hasImage(const Image& image)
{
    return image.width && image.height && image.rgba.size() == std::size_t{image.width} * image.height * 4;
}
const std::uint8_t* texel(const Image& image, double u, double v)
{
    const auto x = std::clamp(static_cast<long long>(std::floor(u)), 0ll, static_cast<long long>(image.width) - 1);
    const auto y = std::clamp(static_cast<long long>(std::floor(v)), 0ll, static_cast<long long>(image.height) - 1);
    return image.rgba.data() + (static_cast<std::size_t>(y) * image.width + static_cast<std::size_t>(x)) * 4;
}
constexpr std::uint8_t kAlphaCut = 128;
bool visible(const Tri& tri)
{
    const auto& image = *tri.texture;
    double u0 = tri.v[0].u, u1 = u0, v0 = tri.v[0].v, v1 = v0;
    for (const auto& v : tri.v) { u0 = std::min(u0, v.u); u1 = std::max(u1, v.u); v0 = std::min(v0, v.v); v1 = std::max(v1, v.v); }
    const auto xa = std::clamp(static_cast<long long>(std::floor(u0)), 0ll, static_cast<long long>(image.width) - 1);
    const auto xb = std::clamp(static_cast<long long>(std::ceil(u1)) - 1, xa, static_cast<long long>(image.width) - 1);
    const auto ya = std::clamp(static_cast<long long>(std::floor(v0)), 0ll, static_cast<long long>(image.height) - 1);
    const auto yb = std::clamp(static_cast<long long>(std::ceil(v1)) - 1, ya, static_cast<long long>(image.height) - 1);
    for (auto y = ya; y <= yb; ++y)
        for (auto x = xa; x <= xb; ++x)
            if (image.rgba[(static_cast<std::size_t>(y) * image.width + static_cast<std::size_t>(x)) * 4 + 3] >= kAlphaCut) return true;
    return false;
}

struct View { double yaw, pitch; };
constexpr std::array<View, 2> kViews{{{25, -10}, {205, -10}}};
struct Screen { double x, y, z; };
Screen project(const Mat& view, const Vec& p) { const auto q = rotate(view, p); return {q[0], -q[1], q[2]}; }
}

std::optional<Image> renderPreview(const Skin& skin, std::string& error)
{
    error.clear();
    if (!hasImage(skin.image)) { error = "the skin has no image"; return std::nullopt; }
    Model model;
    if (!readModel(skin.geometry, skin.resourcePatch, model)) {
        const bool legacy = skin.image.height * 2 == skin.image.width;
        model = builtinModel(skin.slim, legacy);
    }
    const Texture body{&skin.image, skin.image.width / model.textureWidth, skin.image.height / model.textureHeight};
    const bool hasCape = hasImage(skin.cape);
    const Texture cape{&skin.cape, skin.cape.width / 64.0, skin.cape.height / 32.0};

    std::map<std::string, const Bone*> byName;
    for (const auto& bone : model.bones) byName.emplace(lower(bone.name), &bone);
    std::map<const Bone*, Xform> placed;
    std::function<Xform(const Bone*, int)> place = [&](const Bone* bone, int depth) -> Xform {
        if (const auto it = placed.find(bone); it != placed.end()) return it->second;
        Xform parent;
        if (const auto it = byName.find(lower(bone->parent)); depth < 64 && !bone->parent.empty() && it != byName.end() && it->second != bone)
            parent = place(it->second, depth + 1);
        return placed[bone] = compose(parent, about(bone->pivot, bone->rotation));
    };
    std::vector<Tri> tris;
    bool capeDrawn = false;
    for (const auto& bone : model.bones) {
        if (bone.hidden) continue;
        const bool capeBone = lower(bone.name) == "cape";
        if (capeBone && !hasCape) continue;
        const Texture& texture = capeBone ? cape : body;
        const Xform xf = place(&bone, 0);
        for (const auto& cube : bone.cubes) { addCube(tris, texture, cube, xf); capeDrawn |= capeBone; }
        for (const auto& mesh : bone.meshes) { addMesh(tris, texture, mesh, capeBone ? 32 : model.textureHeight, xf); capeDrawn |= capeBone; }
    }
    if (hasCape && !capeDrawn) {
        Xform parent;
        if (const auto it = byName.find("body"); it != byName.end()) parent = place(it->second, 0);
        Cube plate; plate.origin = {-5, 8, 3}; plate.size = {10, 16, 1};
        addCube(tris, cape, plate, compose(parent, about({0, 24, 3}, {0, 180, 0})));
    }
    std::erase_if(tris, [](const Tri& tri) { return !visible(tri); });
    if (tris.empty()) { error = "the skin is invisible"; return std::nullopt; }

    std::array<Mat, kViews.size()> views{};
    double width = 0, top = std::numeric_limits<double>::max(), bottom = -std::numeric_limits<double>::max();
    std::array<double, kViews.size()> left{}, right{};
    for (std::size_t i = 0; i < kViews.size(); ++i) {
        views[i] = mul(rotX(kViews[i].pitch), rotY(kViews[i].yaw));
        left[i] = std::numeric_limits<double>::max(); right[i] = -left[i];
        for (const auto& tri : tris) for (const auto& v : tri.v) {
            const auto s = project(views[i], v.p);
            left[i] = std::min(left[i], s.x); right[i] = std::max(right[i], s.x);
            top = std::min(top, s.y); bottom = std::max(bottom, s.y);
        }
        width = std::max(width, right[i] - left[i]);
    }
    const double height = bottom - top;
    const int slot = kPreviewWidth / static_cast<int>(kViews.size()), pad = 12;
    double scale = std::min((slot - pad) / std::max(width, 1e-6), (kPreviewHeight - 2 * pad) / std::max(height, 1e-6));
    if (scale >= 1) scale = std::floor(scale);
    if (!(scale > 0) || !std::isfinite(scale)) { error = "the skin has no size"; return std::nullopt; }

    Image out; out.width = kPreviewWidth; out.height = kPreviewHeight;
    out.rgba.assign(std::size_t{out.width} * out.height * 4, 0);
    std::vector<double> depth(std::size_t{out.width} * out.height, std::numeric_limits<double>::max());
    std::size_t drawn = 0;
    const double oy = (kPreviewHeight - height * scale) / 2 - top * scale;
    for (std::size_t i = 0; i < kViews.size(); ++i) {
        const int x0 = static_cast<int>(i) * slot, x1 = x0 + slot;
        const double ox = x0 + (slot - (right[i] - left[i]) * scale) / 2 - left[i] * scale;
        for (const auto& tri : tris) {
            std::array<Screen, 3> s{};
            for (int k = 0; k < 3; ++k) { s[k] = project(views[i], tri.v[k].p); s[k].x = s[k].x * scale + ox; s[k].y = s[k].y * scale + oy; }
            const double area = (s[1].x - s[0].x) * (s[2].y - s[0].y) - (s[1].y - s[0].y) * (s[2].x - s[0].x);
            if (std::abs(area) < 1e-9) continue;
            const Vec e1 = sub(rotate(views[i], tri.v[1].p), rotate(views[i], tri.v[0].p)), e2 = sub(rotate(views[i], tri.v[2].p), rotate(views[i], tri.v[0].p));
            const Vec n{e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
            const double length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
            const double light = length > 0 ? 0.55 + 0.45 * std::abs(n[2]) / length : 1.0;
            const int ax = std::max(x0, static_cast<int>(std::floor(std::min({s[0].x, s[1].x, s[2].x}))));
            const int bx = std::min(x1 - 1, static_cast<int>(std::ceil(std::max({s[0].x, s[1].x, s[2].x}))));
            const int ay = std::max(0, static_cast<int>(std::floor(std::min({s[0].y, s[1].y, s[2].y}))));
            const int by = std::min(kPreviewHeight - 1, static_cast<int>(std::ceil(std::max({s[0].y, s[1].y, s[2].y}))));
            constexpr double kEdge = -1e-9;
            for (int y = ay; y <= by; ++y) for (int x = ax; x <= bx; ++x) {
                const double px = x + 0.5, py = y + 0.5;
                const double w0 = ((s[1].x - px) * (s[2].y - py) - (s[1].y - py) * (s[2].x - px)) / area;
                const double w1 = ((s[2].x - px) * (s[0].y - py) - (s[2].y - py) * (s[0].x - px)) / area;
                const double w2 = 1 - w0 - w1;
                if (w0 < kEdge || w1 < kEdge || w2 < kEdge) continue;
                const double z = w0 * s[0].z + w1 * s[1].z + w2 * s[2].z;
                const std::size_t at = static_cast<std::size_t>(y) * out.width + static_cast<std::size_t>(x);
                if (z > depth[at] + 1e-6) continue;
                const auto* c = texel(*tri.texture, w0 * tri.v[0].u + w1 * tri.v[1].u + w2 * tri.v[2].u, w0 * tri.v[0].v + w1 * tri.v[1].v + w2 * tri.v[2].v);
                if (c[3] < kAlphaCut) continue;
                if (depth[at] == std::numeric_limits<double>::max()) ++drawn;
                depth[at] = z;
                auto* o = out.rgba.data() + at * 4;
                for (int k = 0; k < 3; ++k) o[k] = static_cast<std::uint8_t>(std::lround(c[k] * light));
                o[3] = 255;
            }
        }
    }
    if (!drawn) { error = "the skin is invisible"; return std::nullopt; }
    return out;
}

std::optional<std::vector<std::uint8_t>> encodePng(const Image& image, std::string& error)
{
    error.clear();
    if (!hasImage(image)) { error = "the image is empty"; return std::nullopt; }
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(com) && com != RPC_E_CHANGED_MODE) { error = "cannot initialize WIC"; return std::nullopt; }
    std::optional<std::vector<std::uint8_t>> result;
    {
        using Microsoft::WRL::ComPtr;
        ComPtr<IWICImagingFactory> factory;
        ComPtr<IStream> stream;
        ComPtr<IWICBitmapEncoder> encoder;
        ComPtr<IWICBitmapFrameEncode> frame;
        std::vector<std::uint8_t> bgra(image.rgba);
        for (std::size_t i = 0; i + 3 < bgra.size(); i += 4) std::swap(bgra[i], bgra[i + 2]);
        WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
        const bool ok = SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)))
            && SUCCEEDED(CreateStreamOnHGlobal(nullptr, TRUE, &stream))
            && SUCCEEDED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder))
            && SUCCEEDED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache))
            && SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr)) && SUCCEEDED(frame->Initialize(nullptr))
            && SUCCEEDED(frame->SetSize(image.width, image.height)) && SUCCEEDED(frame->SetPixelFormat(&format))
            && format == GUID_WICPixelFormat32bppBGRA
            && SUCCEEDED(frame->WritePixels(image.height, image.width * 4, static_cast<UINT>(bgra.size()), bgra.data()))
            && SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
        ULARGE_INTEGER size{};
        if (ok && SUCCEEDED(stream->Seek({}, STREAM_SEEK_CUR, &size)) && size.QuadPart > 0 && size.QuadPart < (1u << 26)
            && SUCCEEDED(stream->Seek({}, STREAM_SEEK_SET, nullptr))) {
            std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size.QuadPart));
            ULONG read = 0;
            if (SUCCEEDED(stream->Read(bytes.data(), static_cast<ULONG>(bytes.size()), &read)) && read == bytes.size()) result = std::move(bytes);
        }
    }
    if (SUCCEEDED(com)) CoUninitialize();
    if (!result) error = "cannot encode PNG";
    return result;
}
}

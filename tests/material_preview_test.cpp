// G13 — the Materials workspace's preview document (EDIT_MODE_MATERIALS_DESIGN.md
// §9.1, §9.2, §14): a sample surface wearing a copy of one material, built from
// the document alone, device-free.
//
// What matters is that the preview goes through exactly the path the model
// does, so the document is exported with `toMdx` and read back the way the
// adapter reads it: the material, the textures (a replaceable keeping its id),
// the clips, the sample's geometry.

#include "edit/material_edits.h"
#include "edit/material_preview.h"

#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/reflect_bytes.h>
#include <whiteout/models/wem/validate.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstring>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace geom = ::whiteout::models::wem::geom;
namespace mdx = ::whiteout::mdx;

namespace {

template <class T>
mdx::Track<T> MakeTrack(std::vector<u32> times, std::vector<T> values) {
    mdx::Track<T> track;
    track.isUsed = true;
    track.interpolationType = mdx::InterpolationType::Linear;
    track.keyCount = times.size();
    track.timestamps = std::move(times);
    track.keys_data = std::move(values);
    return track;
}

mdx::Geoset Geoset(u32 material, u32 uvSets) {
    mdx::Geoset geoset;
    geoset.lodName = "g" + std::to_string(material);
    geoset.vertexPositions = {Vector3f{0, 0, 0}, Vector3f{1, 0, 0}, Vector3f{1, 1, 0}};
    geoset.vertexNormals = {Vector3f{0, 0, 1}, Vector3f{0, 0, 1}, Vector3f{0, 0, 1}};
    for (u32 s = 0; s < uvSets; ++s)
        geoset.textureCoordinateSets.push_back({Vector2f{0, 0}, Vector2f{1, 0}, Vector2f{1, 1}});
    geoset.faces = {0, 1, 2};
    geoset.materialId = material;
    return geoset;
}

/// Two sequences; texture 2 is team colour (replaceable 1); material 0 keys
/// its alpha and scrolls, material 1 keys its alpha too. One geoset carries two
/// UV sets, so the sample must carry two.
mdx::Model MakeModel() {
    mdx::Model model;
    model.version = 800;
    model.modelName = "preview";
    for (u32 s = 0; s < 2; ++s) {
        mdx::Sequence sequence;
        sequence.name = s == 0 ? "Stand" : "Walk";
        sequence.intervalStart = s * 2000;
        sequence.intervalEnd = s * 2000 + 1000;
        model.sequences.push_back(sequence);
    }
    for (u32 t = 0; t < 3; ++t) {
        mdx::Texture texture;
        texture.fileName = t == 2 ? "" : "textures/p" + std::to_string(t) + ".blp";
        texture.replaceableId = t == 2 ? 1 : 0;
        texture.flags = t == 1 ? mdx::Texture::Flag::None
                               : (mdx::Texture::Flag::WrapWidth | mdx::Texture::Flag::WrapHeight);
        model.textures.push_back(texture);
    }
    for (u32 m = 0; m < 2; ++m) {
        mdx::Material material;
        mdx::Layer base;
        base.filterMode = mdx::Layer::FilterMode::None;
        base.textureId = 2; // team colour under...
        base.textureAnimationId = 0xFFFFFFFF;
        material.layers.push_back(base);
        mdx::Layer top;
        top.filterMode = mdx::Layer::FilterMode::Blend;
        top.textureId = m; // ...a map
        top.textureAnimationId = m == 0 ? 0u : 0xFFFFFFFFu;
        top.alphaTracks = MakeTrack<f32>({0, 1000, 2000, 3000}, {1.0f, 0.5f, 1.0f, 0.25f});
        material.layers.push_back(top);
        model.materials.push_back(material);
    }
    mdx::TextureAnimation scroll;
    scroll.translationTracks = MakeTrack<Vector3f>({0, 1000}, {Vector3f{0, 0, 0}, Vector3f{1, 0, 0}});
    model.textureAnimations.push_back(scroll);
    mdx::Bone root;
    root.node.name = "root";
    root.node.objectId = 0;
    root.node.parentId = mdx::Node::NO_PARENT;
    model.bones.push_back(root);
    model.pivotPoints = {Vector3f{0, 0, 0}};
    model.geosets.push_back(Geoset(0, 2));
    model.geosets.push_back(Geoset(1, 1));
    return model;
}

wem::Document Source() {
    const wem::MdxConverter converter;
    wem::Result<wem::Document> result = converter.fromMdx(MakeModel());
    REQUIRE(result.ok());
    return std::move(*result.value);
}

u32 Errors(const wem::Document& document) {
    u32 errors = 0;
    for (const wem::Diagnostic& entry : wem::Validate(document, wem::ValidateLevel::Profile).all()) {
        if (entry.severity == wem::Severity::Error) {
            UNSCOPED_INFO(entry.message);
            ++errors;
        }
    }
    return errors;
}

mdx::Model Export(const wem::Document& document, wem::ProfileId profile) {
    const wem::MdxConverter converter;
    wem::Result<mdx::Model> out = converter.toMdx(document, profile, 800);
    REQUIRE(out.ok());
    return std::move(*out.value);
}

template <class T>
std::vector<T> Layer(const wem::Mesh& mesh, const std::string& name, geom::Domain domain) {
    const geom::AttrLayer* layer = mesh.attributes.layer(name, domain);
    std::vector<T> values;
    if (!layer)
        return values;
    values.resize(layer->data.size() / sizeof(T));
    std::memcpy(values.data(), layer->data.data(), values.size() * sizeof(T));
    return values;
}

u32 UvSets(const wem::Mesh& mesh) {
    u32 sets = 0;
    while (sets < 8 && mesh.attributes.has(geom::names::uv(sets), geom::Domain::Halfedge))
        ++sets;
    return sets;
}

/// The extent of a sample: its bounding box, and whether its tangents are
/// neither zero nor NaN — finiteness is not extent.
struct Measure {
    Vector3f minimum{1e30f, 1e30f, 1e30f};
    Vector3f maximum{-1e30f, -1e30f, -1e30f};
    bool tangentsSound = true;
    Vector2f uvMin{1e30f, 1e30f};
    Vector2f uvMax{-1e30f, -1e30f};
};

Measure MeasureSample(const wem::Mesh& mesh) {
    Measure m;
    for (const Vector3f& p : Layer<Vector3f>(mesh, geom::names::kPosition, geom::Domain::Vertex)) {
        m.minimum = Vector3f{std::min(m.minimum.x, p.x), std::min(m.minimum.y, p.y), std::min(m.minimum.z, p.z)};
        m.maximum = Vector3f{std::max(m.maximum.x, p.x), std::max(m.maximum.y, p.y), std::max(m.maximum.z, p.z)};
    }
    // Halfedge layers also hold the boundary halfedges of an open shape, which
    // are no face's corner and carry nothing; a corner is one with a normal.
    const auto tangents = Layer<Vector4f>(mesh, geom::names::kTangent, geom::Domain::Halfedge);
    const auto normals = Layer<Vector3f>(mesh, geom::names::kNormal, geom::Domain::Halfedge);
    m.tangentsSound = !tangents.empty() && tangents.size() == normals.size();
    usize corners = 0;
    for (usize i = 0; i < tangents.size() && i < normals.size(); ++i) {
        const Vector3f& n = normals[i];
        if (n.x * n.x + n.y * n.y + n.z * n.z < 0.25f)
            continue;
        ++corners;
        const Vector4f& t = tangents[i];
        const f32 length = std::sqrt(t.x * t.x + t.y * t.y + t.z * t.z);
        if (!std::isfinite(length) || length < 0.5f)
            m.tangentsSound = false;
    }
    m.tangentsSound = m.tangentsSound && corners > 0;
    for (const Vector2f& uv : Layer<Vector2f>(mesh, geom::names::uv(0), geom::Domain::Halfedge)) {
        m.uvMin = Vector2f{std::min(m.uvMin.x, uv.x), std::min(m.uvMin.y, uv.y)};
        m.uvMax = Vector2f{std::max(m.uvMax.x, uv.x), std::max(m.uvMax.y, uv.y)};
    }
    return m;
}

} // namespace

TEST_CASE("the preview document validates and carries the material whole", "[material_preview]") {
    const wem::Document source = Source();
    edit::MaterialPreviewOptions options;
    const auto preview = edit::BuildMaterialPreviewDocument(source, 0, wem::ProfileId::Wc3Classic, 0, options);
    REQUIRE(preview.has_value());
    CHECK(Errors(*preview) == 0u);
    CHECK(preview->defaultProfile == wem::ProfileId::Wc3Classic);

    // The material is the source's, copied whole.
    const wem::Material* original = wem::Resolve(source.models[0], 0, wem::ProfileId::Wc3Classic);
    const wem::Material* copied = wem::Resolve(preview->models[0], 0, wem::ProfileId::Wc3Classic);
    REQUIRE(original != nullptr);
    REQUIRE(copied != nullptr);
    CHECK(wem::SameReflected(*original, *copied));

    // The texture table is the source's, whole and in order; the checker's
    // white after it.
    REQUIRE(preview->textures.size() == source.textures.size() + 1u);
    for (usize t = 0; t < source.textures.size(); ++t)
        CHECK(wem::SameReflected(preview->textures[t], source.textures[t]));
    CHECK(preview->textures.back().path == edit::kBackdropTexture);

    // Only the slot's channels, and every clip of the model.
    usize onSlot = 0;
    for (const wem::AnimChannel& channel : source.models[0].animChannels.channels)
        onSlot += wem::IsMaterialTarget(channel.target.kind) && channel.target.material.slot == 0;
    REQUIRE(onSlot >= 2u); // alpha and the UV scroll
    CHECK(preview->models[0].animChannels.channels.size() == onSlot);
    for (const wem::AnimChannel& channel : preview->models[0].animChannels.channels)
        CHECK(channel.target.material.slot == 0u);
    CHECK(preview->clips.size() == source.clips.size());
    for (const wem::Clip& clip : preview->clips)
        CHECK(clip.events.empty());
}

TEST_CASE("the preview exports the source's block, textures and tracks", "[material_preview]") {
    const wem::Document source = Source();
    edit::MaterialPreviewOptions options;
    const auto preview = edit::BuildMaterialPreviewDocument(source, 0, wem::ProfileId::Wc3Classic, 1, options);
    REQUIRE(preview.has_value());
    const mdx::Model from = Export(source, wem::ProfileId::Wc3Classic);
    const mdx::Model out = Export(*preview, wem::ProfileId::Wc3Classic);

    // The sample geoset and the backdrop's two.
    REQUIRE(out.geosets.size() == 3u);
    CHECK(out.geosets[0].materialId == 0u);
    REQUIRE(out.materials.size() == 2u);
    const mdx::Material& a = from.materials[1];
    const mdx::Material& b = out.materials[0];
    REQUIRE(a.layers.size() == b.layers.size());
    for (usize l = 0; l < a.layers.size(); ++l) {
        CHECK(a.layers[l].filterMode == b.layers[l].filterMode);
        CHECK(a.layers[l].textureId == b.layers[l].textureId);
        CHECK(a.layers[l].alpha == b.layers[l].alpha);
        CHECK(a.layers[l].shadingFlags == b.layers[l].shadingFlags);
        CHECK(a.layers[l].alphaTracks.keys_data == b.layers[l].alphaTracks.keys_data);
    }
    // A replaceable keeps its id, and a clamped texture its word: `toMdx`
    // keeps both only for an MDX-authored default.
    REQUIRE(out.textures.size() >= 3u);
    CHECK(out.textures[2].replaceableId == 1u);
    CHECK(static_cast<u32>(out.textures[1].flags) == 0u);
    CHECK(static_cast<u32>(out.textures[0].flags) == 3u);
    CHECK(out.sequences.size() == from.sequences.size());
}

TEST_CASE("the backdrop is two greys, and the other backdrops leave it out", "[material_preview]") {
    const wem::Document source = Source();
    edit::MaterialPreviewOptions options;
    auto preview = edit::BuildMaterialPreviewDocument(source, 0, wem::ProfileId::Wc3Classic, 0, options);
    REQUIRE(preview.has_value());
    const mdx::Model out = Export(*preview, wem::ProfileId::Wc3Classic);
    std::vector<f32> tints;
    for (const mdx::GeosetAnimation& animation : out.geosetAnimations)
        tints.push_back(animation.color.x);
    std::sort(tints.begin(), tints.end());
    REQUIRE(tints.size() == 2u);
    CHECK(tints[0] == Catch::Approx(edit::kCheckerDark));
    CHECK(tints[1] == Catch::Approx(edit::kCheckerLight));

    options.backdrop = edit::PreviewBackdrop::Black;
    preview = edit::BuildMaterialPreviewDocument(source, 0, wem::ProfileId::Wc3Classic, 0, options);
    REQUIRE(preview.has_value());
    CHECK(preview->models[0].meshes.size() == 1u);
    CHECK(preview->textures.size() == source.textures.size());
    CHECK(Errors(*preview) == 0u);
}

TEST_CASE("an unbound slot has no preview", "[material_preview]") {
    const wem::Document source = Source();
    CHECK_FALSE(edit::BuildMaterialPreviewDocument(source, 0, wem::ProfileId::Wc3Reforged, 0, {}).has_value());
}

TEST_CASE("every sample shape has extent, sound tangents and the model's UV sets",
          "[material_preview]") {
    for (const edit::PreviewShape shape : {edit::PreviewShape::Sphere, edit::PreviewShape::Box,
                                           edit::PreviewShape::Cylinder, edit::PreviewShape::Plane}) {
        INFO(static_cast<int>(shape));
        const wem::Mesh mesh = edit::BuildPreviewSample(shape, 2, 1, wem::ProfileId::Wc3Classic);
        CHECK(mesh.faceCount() > 0u);
        CHECK(UvSets(mesh) == 2u);
        const Measure m = MeasureSample(mesh);
        const Vector3f size{m.maximum.x - m.minimum.x, m.maximum.y - m.minimum.y, m.maximum.z - m.minimum.z};
        // Area, not a point or a line: at least two axes span the radius.
        const int spans = (size.x > edit::kPreviewRadius) + (size.y > edit::kPreviewRadius) +
                          (size.z > edit::kPreviewRadius);
        CHECK(spans >= 2);
        CHECK(m.tangentsSound);
        CHECK(m.uvMin.x == Catch::Approx(0.0f).margin(1e-4));
        CHECK(m.uvMax.x == Catch::Approx(1.0f).margin(1e-4));
    }
}

TEST_CASE("tiling 2x doubles the UV range about the centre", "[material_preview]") {
    const Measure one = MeasureSample(edit::BuildPreviewSample(edit::PreviewShape::Plane, 1, 1, wem::ProfileId::Wc3Classic));
    const Measure two = MeasureSample(edit::BuildPreviewSample(edit::PreviewShape::Plane, 1, 2, wem::ProfileId::Wc3Classic));
    CHECK(two.uvMax.x - two.uvMin.x == Catch::Approx(2.0f * (one.uvMax.x - one.uvMin.x)));
    CHECK(two.uvMax.y - two.uvMin.y == Catch::Approx(2.0f * (one.uvMax.y - one.uvMin.y)));
    CHECK(two.uvMin.x == Catch::Approx(-0.5f));
    CHECK(two.uvMax.x == Catch::Approx(1.5f));
}

TEST_CASE("the sample carries the model's widest UV set count", "[material_preview]") {
    const wem::Document source = Source();
    const auto preview = edit::BuildMaterialPreviewDocument(source, 0, wem::ProfileId::Wc3Classic, 1, {});
    REQUIRE(preview.has_value());
    CHECK(UvSets(preview->models[0].meshes[0]) == 2u);
}

TEST_CASE("a StarCraft composite's preview draws the materials its sections name", "[material_preview]") {
    ::whiteout::m3::Model model;
    model.name = "sc2";
    ::whiteout::m3::StandardMaterial standard;
    standard.name = "painted";
    standard.flags = ::whiteout::m3::MaterialFlag::GeometryVisible;
    ::whiteout::m3::TextureLayer diffuse;
    diffuse.texturePath = "diffuse.dds";
    diffuse.mapAlpha.initValue = 1.0f;
    diffuse.rgbMultiply.initValue = 1.0f;
    standard.diffuseLayer = diffuse;
    model.standardMaterials.push_back(standard);
    ::whiteout::m3::MaterialMap entry;
    entry.materialType = ::whiteout::m3::MaterialType::Standard;
    model.materialMaps.push_back(entry);
    wem::Result<wem::Document> converted = wem::M3Converter{}.fromM3(model, wem::ProfileId::Sc2);
    REQUIRE(converted.ok());
    wem::Document source = std::move(*converted.value);
    const u32 sections[] = {0u};
    const edit::MaterialAddEdit made =
        edit::AddM3Material(source, 0, wem::native::M3MaterialKind::Composite, wem::kInvalidIndex, sections);
    REQUIRE_FALSE(made.empty());

    const auto preview = edit::BuildMaterialPreviewDocument(source, 0, wem::ProfileId::Sc2, made.slot, {});
    REQUIRE(preview.has_value());
    const wem::Model& target = preview->models[0];
    // The composite at 0, the material its section draws after it, then the
    // backdrop's two.
    REQUIRE(target.materialSlots.size() == 4u);
    CHECK(target.materialSlots[0] == source.models[0].materialSlots[made.slot]);
    CHECK(target.materialSlots[1] == source.models[0].materialSlots[0]);
    const wem::Material* composite = wem::Resolve(target, 0, wem::ProfileId::Sc2);
    REQUIRE(composite != nullptr);
    const auto& block = std::get<wem::native::M3Material>(composite->Native());
    CHECK(std::get<wem::native::M3Composite>(block.body).sections.at(0).materialIndex == 1u);
    const wem::Material* drawn = wem::Resolve(target, 1, wem::ProfileId::Sc2);
    REQUIRE(drawn != nullptr);
    CHECK(wem::SameReflected(*drawn, *wem::Resolve(source.models[0], 0, wem::ProfileId::Sc2)));
}

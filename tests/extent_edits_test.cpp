// ============================================================================
// Recompute Extents (extent_edits.h).
//
// A rig whose answers are known in closed form: a translation, a scale, and a
// turn whose widest reach falls between two keys, where only the sampling
// between keys can find it. Stale bounds are replaced, the export writes what
// was measured, and the journal steps it both ways to the byte. Then the corpus,
// against what Blizzard's own tools wrote.
//
// Device-free.
// ============================================================================

#include "edit/anim_edits.h"
#include "edit/edit_session.h"
#include "edit/extent_edits.h"
#include "edit/extents_tool.h"

#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/reflect_bytes.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <span>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace fs = std::filesystem;
using Catch::Approx;

namespace {

template <class T>
mdx::Track<T> MakeTrack(mdx::InterpolationType interp, std::vector<u32> times, std::vector<T> keys) {
    mdx::Track<T> track;
    track.isUsed = true;
    track.interpolationType = interp;
    track.keyCount = times.size();
    track.timestamps = std::move(times);
    track.keys_data = std::move(keys);
    return track;
}

/// A geoset of one triangle, @p at + (0,0,0) (1,0,0) (1,1,0), skinned whole to
/// bone 0.
mdx::Geoset Triangle(const Vector3f& at, const mdx::Extent& stale) {
    mdx::Geoset geoset;
    geoset.lodName = "body";
    geoset.vertexPositions = {at, Vector3f{at.x + 1, at.y, at.z}, Vector3f{at.x + 1, at.y + 1, at.z}};
    geoset.vertexNormals = {Vector3f{0, 0, 1}, Vector3f{0, 0, 1}, Vector3f{0, 0, 1}};
    geoset.textureCoordinateSets.push_back({Vector2f{0, 0}, Vector2f{1, 0}, Vector2f{1, 1}});
    geoset.faces = {0, 1, 2};
    geoset.vertexGroups = {0, 0, 0};
    geoset.matrixGroups = {1};
    geoset.matrixIndices = {0};
    geoset.materialId = 0;
    geoset.extent = stale;
    return geoset;
}

/// One triangle, (0,0,0) (1,0,0) (1,1,0), skinned whole to a root bone at the
/// origin, and three animations with a stale extent each:
/// - Slide [0,1000]: +10 along x at 500 and back;
/// - Grow [2000,3000]: twice the size at 2500 and back;
/// - Turn [4000,5000]: a half turn about z, keyed at 0°, 90° and 180°, which
///   carries (1,1,0) through y = √2 at 45°, halfway between two keys.
///
/// With @p geosets, two more triangles on the same bone: a cape at x = 50 whose
/// alpha is keyed 0 through Slide and 1 in Grow, and Turn keys none of it; and
/// a spare at z = -30 with a static alpha of 0, which no animation draws.
///
/// With @p emitters, two children of the root: a particle emitter at (0,0,5)
/// throwing 10 a second for 2 s into the half-space above it against a gravity
/// of 10, hidden through Slide; and a ribbon at the origin spanning 3 above and
/// 2 below.
mdx::Model Fixture(bool geosets = false, bool emitters = false) {
    mdx::Model model;
    model.version = 800;
    model.modelName = "extents";
    model.modelExtent.minimum = Vector3f{-100, -100, -100};
    model.modelExtent.maximum = Vector3f{100, 100, 100};
    model.modelExtent.boundsRadius = 173.0f;
    for (const auto& [name, start] : {std::pair{"Slide", 0u}, std::pair{"Grow", 2000u}, std::pair{"Turn", 4000u}}) {
        mdx::Sequence sequence;
        sequence.name = name;
        sequence.intervalStart = start;
        sequence.intervalEnd = start + 1000;
        sequence.extent = model.modelExtent;
        model.sequences.push_back(sequence);
    }
    mdx::Texture texture;
    texture.fileName = "textures/body.blp";
    model.textures.push_back(texture);
    mdx::Material material;
    mdx::Layer layer;
    layer.filterMode = mdx::Layer::FilterMode::None;
    layer.textureId = 0;
    layer.textureAnimationId = 0xFFFFFFFF;
    material.layers.push_back(layer);
    model.materials.push_back(material);
    model.geosets.push_back(Triangle(Vector3f{0, 0, 0}, model.modelExtent));
    if (geosets) {
        model.geosets.push_back(Triangle(Vector3f{50, 0, 0}, model.modelExtent));
        model.geosets.push_back(Triangle(Vector3f{0, 0, -30}, model.modelExtent));
        mdx::GeosetAnimation cape;
        cape.geosetId = 1;
        cape.alphaTracks = MakeTrack<f32>(mdx::InterpolationType::None, {0, 1000, 2000}, {0.0f, 0.0f, 1.0f});
        model.geosetAnimations.push_back(cape);
        mdx::GeosetAnimation spare;
        spare.geosetId = 2;
        spare.alpha = 0.0f;
        model.geosetAnimations.push_back(spare);
    }

    mdx::Bone root;
    root.node.name = "root";
    root.node.objectId = 0;
    root.node.parentId = mdx::Node::NO_PARENT;
    root.node.translationTracks =
        MakeTrack<Vector3f>(mdx::InterpolationType::Linear, {0, 500, 1000},
                            {Vector3f{0, 0, 0}, Vector3f{10, 0, 0}, Vector3f{0, 0, 0}});
    root.node.scalingTracks =
        MakeTrack<Vector3f>(mdx::InterpolationType::Linear, {2000, 2500, 3000},
                            {Vector3f{1, 1, 1}, Vector3f{2, 2, 2}, Vector3f{1, 1, 1}});
    const f32 h = std::sqrt(0.5f);
    root.node.rotationTracks = MakeTrack<Quaternion>(
        mdx::InterpolationType::Linear, {4000, 4500, 5000},
        {Quaternion{0, 0, 0, 1}, Quaternion{0, 0, h, h}, Quaternion{0, 0, 1, 0}});
    model.bones.push_back(root);
    model.pivotPoints = {Vector3f{0, 0, 0}};
    if (emitters) {
        mdx::ParticleEmitter2 spray;
        spray.node.name = "spray";
        spray.node.objectId = 1;
        spray.node.parentId = 0;
        spray.speed = 10.0f;
        spray.lifespan = 2.0f;
        spray.latitude = 90.0f;
        spray.gravity = 10.0f;
        spray.emissionRate = 5.0f;
        spray.textureId = 0;
        spray.visibilityTracks =
            MakeTrack<f32>(mdx::InterpolationType::None, {0, 1000, 2000, 4000}, {0.0f, 0.0f, 1.0f, 1.0f});
        model.particleEmitters2.push_back(spray);
        mdx::RibbonEmitter ribbon;
        ribbon.node.name = "ribbon";
        ribbon.node.objectId = 2;
        ribbon.node.parentId = 0;
        ribbon.heightAbove = 3.0f;
        ribbon.heightBelow = 2.0f;
        ribbon.lifespan = 1.0f;
        ribbon.emissionRate = 10;
        ribbon.materialId = 0;
        model.ribbonEmitters.push_back(ribbon);
        model.pivotPoints = {Vector3f{0, 0, 0}, Vector3f{0, 0, 5}, Vector3f{0, 0, 0}};
    }
    return model;
}

wem::Document Import(const mdx::Model& model) {
    wem::MdxConverter converter;
    wem::Result<wem::Document> result = converter.fromMdx(model);
    REQUIRE(result.ok());
    return std::move(*result.value);
}

u32 ClipNamed(const wem::Document& document, const std::string& name) {
    for (u32 c = 0; c < document.clips.size(); ++c)
        if (document.clips[c].name == name)
            return c;
    FAIL("no clip named " << name);
    return wem::kInvalidIndex;
}

void CheckBox(const wem::Extent& extent, Vector3f lo, Vector3f hi, f32 margin = 1e-4f) {
    CHECK(extent.minimum.x == Approx(lo.x).margin(margin));
    CHECK(extent.minimum.y == Approx(lo.y).margin(margin));
    CHECK(extent.minimum.z == Approx(lo.z).margin(margin));
    CHECK(extent.maximum.x == Approx(hi.x).margin(margin));
    CHECK(extent.maximum.y == Approx(hi.y).margin(margin));
    CHECK(extent.maximum.z == Approx(hi.z).margin(margin));
    const Vector3f half{(hi.x - lo.x) * 0.5f, (hi.y - lo.y) * 0.5f, (hi.z - lo.z) * 0.5f};
    CHECK(extent.sphereRadius ==
          Approx(std::sqrt(half.x * half.x + half.y * half.y + half.z * half.z)).margin(margin * 2.0f));
}

fs::path CorpusRoot() {
    if (const char* v = std::getenv("WDX_TEST_WC3_CORPUS"); v && *v)
        return fs::path(v);
    return fs::path("C:/Projects/WhiteoutLib/Corpus/MDL");
}

std::vector<u8> ReadFile(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return {};
    return std::vector<u8>((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
}

} // namespace

TEST_CASE("recompute replaces stale extents with measured ones", "[extents]") {
    wem::Document document = Import(Fixture());
    const edit::ExtentEdit edit = edit::RecomputeExtents(document, 0);
    REQUIRE_FALSE(edit.empty());

    // The rest pose, per mesh and section: the triangle as it is.
    const wem::Model& model = document.models[0];
    REQUIRE(model.meshes.size() == 1);
    CheckBox(model.meshes[0].bounds, {0, 0, 0}, {1, 1, 0});
    for (const wem::MeshSection& section : model.meshes[0].sections)
        CheckBox(section.bounds, {0, 0, 0}, {1, 1, 0});

    // Each animation: the triangle wherever the bone takes it.
    CheckBox(document.clips[ClipNamed(document, "Slide")].bounds, {0, 0, 0}, {11, 1, 0});
    CheckBox(document.clips[ClipNamed(document, "Grow")].bounds, {0, 0, 0}, {2, 2, 0});
    // (1,1,0) turned by θ is (cos θ - sin θ, sin θ + cos θ): y peaks at √2 at
    // 45° and x bottoms out at -√2 at 135°, both between keys, so only the
    // samples between keys can find them. A 33 ms step misses a peak by at most
    // 3° of turn, 1 - cos 3° of √2. The keys give the rest: x = 1 at 0°, and
    // y = -1 at 180°.
    const wem::Extent& turn = document.clips[ClipNamed(document, "Turn")].bounds;
    const f32 root2 = std::sqrt(2.0f);
    CHECK(turn.minimum.x == Approx(-root2).margin(2e-3f));
    CHECK(turn.minimum.x >= -root2 - 1e-4f);
    CHECK(turn.maximum.x == Approx(1.0f).margin(1e-4f));
    CHECK(turn.maximum.y == Approx(root2).margin(2e-3f));
    CHECK(turn.maximum.y <= root2 + 1e-4f);
    CHECK(turn.minimum.y == Approx(-1.0f).margin(1e-4f));
    CHECK(turn.minimum.z == Approx(0.0f).margin(1e-4f));
    CHECK(turn.maximum.z == Approx(0.0f).margin(1e-4f));

    // The model's: the three together, as the shipped models state it.
    CHECK(model.bounds.minimum.x == Approx(turn.minimum.x));
    CHECK(model.bounds.minimum.y == Approx(-1.0f).margin(1e-4f));
    CHECK(model.bounds.maximum.x == Approx(11.0f).margin(1e-4f));
    CHECK(model.bounds.maximum.y == Approx(2.0f).margin(1e-4f));
    CHECK(document.bounds.maximum.x == Approx(11.0f).margin(1e-4f));

    // A second recompute measures the same, bit for bit, so it is no edit.
    CHECK(edit::RecomputeExtents(document, 0).empty());
}

TEST_CASE("the Extents tool tells a stale box from a current one", "[extents]") {
    const wem::Document stated = Import(Fixture());
    wem::Document scratch = stated;
    const edit::ModelExtents measured = edit::RecomputeExtents(scratch, 0).after;
    const u32 slide = ClipNamed(stated, "Slide");
    // The model as measured runs from -√2 to 11 along x, its longest side.
    const f32 size = edit::LongestSide(measured.model);
    CHECK(size == Approx(11.0f + std::sqrt(2.0f)).margin(2e-3f));

    // Slide states ±100 and measures (0,0,0)..(11,1,0): its floor is 100 off.
    const f32 gap = edit::ExtentGap(stated.clips[slide].bounds, measured.clips[slide]);
    CHECK(gap == Approx(100.0f).margin(1e-4f));
    CHECK(edit::GapMatters(gap, size));
    // A measured box sits on itself, and a few hundredths on a model this long
    // is the two measures' rounding.
    CHECK(edit::ExtentGap(measured.clips[slide], measured.clips[slide]) == 0.0f);
    CHECK_FALSE(edit::GapMatters(0.0f, size));
    CHECK_FALSE(edit::GapMatters(0.03f, size));
    CHECK(edit::GapMatters(0.1f, size));

    // A measure is of one session at one revision with one set of options,
    // and nothing before it lands.
    edit::ExtentsMeasure measure;
    CHECK_FALSE(edit::CurrentMeasure(measure, 7, 3, 1));
    measure.extents = std::make_shared<const edit::ModelExtents>(measured);
    measure.session = 7;
    measure.revision = 3;
    measure.serial = 1;
    CHECK(edit::CurrentMeasure(measure, 7, 3, 1));
    CHECK_FALSE(edit::CurrentMeasure(measure, 7, 4, 1));
    CHECK_FALSE(edit::CurrentMeasure(measure, 8, 3, 1));
    CHECK_FALSE(edit::CurrentMeasure(measure, 7, 3, 2));
}

TEST_CASE("the export writes the recomputed extents", "[extents]") {
    wem::Document document = Import(Fixture());
    edit::RecomputeExtents(document, 0);
    wem::MdxConverter converter;
    const wem::Result<mdx::Model> exported = converter.toMdx(document, wem::ProfileId::Wc3Classic);
    REQUIRE(exported.ok());
    CHECK(exported->modelExtent.maximum.x == Approx(11.0f));
    CHECK(exported->modelExtent.maximum.y == Approx(2.0f));
    REQUIRE(exported->geosets.size() == 1);
    CHECK(exported->geosets[0].extent.maximum.x == Approx(1.0f));
    for (const mdx::Sequence& sequence : exported->sequences) {
        INFO(sequence.name);
        if (sequence.name == "Slide")
            CHECK(sequence.extent.maximum.x == Approx(11.0f));
        else if (sequence.name == "Grow")
            CHECK(sequence.extent.maximum.y == Approx(2.0f));
        else
            CHECK(sequence.extent.minimum.y == Approx(-1.0f));
        // Written with the box, and the sphere round the box.
        CHECK(sequence.extent.boundsRadius > 0.0f);
    }
}

TEST_CASE("a geoset counts only where the animation draws it", "[extents]") {
    wem::Document document = Import(Fixture(true));
    edit::RecomputeExtents(document, 0);
    const wem::Model& model = document.models[0];
    REQUIRE(model.meshes.size() == 3);
    // The rest pose knows nothing of alpha: every geoset keeps its own box.
    CheckBox(model.meshes[1].bounds, {50, 0, 0}, {51, 1, 0});
    CheckBox(model.meshes[2].bounds, {0, 0, -30}, {1, 1, -30});

    // Slide keys the cape out; the spare is never drawn.
    CheckBox(document.clips[ClipNamed(document, "Slide")].bounds, {0, 0, 0}, {11, 1, 0});
    // Grow keys it in, and doubles it: (50..51) becomes (100..102).
    CheckBox(document.clips[ClipNamed(document, "Grow")].bounds, {0, 0, 0}, {102, 2, 0});
    // Turn keys none of it, which the renderer reads as drawn. The cape's far
    // corner (51,1) swings to y = √(51² + 1) near 89° and to x = -√(51² + 1)
    // near 179°, both between keys.
    const wem::Extent& turn = document.clips[ClipNamed(document, "Turn")].bounds;
    const f32 reach = std::sqrt(51.0f * 51.0f + 1.0f);
    CHECK(turn.minimum.x == Approx(-reach).margin(1e-2f));
    CHECK(turn.maximum.x == Approx(51.0f).margin(1e-3f));
    CHECK(turn.minimum.y == Approx(-1.0f).margin(1e-3f));
    CHECK(turn.maximum.y == Approx(reach).margin(1e-2f));
    CHECK(turn.minimum.z == Approx(0.0f).margin(1e-4f));

    // The spare stays out of the model's bound too.
    CHECK(model.bounds.minimum.z == Approx(0.0f).margin(1e-4f));
    CHECK(model.bounds.maximum.x == Approx(102.0f).margin(1e-4f));
}

TEST_CASE("the options say what an animation's box and the model's count", "[extents]") {
    wem::Document document = Import(Fixture(true));
    const u32 slide = ClipNamed(document, "Slide");
    const u32 grow = ClipNamed(document, "Grow");
    edit::ExtentOptions options;

    SECTION("an ignored mesh is left out, and keeps its own box") {
        options.ignoredMeshes = {1};
        edit::RecomputeExtents(document, 0, options);
        CheckBox(document.clips[grow].bounds, {0, 0, 0}, {2, 2, 0});
        CheckBox(document.models[0].meshes[1].bounds, {50, 0, 0}, {51, 1, 0});
        CHECK(document.models[0].bounds.maximum.x == Approx(11.0f).margin(1e-4f));
    }
    SECTION("an excluded animation keeps its box and leaves the model's") {
        options.excludedClips = {grow};
        edit::RecomputeExtents(document, 0, options);
        CheckBox(document.clips[grow].bounds, {0, 0, 0}, {102, 2, 0});
        // What is left reaches furthest in Turn, the cape's far edge at 0 degrees.
        CHECK(document.models[0].bounds.maximum.x == Approx(51.0f).margin(1e-3f));
    }
    SECTION("padding grows every side by a share of the longest") {
        options.padding = 10.0f;
        edit::RecomputeExtents(document, 0, options);
        CheckBox(document.clips[slide].bounds, {-1.1f, -1.1f, -1.1f}, {12.1f, 2.1f, 1.1f}, 1e-3f);
        // The model's is its animations' padded, not padded again.
        CHECK(document.models[0].bounds.minimum.z == Approx(-10.2f).margin(1e-2f));
    }
    SECTION("a conservative measure counts what an animation hides") {
        options.conservative = true;
        edit::RecomputeExtents(document, 0, options);
        // The cape rides the slide to 61, and the spare lies at -30.
        CheckBox(document.clips[slide].bounds, {0, 0, -30}, {61, 1, 0});
    }
}

TEST_CASE("particles and ribbons count where the animation shows them", "[extents]") {
    wem::Document document = Import(Fixture(false, true));
    const u32 slide = ClipNamed(document, "Slide");
    const u32 turn = ClipNamed(document, "Turn");
    edit::ExtentOptions options;

    SECTION("neither by default") {
        edit::RecomputeExtents(document, 0);
        CheckBox(document.clips[slide].bounds, {0, 0, 0}, {11, 1, 0});
    }
    SECTION("a ribbon's span rides its node") {
        options.ribbons = true;
        edit::RecomputeExtents(document, 0, options);
        CheckBox(document.clips[slide].bounds, {0, -2, 0}, {11, 3, 0});
    }
    SECTION("a flight is the box of its cone under gravity") {
        options.particles = true;
        edit::RecomputeExtents(document, 0, options);
        // Level it flies 10 * 2 = 20 every way and sinks 10 * 2^2 / 2 = 20,
        // from z = 5; straight up it turns after 1 s, 5 higher.
        CheckBox(document.clips[turn].bounds, {-20, -20, -15}, {20, 20, 10}, 1e-3f);
        // Slide hides the emitter, so its box is the mesh's alone...
        CheckBox(document.clips[slide].bounds, {0, 0, 0}, {11, 1, 0});
        // ...until the measure is told to count it anyway, riding the slide.
        options.conservative = true;
        edit::RecomputeExtents(document, 0, options);
        CheckBox(document.clips[slide].bounds, {-20, -20, -15}, {30, 20, 10}, 1e-3f);
    }
}

TEST_CASE("a session keeps how it measures", "[extents]") {
    edit::EditSession session(Import(Fixture(true)), wem::ProfileId::Wc3Classic);
    edit::SessionExtentOptions(session).padding = 10.0f;
    edit::SessionExtentOptions(session).ignoredMeshes = {1};
    const edit::ExtentOptions& kept = edit::SessionExtentOptions(session);
    CHECK(kept.padding == 10.0f);
    CHECK(kept.ignoredMeshes == std::vector<u32>{1});
}

TEST_CASE("recompute steps through the journal to the byte", "[extents]") {
    edit::EditSession session(Import(Fixture()), wem::ProfileId::Wc3Classic);
    const wem::Document before = session.Document();
    REQUIRE(session.Commit(edit::RecomputeExtents(session.Document(), session.ModelIndex())));
    const wem::Document after = session.Document();
    REQUIRE_FALSE(wem::SameReflected(before, after));
    CHECK(session.Stale());

    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), before));
    REQUIRE(session.Redo());
    CHECK(wem::SameReflected(session.Document(), after));

    // Current extents make an empty step, which the journal drops.
    CHECK_FALSE(session.Commit(edit::RecomputeExtents(session.Document(), session.ModelIndex())));
    CHECK(wem::SameReflected(session.Document(), after));
}

TEST_CASE("an animation recomputed after an edit follows the edit", "[extents]") {
    wem::Document document = Import(Fixture());
    edit::RecomputeExtents(document, 0);
    const u32 slide = ClipNamed(document, "Slide");
    // Push the Slide key at 500 ms from +10 to +20 along x: the stale box
    // stops at 11, the recomputed one at 21.
    for (wem::SubTrackContainer& container : document.clips[slide].containers)
        for (wem::SubTrack& track : container.subTracks) {
            const wem::AnimChannel* channel = document.models[0].animChannels.find(track.channel);
            if (!channel || edit::TrsBit(*channel) != edit::kTrsTranslation)
                continue;
            for (usize k = 0; k < track.times.size(); ++k) {
                Vector3f value;
                std::memcpy(&value, track.values.data() + k * sizeof(Vector3f), sizeof(Vector3f));
                if (value.x == 10.0f) {
                    value.x = 20.0f;
                    std::memcpy(track.values.data() + k * sizeof(Vector3f), &value, sizeof(Vector3f));
                }
            }
        }
    CHECK(document.clips[slide].bounds.maximum.x == Approx(11.0f));
    const edit::ExtentEdit edit = edit::RecomputeExtents(document, 0);
    CHECK_FALSE(edit.empty());
    CHECK(document.clips[slide].bounds.maximum.x == Approx(21.0f));
    // Only Slide moved.
    CHECK(edit.before.clips[ClipNamed(document, "Grow")].maximum.y ==
          edit.after.clips[ClipNamed(document, "Grow")].maximum.y);
}

// ---------------------------------------------------------------------------
// The corpus: what the recompute says against what Blizzard's tools wrote
// ---------------------------------------------------------------------------

TEST_CASE("recomputed extents against the shipped ones", "[extents][corpus]") {
    const fs::path root = CorpusRoot();
    REQUIRE(fs::exists(root));
    const fs::path footman = root / "war3.w3mod/_hd.w3mod/units/human/footman/footman.mdx";
    REQUIRE(fs::exists(footman));
    const std::vector<u8> bytes = ReadFile(footman);
    wem::MdxConverter converter;
    wem::Result<wem::Document> imported = converter.importFromBytes(std::span<const u8>(bytes));
    REQUIRE(imported.ok());
    wem::Document document = std::move(*imported.value);
    const edit::ExtentEdit edit = edit::RecomputeExtents(document, 0);
    const auto show = [](const char* what, const wem::Extent& e) {
        std::printf("  %-12s (%8.2f %8.2f %8.2f) (%8.2f %8.2f %8.2f) r %8.2f\n", what, e.minimum.x, e.minimum.y,
                    e.minimum.z, e.maximum.x, e.maximum.y, e.maximum.z, e.sphereRadius);
    };
    // How far @p ours would have to grow to hold @p shipped: 0 when it does.
    const auto shortfall = [](const wem::Extent& ours, const wem::Extent& shipped) {
        f32 worst = 0.0f;
        for (int a = 0; a < 3; ++a) {
            worst = std::max(worst, (&ours.minimum.x)[a] - (&shipped.minimum.x)[a]);
            worst = std::max(worst, (&shipped.maximum.x)[a] - (&ours.maximum.x)[a]);
        }
        return worst;
    };
    const auto spread = [](const wem::Extent& a, const wem::Extent& b) {
        f32 worst = 0.0f;
        for (int i = 0; i < 3; ++i) {
            worst = std::max(worst, std::abs((&a.minimum.x)[i] - (&b.minimum.x)[i]));
            worst = std::max(worst, std::abs((&a.maximum.x)[i] - (&b.maximum.x)[i]));
        }
        return worst;
    };

    // Geosets: the rest pose, which is what the file states per geoset.
    u32 geosets = 0;
    u32 geosetsAgree = 0;
    for (usize m = 0; m < edit.after.sections.size(); ++m)
        for (usize g = 0; g < edit.after.sections[m].size(); ++g, ++geosets)
            geosetsAgree += spread(edit.before.sections[m][g], edit.after.sections[m][g]) <= 0.01f ? 1 : 0;
    std::printf("footman: %u of %u geosets agree to 0.01\n", geosetsAgree, geosets);
    CHECK(geosetsAgree == geosets);

    // Sequences: most agree to a few hundredths. Ours is wider where the model
    // reaches further than the shipped box says — Attack 2's sword, 38 units
    // past it at a key — but a shipped box ours does not hold would be a rule
    // missed.
    u32 sequences = 0;
    u32 agree = 0;
    f32 worstShort = 0.0f;
    for (const u32 clip : edit::ListTimelineClips(document, 0).animations) {
        ++sequences;
        const f32 gap = spread(edit.before.clips[clip], edit.after.clips[clip]);
        agree += gap <= 0.5f ? 1 : 0;
        // Decay Bone keys the flesh out: the shipped box is the skeleton's
        // alone, and only a recompute that leaves hidden geosets out lands on it.
        if (document.clips[clip].name == "Decay Bone")
            CHECK(gap <= 0.05f);
        worstShort = std::max(worstShort, shortfall(edit.after.clips[clip], edit.before.clips[clip]));
        std::printf("%s (%.2f)\n", document.clips[clip].name.c_str(), gap);
        show("shipped", edit.before.clips[clip]);
        show("recomputed", edit.after.clips[clip]);
    }
    std::printf("footman: %u of %u sequences within 0.5; shipped past ours by at most %.3f\n", agree, sequences,
                worstShort);
    std::printf("model\n");
    show("shipped", edit.before.model);
    show("recomputed", edit.after.model);
    CHECK(sequences == 27);
    CHECK(worstShort <= 0.05f);
    CHECK(shortfall(edit.after.model, edit.before.model) <= 0.05f);
}

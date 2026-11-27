// ============================================================================
// The TVAnim Editor's device-free half (EDIT_MODE_TVANIM_PLAN.md §7): V1 to V6,
// V8, V12, V13, V15, V16, and the measurements the plan asks for first.
//
// The solve is held to the matrix the renderer composes; a gesture is driven
// the way the window drives it, and every undo is checked with `SameReflected`
// over the whole document. What reaches the file is read off `toMdx`.
//
// Device-free.
// ============================================================================

#include "bls/bls_frame.h"
#include "core/render_detail.h"
#include "edit/anim_channels.h"
#include "edit/anim_edits.h"
#include "edit/anim_sample.h"
#include "edit/edit_session.h"
#include "edit/material_edits.h"
#include "edit/timeline_state.h"
#include "edit/tvanim.h"
#include "io/m3/m3_model_adapter.h"

#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/anim/mdx_uv.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/reflect_bytes.h>
#include <whiteout/models/wem/retarget.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace mdx_uv = ::whiteout::models::wem::mdx_uv;
using Catch::Approx;
using edit::TvTrack;

namespace {

constexpr f32 kPi = 3.14159265358979f;
constexpr u32 kNoGlobalSequence = mdx::Track<f32>::kNoGlobalSequence;

f32 Degrees(f32 degrees) {
    return degrees * kPi / 180.0f;
}

/// Two sequences on one timeline, one textured SD layer, one geoset whose UVs
/// fill a quarter of the tile.
mdx::Model MakeModel() {
    mdx::Model model;
    model.version = 800;
    model.modelName = "tvanim";
    mdx::Sequence stand;
    stand.name = "Stand";
    stand.intervalStart = 0;
    stand.intervalEnd = 1000;
    model.sequences.push_back(stand);
    mdx::Sequence walk;
    walk.name = "Walk";
    walk.intervalStart = 2000;
    walk.intervalEnd = 3000;
    model.sequences.push_back(walk);

    for (const char* name : {"textures/water.blp", "textures/glow.blp"}) {
        mdx::Texture texture;
        texture.fileName = name;
        texture.flags = mdx::Texture::Flag::WrapWidth | mdx::Texture::Flag::WrapHeight;
        model.textures.push_back(texture);
    }
    mdx::Material material;
    mdx::Layer layer;
    layer.filterMode = mdx::Layer::FilterMode::None;
    layer.textureId = 0;
    layer.textureAnimationId = 0xFFFFFFFF;
    material.layers.push_back(layer);
    model.materials.push_back(material);

    mdx::Bone root;
    root.node.name = "root";
    root.node.objectId = 0;
    root.node.parentId = mdx::Node::NO_PARENT;
    model.bones.push_back(root);
    model.pivotPoints = {Vector3f{0, 0, 0}};

    mdx::Geoset geoset;
    geoset.lodName = "body";
    geoset.vertexPositions = {Vector3f{0, 0, 0}, Vector3f{1, 0, 0}, Vector3f{1, 1, 0}};
    geoset.vertexNormals = {Vector3f{0, 0, 1}, Vector3f{0, 0, 1}, Vector3f{0, 0, 1}};
    geoset.textureCoordinateSets.push_back({Vector2f{0.25f, 0.25f}, Vector2f{0.75f, 0.25f}, Vector2f{0.75f, 0.5f}});
    geoset.faces = {0, 1, 2};
    geoset.materialId = 0;
    model.geosets.push_back(geoset);
    return model;
}

wem::Document Convert(const mdx::Model& model = MakeModel()) {
    const wem::MdxConverter converter;
    wem::Result<wem::Document> result = converter.fromMdx(model);
    REQUIRE(result.ok());
    return std::move(*result.value);
}

u32 ClipNamed(const wem::Document& document, const std::string& name) {
    for (u32 c = 0; c < document.clips.size(); ++c)
        if (document.clips[c].name == name)
            return c;
    return wem::kInvalidIndex;
}

/// @p document with the Classic material's block dropped: the shape a derive
/// leaves, where the common view is the truth.
void DropBlock(wem::Document& document, wem::ProfileId profile = wem::ProfileId::Wc3Classic) {
    wem::ProfileMaterialSet* set = document.models[0].setFor(profile);
    REQUIRE(set != nullptr);
    set->materials[0].ClearNative();
}

wem::TextureInput& InputOf(wem::Document& document, wem::ProfileId profile, u32 ordinal) {
    wem::ProfileMaterialSet* set = document.models[0].setFor(profile);
    REQUIRE(set != nullptr);
    wem::TextureInput* input = set->materials[0].InitCommon().inputAt(ordinal);
    REQUIRE(input != nullptr);
    return *input;
}

void Tile(wem::TextureInput& input, f32 su, f32 sv) {
    input.uvTransform = wem::Matrix3x2f{};
    input.uvTransform.m[0][0] = su;
    input.uvTransform.m[1][1] = sv;
}

struct Fixture {
    explicit Fixture(wem::Document document = Convert(), wem::ProfileId profile = wem::ProfileId::Wc3Classic)
        : session(std::move(document), profile), game(*edit::TvGameOf(profile)) {}

    edit::EditSession session;
    const edit::TvGame& game;

    wem::Document& Doc() {
        return session.Document();
    }
    edit::TvSubject Subject(u32 ordinal = 0) {
        return edit::ResolveTvSubject(Doc(), 0, game, session.Profile(), 0, ordinal);
    }
    /// Add on @p ordinal, as the window's button does.
    edit::TvSubject Added(u32 ordinal = 0) {
        REQUIRE(session.Commit(edit::AddTextureAnimation(Doc(), 0, session.Profile(), 0, ordinal)));
        const edit::TvSubject subject = Subject(ordinal);
        REQUIRE(subject.HasFeature());
        return subject;
    }
    edit::PoseTime At(u32 clip, u32 ms) {
        return edit::PoseTime{clip, ms, static_cast<i32>(ms)};
    }
    edit::TvValues Sample(const edit::TvSubject& subject, u32 clip, u32 ms) {
        return edit::SampleTv(Doc(), 0, game, subject, At(clip, ms));
    }
    /// One whole gesture: the press, one frame and the release, committed.
    bool Drag(const edit::TvSubject& subject, u32 clip, u32 ms, edit::TvTool tool, const Vector2f& amount, f32 turned,
              const Vector2f& pivot, u32* inBetweens = nullptr) {
        edit::TvGesture gesture;
        const edit::TvGate gate = edit::BeginTvGesture(Doc(), 0, game, subject, clip, At(clip, ms), ms,
                                                      edit::TvTracksOf(game, tool, pivot), gesture);
        if (!gate.ok())
            return false;
        const edit::TvValues values = tool == edit::TvTool::Move     ? game.move(gesture.press, amount)
                                      : tool == edit::TvTool::Rotate ? game.turn(gesture.press, turned, pivot)
                                                                     : game.scale(gesture.press, amount, pivot);
        edit::TrackTvGesture(Doc(), 0, game, gesture, values, turned,
                             tool == edit::TvTool::Rotate ? &pivot : nullptr);
        if (inBetweens)
            *inBetweens = gesture.inBetweens;
        return session.Commit(edit::EndTvGesture(Doc(), 0, gesture));
    }
    mdx::Model Export(u32 version = 0) {
        const wem::MdxConverter converter;
        wem::Result<mdx::Model> out = converter.toMdx(Doc(), session.DrawnProfile(), version);
        REQUIRE(out.ok());
        return std::move(*out.value);
    }
    const wem::AnimChannel* Channel(const edit::TvSubject& subject, TvTrack track) {
        return edit::FindChannel(Doc().models[0], subject.rows[static_cast<usize>(track)].target);
    }
    u32 KeysIn(const edit::TvSubject& subject, TvTrack track, u32 clip) {
        const wem::AnimChannel* channel = Channel(subject, track);
        const wem::SubTrack* keys = channel ? edit::FindSubTrack(Doc().clips[clip], channel->id) : nullptr;
        return keys ? static_cast<u32>(keys->times.size()) : 0u;
    }
};

Vector2f Apply(const wem::Matrix3x2f& matrix, const Vector2f& uv) {
    return matrix.apply(uv);
}

Vector2f Turned(const Vector2f& v, f32 radians) {
    return Vector2f{std::cos(radians) * v.x - std::sin(radians) * v.y, std::sin(radians) * v.x + std::cos(radians) * v.y};
}

/// The texture animation the first material's first layer names in @p file.
const mdx::TextureAnimation* TextureAnimationOf(const mdx::Model& file, u32 layer = 0) {
    if (file.materials.empty() || layer >= file.materials[0].layers.size())
        return nullptr;
    const u32 id = file.materials[0].layers[layer].textureAnimationId;
    return id < file.textureAnimations.size() ? &file.textureAnimations[id] : nullptr;
}

template <class T>
const T* KeyAt(const mdx::Track<T>& track, u32 time) {
    for (usize k = 0; k < track.timestamps.size() && k < track.keys_data.size(); ++k)
        if (track.timestamps[k] == time)
            return &track.keys_data[k];
    return nullptr;
}

} // namespace

// ============================================================================
// V1: the solve, against the renderer's matrix
// ============================================================================

TEST_CASE("the tool's matrix is the one the renderer composes", "[tvanim][v1]") {
    const edit::TvGame& game = *edit::TvGameOf(wem::ProfileId::Wc3Classic);
    for (const edit::TvValues& values :
         {edit::TvValues{}, edit::TvValues{{0.3f, -0.2f}, 0.7f, {2.0f, 3.0f}},
          edit::TvValues{{-1.5f, 0.25f}, -2.4f, {0.5f, 1.5f}}, edit::TvValues{{0.0f, 0.0f}, kPi, {-1.0f, 1.0f}}}) {
        const wem::Matrix3x2f ours = game.matrix(values);
        const renderer::bls::ShaderTexMtx theirs = renderer::bls::ComposeTexAnimMatrix(
            mdx_uv::TurnAboutZ(values.angle), Vector3f{values.scale.x, values.scale.y, 1.0f},
            Vector3f{values.translation.x, values.translation.y, 0.0f});
        CHECK(ours.m[0][0] == Approx(theirs.rows[0].x).margin(1e-5f));
        CHECK(ours.m[0][1] == Approx(theirs.rows[0].y).margin(1e-5f));
        CHECK(ours.m[0][2] == Approx(theirs.rows[0].w).margin(1e-5f));
        CHECK(ours.m[1][0] == Approx(theirs.rows[1].x).margin(1e-5f));
        CHECK(ours.m[1][1] == Approx(theirs.rows[1].y).margin(1e-5f));
        CHECK(ours.m[1][2] == Approx(theirs.rows[1].w).margin(1e-5f));
    }
}

TEST_CASE("the solved values draw the drag applied to the old picture", "[tvanim][v1]") {
    const edit::TvGame& game = *edit::TvGameOf(wem::ProfileId::Wc3Classic);
    const Vector2f points[] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {0.3f, 0.8f}, {-0.4f, 1.6f}};
    const Vector2f pivots[] = {{0.5f, 0.5f}, {0.1f, 0.9f}, {1.4f, -0.3f}};
    for (const edit::TvValues& start :
         {edit::TvValues{}, edit::TvValues{{0.3f, -0.2f}, 0.7f, {2.0f, 3.0f}},
          edit::TvValues{{-1.5f, 0.25f}, -2.4f, {0.5f, 1.5f}}}) {
        const wem::Matrix3x2f before = game.matrix(start);

        // Move: every point of the drawn set goes by the drag.
        const Vector2f delta{0.37f, -0.12f};
        const wem::Matrix3x2f moved = game.matrix(game.move(start, delta));
        for (const Vector2f& p : points) {
            CHECK(Apply(moved, p).x == Approx(Apply(before, p).x + delta.x).margin(1e-4f));
            CHECK(Apply(moved, p).y == Approx(Apply(before, p).y + delta.y).margin(1e-4f));
        }
        // And it is in the set's own axes: one track's two numbers.
        CHECK(game.move(start, delta).angle == start.angle);
        CHECK(game.move(start, delta).scale == start.scale);

        for (const Vector2f& pivot : pivots) {
            // Turn: the old picture turned about the pivot.
            const f32 phi = 1.1f;
            const wem::Matrix3x2f turned = game.matrix(game.turn(start, phi, pivot));
            for (const Vector2f& p : points) {
                const Vector2f old = Apply(before, p);
                const Vector2f want = Turned(Vector2f{old.x - pivot.x, old.y - pivot.y}, phi);
                CHECK(Apply(turned, p).x == Approx(want.x + pivot.x).margin(1e-4f));
                CHECK(Apply(turned, p).y == Approx(want.y + pivot.y).margin(1e-4f));
            }
            // Scale: stretched along the box's own axes, about the pivot.
            const Vector2f k{1.5f, 0.6f};
            const wem::Matrix3x2f scaled = game.matrix(game.scale(start, k, pivot));
            for (const Vector2f& p : points) {
                const Vector2f old = Apply(before, p);
                const Vector2f local = Turned(Vector2f{old.x - pivot.x, old.y - pivot.y}, -start.angle);
                const Vector2f want = Turned(Vector2f{local.x * k.x, local.y * k.y}, start.angle);
                CHECK(Apply(scaled, p).x == Approx(want.x + pivot.x).margin(1e-4f));
                CHECK(Apply(scaled, p).y == Approx(want.y + pivot.y).margin(1e-4f));
            }
        }
    }
}

TEST_CASE("the gizmo's box turns with the set", "[tvanim][v1]") {
    const edit::TvGame& game = *edit::TvGameOf(wem::ProfileId::Wc3Classic);
    const edit::TvValues values{{0.1f, 0.0f}, Degrees(90.0f), {2.0f, 1.0f}};
    const Vector2f low{0.25f, 0.25f};
    const Vector2f high{0.75f, 0.5f};
    const edit::TvBox box = game.box(values, low, high);
    // Its centre is the middle of the set's own bounds through the matrix, and
    // its sides lie along the set's own U and V, a quarter turn round.
    const Vector2f centre = Apply(game.matrix(values), Vector2f{0.5f, 0.375f});
    CHECK(box.centre.x == Approx(centre.x));
    CHECK(box.centre.y == Approx(centre.y));
    CHECK(box.axisU.x == Approx(0.0f).margin(1e-6f));
    CHECK(box.axisU.y == Approx(1.0f));
    CHECK(box.half.x == Approx(0.5f));
    CHECK(box.half.y == Approx(0.125f));
    // Each corner of the set lands on a corner of the box.
    const Vector2f corner = Apply(game.matrix(values), high);
    CHECK(corner.x == Approx(box.centre.x + box.axisU.x * box.half.x + box.axisV.x * box.half.y).margin(1e-5f));
    CHECK(corner.y == Approx(box.centre.y + box.axisU.y * box.half.x + box.axisV.y * box.half.y).margin(1e-5f));
}

// ============================================================================
// V2, V4: what a gesture writes, and how
// StarCraft II's arm (EDIT_MODE_SC2_PROFILE_PLAN.md S4.11): `S * R` about the
// centre, with the offset taken off ahead of both.
TEST_CASE("StarCraft II's matrix is the one the .m3 adapter composes", "[tvanim][sc2]") {
    const edit::TvGame& game = *edit::TvGameOf(wem::ProfileId::Sc2);
    CHECK(edit::TvGameOf(wem::ProfileId::Heroes) == &game);
    for (const edit::TvValues& values :
         {edit::TvValues{}, edit::TvValues{{0.3f, -0.2f}, 0.7f, {2.0f, 3.0f}},
          edit::TvValues{{-1.5f, 0.25f}, -2.4f, {0.5f, 1.5f}}}) {
        const wem::Matrix3x2f ours = game.matrix(values);
        f32 row0[4], row1[4];
        io::M3ComposeUvTransform(values.translation, Vector3f{0.0f, 0.0f, values.angle}, values.scale, row0, row1);
        CHECK(ours.m[0][0] == Approx(row0[0]).margin(1e-5f));
        CHECK(ours.m[0][1] == Approx(row0[1]).margin(1e-5f));
        CHECK(ours.m[0][2] == Approx(row0[3]).margin(1e-5f));
        CHECK(ours.m[1][0] == Approx(row1[0]).margin(1e-5f));
        CHECK(ours.m[1][1] == Approx(row1[1]).margin(1e-5f));
        CHECK(ours.m[1][2] == Approx(row1[3]).margin(1e-5f));
        // A layer's rest reads back as the values that compose it.
        const edit::TvValues back = game.fixed(ours);
        CHECK(back.translation.x == Approx(values.translation.x).margin(1e-4f));
        CHECK(back.translation.y == Approx(values.translation.y).margin(1e-4f));
        CHECK(back.scale.x == Approx(values.scale.x).margin(1e-4f));
        CHECK(back.scale.y == Approx(values.scale.y).margin(1e-4f));
        CHECK_FALSE(game.unplayable(ours));
    }
    wem::Matrix3x2f shear;
    shear.m[0][1] = 0.5f;
    CHECK(game.unplayable(shear));
}

TEST_CASE("StarCraft II's solve draws the drag applied to the old picture", "[tvanim][sc2]") {
    const edit::TvGame& game = *edit::TvGameOf(wem::ProfileId::Sc2);
    const Vector2f points[] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {0.3f, 0.8f}, {-0.4f, 1.6f}};
    const Vector2f pivots[] = {{0.5f, 0.5f}, {0.1f, 0.9f}, {1.4f, -0.3f}};
    for (const edit::TvValues& start :
         {edit::TvValues{}, edit::TvValues{{0.3f, -0.2f}, 0.7f, {2.0f, 2.0f}},
          edit::TvValues{{-1.5f, 0.25f}, -2.4f, {0.5f, 1.5f}}}) {
        const wem::Matrix3x2f before = game.matrix(start);
        const Vector2f delta{0.37f, -0.12f};
        const wem::Matrix3x2f moved = game.matrix(game.move(start, delta));
        for (const Vector2f& p : points) {
            CHECK(Apply(moved, p).x == Approx(Apply(before, p).x + delta.x).margin(1e-4f));
            CHECK(Apply(moved, p).y == Approx(Apply(before, p).y + delta.y).margin(1e-4f));
        }
        CHECK(game.move(start, delta).angle == start.angle);
        CHECK(game.move(start, delta).scale == start.scale);
        const bool uniform = start.scale.x == start.scale.y;
        for (const Vector2f& pivot : pivots) {
            // Turn: the set's point at the pivot stays there, and an even
            // tiling turns the whole picture about it.
            const f32 phi = 1.1f;
            const wem::Matrix3x2f turned = game.matrix(game.turn(start, phi, pivot));
            for (const Vector2f& p : points) {
                const Vector2f old = Apply(before, p);
                const Vector2f want = Turned(Vector2f{old.x - pivot.x, old.y - pivot.y}, phi);
                if (uniform) {
                    CHECK(Apply(turned, p).x == Approx(want.x + pivot.x).margin(1e-4f));
                    CHECK(Apply(turned, p).y == Approx(want.y + pivot.y).margin(1e-4f));
                }
            }
            // The set's point that sat at the pivot, whatever the tiling.
            const f32 det = before.m[0][0] * before.m[1][1] - before.m[0][1] * before.m[1][0];
            const Vector2f d{pivot.x - before.m[0][2], pivot.y - before.m[1][2]};
            const Vector2f held{(before.m[1][1] * d.x - before.m[0][1] * d.y) / det,
                                (before.m[0][0] * d.y - before.m[1][0] * d.x) / det};
            CHECK(Apply(turned, held).x == Approx(pivot.x).margin(1e-4f));
            CHECK(Apply(turned, held).y == Approx(pivot.y).margin(1e-4f));
            // Scale: stretched along the canvas, about the pivot.
            const Vector2f k{1.5f, 0.6f};
            const wem::Matrix3x2f scaled = game.matrix(game.scale(start, k, pivot));
            for (const Vector2f& p : points) {
                const Vector2f old = Apply(before, p);
                CHECK(Apply(scaled, p).x == Approx(pivot.x + (old.x - pivot.x) * k.x).margin(1e-4f));
                CHECK(Apply(scaled, p).y == Approx(pivot.y + (old.y - pivot.y) * k.y).margin(1e-4f));
            }
        }
    }
}

TEST_CASE("StarCraft II's box stands along the canvas round the set", "[tvanim][sc2]") {
    const edit::TvGame& game = *edit::TvGameOf(wem::ProfileId::Sc2);
    const edit::TvValues values{{0.1f, 0.0f}, Degrees(30.0f), {2.0f, 1.0f}};
    const Vector2f low{0.25f, 0.25f};
    const Vector2f high{0.75f, 0.5f};
    const edit::TvBox box = game.box(values, low, high);
    CHECK(box.axisU.x == 1.0f);
    CHECK(box.axisV.y == 1.0f);
    // Every corner of the set is inside it, and each side touches one.
    f32 touched = 0.0f;
    for (const Vector2f& corner : {low, Vector2f{high.x, low.y}, high, Vector2f{low.x, high.y}}) {
        const Vector2f at = Apply(game.matrix(values), corner);
        CHECK(std::fabs(at.x - box.centre.x) <= box.half.x + 1e-5f);
        CHECK(std::fabs(at.y - box.centre.y) <= box.half.y + 1e-5f);
        touched += std::fabs(std::fabs(at.x - box.centre.x) - box.half.x) < 1e-5f ? 1.0f : 0.0f;
    }
    CHECK(touched >= 2.0f);
}

// ============================================================================

TEST_CASE("a turn or a scale about the texture centre writes its own track only", "[tvanim][v2]") {
    Fixture f;
    const edit::TvSubject subject = f.Added();
    const u32 stand = ClipNamed(f.Doc(), "Stand");
    const Vector2f centre = f.game.centre();
    CHECK(edit::TvTracksOf(f.game, edit::TvTool::Rotate, centre) == edit::TvBit(TvTrack::Rotation));
    CHECK(edit::TvTracksOf(f.game, edit::TvTool::Scale, centre) == edit::TvBit(TvTrack::Scale));
    CHECK(edit::TvTracksOf(f.game, edit::TvTool::Move, Vector2f{0.1f, 0.9f}) == edit::TvBit(TvTrack::Translation));
    CHECK(edit::TvTracksOf(f.game, edit::TvTool::Rotate, Vector2f{0.1f, 0.9f}) ==
          (edit::TvBit(TvTrack::Rotation) | edit::TvBit(TvTrack::Translation)));

    SECTION("about the centre") {
        REQUIRE(f.Drag(subject, stand, 500, edit::TvTool::Rotate, {}, Degrees(30.0f), centre));
        CHECK(f.Channel(subject, TvTrack::Rotation) != nullptr);
        CHECK(f.Channel(subject, TvTrack::Translation) == nullptr);
        CHECK(f.Channel(subject, TvTrack::Scale) == nullptr);
        CHECK(f.Sample(subject, stand, 500).angle == Approx(Degrees(30.0f)));
    }
    SECTION("about another point") {
        const Vector2f pivot{0.25f, 0.25f};
        const edit::TvValues before = f.Sample(subject, stand, 500);
        REQUIRE(f.Drag(subject, stand, 500, edit::TvTool::Scale, Vector2f{2.0f, 2.0f}, 0.0f, pivot));
        CHECK(f.Channel(subject, TvTrack::Scale) != nullptr);
        CHECK(f.Channel(subject, TvTrack::Translation) != nullptr);
        CHECK(f.Channel(subject, TvTrack::Rotation) == nullptr);
        // The pivot stays where it was, which is what scaling about it means.
        const Vector2f own{0.25f, 0.25f};
        const Vector2f was = Apply(f.game.matrix(before), own);
        const Vector2f now = Apply(f.game.matrix(f.Sample(subject, stand, 500)), own);
        CHECK(now.x == Approx(pivot.x + (was.x - pivot.x) * 2.0f).margin(1e-4f));
        CHECK(now.y == Approx(pivot.y + (was.y - pivot.y) * 2.0f).margin(1e-4f));
    }
}

TEST_CASE("a gesture keys the playhead as ANIM 5.3 says, as one entry", "[tvanim][v4]") {
    Fixture f;
    const edit::TvSubject subject = f.Added();
    const u32 stand = ClipNamed(f.Doc(), "Stand");
    const u32 walk = ClipNamed(f.Doc(), "Walk");
    REQUIRE(edit::OnImportedTimeline(f.Doc().clips[stand]));
    const wem::Document before = f.Doc();
    const usize journal = f.session.JournalSize();

    REQUIRE(f.Drag(subject, stand, 400, edit::TvTool::Move, Vector2f{0.5f, 0.0f}, 0.0f, f.game.centre()));
    CHECK(f.session.JournalSize() == journal + 1);
    // The animation left the imported timeline on its first edit.
    CHECK_FALSE(edit::OnImportedTimeline(f.Doc().clips[stand]));
    // A first key away from 0 brings a key at 0 holding what the track showed.
    const wem::AnimChannel* channel = f.Channel(subject, TvTrack::Translation);
    REQUIRE(channel != nullptr);
    CHECK(channel->valueType == wem::geom::AttrType::F32x3);
    CHECK(f.KeysIn(subject, TvTrack::Translation, stand) == 2u);
    CHECK(f.Sample(subject, stand, 0).translation.x == Approx(0.0f).margin(1e-6f));
    CHECK(f.Sample(subject, stand, 400).translation.x == Approx(0.5f));
    // No other animation is written: the track has one rest.
    CHECK(f.KeysIn(subject, TvTrack::Translation, walk) == 0u);
    CHECK(wem::SameReflected(before.clips[walk], f.Doc().clips[walk]));

    // A key already there is replaced, not added to.
    REQUIRE(f.Drag(subject, stand, 400, edit::TvTool::Move, Vector2f{0.25f, 0.0f}, 0.0f, f.game.centre()));
    CHECK(f.KeysIn(subject, TvTrack::Translation, stand) == 2u);
    CHECK(f.Sample(subject, stand, 400).translation.x == Approx(0.75f));

    const wem::Document after = f.Doc();
    REQUIRE(f.session.Undo());
    REQUIRE(f.session.Undo());
    CHECK(wem::SameReflected(before, f.Doc()));
    REQUIRE(f.session.Redo());
    REQUIRE(f.session.Redo());
    CHECK(wem::SameReflected(after, f.Doc()));
}

TEST_CASE("Esc, and a drag that ends where it began, put the press back", "[tvanim][v4]") {
    Fixture f;
    const edit::TvSubject subject = f.Added();
    const u32 stand = ClipNamed(f.Doc(), "Stand");
    const wem::Document before = f.Doc();
    const usize journal = f.session.JournalSize();

    edit::TvGesture gesture;
    REQUIRE(edit::BeginTvGesture(f.Doc(), 0, f.game, subject, stand, f.At(stand, 400), 400,
                                 edit::TvBit(TvTrack::Translation), gesture)
                .ok());
    edit::TrackTvGesture(f.Doc(), 0, f.game, gesture, f.game.move(gesture.press, Vector2f{0.5f, 0.25f}), 0.0f);
    CHECK_FALSE(wem::SameReflected(before, f.Doc()));

    SECTION("Esc") {
        edit::CancelTvGesture(f.Doc(), 0, gesture);
    }
    SECTION("back to where it began") {
        edit::TrackTvGesture(f.Doc(), 0, f.game, gesture, gesture.press, 0.0f);
        CHECK(edit::EndTvGesture(f.Doc(), 0, gesture).empty());
    }
    CHECK_FALSE(gesture.open);
    CHECK(wem::SameReflected(before, f.Doc()));
    CHECK(f.session.JournalSize() == journal);
}

// ============================================================================
// V3: a turn past half a circle
// ============================================================================

TEST_CASE("a turn of more than 120 degrees from the key before brings in-between keys", "[tvanim][v3]") {
    Fixture f;
    const edit::TvSubject subject = f.Added();
    const u32 stand = ClipNamed(f.Doc(), "Stand");
    const Vector2f centre = f.game.centre();

    SECTION("a whole turn and more plays as it was dragged") {
        u32 added = 0;
        REQUIRE(f.Drag(subject, stand, 900, edit::TvTool::Rotate, {}, Degrees(400.0f), centre, &added));
        // Four spans of 100 degrees: three keys between 0 and the playhead.
        CHECK(added == 3u);
        CHECK(f.KeysIn(subject, TvTrack::Rotation, stand) == 5u);
        // The game goes the short way between two keys, so the turn is read
        // back by adding the short steps up: it never goes back, and it gets
        // the whole way round.
        f32 total = 0.0f;
        f32 last = f.Sample(subject, stand, 0).angle;
        for (u32 ms = 10; ms <= 900; ms += 10) {
            const f32 now = f.Sample(subject, stand, ms).angle;
            f32 step = std::fmod(now - last, 2.0f * kPi);
            if (step > kPi)
                step -= 2.0f * kPi;
            else if (step <= -kPi)
                step += 2.0f * kPi;
            CHECK(step > -1e-3f);
            total += step;
            last = now;
        }
        CHECK(total == Approx(Degrees(400.0f)).margin(1e-2f));
    }
    SECTION("up to 120 degrees needs none") {
        u32 added = 7;
        REQUIRE(f.Drag(subject, stand, 900, edit::TvTool::Rotate, {}, Degrees(120.0f), centre, &added));
        CHECK(added == 0u);
        CHECK(f.KeysIn(subject, TvTrack::Rotation, stand) == 2u);
    }
    SECTION("it is counted from the key before, not from the press") {
        // 100 degrees at 300 ms, then 100 more at 900: each span is 100.
        REQUIRE(f.Drag(subject, stand, 300, edit::TvTool::Rotate, {}, Degrees(100.0f), centre));
        u32 added = 7;
        REQUIRE(f.Drag(subject, stand, 900, edit::TvTool::Rotate, {}, Degrees(100.0f), centre, &added));
        CHECK(added == 0u);
        // And 130 more on the same key makes that span 230: two keys between.
        REQUIRE(f.Drag(subject, stand, 900, edit::TvTool::Rotate, {}, Degrees(130.0f), centre, &added));
        CHECK(added == 1u);
    }
    SECTION("a Don't Interpolate track gets none") {
        REQUIRE(f.Drag(subject, stand, 300, edit::TvTool::Rotate, {}, Degrees(10.0f), centre));
        const wem::AnimChannel* channel = f.Channel(subject, TvTrack::Rotation);
        REQUIRE(channel != nullptr);
        REQUIRE(f.session.Commit(edit::SetController(f.Doc(), 0, channel->id, edit::Controller::Step)));
        u32 added = 7;
        REQUIRE(f.Drag(subject, stand, 900, edit::TvTool::Rotate, {}, Degrees(400.0f), centre, &added));
        CHECK(added == 0u);
    }
}

// The game turns about the texture's centre and nothing else, so a turn about
// another point is a turn and a translation: exact at a key, and between two
// keys a swing unless they are close.
TEST_CASE("a turn about a pivot is played about it between its keys too", "[tvanim][v3]") {
    Fixture f;
    const edit::TvSubject subject = f.Added();
    const u32 stand = ClipNamed(f.Doc(), "Stand");
    const Vector2f pivot{0.1f, 0.9f};

    SECTION("from the key at 0") {
        u32 added = 0;
        REQUIRE(f.Drag(subject, stand, 1000, edit::TvTool::Rotate, {}, Degrees(90.0f), pivot, &added));
        // Cut finer than the rotation alone would need, and on both tracks.
        CHECK(added >= 4u);
        CHECK(f.KeysIn(subject, TvTrack::Rotation, stand) == added + 2);
        CHECK(f.KeysIn(subject, TvTrack::Translation, stand) == added + 2);
        // The point under the pivot stays under it the whole way, and the set
        // turns round it at an even pace.
        f32 worst = 0.0f;
        for (u32 ms = 0; ms <= 1000; ms += 10) {
            const edit::TvValues at = f.Sample(subject, stand, ms);
            const Vector2f p = Apply(f.game.matrix(at), pivot);
            worst = std::max(worst, std::hypot(p.x - pivot.x, p.y - pivot.y));
            CHECK(at.angle == Approx(Degrees(90.0f) * static_cast<f32>(ms) / 1000.0f).margin(1e-3f));
        }
        CHECK(worst <= 1.0f / 256.0f + 5e-4f);
    }
    SECTION("from a later key, with nothing ahead of it moved") {
        REQUIRE(f.Drag(subject, stand, 300, edit::TvTool::Rotate, {}, Degrees(10.0f), f.game.centre()));
        const edit::TvValues was = f.Sample(subject, stand, 150);
        REQUIRE(f.Drag(subject, stand, 900, edit::TvTool::Rotate, {}, Degrees(60.0f), pivot));
        for (const u32 ms : {0u, 150u, 300u}) {
            const edit::TvValues now = f.Sample(subject, stand, ms);
            CHECK(now.translation.x == Approx(0.0f).margin(1e-5f));
            CHECK(now.translation.y == Approx(0.0f).margin(1e-5f));
        }
        CHECK(f.Sample(subject, stand, 150).angle == Approx(was.angle).margin(1e-5f));
        // From 300 on, the set's point that the 10 degrees there had brought
        // under the pivot stays under it.
        const Vector2f c = f.game.centre();
        const Vector2f arm = Turned(Vector2f{pivot.x - c.x, pivot.y - c.y}, -Degrees(10.0f));
        const Vector2f under{c.x + arm.x, c.y + arm.y};
        f32 worst = 0.0f;
        for (u32 ms = 300; ms <= 900; ms += 10) {
            const Vector2f p = Apply(f.game.matrix(f.Sample(subject, stand, ms)), under);
            worst = std::max(worst, std::hypot(p.x - pivot.x, p.y - pivot.y));
        }
        CHECK(worst <= 1.0f / 256.0f + 5e-4f);
    }
    SECTION("a typed turn is cut the same") {
        u32 added = 0;
        REQUIRE(f.Drag(subject, stand, 1000, edit::TvTool::Rotate, {}, Degrees(360.0f), pivot, &added));
        // A whole turn about a point this far off needs far more than the two
        // keys that hold the rotation's own 120 degrees.
        CHECK(added > 2u);
        const Vector2f p = Apply(f.game.matrix(f.Sample(subject, stand, 500)), pivot);
        CHECK(std::hypot(p.x - pivot.x, p.y - pivot.y) <= 1.0f / 256.0f + 5e-4f);
    }
}

TEST_CASE("the next key reached the short way is noticed, and can be keyed in between", "[tvanim][v3]") {
    Fixture f;
    const edit::TvSubject subject = f.Added();
    const u32 stand = ClipNamed(f.Doc(), "Stand");
    const Vector2f centre = f.game.centre();
    // A key at 900 ms, then one at 300 that leaves it 170 degrees away.
    REQUIRE(f.Drag(subject, stand, 900, edit::TvTool::Rotate, {}, Degrees(100.0f), centre));
    CHECK_FALSE(edit::TvShortWayAhead(f.Doc(), 0, f.game, subject, stand, 300));
    REQUIRE(f.Drag(subject, stand, 300, edit::TvTool::Rotate, {}, Degrees(-100.0f), centre));
    u32 from = 0;
    u32 to = 0;
    REQUIRE(edit::TvShortWayAhead(f.Doc(), 0, f.game, subject, stand, 300, &from, &to));
    CHECK(from == 300u);
    CHECK(to == 900u);

    const u32 keys = f.KeysIn(subject, TvTrack::Rotation, stand);
    const f32 middle = f.Sample(subject, stand, 600).angle;
    REQUIRE(f.session.Commit(edit::AddTvInBetweens(f.Doc(), 0, f.game, subject, stand, 300)));
    CHECK(f.KeysIn(subject, TvTrack::Rotation, stand) == keys + 1);
    // The keys are on the path the span already played.
    CHECK(f.Sample(subject, stand, 600).angle == Approx(middle).margin(1e-4f));
    CHECK_FALSE(edit::TvShortWayAhead(f.Doc(), 0, f.game, subject, stand, 300));
}

// ============================================================================
// V5: Remove
// ============================================================================

TEST_CASE("Remove takes the feature and every key, as one undo step", "[tvanim][v5]") {
    Fixture f;
    const edit::TvSubject added = f.Added();
    const u32 stand = ClipNamed(f.Doc(), "Stand");
    const u32 walk = ClipNamed(f.Doc(), "Walk");
    REQUIRE(f.Drag(added, stand, 500, edit::TvTool::Move, Vector2f{0.5f, 0.0f}, 0.0f, f.game.centre()));
    REQUIRE(f.Drag(added, walk, 500, edit::TvTool::Move, Vector2f{0.25f, 0.0f}, 0.0f, f.game.centre()));
    REQUIRE(f.Drag(added, stand, 500, edit::TvTool::Rotate, {}, Degrees(45.0f), f.game.centre()));
    const edit::TvSubject subject = f.Subject();
    REQUIRE(TextureAnimationOf(f.Export()) != nullptr);

    const edit::TvRemoveEffect effect = edit::PreviewTvRemove(f.Doc(), 0, subject);
    CHECK(effect.keys == 6u);
    CHECK(effect.clips == 2u);
    CHECK_FALSE(effect.rate);

    const wem::Document before = f.Doc();
    const usize journal = f.session.JournalCursor();
    REQUIRE(edit::CommitTvRemove(f.session, subject, "Remove Texture Animation"));
    CHECK_FALSE(f.Subject().HasFeature());
    for (const wem::Clip& clip : f.Doc().clips)
        for (const TvTrack track : {TvTrack::Translation, TvTrack::Rotation, TvTrack::Scale})
            CHECK(edit::FindSubTrack(clip, subject.rows[static_cast<usize>(track)].channel) == nullptr);
    // The layer names no texture animation in the file, and Other lists none
    // of the channels it left behind.
    CHECK(TextureAnimationOf(f.Export()) == nullptr);
    CHECK(edit::UnlistedChannels(f.Doc(), 0).empty());
    // The block is as true as it was: the material still exports from it.
    const wem::ProfileMaterialSet* set = f.Doc().models[0].setFor(wem::ProfileId::Wc3Classic);
    REQUIRE(set != nullptr);
    CHECK(set->materials[0].sync() == before.models[0].setFor(wem::ProfileId::Wc3Classic)->materials[0].sync());

    // One step back puts the feature, the targets and every key where they were.
    REQUIRE(f.session.Undo());
    CHECK(wem::SameReflected(before, f.Doc()));
    CHECK(f.session.JournalCursor() == journal);
    REQUIRE(f.session.Redo());
    CHECK_FALSE(f.Subject().HasFeature());
}

// ============================================================================
// V6: what the tool keys comes back from the file
// ============================================================================

TEST_CASE("tracks keyed by the tool cross the file and come back", "[tvanim][v6]") {
    Fixture f;
    const edit::TvSubject subject = f.Added();
    const u32 stand = ClipNamed(f.Doc(), "Stand");
    const Vector2f centre = f.game.centre();
    REQUIRE(f.Drag(subject, stand, 500, edit::TvTool::Move, Vector2f{0.5f, -0.25f}, 0.0f, centre));
    REQUIRE(f.Drag(subject, stand, 1000, edit::TvTool::Rotate, {}, Degrees(90.0f), centre));
    REQUIRE(f.Drag(subject, stand, 250, edit::TvTool::Scale, Vector2f{2.0f, 0.5f}, 0.0f, centre));

    const wem::MdxConverter converter;
    wem::Result<wem::Document> back = converter.fromMdx(f.Export());
    REQUIRE(back.ok());
    Fixture again(std::move(*back.value));
    const edit::TvSubject read = again.Subject();
    REQUIRE(read.HasFeature());
    const u32 standAgain = ClipNamed(again.Doc(), "Stand");
    for (const u32 ms : {0u, 125u, 250u, 500u, 750u, 1000u}) {
        const edit::TvValues was = f.Sample(f.Subject(), stand, ms);
        const edit::TvValues now = again.Sample(read, standAgain, ms);
        CAPTURE(ms);
        CHECK(now.translation.x == Approx(was.translation.x).margin(1e-5f));
        CHECK(now.translation.y == Approx(was.translation.y).margin(1e-5f));
        CHECK(now.angle == Approx(was.angle).margin(1e-5f));
        CHECK(now.scale.x == Approx(was.scale.x).margin(1e-5f));
        CHECK(now.scale.y == Approx(was.scale.y).margin(1e-5f));
    }
    // Every key the tool wrote is a key of the file's, at its time. The export
    // adds one at a window's end where the track does not key it, holding what
    // the track showed there, so a track may come back one key longer.
    for (const TvTrack track : {TvTrack::Translation, TvTrack::Rotation, TvTrack::Scale}) {
        const wem::SubTrack* wrote = edit::FindSubTrack(f.Doc().clips[stand], f.Channel(f.Subject(), track)->id);
        const wem::SubTrack* came = edit::FindSubTrack(again.Doc().clips[standAgain], again.Channel(read, track)->id);
        REQUIRE(wrote != nullptr);
        REQUIRE(came != nullptr);
        for (const f32 time : wrote->times) {
            bool found = false;
            for (const f32 other : came->times)
                found = found || edit::Milliseconds(other) == edit::Milliseconds(time);
            CHECK(found);
        }
        CHECK(came->times.size() <= wrote->times.size() + 1);
    }
}

// ============================================================================
// V8: refusals
// ============================================================================

TEST_CASE("a gesture that would write a refused track does not start", "[tvanim][v8]") {
    Fixture f;
    const u32 stand = ClipNamed(f.Doc(), "Stand");
    edit::NewClip spec;
    spec.name = "Loop";
    spec.duration = 1.5f;
    spec.globalLoop = true;
    REQUIRE(f.session.Commit(edit::AddClip(f.Doc(), 0, spec)));
    const u32 loop = ClipNamed(f.Doc(), "Loop");
    REQUIRE(edit::IsGlobalLoop(f.Doc().clips[loop]));
    const Vector2f centre = f.game.centre();
    const Vector2f off{0.2f, 0.8f};
    const wem::Document before = f.Doc();
    edit::TvGesture gesture;

    SECTION("a layer with no texture animation") {
        const edit::TvGate gate = edit::BeginTvGesture(f.Doc(), 0, f.game, f.Subject(), stand, f.At(stand, 0), 0,
                                                      edit::TvBit(TvTrack::Translation), gesture);
        CHECK(gate.why == edit::TvGate::Why::NoTextureAnimation);
        CHECK_FALSE(gesture.open);
        CHECK(wem::SameReflected(before, f.Doc()));
    }
    SECTION("no animation on the timeline") {
        const edit::TvSubject subject = f.Added();
        const edit::TvGate gate = edit::CanTvGesture(f.Doc(), 0, subject, wem::kInvalidIndex,
                                                    edit::TvBit(TvTrack::Translation));
        CHECK(gate.why == edit::TvGate::Why::Key);
        CHECK(gate.key.refusal == edit::KeyRefusal::NoAnimation);
    }
    SECTION("a track on a global loop, with the timeline on an animation") {
        const edit::TvSubject subject = f.Added();
        REQUIRE(f.Drag(subject, loop, 500, edit::TvTool::Move, Vector2f{1.0f, 0.0f}, 0.0f, centre));
        const edit::TvSubject keyed = f.Subject();
        const edit::TvGate move = edit::CanTvGesture(f.Doc(), 0, keyed, stand, edit::TvBit(TvTrack::Translation));
        CHECK(move.why == edit::TvGate::Why::Key);
        CHECK(move.key.refusal == edit::KeyRefusal::OnGlobalLoop);
        CHECK(move.key.loop == loop);
        // Rotation is on no clock yet, so a turn about the centre still goes...
        CHECK(edit::CanTvGesture(f.Doc(), 0, keyed, stand, edit::TvTracksOf(f.game, edit::TvTool::Rotate, centre)).ok());
        // ...and one about another point, which needs Translation, does not start.
        const wem::Document held = f.Doc();
        const edit::TvGate turn = edit::BeginTvGesture(f.Doc(), 0, f.game, keyed, stand, f.At(stand, 500), 500,
                                                      edit::TvTracksOf(f.game, edit::TvTool::Rotate, off), gesture);
        CHECK(turn.why == edit::TvGate::Why::Key);
        CHECK(turn.track == TvTrack::Translation);
        CHECK_FALSE(gesture.open);
        CHECK(wem::SameReflected(held, f.Doc()));
    }
    SECTION("a track the animations key, with the timeline on a global loop") {
        const edit::TvSubject subject = f.Added();
        REQUIRE(f.Drag(subject, stand, 500, edit::TvTool::Move, Vector2f{1.0f, 0.0f}, 0.0f, centre));
        const edit::TvGate gate = edit::CanTvGesture(f.Doc(), 0, f.Subject(), loop, edit::TvBit(TvTrack::Translation));
        CHECK(gate.why == edit::TvGate::Why::Key);
        CHECK(gate.key.refusal == edit::KeyRefusal::OnAnimations);
    }
}

// ============================================================================
// V12: one rest, held by the export
// ============================================================================

TEST_CASE("an unkeyed track rests at the layer's fixed transform, in every animation", "[tvanim][v12]") {
    wem::Document document = Convert();
    DropBlock(document);
    Tile(InputOf(document, wem::ProfileId::Wc3Classic, 0), 2.0f, 2.0f);
    Fixture f(std::move(document));
    const u32 stand = ClipNamed(f.Doc(), "Stand");
    const u32 walk = ClipNamed(f.Doc(), "Walk");

    // With no texture animation at all the layer still shows its tiling.
    const edit::TvValues bare = f.Sample(f.Subject(), stand, 0);
    CHECK(bare.scale.x == Approx(2.0f));
    CHECK(bare.translation.x == Approx(0.25f));

    const edit::TvSubject subject = f.Added();
    for (const u32 clip : {stand, walk}) {
        const edit::TvValues rest = f.Sample(subject, clip, 300);
        CHECK(rest.scale.x == Approx(2.0f));
        CHECK(rest.scale.y == Approx(2.0f));
        CHECK(rest.translation.x == Approx(0.25f));
        CHECK(rest.translation.y == Approx(0.25f));
        CHECK(rest.angle == Approx(0.0f).margin(1e-6f));
    }
    // The matrix of the rest is the fixed transform itself.
    CHECK(Apply(f.game.matrix(f.Sample(subject, stand, 0)), Vector2f{0.3f, 0.7f}).x == Approx(0.6f));
    CHECK(Apply(f.game.matrix(f.Sample(subject, stand, 0)), Vector2f{0.3f, 0.7f}).y == Approx(1.4f));

    // The first key, in Stand: no other animation is written...
    const wem::Clip walkBefore = f.Doc().clips[walk];
    REQUIRE(f.Drag(subject, stand, 500, edit::TvTool::Move, Vector2f{1.0f, 0.0f}, 0.0f, f.game.centre()));
    CHECK(wem::SameReflected(walkBefore, f.Doc().clips[walk]));
    // ...the key at 0 holds the fixed value, not the identity...
    CHECK(f.Sample(f.Subject(), stand, 0).translation.x == Approx(0.25f));
    // ...and Walk, and an animation made afterwards, still show the tiling.
    edit::NewClip spec;
    spec.name = "Attack";
    spec.duration = 0.8f;
    REQUIRE(f.session.Commit(edit::AddClip(f.Doc(), 0, spec)));
    const u32 attack = ClipNamed(f.Doc(), "Attack");
    for (const u32 clip : {walk, attack}) {
        const edit::TvValues rest = f.Sample(f.Subject(), clip, 100);
        CHECK(rest.translation.x == Approx(0.25f));
        CHECK(rest.scale.x == Approx(2.0f));
    }

    // And so does the file: the keyed track holds the fixed value at the
    // start of each sequence that does not key it, and the tiling rides a
    // global sequence.
    const mdx::Model file = f.Export();
    REQUIRE(file.sequences.size() == 3u);
    const mdx::TextureAnimation* animation = TextureAnimationOf(file);
    REQUIRE(animation != nullptr);
    for (const usize sequence : {usize{1}, usize{2}}) {
        const Vector3f* held = KeyAt(animation->translationTracks, file.sequences[sequence].intervalStart);
        REQUIRE(held != nullptr);
        CHECK(held->x == Approx(0.25f));
        CHECK(held->y == Approx(0.25f));
    }
    REQUIRE(animation->scalingTracks.isUsed);
    CHECK(animation->scalingTracks.globalSequenceId != kNoGlobalSequence);
    CHECK(animation->scalingTracks.keys_data[0].x == Approx(2.0f));
}

// ============================================================================
// V13: Convert to Keys
// ============================================================================

TEST_CASE("Convert to Keys leaves the file as it was, and is one undo step", "[tvanim][v13]") {
    wem::Document document = Convert();
    DropBlock(document);
    Tile(InputOf(document, wem::ProfileId::Wc3Classic, 0), 2.0f, 1.0f);
    Fixture f(std::move(document));
    f.Added();
    // Half a tile a second along U, half a turn a second, and a scale rate,
    // which no key can say.
    wem::UvAnimationFeature rate;
    rate.scrollRate = Vector2f{0.5f, 0.0f};
    rate.rotateRate = kPi;
    rate.scaleRate = Vector2f{0.1f, 0.0f};
    f.Doc().models[0].setFor(wem::ProfileId::Wc3Classic)->materials[0].InitCommon().features[0].payload = rate;

    const edit::TvSubject subject = f.Subject();
    REQUIRE(subject.rateScroll);
    REQUIRE(subject.rateTurn);
    REQUIRE(subject.rateScale);
    // Until it is converted, the tracks a rate drives are not keyed.
    const u32 stand = ClipNamed(f.Doc(), "Stand");
    CHECK(edit::CanTvGesture(f.Doc(), 0, subject, stand, edit::TvBit(TvTrack::Translation)).why ==
          edit::TvGate::Why::Rate);
    CHECK(edit::CanTvGesture(f.Doc(), 0, subject, stand, edit::TvBit(TvTrack::Scale)).ok());

    const mdx::Model fileBefore = f.Export();
    const mdx::TextureAnimation* was = TextureAnimationOf(fileBefore);
    REQUIRE(was != nullptr);
    REQUIRE(was->translationTracks.globalSequenceId < fileBefore.globalSequences.size());

    const wem::Document before = f.Doc();
    const usize clips = f.Doc().clips.size();
    REQUIRE(edit::CommitTvConvert(f.session, f.game, subject, "Convert Texture Animation to Keys"));
    const edit::TvSubject converted = f.Subject();
    CHECK_FALSE(converted.AnyRate());
    // A loop of the scroll's period was made for the keys.
    REQUIRE(f.Doc().clips.size() == clips + 1);
    CHECK(edit::IsGlobalLoop(f.Doc().clips.back()));
    CHECK(edit::ClipMs(f.Doc().clips.back()) == 2000u);

    const mdx::Model fileAfter = f.Export();
    const mdx::TextureAnimation* now = TextureAnimationOf(fileAfter);
    REQUIRE(now != nullptr);
    const auto sameTrack = [&](const auto& a, const auto& b, const char* name) {
        CAPTURE(name);
        REQUIRE(a.isUsed == b.isUsed);
        if (!a.isUsed)
            return;
        CHECK(a.interpolationType == b.interpolationType);
        CHECK(a.timestamps == b.timestamps);
        REQUIRE((a.globalSequenceId < fileBefore.globalSequences.size()) ==
                (b.globalSequenceId < fileAfter.globalSequences.size()));
        if (a.globalSequenceId < fileBefore.globalSequences.size())
            CHECK(fileBefore.globalSequences[a.globalSequenceId] == fileAfter.globalSequences[b.globalSequenceId]);
        REQUIRE(a.keys_data.size() == b.keys_data.size());
        for (usize k = 0; k < a.keys_data.size(); ++k) {
            CHECK(a.keys_data[k].x == Approx(b.keys_data[k].x).margin(1e-5f));
            CHECK(a.keys_data[k].y == Approx(b.keys_data[k].y).margin(1e-5f));
            CHECK(a.keys_data[k].z == Approx(b.keys_data[k].z).margin(1e-5f));
        }
    };
    sameTrack(was->translationTracks, now->translationTracks, "translation");
    sameTrack(was->scalingTracks, now->scalingTracks, "scale");
    sameTrack(was->rotationTracks, now->rotationTracks, "rotation");
    for (usize k = 0; k < was->rotationTracks.keys_data.size() && k < now->rotationTracks.keys_data.size(); ++k)
        CHECK(was->rotationTracks.keys_data[k].w == Approx(now->rotationTracks.keys_data[k].w).margin(1e-5f));

    // From here it is an ordinary keyed texture animation.
    CHECK(edit::CanTvGesture(f.Doc(), 0, converted, static_cast<u32>(f.Doc().clips.size() - 1),
                             edit::TvBit(TvTrack::Translation))
              .ok());

    REQUIRE(f.session.Undo());
    CHECK(wem::SameReflected(before, f.Doc()));
    REQUIRE(f.session.Redo());
    CHECK_FALSE(f.Subject().AnyRate());

    // A second layer scrolling at the same rate shares the loop the model has.
    SECTION("a loop of that length is used again") {
        const usize loops = f.Doc().clips.size();
        f.Doc().models[0].setFor(wem::ProfileId::Wc3Classic)->materials[0].InitCommon().features[0].payload = [] {
            wem::UvAnimationFeature again;
            again.rotateRate = kPi;
            return again;
        }();
        // The rotation is keyed already, so its rate has nothing left to say.
        REQUIRE(edit::CommitTvConvert(f.session, f.game, f.Subject(), "Convert"));
        CHECK(f.Doc().clips.size() == loops);
        CHECK_FALSE(f.Subject().AnyRate());
    }
}

// ============================================================================
// V15: a material with no block
// ============================================================================

TEST_CASE("a Reforged derive lists one layer, and Add lands on its base colour", "[tvanim][v15]") {
    wem::Document document = Convert();
    wem::RetargetOptions options;
    options.keepSharedNative = false;
    REQUIRE(wem::DeriveProfile(document, wem::ProfileId::Wc3Classic, wem::ProfileId::Wc3Reforged, options).ok);
    {
        wem::ProfileMaterialSet* set = document.models[0].setFor(wem::ProfileId::Wc3Reforged);
        REQUIRE(set != nullptr);
        REQUIRE_FALSE(set->materials[0].hasNative());
        wem::PbrDeferredBody* body = set->materials[0].InitCommon().pbr();
        REQUIRE(body != nullptr);
        wem::TextureInput glow;
        glow.texture = 1;
        Tile(glow, 3.0f, 3.0f);
        body->set(wem::PbrSlot::Emissive, glow);
    }
    Fixture f(std::move(document), wem::ProfileId::Wc3Reforged);
    const wem::PbrDeferredBody* body =
        f.Doc().models[0].setFor(wem::ProfileId::Wc3Reforged)->materials[0].Common().pbr();
    REQUIRE(body->slots.size() >= 2u);
    REQUIRE(body->slots[0].first == wem::PbrSlot::BaseColor);

    // Two maps, one HD layer: the base colour stands for it, and the window is
    // told that another map has a transform the game will not play.
    const std::vector<edit::TvLayer> layers = f.game.layers(f.Doc(), 0, wem::ProfileId::Wc3Reforged, 0);
    REQUIRE(layers.size() == 1u);
    CHECK(layers[0].layer == 0u);
    CHECK(layers[0].ordinal == 0u);
    CHECK(layers[0].refusal == edit::TvRefusal::None);
    CHECK(layers[0].otherMap);
    // The other map is not offered.
    CHECK(f.Subject(1).refusal == edit::TvRefusal::OtherMap);

    const edit::TvSubject subject = f.Added(0);
    CHECK(subject.texture == 0u);
    CHECK(subject.uvSet == std::optional<u32>(0u));
    CHECK(subject.meshes == std::vector<u32>{0u});
    const u32 stand = ClipNamed(f.Doc(), "Stand");
    REQUIRE(f.Drag(subject, stand, 500, edit::TvTool::Move, Vector2f{0.5f, 0.0f}, 0.0f, f.game.centre()));

    const mdx::Model file = f.Export();
    REQUIRE(file.materials[0].layers.size() == 1u);
    const mdx::TextureAnimation* animation = TextureAnimationOf(file);
    REQUIRE(animation != nullptr);
    const Vector3f* key = KeyAt(animation->translationTracks, file.sequences[0].intervalStart + 500);
    REQUIRE(key != nullptr);
    CHECK(key->x == Approx(0.5f));
}

TEST_CASE("a layered material with no block lists its layers", "[tvanim][v15]") {
    mdx::Model model = MakeModel();
    mdx::Layer glow;
    glow.filterMode = mdx::Layer::FilterMode::Additive;
    glow.textureId = 1;
    glow.textureAnimationId = 0xFFFFFFFF;
    model.materials[0].layers.push_back(glow);
    wem::Document document = Convert(model);
    DropBlock(document);
    Fixture f(std::move(document));

    const std::vector<edit::TvLayer> layers = f.game.layers(f.Doc(), 0, wem::ProfileId::Wc3Classic, 0);
    REQUIRE(layers.size() == 2u);
    CHECK(layers[0].ordinal == 0u);
    CHECK(layers[1].ordinal == 1u);
    CHECK(layers[1].layer == 1u);

    const edit::TvSubject subject = f.Added(1);
    CHECK(subject.texture == 1u);
    CHECK(subject.layer == 1u);
    REQUIRE(f.Drag(subject, ClipNamed(f.Doc(), "Stand"), 500, edit::TvTool::Move, Vector2f{0.5f, 0.0f}, 0.0f,
                   f.game.centre()));
    const mdx::Model file = f.Export();
    CHECK(TextureAnimationOf(file, 0) == nullptr);
    CHECK(TextureAnimationOf(file, 1) != nullptr);
}

TEST_CASE("a layer of a material with a block is offered as the block has it", "[tvanim][v15]") {
    Fixture f;
    const std::vector<edit::TvLayer> layers = f.game.layers(f.Doc(), 0, wem::ProfileId::Wc3Classic, 0);
    REQUIRE(layers.size() == 1u);
    const edit::TvSubject subject = f.Subject();
    REQUIRE(subject.Valid());
    CHECK_FALSE(subject.HasFeature());
    CHECK(subject.refusal == edit::TvRefusal::None);
    CHECK(subject.texture == 0u);
    CHECK(subject.wrapU);
    CHECK(subject.meshes == std::vector<u32>{0u});
    Vector2f low, high;
    edit::TvSetBounds(f.Doc(), 0, subject, low, high);
    CHECK(low.x == Approx(0.25f));
    CHECK(low.y == Approx(0.25f));
    CHECK(high.x == Approx(0.75f));
    CHECK(high.y == Approx(0.5f));
    // An ordinal past the material resolves to nothing.
    CHECK_FALSE(f.Subject(5).Valid());
}

// ============================================================================
// V16: a track typed another game's way
// ============================================================================

namespace {

/// A `UvAnimation` feature on ordinal 0 whose three tracks are keyed in Stand
/// the way an `.m3` layer keys them: a two-float offset, a three-float euler
/// angle, a two-float tiling.
wem::Document StarCraftTyped() {
    wem::Document document = Convert();
    DropBlock(document);
    wem::Model& model = document.models[0];
    wem::CommonMaterial& common = model.setFor(wem::ProfileId::Wc3Classic)->materials[0].InitCommon();
    wem::MaterialFeature feature;
    feature.id = wem::NextFeatureId(common.features);
    feature.layer = 0;
    feature.payload = wem::UvAnimationFeature{};
    common.features.push_back(feature);

    const auto key = [&](wem::Channel kind, wem::geom::AttrType type, std::vector<f32> times, std::vector<f32> values) {
        wem::AnimChannel channel;
        channel.id = (std::max)(1u, model.animChannels.nextFreeId());
        channel.target.kind = wem::TrackTarget::Kind::MaterialFeature;
        channel.target.material.profile = wem::ProfileId::Wc3Classic;
        channel.target.material.slot = 0;
        channel.target.sub = feature.id;
        channel.target.channel = kind;
        channel.valueType = type;
        model.animChannels.add(channel);
        wem::SubTrack track;
        track.channel = channel.id;
        track.interp = wem::Interpolation::Linear;
        track.times = std::move(times);
        track.values.resize(values.size() * sizeof(f32));
        std::memcpy(track.values.data(), values.data(), track.values.size());
        document.clips[0].containers[0].subTracks.push_back(std::move(track));
    };
    key(wem::Channel::UvTranslate, wem::geom::AttrType::F32x2, {0.0f, 1.0f}, {0.0f, 0.0f, -1.0f, 0.5f});
    key(wem::Channel::UvRotate, wem::geom::AttrType::F32x3, {0.0f, 1.0f}, {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.5707963f});
    key(wem::Channel::UvScale, wem::geom::AttrType::F32x2, {0.0f}, {2.0f, 3.0f});
    return document;
}

} // namespace

TEST_CASE("another game's track is read as the export reads it", "[tvanim][v16]") {
    Fixture f(StarCraftTyped());
    const edit::TvSubject subject = f.Subject();
    REQUIRE(subject.HasFeature());
    // The rows are typed as their channels are, not as MDX would type them.
    CHECK(subject.rows[0].type == wem::geom::AttrType::F32x2);
    CHECK(subject.rows[1].type == wem::geom::AttrType::F32x3);
    CHECK(subject.rows[2].type == wem::geom::AttrType::F32x2);
    // Such a track holds no tangents.
    CHECK_FALSE(f.game.smooth(TvTrack::Translation, subject.rows[0].type));
    CHECK(f.game.smooth(TvTrack::Translation, wem::geom::AttrType::F32x3));

    const mdx::Model file = f.Export();
    const mdx::TextureAnimation* animation = TextureAnimationOf(file);
    REQUIRE(animation != nullptr);
    const u32 stand = ClipNamed(f.Doc(), "Stand");
    for (const u32 ms : {0u, 1000u}) {
        const edit::TvValues values = f.Sample(subject, stand, ms);
        // Stand is the first sequence; the file's timeline need not start at 0.
        const u32 at = file.sequences[0].intervalStart + ms;
        const Vector3f* t = KeyAt(animation->translationTracks, at);
        const Quaternion* r = KeyAt(animation->rotationTracks, at);
        CAPTURE(ms, animation->translationTracks.timestamps, animation->rotationTracks.timestamps);
        REQUIRE(t != nullptr);
        REQUIRE(r != nullptr);
        CHECK(values.translation.x == Approx(t->x));
        CHECK(values.translation.y == Approx(t->y));
        CHECK(values.angle == Approx(2.0f * std::atan2(r->z, r->w)).margin(1e-5f));
        CHECK(values.scale.x == Approx(animation->scalingTracks.keys_data[0].x));
        CHECK(values.scale.y == Approx(animation->scalingTracks.keys_data[0].y));
    }
    // A whole turn between two keys plays as one on a number, so nothing is
    // cut: the rule is the quaternion's.
    CHECK(f.game.turnSpans(subject.rows[1].type, Degrees(400.0f)) == 1u);
    CHECK(f.game.turnSpans(wem::geom::AttrType::Quat, Degrees(400.0f)) == 4u);
}

TEST_CASE("a key the tool writes leaves another game's track in its own type", "[tvanim][v16]") {
    Fixture f(StarCraftTyped());
    const edit::TvSubject subject = f.Subject();
    const u32 stand = ClipNamed(f.Doc(), "Stand");
    const wem::Document before = f.Doc();
    const Vector2f centre = f.game.centre();

    const edit::TvValues was = f.Sample(subject, stand, 500);
    REQUIRE(f.Drag(subject, stand, 500, edit::TvTool::Move, Vector2f{0.3f, -0.1f}, 0.0f, centre));
    REQUIRE(f.Drag(subject, stand, 500, edit::TvTool::Rotate, {}, Degrees(400.0f), centre));
    REQUIRE(f.Drag(subject, stand, 500, edit::TvTool::Scale, Vector2f{2.0f, 0.5f}, 0.0f, centre));

    // The channels are the ones that were there, typed as they were.
    const wem::Model& model = f.Doc().models[0];
    REQUIRE(model.animChannels.channels.size() == before.models[0].animChannels.channels.size());
    for (usize c = 0; c < model.animChannels.channels.size(); ++c)
        CHECK(model.animChannels.channels[c].valueType == before.models[0].animChannels.channels[c].valueType);

    // What it wrote is what the solve gave: the set moved by the drag, turned
    // 400 degrees with no key between, and scaled.
    const edit::TvValues now = f.Sample(subject, stand, 500);
    const Vector2f step = f.game.move(was, Vector2f{0.3f, -0.1f}).translation;
    CHECK(now.translation.x == Approx(step.x).margin(1e-5f));
    CHECK(now.translation.y == Approx(step.y).margin(1e-5f));
    CHECK(now.angle == Approx(was.angle + Degrees(400.0f)).margin(1e-4f));
    CHECK(now.scale.x == Approx(was.scale.x * 2.0f));
    CHECK(now.scale.y == Approx(was.scale.y * 0.5f));
    CHECK(f.KeysIn(subject, TvTrack::Rotation, stand) == 3u);

    // And the file plays the solved values.
    const mdx::Model file = f.Export();
    const mdx::TextureAnimation* animation = TextureAnimationOf(file);
    REQUIRE(animation != nullptr);
    // The edited animation left its imported window, so the file places it anew.
    const u32 at = file.sequences[0].intervalStart + 500;
    const Vector3f* t = KeyAt(animation->translationTracks, at);
    const Vector3f* s = KeyAt(animation->scalingTracks, at);
    REQUIRE(t != nullptr);
    REQUIRE(s != nullptr);
    CHECK(t->x == Approx(now.translation.x).margin(1e-5f));
    CHECK(t->y == Approx(now.translation.y).margin(1e-5f));
    CHECK(s->x == Approx(now.scale.x));
    CHECK(s->y == Approx(now.scale.y));

    // No other key of the document changed: the keys that were there are
    // there, byte for byte, beside the new ones.
    for (const wem::AnimChannel& channel : model.animChannels.channels) {
        const wem::SubTrack* old = edit::FindSubTrack(before.clips[stand], channel.id);
        const wem::SubTrack* kept = edit::FindSubTrack(f.Doc().clips[stand], channel.id);
        if (!old)
            continue;
        REQUIRE(kept != nullptr);
        const usize size = wem::geom::AttrTypeSize(channel.valueType);
        for (usize k = 0; k < old->times.size(); ++k) {
            usize at = kept->times.size();
            for (usize j = 0; j < kept->times.size(); ++j)
                if (edit::Milliseconds(kept->times[j]) == edit::Milliseconds(old->times[k]))
                    at = j;
            REQUIRE(at < kept->times.size());
            CHECK(std::memcmp(old->values.data() + k * size, kept->values.data() + at * size, size) == 0);
        }
    }
    for (u32 c = 0; c < before.clips.size(); ++c)
        if (c != stand)
            CHECK(wem::SameReflected(before.clips[c], f.Doc().clips[c]));
}

TEST_CASE("F2: a row typed for MDX writes nothing into a two-float track", "[tvanim][f2]") {
    // The Curve Editor's rows are typed for MDX by declaration, so a key of a
    // row's type is three floats where the channel holds two. It is refused,
    // not written past the key.
    Fixture f(StarCraftTyped());
    const edit::TvSubject subject = f.Subject();
    const u32 stand = ClipNamed(f.Doc(), "Stand");
    const wem::AnimChannel* channel = f.Channel(subject, TvTrack::Translation);
    REQUIRE(channel != nullptr);
    const wem::SubTrack tracked = *edit::FindSubTrack(f.Doc().clips[stand], channel->id);

    const Vector3f asMdx{0.5f, 0.5f, 0.0f};
    std::vector<u8> bytes(sizeof(asMdx));
    std::memcpy(bytes.data(), &asMdx, sizeof(asMdx));
    edit::WriteTrackKey(f.Doc(), 0, stand, subject.rows[0].target, wem::geom::AttrType::F32x3, 500, bytes, bytes);
    const wem::SubTrack* after = edit::FindSubTrack(f.Doc().clips[stand], channel->id);
    REQUIRE(after != nullptr);
    CHECK(after->times == tracked.times);
    CHECK(after->values == tracked.values);

    // In the channel's own type it lands.
    const Vector2f offset{0.5f, 0.5f};
    std::vector<u8> own(sizeof(offset));
    std::memcpy(own.data(), &offset, sizeof(offset));
    edit::WriteTrackKey(f.Doc(), 0, stand, subject.rows[0].target, channel->valueType, 500, own, own);
    after = edit::FindSubTrack(f.Doc().clips[stand], channel->id);
    REQUIRE(after != nullptr);
    CHECK(after->times.size() == tracked.times.size() + 1);
    CHECK(after->values.size() == after->times.size() * sizeof(Vector2f));
}

// ============================================================================
// O4: a Generic session
// ============================================================================

TEST_CASE("a texture animation added in a Generic session reaches the file it is drawn as", "[tvanim][o4]") {
    // The set edited is Generic and the file drawn is its Reforged derive, made
    // on a copy when the actor is built.
    wem::Document document = Convert();
    REQUIRE(wem::DeriveProfile(document, wem::ProfileId::Wc3Classic, wem::ProfileId::Generic).ok);
    REQUIRE(document.models[0].setFor(wem::ProfileId::Generic) != nullptr);
    Fixture f(std::move(document), wem::ProfileId::Generic);

    const std::vector<edit::TvLayer> layers = f.game.layers(f.Doc(), 0, wem::ProfileId::Generic, 0);
    REQUIRE(layers.size() == 1u);
    const edit::TvSubject subject = f.Added(layers[0].ordinal);
    REQUIRE(subject.refusal == edit::TvRefusal::None);
    REQUIRE(f.Drag(subject, ClipNamed(f.Doc(), "Stand"), 500, edit::TvTool::Move, Vector2f{0.5f, 0.0f}, 0.0f,
                   f.game.centre()));

    wem::Document drawn = f.Doc();
    if (drawn.models[0].setFor(wem::ProfileId::Wc3Reforged) == nullptr)
        REQUIRE(wem::DeriveProfile(drawn, wem::ProfileId::Generic, wem::ProfileId::Wc3Reforged).ok);
    const wem::MdxConverter converter;
    const wem::Result<mdx::Model> file = converter.toMdx(drawn, wem::ProfileId::Wc3Reforged);
    REQUIRE(file.ok());
    const mdx::TextureAnimation* animation = TextureAnimationOf(*file.value);
    REQUIRE(animation != nullptr);
    REQUIRE(animation->translationTracks.isUsed);
    const Vector3f* key = KeyAt(animation->translationTracks, file.value->sequences[0].intervalStart + 500);
    REQUIRE(key != nullptr);
    CHECK(key->x == Approx(0.5f));
    // And the layer the window lists is the one the file numbers.
    CHECK(file.value->materials[0].layers.size() == 1u);
}

// ============================================================================
// Set Key
// ============================================================================

TEST_CASE("Set Key keys the three tracks where they stand", "[tvanim][setkey]") {
    Fixture f;
    const edit::TvSubject subject = f.Added();
    const u32 stand = ClipNamed(f.Doc(), "Stand");
    REQUIRE(f.Drag(subject, stand, 1000, edit::TvTool::Move, Vector2f{1.0f, 0.0f}, 0.0f, f.game.centre()));
    const edit::TvValues was = f.Sample(f.Subject(), stand, 500);
    const usize journal = f.session.JournalSize();
    REQUIRE(f.session.Commit(
        edit::SetTvKeys(f.Doc(), 0, f.game, f.Subject(), stand, f.At(stand, 500), 500, edit::kTrsAll)));
    CHECK(f.session.JournalSize() == journal + 1);
    // The picture is as it was, and the pose is held by a key on each track.
    const edit::TvSubject keyed = f.Subject();
    CHECK(f.Sample(keyed, stand, 500).translation.x == Approx(was.translation.x));
    CHECK(f.KeysIn(keyed, TvTrack::Translation, stand) == 3u);
    CHECK(f.KeysIn(keyed, TvTrack::Rotation, stand) == 2u);
    CHECK(f.KeysIn(keyed, TvTrack::Scale, stand) == 2u);
    // The filter narrows it.
    REQUIRE(f.session.Commit(edit::SetTvKeys(f.Doc(), 0, f.game, keyed, stand, f.At(stand, 750), 750,
                                             edit::TvBit(TvTrack::Rotation))));
    CHECK(f.KeysIn(keyed, TvTrack::Rotation, stand) == 3u);
    CHECK(f.KeysIn(keyed, TvTrack::Translation, stand) == 3u);
}

// ============================================================================
// The track bar's subject (§6.3)
// ============================================================================

TEST_CASE("the track bar shows a layer's three tracks, and hands itself back", "[tvanim][subject]") {
    Fixture f;
    const edit::TvSubject added = f.Added();
    const u32 stand = ClipNamed(f.Doc(), "Stand");
    REQUIRE(f.Drag(added, stand, 500, edit::TvTool::Move, Vector2f{0.5f, 0.0f}, 0.0f, f.game.centre()));
    REQUIRE(f.Drag(added, stand, 750, edit::TvTool::Rotate, {}, Degrees(45.0f), f.game.centre()));
    const edit::TvSubject subject = f.Subject();
    const wem::ProfileId profile = f.session.Profile();
    edit::TimelineState& timeline = f.session.Timeline();
    timeline.clip = stand;

    // The nodes have the bar until the window takes it, and a key selection
    // made on one subject is not the other's.
    CHECK(edit::TvLanesOf(f.Doc(), 0, profile, timeline).empty());
    timeline.keys = {{7u, 0u}};
    edit::TakeTrackBar(timeline, subject);
    CHECK(timeline.keys.empty());
    const std::vector<edit::TrackLane> lanes = edit::TvLanesOf(f.Doc(), 0, profile, timeline);
    REQUIRE(lanes.size() == 3u);
    CHECK(edit::TvSubjectOf(f.Doc(), 0, f.game, profile, timeline).feature == subject.feature);

    // A column per key time, in the lane of each track keyed there.
    const auto timesOf = [&](TvTrack track) {
        std::vector<u32> times;
        const wem::SubTrack* keys = edit::FindSubTrack(f.Doc().clips[stand], f.Channel(subject, track)->id);
        REQUIRE(keys != nullptr);
        for (const f32 t : keys->times)
            times.push_back(static_cast<u32>(std::lround(t * 1000.0f)));
        return times;
    };
    const std::vector<u32> moved = timesOf(TvTrack::Translation);
    const std::vector<u32> turned = timesOf(TvTrack::Rotation);
    const std::vector<edit::TrackColumn> columns = edit::BuildLaneColumns(f.Doc(), 0, stand, lanes, edit::kTrsAll);
    REQUIRE_FALSE(columns.empty());
    bool at500 = false;
    bool at750 = false;
    for (const edit::TrackColumn& column : columns) {
        const bool t = std::find(moved.begin(), moved.end(), column.ms) != moved.end();
        const bool r = std::find(turned.begin(), turned.end(), column.ms) != turned.end();
        CHECK(((column.kinds & edit::kTrsTranslation) != 0) == t);
        CHECK(((column.kinds & edit::kTrsRotation) != 0) == r);
        CHECK(column.holders.empty());
        at500 = at500 || (column.ms == 500 && column.kinds == edit::kTrsTranslation);
        at750 = at750 || (column.ms == 750 && column.kinds == edit::kTrsRotation);
    }
    CHECK(at500);
    CHECK(at750);
    // The filter hides a lane, and the columns only it held.
    for (const edit::TrackColumn& column :
         edit::BuildLaneColumns(f.Doc(), 0, stand, lanes, edit::kTrsRotation)) {
        CHECK(column.kinds == edit::kTrsRotation);
        CHECK(column.ms != 500u);
    }
    // The node subject lists none of them.
    const std::vector<u32> everyNode = {0u, 1u};
    for (const edit::TrackColumn& column : edit::BuildTrackColumns(f.Doc(), 0, stand, everyNode, edit::kTrsAll))
        CHECK_FALSE(column.holders.empty());

    // The keys of a column, and what a narrower filter leaves selected.
    const u32 ms = 500;
    timeline.keys = edit::LaneKeysAt(f.Doc(), 0, stand, lanes, edit::kTrsAll, std::span<const u32>(&ms, 1));
    REQUIRE(timeline.keys.size() == 1u);
    CHECK(timeline.keys[0].channel == f.Channel(subject, TvTrack::Translation)->id);
    edit::PruneLaneKeys(f.Doc(), 0, stand, lanes, edit::kTrsAll, timeline.keys);
    CHECK(timeline.keys.size() == 1u);
    edit::PruneLaneKeys(f.Doc(), 0, stand, lanes, edit::kTrsRotation, timeline.keys);
    CHECK(timeline.keys.empty());

    // Remove takes the subject away, and the bar is the nodes' again; Undo
    // brings the feature back and leaves the bar where it is.
    timeline.keys = edit::LaneKeysAt(f.Doc(), 0, stand, lanes, edit::kTrsAll, std::span<const u32>(&ms, 1));
    REQUIRE(edit::CommitTvRemove(f.session, subject, "Remove Texture Animation"));
    CHECK(f.session.Timeline().subject == edit::TimelineSubject::Nodes);
    CHECK(f.session.Timeline().keys.empty());
    CHECK(edit::TvLanesOf(f.Doc(), 0, profile, f.session.Timeline()).empty());
    REQUIRE(f.session.Undo());
    CHECK(f.session.Timeline().subject == edit::TimelineSubject::Nodes);
    edit::TakeTrackBar(f.session.Timeline(), f.Subject());
    CHECK(edit::TvLanesOf(f.Doc(), 0, profile, f.session.Timeline()).size() == 3u);
    edit::GiveTrackBarBack(f.session.Timeline());
    CHECK(edit::TvLanesOf(f.Doc(), 0, profile, f.session.Timeline()).empty());
}

// ============================================================================
// V7: the view under a drag, device-free
// ============================================================================

TEST_CASE("a layer's override is the matrix the rebuild would upload", "[tvanim][v7]") {
    // While a drag is held the host hands the actor the flat affine of the
    // values the document holds (`Actor::layerUvOverrides`); after the rebuild
    // the actor plays the same values off the file's own track. Every pass
    // asks `LayerTexMatrix`, so the two have to agree there.
    const edit::TvGame& game = *edit::TvGameOf(wem::ProfileId::Wc3Classic);
    const edit::TvValues values{{0.3f, -0.2f}, 0.7f, {2.0f, 3.0f}};
    renderer::model::Actor actor;
    renderer::render_detail::RenderableView view;
    view.model = &actor.render;
    view.texAnimPalette = &actor.render.texAnimPalette;

    // The rebuilt actor: the adapter's matrix of the three values, in the palette.
    const renderer::bls::ShaderTexMtx built = renderer::bls::ComposeTexAnimMatrix(
        mdx_uv::TurnAboutZ(values.angle), Vector3f{values.scale.x, values.scale.y, 1.0f},
        Vector3f{values.translation.x, values.translation.y, 0.0f});
    renderer::model::RenderModel::TexAnimPaletteEntry entry;
    for (int k = 0; k < 4; ++k) {
        entry.row0[k] = (&built.rows[0].x)[k];
        entry.row1[k] = (&built.rows[1].x)[k];
    }
    actor.render.texAnimPalette.push_back(entry);
    const renderer::bls::ShaderTexMtx played = renderer::render_detail::LayerTexMatrix(view, 3, 1, 0);
    CHECK(std::memcmp(&played, &built, sizeof(built)) == 0);

    // The same layer under the drag, before the file names a texture
    // animation on it at all.
    const wem::Matrix3x2f matrix = game.matrix(values);
    renderer::model::LayerUvOverride held;
    held.materialId = 3;
    held.layerIndex = 1;
    for (int c = 0; c < 3; ++c) {
        held.row0[c] = matrix.m[0][c];
        held.row1[c] = matrix.m[1][c];
    }
    actor.layerUvOverrides = {held};
    actor.render.ApplyLayerUvOverrides(actor.layerUvOverrides);
    const renderer::bls::ShaderTexMtx dragged = renderer::render_detail::LayerTexMatrix(view, 3, 1, -1);
    for (int r = 0; r < 2; ++r) {
        CHECK(dragged.rows[r].x == Approx(built.rows[r].x).margin(1e-5f));
        CHECK(dragged.rows[r].y == Approx(built.rows[r].y).margin(1e-5f));
        CHECK(dragged.rows[r].z == 0.0f);
        CHECK(dragged.rows[r].w == Approx(built.rows[r].w).margin(1e-5f));
    }
    // It names one layer: its neighbour and another material read as before.
    const renderer::bls::ShaderTexMtx identity = renderer::bls::IdentityTexMtx();
    const renderer::bls::ShaderTexMtx neighbour = renderer::render_detail::LayerTexMatrix(view, 3, 0, -1);
    const renderer::bls::ShaderTexMtx other = renderer::render_detail::LayerTexMatrix(view, 2, 1, 0);
    CHECK(std::memcmp(&neighbour, &identity, sizeof(identity)) == 0);
    CHECK(std::memcmp(&other, &built, sizeof(built)) == 0);

    // With none, a layer reads bit for bit what it read before there were any.
    actor.layerUvOverrides.clear();
    actor.render.ApplyLayerUvOverrides(actor.layerUvOverrides);
    const renderer::bls::ShaderTexMtx bare = renderer::render_detail::LayerTexMatrix(view, 3, 1, -1);
    const renderer::bls::ShaderTexMtx again = renderer::render_detail::LayerTexMatrix(view, 3, 1, 0);
    CHECK(std::memcmp(&bare, &identity, sizeof(identity)) == 0);
    CHECK(std::memcmp(&again, &built, sizeof(built)) == 0);
}

// ============================================================================
// A2 and A4 — keys, and what each tool writes (EDIT_MODE_ANIMATIONS_DESIGN.md
// §3, §5, §14).
//
// A2, the keys: where a key lands, what a first key brings with it, what a new
// channel and a new sub-track are made as; moving, copying and erasing them,
// with the key selection following a move there and back. And the
// controllers: each conversion of §3.6 with the curve it promises, TCB's
// tangents, and the refusals. Every one of them undoes and redoes to the byte
// through the session's journal.
//
// A4, the tools: Move, Rotate and Scale each write ONE channel, and the node
// ends up exactly where the gizmo put it — under a turned, scaled parent and
// under every don't-inherit flag, where a solve that assumed one matrix for
// both terms would be off. Read back through the host sampler, which A1 holds
// to the renderer.
//
// Device-free.
// ============================================================================

#include "edit/auto_ik.h"
#include "edit/dope_rows.h"
#include "edit/ghost_outline.h"
#include "edit/ik_goals.h"
#include "edit/ik_hold.h"
#include "edit/pose_stage_edits.h"
#include "io/file_content_provider.h"
#include "edit/anim_pose.h"
#include "edit/anim_tween.h"
#include "edit/anim_curves.h"
#include "edit/anim_edits.h"
#include "edit/anim_sample.h"
#include "edit/edit_session.h"
#include "edit/foot_pivots.h"
#include "edit/pose_library.h"
#include "edit/repose_edits.h"
#include "edit/repose_ik.h"
#include "edit/rig_edits.h"
#include "edit/timeline_state.h"
#include "edit/twist_shares.h"

#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/anim/animator.h>
#include <whiteout/models/wem/anim/pose_stage.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/reflect_bytes.h>
#include <whiteout/models/wem/rigging/followers.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <span>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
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

mdx::Node MakeNode(const std::string& name, u32 objectId, u32 parent, u32 flags = 0) {
    mdx::Node node;
    node.name = name;
    node.objectId = objectId;
    node.parentId = parent;
    node.flags = static_cast<mdx::Node::NodeFlag>(flags);
    return node;
}

/// Stand [0,1000] and Walk [2000,3000]. A root turned and uniformly scaled
/// through both; under it a plain child, one child per don't-inherit flag, and
/// a grandchild. The children key their own motion in Walk only, with Hermite
/// so an existing channel's controller is Hermite.
mdx::Model Rig() {
    mdx::Model model;
    model.version = 800;
    model.modelName = "a4";
    for (const auto& [name, start] : {std::pair{"Stand", 0u}, std::pair{"Walk", 2000u}}) {
        mdx::Sequence sequence;
        sequence.name = name;
        sequence.intervalStart = start;
        sequence.intervalEnd = start + 1000;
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
    mdx::Geoset geoset;
    geoset.lodName = "body";
    geoset.vertexPositions = {Vector3f{0, 0, 0}, Vector3f{1, 0, 0}, Vector3f{1, 1, 0}};
    geoset.vertexNormals = {Vector3f{0, 0, 1}, Vector3f{0, 0, 1}, Vector3f{0, 0, 1}};
    geoset.textureCoordinateSets.push_back({Vector2f{0, 0}, Vector2f{1, 0}, Vector2f{1, 1}});
    geoset.faces = {0, 1, 2};
    geoset.materialId = 0;
    model.geosets.push_back(geoset);

    using NF = mdx::Node::NodeFlag;
    mdx::Bone root;
    root.node = MakeNode("root", 0, mdx::Node::NO_PARENT);
    root.node.translationTracks = MakeTrack<Vector3f>(mdx::InterpolationType::Linear, {0, 1000, 2000, 3000},
                                                      {Vector3f{0, 0, 0}, Vector3f{5, 0, 2}, Vector3f{0, 3, 0},
                                                       Vector3f{-4, 1, 6}});
    const Quaternion a = Quaternion::from_axis_angle(Vector3f{0, 0, 1}, 0.6f);
    const Quaternion b = Quaternion::from_axis_angle(Vector3f{0.3f, 0.8f, 0.52f}.normalized(), 1.1f);
    root.node.rotationTracks =
        MakeTrack<Quaternion>(mdx::InterpolationType::Linear, {0, 1000, 2000, 3000}, {a, b, a, b});
    root.node.scalingTracks = MakeTrack<Vector3f>(mdx::InterpolationType::Linear, {0, 3000},
                                                  {Vector3f{1.5f, 1.5f, 1.5f}, Vector3f{1.2f, 1.2f, 1.2f}});
    model.bones.push_back(root);
    const std::vector<std::pair<const char*, u32>> children = {
        {"plain", 0u},
        {"no_t", static_cast<u32>(NF::DontInheritTranslation)},
        {"no_r", static_cast<u32>(NF::DontInheritRotation)},
        {"no_s", static_cast<u32>(NF::DontInheritScaling)},
    };
    u32 id = 1;
    for (const auto& [name, flags] : children) {
        mdx::Bone bone;
        bone.node = MakeNode(name, id, 0, flags);
        bone.node.translationTracks = MakeTrack<Vector3f>(
            mdx::InterpolationType::Hermite, {2000, 2600, 3000},
            {Vector3f{0, 0, 0}, Vector3f{1, 0, 0}, Vector3f{1, 0, 0}, Vector3f{2, 1, 0}, Vector3f{0, 1, 0},
             Vector3f{0, 1, 0}, Vector3f{0, 0, 3}, Vector3f{0, 0, 1}, Vector3f{0, 0, 1}});
        model.bones.push_back(bone);
        ++id;
    }
    mdx::Bone grandchild;
    grandchild.node = MakeNode("grandchild", id, 1);
    model.bones.push_back(grandchild);
    model.pivotPoints = {Vector3f{1, 2, 3}, Vector3f{10, 0, 20}, Vector3f{-6, 4, 30},
                         Vector3f{0, 9, 25}, Vector3f{3, -7, 28}, Vector3f{12, 1, 40}};
    return model;
}

/// `Rig()` imported, under @p starcraft as a StarCraft II document: its
/// profile, and clips read as the game reads them. They play once, so a key on
/// a clip's end is read there and not as the wrap to its first.
edit::EditSession Session(bool starcraft = false) {
    wem::MdxConverter converter;
    wem::Result<wem::Document> result = converter.fromMdx(Rig());
    REQUIRE(result.ok());
    if (!starcraft)
        return edit::EditSession(std::move(*result.value), wem::ProfileId::Wc3Classic);
    wem::Document document = std::move(*result.value);
    document.declare(wem::ProfileId::Sc2);
    document.defaultProfile = wem::ProfileId::Sc2;
    for (wem::Clip& clip : document.clips) {
        clip.readRule = wem::ReadRule::Sc2;
        clip.looping = false;
    }
    return edit::EditSession(std::move(document), wem::ProfileId::Sc2);
}

u32 ClipNamed(const wem::Document& document, const std::string& name) {
    for (u32 c = 0; c < document.clips.size(); ++c)
        if (document.clips[c].name == name)
            return c;
    return wem::kInvalidIndex;
}

u32 NodeNamed(const wem::Document& document, const std::string& name) {
    const wem::NodeTree& tree = document.models[0].nodes;
    for (u32 n = 0; n < tree.size(); ++n)
        if (tree.nodes[n].name == name)
            return n;
    return wem::kInvalidNode;
}

const wem::SubTrack* TrackOf(const wem::Document& document, u32 clip, u32 node, u8 kind) {
    const wem::AnimChannel* channel = edit::TrsChannel(document.models[0], node, kind);
    return channel ? edit::FindSubTrack(document.clips[clip], channel->id) : nullptr;
}

template <class T>
std::vector<u8> Bytes(const T& value) {
    std::vector<u8> out(sizeof(T));
    std::memcpy(out.data(), &value, sizeof(T));
    return out;
}

/// Key @p key's value (@p slot 0), in-tangent (1) or out-tangent (2).
template <class T>
T ValueAt(const wem::SubTrack& track, usize key, usize slot = 0) {
    T value{};
    const usize stride = wem::ValuesPerKey(track.interp) * sizeof(T);
    std::memcpy(&value, track.values.data() + key * stride + slot * sizeof(T), sizeof(T));
    return value;
}

/// The same rotation within @p eps per component, either sign.
bool Close(const Quaternion& a, const Quaternion& b, f32 eps) {
    const f32 sign = a.dot(b) < 0.0f ? -1.0f : 1.0f;
    return std::abs(a.x - sign * b.x) <= eps && std::abs(a.y - sign * b.y) <= eps &&
           std::abs(a.z - sign * b.z) <= eps && std::abs(a.w - sign * b.w) <= eps;
}

bool Close(const Matrix44f& a, const Matrix44f& b, f32 eps) {
    for (i32 r = 0; r < 4; ++r)
        for (i32 c = 0; c < 4; ++c) {
            const f32 scale = std::max(1.0f, std::max(std::abs(a.data[r][c]), std::abs(b.data[r][c])));
            if (std::abs(a.data[r][c] - b.data[r][c]) > eps * scale)
                return false;
        }
    return true;
}

/// @p write run inside a capture, committed, undone and redone: the undo lands
/// on the document before it byte for byte, and the redo on the one after.
void Journalled(edit::EditSession& session, u32 clip, const std::function<void(wem::Document&)>& write) {
    const wem::Document before = session.Document();
    const edit::AnimCapture capture = edit::CaptureClips(session.Document(), 0, {clip});
    write(session.Document());
    const wem::Document after = session.Document();
    REQUIRE(session.Commit(edit::DiffClips(session.Document(), 0, capture)));
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), before));
    REQUIRE(session.Redo());
    CHECK(wem::SameReflected(session.Document(), after));
}

/// @p write's entry committed, undone and redone: the undo lands on the
/// document before it byte for byte, and the redo on the one after.
void Checked(edit::EditSession& session, const std::function<edit::AnimEdit(wem::Document&)>& write) {
    const wem::Document before = session.Document();
    edit::AnimEdit edit = write(session.Document());
    const wem::Document after = session.Document();
    REQUIRE(session.Commit(std::move(edit)));
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), before));
    REQUIRE(session.Redo());
    CHECK(wem::SameReflected(session.Document(), after));
}

u32 ChannelOf(const wem::Document& document, u32 node, u8 kind) {
    const wem::AnimChannel* channel = edit::TrsChannel(document.models[0], node, kind);
    REQUIRE(channel != nullptr);
    return channel->id;
}

std::vector<u32> TimesOf(const wem::SubTrack& track) {
    std::vector<u32> ms;
    for (const f32 t : track.times) {
        ms.push_back(edit::Milliseconds(t));
        // Every written time is a whole millisecond.
        CHECK(std::abs(t * 1000.0f - static_cast<f32>(edit::Milliseconds(t))) < 1e-3f);
    }
    return ms;
}

/// A vector channel's value at every millisecond of @p clip, as the renderer
/// plays the export of it (A1 holds the sampler to that).
std::vector<Vector3f> EveryMs(const wem::Document& document, u32 clip, u32 channel) {
    const wem::Clip& source = document.clips[clip];
    const wem::SubTrack* track = edit::FindSubTrack(source, channel);
    REQUIRE(track != nullptr);
    std::vector<Vector3f> out;
    for (u32 ms = 0; ms <= edit::ClipMs(source); ++ms)
        out.push_back(edit::SampleVec3(source, *track, edit::ClipWindow(source, ms, static_cast<i32>(ms)),
                                       Vector3f{}));
    return out;
}

f32 WorstGap(const std::vector<Vector3f>& a, const std::vector<Vector3f>& b) {
    REQUIRE(a.size() == b.size());
    f32 worst = 0.0f;
    for (usize i = 0; i < a.size(); ++i)
        worst = std::max(worst, (a[i] - b[i]).length());
    return worst;
}

/// The root's translation in Walk with two more keys, unevenly spaced: 0, 300,
/// 450 and 1000 ms, Linear.
u32 FourKeyRoot(edit::EditSession& session, u32 walk) {
    wem::Document& document = session.Document();
    const u32 root = NodeNamed(document, "root");
    const Vector3f a{1, 5, -2};
    const Vector3f b{3, -1, 4};
    edit::WriteKey(document, 0, walk, root, edit::kTrsTranslation, 300, Bytes(a), Bytes(a));
    edit::WriteKey(document, 0, walk, root, edit::kTrsTranslation, 450, Bytes(b), Bytes(b));
    const u32 channel = ChannelOf(document, root, edit::kTrsTranslation);
    REQUIRE(TimesOf(*TrackOf(document, walk, root, edit::kTrsTranslation)) == std::vector<u32>{0, 300, 450, 1000});
    return channel;
}

/// The rotation about @p axis through @p origin, as the gizmo hands it over: a
/// world delta in the row-vector convention.
Matrix44f TurnAbout(const Vector3f& origin, const Vector3f& axis, f32 angle) {
    const Matrix44f r = Matrix44f::rotation(Quaternion::from_axis_angle(axis.normalized(), angle)).transpose();
    Matrix44f linear = Matrix44f::identity();
    for (i32 i = 0; i < 3; ++i)
        for (i32 j = 0; j < 3; ++j)
            linear.data[i][j] = r.data[i][j];
    return Matrix44f::translation(-origin) * linear * Matrix44f::translation(origin);
}

Vector3f Origin(const Matrix44f& m) {
    return Vector3f{m.data[3][0], m.data[3][1], m.data[3][2]};
}

Vector3f Axis(const Matrix44f& m, i32 row) {
    return Vector3f{m.data[row][0], m.data[row][1], m.data[row][2]}.normalized();
}

} // namespace

// ---------------------------------------------------------------------------
// A2 — keys
// ---------------------------------------------------------------------------

TEST_CASE("a key lands at the playhead's millisecond and replaces one already there", "[anim][a2]") {
    edit::EditSession session = Session();
    wem::Document& document = session.Document();
    const u32 walk = ClipNamed(document, "Walk");
    const u32 plain = NodeNamed(document, "plain");
    const Vector3f moved{7, 8, 9};

    Journalled(session, walk, [&](wem::Document& d) {
        edit::WriteKey(d, 0, walk, plain, edit::kTrsTranslation, 400, Bytes(moved), Bytes(Vector3f{}));
    });
    const wem::SubTrack* track = TrackOf(document, walk, plain, edit::kTrsTranslation);
    REQUIRE(track != nullptr);
    // Detached, so no bracket keys: the edges, the new key, the keys it had.
    CHECK_FALSE(edit::OnImportedTimeline(document.clips[walk]));
    std::vector<u32> ms;
    for (const f32 t : track->times) {
        ms.push_back(edit::Milliseconds(t));
        CHECK(std::abs(t * 1000.0f - static_cast<f32>(edit::Milliseconds(t))) < 1e-3f);
    }
    CHECK(ms == std::vector<u32>{0, 400, 600, 1000});
    CHECK(ValueAt<Vector3f>(*track, 1) == moved);
    // A Hermite channel's new key is Hermite, and smooth.
    CHECK(track->interp == wem::Interpolation::Hermite);

    // The same millisecond again replaces rather than adds, and a Hermite
    // key keeps its tangents (§3.5).
    const Vector3f again{-1, -2, -3};
    const Vector3f tangentBefore = ValueAt<Vector3f>(*track, 1, 1);
    Journalled(session, walk, [&](wem::Document& d) {
        edit::WriteKey(d, 0, walk, plain, edit::kTrsTranslation, 400, Bytes(again), Bytes(Vector3f{}));
    });
    track = TrackOf(document, walk, plain, edit::kTrsTranslation);
    REQUIRE(track->times.size() == 4u);
    CHECK(ValueAt<Vector3f>(*track, 1) == again);
    CHECK(ValueAt<Vector3f>(*track, 1, 1) == tangentBefore);
}

TEST_CASE("a first key away from 0 brings a key at 0 and none at the end", "[anim][a2]") {
    edit::EditSession session = Session();
    wem::Document& document = session.Document();
    const u32 stand = ClipNamed(document, "Stand");
    const u32 plain = NodeNamed(document, "plain");
    // "plain" is keyed in Walk only: Stand holds just the bracket copies of
    // Walk's first key, which the detach drops.
    const Vector3f shown{0, 0, 0};
    const Vector3f turned{3, 0, 0};
    Journalled(session, stand, [&](wem::Document& d) {
        edit::WriteKey(d, 0, stand, plain, edit::kTrsTranslation, 1000 / 2, Bytes(turned), Bytes(shown));
    });
    const wem::SubTrack* track = TrackOf(document, stand, plain, edit::kTrsTranslation);
    REQUIRE(track != nullptr);
    REQUIRE(track->times.size() == 2u);
    CHECK(edit::Milliseconds(track->times[0]) == 0u);
    CHECK(edit::Milliseconds(track->times[1]) == 500u);
    CHECK(ValueAt<Vector3f>(*track, 0) == shown);
    // The channel keeps its controller: it is Hermite in Walk.
    CHECK(track->interp == wem::Interpolation::Hermite);
}

TEST_CASE("a new channel is Linear and a rotation's Linear is Slerp", "[anim][a2]") {
    edit::EditSession session = Session();
    wem::Document& document = session.Document();
    const u32 stand = ClipNamed(document, "Stand");
    const u32 grandchild = NodeNamed(document, "grandchild");
    const usize channels = document.models[0].animChannels.channels.size();
    REQUIRE(edit::TrsChannel(document.models[0], grandchild, edit::kTrsRotation) == nullptr);
    const Quaternion q = Quaternion::from_axis_angle(Vector3f{1, 0, 0}, 0.4f);
    Journalled(session, stand, [&](wem::Document& d) {
        edit::WriteKey(d, 0, stand, grandchild, edit::kTrsRotation, 0, Bytes(q), Bytes(Quaternion{0, 0, 0, 1}));
    });
    CHECK(document.models[0].animChannels.channels.size() == channels + 1);
    const wem::AnimChannel* channel = edit::TrsChannel(document.models[0], grandchild, edit::kTrsRotation);
    REQUIRE(channel != nullptr);
    CHECK(channel->valueType == wem::geom::AttrType::Quat);
    const wem::SubTrack* track = TrackOf(document, stand, grandchild, edit::kTrsRotation);
    REQUIRE(track != nullptr);
    CHECK(track->interp == wem::Interpolation::Slerp);
    // At 0, so no key at 0 besides it.
    CHECK(track->times.size() == 1u);
    // Undone, the channel goes with its id; redone, it comes back with it.
    const u32 id = channel->id;
    REQUIRE(session.Undo());
    CHECK(document.models[0].animChannels.channels.size() == channels);
    REQUIRE(session.Redo());
    CHECK(edit::TrsChannel(document.models[0], grandchild, edit::kTrsRotation)->id == id);
}

TEST_CASE("Set Key keys the selection where it is and moves nothing", "[anim][a2]") {
    edit::EditSession session = Session();
    wem::Document& document = session.Document();
    const u32 walk = ClipNamed(document, "Walk");
    const edit::PoseTime at{walk, 300, 300};
    const edit::NodePose before = edit::PoseNodes(document, 0, at);
    std::vector<u32> nodes;
    for (u32 n = 0; n < document.models[0].nodes.size(); ++n)
        nodes.push_back(n);
    // The document as the detach alone leaves it: what Set Key must not move.
    wem::Document detached = document;
    edit::Detach(detached, 0, walk);
    const edit::AnimEdit edit = edit::SetKeys(document, 0, walk, nodes, edit::kTrsAll, 300, before);
    REQUIRE_FALSE(edit.empty());
    const edit::NodePose after = edit::PoseNodes(document, 0, at);
    for (u32 n = 0; n < nodes.size(); ++n)
        CHECK(Close(before.frame[n], after.frame[n], 1e-4f));
    // And at every other time each channel is what it was: the exact split.
    // The root turns Linear, whose slerp the renderer runs as a normalised lerp
    // over short spans, so a split rotation keeps to that within A3's 2e-3;
    // compared per channel, as the frames would lever that out by the pivots.
    for (u32 ms = 0; ms <= 1000; ms += 25) {
        const edit::PoseTime when{walk, ms, static_cast<i32>(ms)};
        const edit::NodePose was = edit::PoseNodes(detached, 0, when);
        const edit::NodePose now = edit::PoseNodes(document, 0, when);
        for (u32 n = 0; n < nodes.size(); ++n) {
            INFO(ms << " ms, node " << n);
            CHECK((was.t[n] - now.t[n]).length() < 1e-4f);
            CHECK((was.s[n] - now.s[n]).length() < 1e-4f);
            CHECK(Close(was.r[n], now.r[n], 2e-3f));
        }
    }
}

// ---------------------------------------------------------------------------
// A4 — each tool writes one channel, and the node goes where the gizmo put it
// ---------------------------------------------------------------------------

TEST_CASE("each tool writes one channel and lands the node where the gizmo put it", "[anim][a4]") {
    for (const char* name : {"plain", "no_t", "no_r", "no_s", "grandchild"}) {
        for (const edit::KeyTool tool : {edit::KeyTool::Move, edit::KeyTool::Rotate, edit::KeyTool::Scale}) {
            // Three deltas per tool: along world, parent and local axes — the
            // Space combo's three answers, and Scale's own axes whatever it says.
            for (i32 space = 0; space < 3; ++space) {
                INFO(name << ", tool " << static_cast<int>(tool) << ", space " << space);
                edit::EditSession session = Session();
                wem::Document& document = session.Document();
                const u32 walk = ClipNamed(document, "Walk");
                const u32 node = NodeNamed(document, name);
                const u32 ms = 300; // between keys
                const edit::PoseTime at{walk, ms, static_cast<i32>(ms)};
                const edit::NodePose pose = edit::PoseNodes(document, 0, at);
                const edit::NodeSolveFrame solve = edit::SolveFrameOf(document.models[0].nodes, pose, node);
                const Matrix44f frame = pose.frame[node];
                const u32 parent = document.models[0].nodes.nodes[node].parent;
                const Matrix44f parentFrame = pose.frame[parent];
                const Vector3f axis = space == 0 ? Vector3f{0.2f, 0.9f, 0.4f}.normalized()
                                      : space == 1 ? Axis(parentFrame, 1)
                                                   : Axis(frame, 2);

                Matrix44f delta = Matrix44f::identity();
                Vector3f factors{1, 1, 1};
                if (tool == edit::KeyTool::Move)
                    delta = Matrix44f::translation(axis * 4.5f);
                else if (tool == edit::KeyTool::Rotate)
                    delta = TurnAbout(Origin(frame), axis, 0.7f);
                else
                    factors = Vector3f{1.3f, 0.8f, 1.1f};

                const wem::Document untouched = document;
                const std::vector<u8> value = edit::SolveKey(solve, tool, delta, factors);
                const std::vector<u8> shown = tool == edit::KeyTool::Rotate  ? Bytes(solve.r)
                                              : tool == edit::KeyTool::Scale ? Bytes(solve.s)
                                                                             : Bytes(solve.t);
                edit::WriteKey(document, 0, walk, node, edit::KindOf(tool), ms, value, shown);
                const edit::NodePose moved = edit::PoseNodes(document, 0, at);

                // Where the gizmo put it.
                Matrix44f expected = frame * delta;
                if (tool == edit::KeyTool::Scale)
                    for (i32 r = 0; r < 3; ++r)
                        for (i32 c = 0; c < 3; ++c)
                            expected.data[r][c] = frame.data[r][c] * factors.data[r];
                CHECK(Close(moved.frame[node], expected, 1e-4f));

                // And only the tool's channel moved.
                const edit::NodePose still = edit::PoseNodes(untouched, 0, at);
                const bool t = tool == edit::KeyTool::Move;
                const bool r = tool == edit::KeyTool::Rotate;
                const bool s = tool == edit::KeyTool::Scale;
                CHECK((moved.t[node] != still.t[node]) == t);
                CHECK((std::abs(moved.r[node].dot(still.r[node])) < 0.99999f) == r);
                CHECK((moved.s[node] != still.s[node]) == s);

                // And only its channel was written, even at the value it had:
                // every other sub-track is the detached one, and no other
                // channel was made.
                wem::Document detachedUntouched = untouched;
                edit::Detach(detachedUntouched, 0, walk);
                const wem::AnimChannel* written = edit::TrsChannel(document.models[0], node, edit::KindOf(tool));
                REQUIRE(written != nullptr);
                const usize channelsBefore = untouched.models[0].animChannels.channels.size();
                const bool made = edit::TrsChannel(untouched.models[0], node, edit::KindOf(tool)) == nullptr;
                CHECK(document.models[0].animChannels.channels.size() == channelsBefore + (made ? 1u : 0u));
                for (const wem::SubTrack& track : document.clips[walk].containers[0].subTracks) {
                    if (track.channel == written->id)
                        continue;
                    const wem::SubTrack* was = edit::FindSubTrack(detachedUntouched.clips[walk], track.channel);
                    REQUIRE(was != nullptr);
                    CHECK((was->interp == track.interp && was->times == track.times && was->values == track.values));
                }
            }
        }
    }
}

TEST_CASE("a selected descendant is left to its ancestor", "[anim][a4]") {
    edit::EditSession session = Session();
    const wem::Document& document = session.Document();
    const wem::NodeTree& tree = document.models[0].nodes;
    const u32 root = NodeNamed(document, "root");
    const u32 plain = NodeNamed(document, "plain");
    const u32 grandchild = NodeNamed(document, "grandchild");
    const u32 noT = NodeNamed(document, "no_t");
    const std::vector<u32> selected = {grandchild, plain, noT};
    CHECK(edit::DragRoots(tree, selected) == std::vector<u32>{plain, noT});
    const std::vector<u32> all = {root, plain, grandchild};
    CHECK(edit::DragRoots(tree, all) == std::vector<u32>{root});
}

TEST_CASE("a channel keys in one clock only", "[anim][a2]") {
    // A channel on a global loop cannot be keyed in an animation, and an
    // animation's channel cannot be keyed in a global loop (§1.4, §5.7).
    edit::EditSession session = Session();
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 stand = ClipNamed(document, "Stand");
    const u32 plain = NodeNamed(document, "plain");
    REQUIRE(session.Commit(edit::AddClip(document, model, {"Blink", 1.0f, true, true})));
    const u32 loop = static_cast<u32>(document.clips.size() - 1);
    // "plain"'s translation is keyed in Walk: not in the loop.
    CHECK(edit::CanKey(document, model, loop, plain, edit::kTrsTranslation).refusal ==
          edit::KeyRefusal::OnAnimations);
    // Its rotation is keyed nowhere, so the loop can take it...
    CHECK(edit::CanKey(document, model, loop, plain, edit::kTrsRotation).ok());
    edit::WriteKey(document, model, loop, plain, edit::kTrsRotation, 200,
                   Bytes(Quaternion::from_axis_angle(Vector3f{0, 0, 1}, 0.3f)), Bytes(Quaternion{0, 0, 0, 1}));
    // ...and then an animation cannot.
    const edit::KeyGate gate = edit::CanKey(document, model, stand, plain, edit::kTrsRotation);
    CHECK(gate.refusal == edit::KeyRefusal::OnGlobalLoop);
    CHECK(gate.loop == loop);
    // And a write that is refused writes nothing.
    const wem::Document before = document;
    edit::WriteKey(document, model, stand, plain, edit::kTrsRotation, 100, Bytes(Quaternion{0, 0, 0, 1}),
                   Bytes(Quaternion{0, 0, 0, 1}));
    CHECK(wem::SameReflected(document, before));
    CHECK(edit::CanKey(document, model, wem::kInvalidIndex, plain, edit::kTrsTranslation).refusal ==
          edit::KeyRefusal::NoAnimation);
}

TEST_CASE("a key goes to the layer that plays its channel and undoes there", "[anim][a2]") {
    // A layered clip (an .m3 import): "plain"'s translation lives in a second
    // container. A key must land there, not in a copy in container 0, and the
    // journal must carry both containers.
    edit::EditSession session = Session();
    wem::Document& document = session.Document();
    const u32 walk = ClipNamed(document, "Walk");
    const u32 plain = NodeNamed(document, "plain");
    const u32 channel = ChannelOf(document, plain, edit::kTrsTranslation);
    wem::Clip& clip = document.clips[walk];
    REQUIRE(clip.containers.size() == 1u);
    std::vector<wem::SubTrack>& first = clip.containers[0].subTracks;
    const auto held = std::find_if(first.begin(), first.end(),
                                   [&](const wem::SubTrack& t) { return t.channel == channel; });
    REQUIRE(held != first.end());
    wem::SubTrackContainer upper;
    upper.name = "Walk_Upper";
    upper.priority = 1;
    upper.subTracks.push_back(*held);
    first.erase(held);
    clip.containers.push_back(std::move(upper));
    const usize keysBefore = clip.containers[1].subTracks[0].times.size();

    Journalled(session, walk, [&](wem::Document& d) {
        edit::WriteKey(d, 0, walk, plain, edit::kTrsTranslation, 400, Bytes(Vector3f{7, 8, 9}), Bytes(Vector3f{}));
    });
    const wem::Clip& keyed = document.clips[walk];
    CHECK(keyed.containers[0].find(channel) == nullptr);
    REQUIRE(keyed.containers[1].find(channel) != nullptr);
    CHECK(keyed.containers[1].find(channel)->times.size() > keysBefore);
}

TEST_CASE("a channel a layered clip keys nowhere goes into the timeline's layer", "[anim][a2]") {
    // EDIT_MODE_SC2_PROFILE_PLAN.md S6.3: the picked container takes it, and
    // one the clip does not have falls back to container 0.
    edit::EditSession session = Session();
    wem::Document& document = session.Document();
    const u32 walk = ClipNamed(document, "Walk");
    const u32 plain = NodeNamed(document, "plain");
    wem::Clip& clip = document.clips[walk];
    clip.containers.emplace_back().name = "Walk_Upper";
    Journalled(session, walk, [&](wem::Document& d) {
        edit::WriteKey(d, 0, walk, plain, edit::kTrsRotation, 400, Bytes(Quaternion::from_axis_angle(Vector3f{0, 0, 1}, 0.3f)),
                       Bytes(Quaternion{0, 0, 0, 1}), false, 1);
    });
    const u32 rotation = ChannelOf(document, plain, edit::kTrsRotation);
    CHECK(document.clips[walk].containers[0].find(rotation) == nullptr);
    CHECK(document.clips[walk].containers[1].find(rotation) != nullptr);
    edit::WriteKey(document, 0, walk, plain, edit::kTrsScale, 400, Bytes(Vector3f{2, 2, 2}), Bytes(Vector3f{1, 1, 1}),
                   false, 7);
    CHECK(document.clips[walk].containers[0].find(ChannelOf(document, plain, edit::kTrsScale)) != nullptr);
}

TEST_CASE("a camera turns by its target in Warcraft III and as a bone in StarCraft II", "[anim][a2]") {
    // V24: the key gate asks the game's camera convention.
    edit::EditSession session = Session();
    wem::Document& document = session.Document();
    const u32 walk = ClipNamed(document, "Walk");
    const u32 plain = NodeNamed(document, "plain");
    document.models[0].nodes.nodes[plain].kind = wem::NodeKind::Camera;
    CHECK(edit::CanKey(document, 0, walk, plain, edit::kTrsTranslation).ok());
    CHECK(edit::CanKey(document, 0, walk, plain, edit::kTrsRotation).refusal == edit::KeyRefusal::Camera);
    CHECK(edit::CanKey(document, 0, walk, plain, edit::kTrsScale).refusal == edit::KeyRefusal::Camera);
    document.defaultProfile = wem::ProfileId::Sc2;
    CHECK(edit::CanKey(document, 0, walk, plain, edit::kTrsRotation).ok());
    CHECK(edit::CanKey(document, 0, walk, plain, edit::kTrsScale).ok());
}

// ---------------------------------------------------------------------------
// A2 — moving, copying and erasing keys (§6.5, §6.6)
// ---------------------------------------------------------------------------

TEST_CASE("erasing a channel's last key in an animation removes its sub-track", "[anim][a2]") {
    edit::EditSession session = Session();
    wem::Document& document = session.Document();
    const u32 walk = ClipNamed(document, "Walk");
    const u32 plain = NodeNamed(document, "plain");
    const u32 channel = ChannelOf(document, plain, edit::kTrsTranslation);
    std::vector<edit::KeyRef> keys;
    for (const u32 ms : edit::KeyTimes(document, walk, channel))
        keys.push_back({channel, ms});
    REQUIRE(keys.size() == 3u);
    Checked(session, [&](wem::Document& d) { return edit::EraseKeys(d, 0, walk, keys); });
    CHECK(edit::FindSubTrack(document.clips[walk], channel) == nullptr);
    // The channel stays: other animations may key it.
    CHECK(document.models[0].animChannels.find(channel) != nullptr);
}

TEST_CASE("a key moved past its neighbour reorders and one landing on a key replaces it", "[anim][a2]") {
    // plain's translation in Walk: (0,0,0) at 0, (2,1,0) at 600, (0,0,3) at 1000.
    SECTION("past") {
        edit::EditSession session = Session();
        wem::Document& document = session.Document();
        const u32 walk = ClipNamed(document, "Walk");
        const u32 plain = NodeNamed(document, "plain");
        const u32 channel = ChannelOf(document, plain, edit::kTrsTranslation);
        const std::vector<edit::KeyRef> keys = {{channel, 0}};
        Checked(session, [&](wem::Document& d) { return edit::MoveKeys(d, 0, walk, keys, 700, false); });
        const wem::SubTrack* track = TrackOf(document, walk, plain, edit::kTrsTranslation);
        CHECK(TimesOf(*track) == std::vector<u32>{600, 700, 1000});
        CHECK(ValueAt<Vector3f>(*track, 1) == Vector3f{0, 0, 0});
        CHECK(ValueAt<Vector3f>(*track, 0) == Vector3f{2, 1, 0});
    }
    SECTION("onto") {
        edit::EditSession session = Session();
        wem::Document& document = session.Document();
        const u32 walk = ClipNamed(document, "Walk");
        const u32 plain = NodeNamed(document, "plain");
        const u32 channel = ChannelOf(document, plain, edit::kTrsTranslation);
        const std::vector<edit::KeyRef> keys = {{channel, 0}};
        // The red outline names the key it will replace.
        CHECK(edit::OverwrittenMs(document, walk, keys, 600, false) == std::vector<u32>{600});
        Checked(session, [&](wem::Document& d) { return edit::MoveKeys(d, 0, walk, keys, 600, false); });
        const wem::SubTrack* track = TrackOf(document, walk, plain, edit::kTrsTranslation);
        CHECK(TimesOf(*track) == std::vector<u32>{600, 1000});
        CHECK(ValueAt<Vector3f>(*track, 0) == Vector3f{0, 0, 0});
    }
}

TEST_CASE("a copy leaves the original and the selection follows the copies", "[anim][a2]") {
    edit::EditSession session = Session();
    wem::Document& document = session.Document();
    const u32 walk = ClipNamed(document, "Walk");
    const u32 plain = NodeNamed(document, "plain");
    const u32 channel = ChannelOf(document, plain, edit::kTrsTranslation);
    session.Selection().Set(plain);
    session.Timeline().clip = walk;
    session.Timeline().keys = {{channel, 600}};
    REQUIRE(session.Commit(edit::MoveKeys(document, 0, walk, session.Timeline().keys, -300, true)));
    const wem::SubTrack* track = TrackOf(document, walk, plain, edit::kTrsTranslation);
    CHECK(TimesOf(*track) == std::vector<u32>{0, 300, 600, 1000});
    CHECK(ValueAt<Vector3f>(*track, 1) == ValueAt<Vector3f>(*track, 2));
    CHECK(session.Timeline().keys == std::vector<edit::KeyRef>{{channel, 300}});
    REQUIRE(session.Undo());
    CHECK(session.Timeline().keys == std::vector<edit::KeyRef>{{channel, 600}});
    REQUIRE(session.Redo());
    CHECK(session.Timeline().keys == std::vector<edit::KeyRef>{{channel, 300}});
}

TEST_CASE("a move keeps its keys selected and undo and redo move the selection with them", "[anim][a2]") {
    edit::EditSession session = Session();
    wem::Document& document = session.Document();
    const u32 walk = ClipNamed(document, "Walk");
    const u32 plain = NodeNamed(document, "plain");
    const u32 root = NodeNamed(document, "root");
    const u32 channel = ChannelOf(document, plain, edit::kTrsTranslation);
    const u32 rootChannel = ChannelOf(document, root, edit::kTrsRotation);
    session.Selection().SetAll({root, plain});
    session.Timeline().clip = walk;
    // Two channels, and keys moving onto each other's old times: 600 -> 500
    // and 1000 -> 900 on one, 1000 -> 900 on the other.
    const std::vector<edit::KeyRef> selected = {{channel, 600}, {channel, 1000}, {rootChannel, 1000}};
    session.Timeline().keys = selected;
    REQUIRE(session.Commit(edit::MoveKeys(document, 0, walk, selected, -100, false)));
    const std::vector<edit::KeyRef> moved = {{channel, 500}, {channel, 900}, {rootChannel, 900}};
    std::vector<edit::KeyRef> now = session.Timeline().keys;
    std::sort(now.begin(), now.end());
    std::vector<edit::KeyRef> want = moved;
    std::sort(want.begin(), want.end());
    CHECK(now == want);
    for (const edit::KeyRef& key : moved)
        CHECK(edit::HasKey(document, walk, key));
    REQUIRE(session.Undo());
    now = session.Timeline().keys;
    std::sort(now.begin(), now.end());
    want = selected;
    std::sort(want.begin(), want.end());
    CHECK(now == want);
    REQUIRE(session.Redo());
    now = session.Timeline().keys;
    std::sort(now.begin(), now.end());
    want = moved;
    std::sort(want.begin(), want.end());
    CHECK(now == want);
}

// ---------------------------------------------------------------------------
// A2 — controllers (§3)
// ---------------------------------------------------------------------------

TEST_CASE("Hermite and Bezier convert into each other with the curve unchanged", "[anim][a2]") {
    const bool starcraft = GENERATE(false, true);
    INFO((starcraft ? "starcraft" : "warcraft"));
    edit::EditSession session = Session(starcraft);
    wem::Document& document = session.Document();
    const u32 walk = ClipNamed(document, "Walk");
    const u32 plain = NodeNamed(document, "plain");
    const u32 channel = ChannelOf(document, plain, edit::kTrsTranslation);
    // The conversion detaches (§3.6); what it must not change is the curve the
    // detached animation plays.
    wem::Document detached = document;
    edit::Detach(detached, 0, walk);
    const std::vector<Vector3f> before = EveryMs(detached, walk, channel);

    Checked(session, [&](wem::Document& d) { return edit::SetController(d, 0, channel, edit::Controller::Bezier); });
    CHECK(TrackOf(document, walk, plain, edit::kTrsTranslation)->interp == wem::Interpolation::Bezier);
    CHECK(edit::ControllerOf(document, 0, *document.models[0].animChannels.find(channel)) == edit::Controller::Bezier);
    CHECK(WorstGap(before, EveryMs(document, walk, channel)) < 1e-4f);

    Checked(session, [&](wem::Document& d) { return edit::SetController(d, 0, channel, edit::Controller::Hermite); });
    CHECK(TrackOf(document, walk, plain, edit::kTrsTranslation)->interp == wem::Interpolation::Hermite);
    CHECK(WorstGap(before, EveryMs(document, walk, channel)) < 1e-4f);
}

TEST_CASE("TCB at zero is Catmull-Rom", "[anim][a2]") {
    const bool starcraft = GENERATE(false, true);
    INFO((starcraft ? "starcraft" : "warcraft"));
    edit::EditSession hermite = Session(starcraft);
    edit::EditSession tcb = Session(starcraft);
    const u32 walk = ClipNamed(hermite.Document(), "Walk");
    const u32 root = NodeNamed(hermite.Document(), "root");
    const u32 channel = FourKeyRoot(hermite, walk);
    FourKeyRoot(tcb, walk);
    // Linear to Hermite makes the tangents smooth: Catmull-Rom, spaced (§3.6).
    Checked(hermite, [&](wem::Document& d) { return edit::SetController(d, 0, channel, edit::Controller::Hermite); });
    Checked(tcb, [&](wem::Document& d) { return edit::SetController(d, 0, channel, edit::Controller::Tcb); });
    const wem::SubTrack* a = TrackOf(hermite.Document(), walk, root, edit::kTrsTranslation);
    const wem::SubTrack* b = TrackOf(tcb.Document(), walk, root, edit::kTrsTranslation);
    REQUIRE(b->interp == wem::Interpolation::Hermite);
    CHECK(b->tcb == std::vector<f32>(3 * b->times.size(), 0.0f));
    CHECK(edit::ControllerOfTrack(*b) == edit::Controller::Tcb);
    REQUIRE(a->times == b->times);
    for (usize k = 0; k < a->times.size(); ++k)
        for (usize slot = 0; slot < 3; ++slot)
            CHECK((ValueAt<Vector3f>(*a, k, slot) - ValueAt<Vector3f>(*b, k, slot)).length() < 1e-5f);
}

TEST_CASE("TCB with uneven spacing and no continuity term is smooth across a key", "[anim][a2]") {
    const bool starcraft = GENERATE(false, true);
    INFO((starcraft ? "starcraft" : "warcraft"));
    for (const f32 continuity : {0.0f, 0.5f}) {
        INFO("continuity " << continuity);
        edit::EditSession session = Session(starcraft);
        wem::Document& document = session.Document();
        const u32 walk = ClipNamed(document, "Walk");
        const u32 root = NodeNamed(document, "root");
        const u32 channel = FourKeyRoot(session, walk);
        REQUIRE(session.Commit(edit::SetController(document, 0, channel, edit::Controller::Tcb)));
        // Tension and bias away from zero; continuity is what breaks the join.
        REQUIRE(edit::WriteKeyTcb(document, 0, walk, {channel, 300}, Vector3f{0.4f, continuity, -0.6f}));
        REQUIRE(edit::WriteKeyTcb(document, 0, walk, {channel, 450}, Vector3f{-0.3f, continuity, 0.5f}));
        const wem::SubTrack* track = TrackOf(document, walk, root, edit::kTrsTranslation);
        REQUIRE(track->tcb.size() == 12u);
        CHECK(track->tcb[3] == 0.4f);
        // The derivative in time on either side of each middle key: the span's
        // parameter runs 0..1 over its own length, so d/dt = tangent / length.
        const std::vector<Vector3f> curve = EveryMs(document, walk, channel);
        for (const usize k : {usize{1}, usize{2}}) {
            const f32 left = track->times[k] - track->times[k - 1];
            const f32 right = track->times[k + 1] - track->times[k];
            const Vector3f arriving = ValueAt<Vector3f>(*track, k, 1) * (1.0f / left);
            const Vector3f leaving = ValueAt<Vector3f>(*track, k, 2) * (1.0f / right);
            const u32 ms = edit::Milliseconds(track->times[k]);
            // And the curve as played, from either side: second-order one-sided
            // differences, so the curvature of a 150 ms span does not read as
            // a kink.
            const Vector3f before = (curve[ms] * 3.0f - curve[ms - 1] * 4.0f + curve[ms - 2]) * 500.0f;
            const Vector3f after = (curve[ms + 1] * 4.0f - curve[ms] * 3.0f - curve[ms + 2]) * 500.0f;
            if (continuity == 0.0f) {
                CHECK((arriving - leaving).length() < 1e-3f);
                CHECK((before - after).length() < 0.05f);
            } else {
                CHECK((arriving - leaving).length() > 1.0f);
                CHECK((before - after).length() > 1.0f);
            }
        }
    }
}

TEST_CASE("TCB to Hermite leaves the curve as it was", "[anim][a2]") {
    const bool starcraft = GENERATE(false, true);
    INFO((starcraft ? "starcraft" : "warcraft"));
    edit::EditSession session = Session(starcraft);
    wem::Document& document = session.Document();
    const u32 walk = ClipNamed(document, "Walk");
    const u32 root = NodeNamed(document, "root");
    const u32 channel = FourKeyRoot(session, walk);
    REQUIRE(session.Commit(edit::SetController(document, 0, channel, edit::Controller::Tcb)));
    REQUIRE(edit::WriteKeyTcb(document, 0, walk, {channel, 300}, Vector3f{0.2f, -0.5f, 0.3f}));
    const std::vector<u8> values = TrackOf(document, walk, root, edit::kTrsTranslation)->values;
    const std::vector<Vector3f> before = EveryMs(document, walk, channel);
    Checked(session, [&](wem::Document& d) { return edit::SetController(d, 0, channel, edit::Controller::Hermite); });
    const wem::SubTrack* track = TrackOf(document, walk, root, edit::kTrsTranslation);
    CHECK(track->tcb.empty());
    CHECK(track->values == values);
    CHECK(WorstGap(before, EveryMs(document, walk, channel)) == 0.0f);
}

TEST_CASE("a rotation's smooth points are squad's inner points", "[anim][a2]") {
    const bool starcraft = GENERATE(false, true);
    INFO((starcraft ? "starcraft" : "warcraft"));
    for (const edit::Controller to : {edit::Controller::Hermite, edit::Controller::Tcb}) {
        INFO("controller " << static_cast<int>(to));
        edit::EditSession session = Session(starcraft);
        wem::Document& document = session.Document();
        const u32 walk = ClipNamed(document, "Walk");
        const u32 root = NodeNamed(document, "root");
        const u32 channel = ChannelOf(document, root, edit::kTrsRotation);
        const Quaternion c = Quaternion::from_axis_angle(Vector3f{1, 0.2f, 0}.normalized(), 0.9f);
        edit::WriteKey(document, 0, walk, root, edit::kTrsRotation, 400, Bytes(c), Bytes(c));
        Checked(session, [&](wem::Document& d) { return edit::SetController(d, 0, channel, to); });
        const wem::SubTrack* track = TrackOf(document, walk, root, edit::kTrsRotation);
        REQUIRE(track->interp == wem::Interpolation::Hermite);
        std::vector<edit::CurveKey<Quaternion>> keys = edit::DecodeKeys<Quaternion>(*track);
        REQUIRE(keys.size() == 3u);
        std::vector<edit::CurveKey<Quaternion>> squad = keys;
        for (usize k = 0; k < squad.size(); ++k)
            edit::DeriveSquadPoints(squad, k);
        for (usize k = 0; k < keys.size(); ++k) {
            CHECK(std::abs(std::abs(keys[k].in.dot(squad[k].in)) - 1.0f) < 1e-5f);
            CHECK(std::abs(std::abs(keys[k].out.dot(squad[k].out)) - 1.0f) < 1e-5f);
        }
        // And back to Linear drops them: Slerp, one value per key.
        Checked(session, [&](wem::Document& d) { return edit::SetController(d, 0, channel, edit::Controller::Linear); });
        track = TrackOf(document, walk, root, edit::kTrsRotation);
        CHECK(track->interp == wem::Interpolation::Slerp);
        CHECK(track->values.size() == 3 * sizeof(Quaternion));
    }
}

TEST_CASE("a controller change reaches every animation as one entry", "[anim][a2]") {
    edit::EditSession session = Session();
    wem::Document& document = session.Document();
    const u32 stand = ClipNamed(document, "Stand");
    const u32 walk = ClipNamed(document, "Walk");
    const u32 root = NodeNamed(document, "root");
    const u32 channel = ChannelOf(document, root, edit::kTrsTranslation);
    const wem::AnimChannel& entry = *document.models[0].animChannels.find(channel);
    CHECK(edit::ControllerOf(document, 0, entry) == edit::Controller::Linear);
    Checked(session, [&](wem::Document& d) { return edit::SetController(d, 0, channel, edit::Controller::Step); });
    CHECK(TrackOf(document, stand, root, edit::kTrsTranslation)->interp == wem::Interpolation::Step);
    CHECK(TrackOf(document, walk, root, edit::kTrsTranslation)->interp == wem::Interpolation::Step);
    // One entry: a single undo takes both back.
    REQUIRE(session.Undo());
    CHECK(TrackOf(document, stand, root, edit::kTrsTranslation)->interp == wem::Interpolation::Linear);
    CHECK(TrackOf(document, walk, root, edit::kTrsTranslation)->interp == wem::Interpolation::Linear);
    // A document whose animations disagree shows Mixed, which is never a pick.
    wem::SubTrack* one = nullptr;
    for (wem::SubTrack& track : document.clips[stand].containers[0].subTracks)
        if (track.channel == channel)
            one = &track;
    REQUIRE(one != nullptr);
    one->interp = wem::Interpolation::Step;
    CHECK(edit::ControllerOf(document, 0, entry) == edit::Controller::Mixed);
    CHECK_FALSE(edit::ControllerAllowed(edit::Controller::Mixed, entry));
}

TEST_CASE("Bezier is refused for a rotation and None for a transform", "[anim][a2]") {
    const bool starcraft = GENERATE(false, true);
    INFO((starcraft ? "starcraft" : "warcraft"));
    edit::EditSession session = Session(starcraft);
    wem::Document& document = session.Document();
    const u32 root = NodeNamed(document, "root");
    const wem::AnimChannel rotation = *edit::TrsChannel(document.models[0], root, edit::kTrsRotation);
    const wem::AnimChannel translation = *edit::TrsChannel(document.models[0], root, edit::kTrsTranslation);
    CHECK_FALSE(edit::ControllerAllowed(edit::Controller::Bezier, rotation));
    CHECK(edit::ControllerAllowed(edit::Controller::Bezier, translation));
    for (const wem::AnimChannel* channel : {&rotation, &translation})
        CHECK_FALSE(edit::ControllerAllowed(edit::Controller::None, *channel));
    const wem::Document before = document;
    CHECK(edit::SetController(document, 0, rotation.id, edit::Controller::Bezier).empty());
    CHECK(edit::SetController(document, 0, translation.id, edit::Controller::None).empty());
    CHECK(wem::SameReflected(document, before));
}

TEST_CASE("under StarCraft II a new animation keys a disputed channel as a new one", "[anim][a2][sc2]") {
    // SC2_CURVE_LIFT_DESIGN.md §3.3: each animation picks its own controller,
    // so the first one's says nothing once they differ. Where they agree, the
    // new animation takes theirs.
    using I = wem::Interpolation;
    for (const auto& [first, second, want] :
         {std::tuple{I::Hermite, I::Linear, I::Linear}, std::tuple{I::Linear, I::Hermite, I::Linear},
          std::tuple{I::Hermite, I::Hermite, I::Hermite}}) {
        INFO(static_cast<int>(first) << " then " << static_cast<int>(second));
        wem::Document document;
        document.declare(wem::ProfileId::Sc2);
        document.defaultProfile = wem::ProfileId::Sc2;
        wem::Model& model = document.models.emplace_back();
        model.nodes.rig = wem::RigConvention::ExplicitBind;
        wem::Node bone;
        bone.name = "Bone";
        bone.kind = wem::NodeKind::Bone;
        bone.resetPayloadForKind();
        const u32 node = model.nodes.add(std::move(bone));
        wem::AnimChannel move;
        move.id = model.animChannels.nextFreeId();
        move.target.kind = wem::TrackTarget::Kind::Node;
        move.target.node = node;
        move.target.channel = wem::Channel::Translation;
        move.valueType = wem::geom::AttrType::F32x3;
        model.animChannels.add(move);
        for (const I interp : {first, second, I::Linear}) {
            wem::Clip clip;
            clip.name = "Clip " + std::to_string(document.clips.size());
            clip.model = 0;
            clip.duration = 1.0f;
            clip.readRule = wem::ReadRule::Sc2;
            clip.looping = true;
            wem::SubTrackContainer& container = clip.containers.emplace_back();
            // The third clip keys nothing.
            if (document.clips.size() < 2) {
                wem::SubTrack track;
                track.channel = move.id;
                track.interp = interp;
                track.times = {0.0f, 1.0f};
                for (const Vector3f& v : {Vector3f{0, 0, 0}, Vector3f{1, 2, 3}})
                    for (u32 slot = 0; slot < wem::ValuesPerKey(interp); ++slot) {
                        const std::vector<u8> bytes = Bytes(v);
                        track.values.insert(track.values.end(), bytes.begin(), bytes.end());
                    }
                container.subTracks.push_back(std::move(track));
            }
            document.clips.push_back(std::move(clip));
        }
        const Vector3f to{4, 0, 0};
        edit::WriteKey(document, 0, 2, node, edit::kTrsTranslation, 300, Bytes(to), Bytes(Vector3f{}));
        const wem::SubTrack* made = edit::FindSubTrack(document.clips[2], move.id);
        REQUIRE(made != nullptr);
        CHECK(made->interp == want);
    }
}

// ---------------------------------------------------------------------------
// P3's check by hand, on shipped content: the footman's head turned at 0.5 s
// in Stand, saved as .mdx and reopened
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// Auto IK (EDIT_MODE_AUTO_IK_PLAN.md A3–A5): §4's table on a hand-built figure
// the rig record reads, then plants and riders, then Blend, and the same on the
// shipped HD Footman and HD Knight.
// ---------------------------------------------------------------------------

namespace {

struct SkeletonRow {
    const char* name;
    u32 parent;
    Vector3f pivot;
};

/// @p rows as bones, in that order, with one textured triangle and Stand
/// [0, 1000] keying the first bone, so there is a clip to key into.
mdx::Model Skeleton(const char* name, std::span<const SkeletonRow> rows) {
    mdx::Model model;
    model.version = 800;
    model.modelName = name;
    mdx::Sequence stand;
    stand.name = "Stand";
    stand.intervalStart = 0;
    stand.intervalEnd = 1000;
    model.sequences.push_back(stand);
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
    mdx::Geoset geoset;
    geoset.lodName = "body";
    geoset.vertexPositions = {Vector3f{0, 0, 50}, Vector3f{1, 0, 50}, Vector3f{1, 1, 50}};
    geoset.vertexNormals = {Vector3f{0, 0, 1}, Vector3f{0, 0, 1}, Vector3f{0, 0, 1}};
    geoset.textureCoordinateSets.push_back({Vector2f{0, 0}, Vector2f{1, 0}, Vector2f{1, 1}});
    geoset.faces = {0, 1, 2};
    geoset.materialId = 0;
    model.geosets.push_back(geoset);
    for (u32 i = 0; i < rows.size(); ++i) {
        mdx::Bone bone;
        bone.node = MakeNode(rows[i].name, i, rows[i].parent);
        if (i == 0)
            bone.node.translationTracks = MakeTrack<Vector3f>(mdx::InterpolationType::Linear, {0, 1000},
                                                              {Vector3f{0, 0, 0}, Vector3f{0, 0, 0}});
        model.bones.push_back(bone);
        model.pivotPoints.push_back(rows[i].pivot);
    }
    return model;
}

/// An HD-named biped: a pelvis and a turret on one point, two legs bent a
/// little forward, a left arm, and a five-joint tail off the pelvis.
/// Detection names every part of it when the session opens (the plan's P3).
mdx::Model Biped() {
    constexpr u32 kRoot = mdx::Node::NO_PARENT;
    const SkeletonRow rows[] = {
        {"pelvis_bind_jnt", kRoot, {0, 0, 50}},  // 0
        {"L_leg_01_bind_jnt", 0, {0, 10, 48}},   // 1
        {"L_leg_02_bind_jnt", 1, {3, 10, 26}},   // 2
        {"bone_leg_left", 2, {0, 10, 4}},        // 3
        {"R_leg_01_bind_jnt", 0, {0, -10, 48}},  // 4
        {"R_leg_02_bind_jnt", 4, {3, -10, 26}},  // 5
        {"bone_leg_right", 5, {0, -10, 4}},      // 6
        {"bone_turret", kRoot, {0, 0, 50}},      // 7
        {"bone_chest", 7, {0, 0, 75}},           // 8
        {"L_upr_arm_bind_jnt", 8, {0, 18, 90}},  // 9
        {"L_lwr_arm_bind_jnt", 9, {-3, 20, 70}}, // 10
        {"bone_hand_left", 10, {0, 20, 52}},     // 11
        {"tail_01_bind_jnt", 0, {-8, 0, 48}},    // 12
        {"tail_02_bind_jnt", 12, {-16, 0, 46}},  // 13
        {"tail_03_bind_jnt", 13, {-24, 0, 45}},  // 14
        {"tail_04_bind_jnt", 14, {-32, 0, 45}},  // 15
        {"tail_05_bind_jnt", 15, {-40, 0, 46}},  // 16
    };
    return Skeleton("biped", rows);
}

/// An HD rig on a stage, as many shipped ones are: `root_bind_jnt` at the
/// origin holds the pelvis and the turret, so the Body is not a root. A toe
/// hangs past the left foot, a tail off the pelvis, and the left forearm's two
/// twist bones sit above the hand, which stands on the second one's point.
mdx::Model Staged() {
    constexpr u32 kRoot = mdx::Node::NO_PARENT;
    const SkeletonRow rows[] = {
        {"root_bind_jnt", kRoot, {0, 0, 0}},               // 0
        {"pelvis_bind_jnt", 0, {0, 0, 50}},                // 1
        {"L_leg_01_bind_jnt", 1, {0, 10, 48}},             // 2
        {"L_leg_02_bind_jnt", 2, {3, 10, 26}},             // 3
        {"bone_leg_left", 3, {0, 10, 4}},                  // 4
        {"L_leg_04_bind_jnt", 4, {6, 10, 1}},              // 5
        {"R_leg_01_bind_jnt", 1, {0, -10, 48}},            // 6
        {"R_leg_02_bind_jnt", 6, {3, -10, 26}},            // 7
        {"bone_leg_right", 7, {0, -10, 4}},                // 8
        {"bone_turret", 0, {0, 0, 50}},                    // 9
        {"bone_chest", 9, {0, 0, 75}},                     // 10
        {"L_upr_arm_bind_jnt", 10, {0, 18, 90}},           // 11
        {"L_lwr_arm_bind_jnt", 11, {-3, 20, 70}},          // 12
        {"L_lwr_arm_twist_01_bind_jnt", 12, {-2, 20, 64}}, // 13
        {"L_lwr_arm_twist_02_bind_jnt", 13, {-1, 20, 58}}, // 14
        {"bone_hand_left", 14, {-1, 20, 58}},              // 15
        {"tail_01_bind_jnt", 1, {-8, 0, 48}},              // 16
        {"tail_02_bind_jnt", 16, {-16, 0, 46}},            // 17
        {"tail_03_bind_jnt", 17, {-24, 0, 45}},            // 18
        {"tail_04_bind_jnt", 18, {-32, 0, 45}},            // 19
        {"tail_05_bind_jnt", 19, {-40, 0, 46}},            // 20
    };
    return Skeleton("staged", rows);
}

/// A rider on a mount, none of the three parented to another, and the
/// rider's face rig listed first: its own root, riding the rider's head.
mdx::Model Mounted() {
    constexpr u32 kRoot = mdx::Node::NO_PARENT;
    const SkeletonRow rows[] = {
        {"hd_anim_bind_jnt", kRoot, {2, 0, 128}},         // 0
        {"mount_pelvis_bind_jnt", kRoot, {-20, 0, 80}},   // 1
        {"mount_L_leg_01_bind_jnt", 1, {-24, 10, 76}},    // 2
        {"mount_L_leg_02_bind_jnt", 2, {-20, 10, 45}},    // 3
        {"mount_bone_leg_left", 3, {-24, 10, 6}},         // 4
        {"mount_spine_01_bind_jnt", kRoot, {-20, 0, 80}}, // 5
        {"mount_bone_chest", 5, {20, 0, 85}},             // 6
        {"mount_L_arm_01_bind_jnt", 6, {24, 10, 76}},     // 7
        {"mount_L_arm_02_bind_jnt", 7, {26, 10, 45}},     // 8
        {"mount_bone_hand_left", 8, {24, 10, 6}},         // 9
        {"pelvis_bind_jnt", kRoot, {0, 0, 100}},          // 10
        {"L_leg_01_bind_jnt", 10, {0, 10, 98}},           // 11
        {"L_leg_02_bind_jnt", 11, {10, 14, 80}},          // 12
        {"bone_leg_left", 12, {4, 14, 62}},               // 13
        {"bone_turret", kRoot, {0, 0, 100}},              // 14
        {"bone_chest", 14, {0, 0, 115}},                  // 15
        {"neck_bind_jnt", 15, {1, 0, 122}},               // 16
        {"bone_head", 16, {2, 0, 128}},                   // 17
    };
    return Skeleton("mounted", rows);
}

edit::EditSession SessionOf(const mdx::Model& model) {
    wem::MdxConverter converter;
    wem::Result<wem::Document> result = converter.fromMdx(model);
    REQUIRE(result.ok());
    return edit::EditSession(std::move(*result.value), wem::ProfileId::Wc3Classic);
}

edit::EditSession BipedSession() {
    return SessionOf(Biped());
}

Quaternion WorldTurn(const Matrix44f& frame) {
    return wem::FromMatrix(frame).rotation.normalized();
}

/// How far apart two rotations are, in degrees: an arctangent of the turn
/// between them, which floats resolve to well under the hundredths the gates
/// ask about, where an arccosine of their dot would not.
f32 DegreesApart(const Quaternion& a, const Quaternion& b) {
    const Quaternion d = Quaternion{-a.x, -a.y, -a.z, a.w} * b;
    const f32 sine = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    return 2.0f * std::atan2(sine, std::abs(d.w)) * 180.0f / 3.14159265358979323846f;
}

/// Every non-root node's distance to its parent at @p pose.
std::vector<f32> Lengths(const wem::NodeTree& tree, const edit::NodePose& pose) {
    std::vector<f32> out(tree.size(), 0.0f);
    for (u32 n = 0; n < tree.size(); ++n)
        if (tree.nodes[n].parent < tree.size())
            out[n] = (Origin(pose.frame[n]) - Origin(pose.frame[tree.nodes[n].parent])).length();
    return out;
}

/// The (node, channel kind) pairs whose sub-track in @p clip differs.
std::vector<std::pair<u32, u8>> Changed(const wem::Document& before, const wem::Document& after, u32 clip) {
    std::vector<std::pair<u32, u8>> out;
    for (u32 n = 0; n < after.models[0].nodes.size(); ++n)
        for (const u8 kind : {edit::kTrsTranslation, edit::kTrsRotation, edit::kTrsScale}) {
            const wem::SubTrack* a = TrackOf(before, clip, n, kind);
            const wem::SubTrack* b = TrackOf(after, clip, n, kind);
            if ((a == nullptr) != (b == nullptr) || (a && b && (a->times != b->times || a->values != b->values)))
                out.emplace_back(n, kind);
        }
    return out;
}

edit::AutoIkDrag Plan(const edit::EditSession& session, std::vector<u32> nodes, edit::TransformTool tool,
                      const edit::PoseTime& when, u32 chainLength = 2) {
    return edit::PlanAutoIk(session.Document(), 0, nodes, nodes.empty() ? wem::kInvalidNode : nodes.front(),
                            tool, chainLength, when, true);
}

/// @p drag applied with @p delta and committed as ONE entry, which undoes and
/// redoes to the byte.
void Apply(edit::EditSession& session, const edit::AutoIkDrag& drag, const Matrix44f& delta, u32 blendMs = 0) {
    wem::Document& document = session.Document();
    const wem::Document before = document;
    const edit::KeyDrag keys = edit::BeginKeyDrag(document, 0, drag.when.clip);
    REQUIRE(edit::ApplyAutoIk(document, 0, keys, drag, delta, blendMs));
    const wem::Document after = document;
    REQUIRE(session.Commit(edit::DiffClips(document, 0, keys.before)));
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), before));
    REQUIRE(session.Redo());
    CHECK(wem::SameReflected(session.Document(), after));
}

/// No non-root bone ends a drag further from its parent or nearer it.
void LengthsKept(const wem::NodeTree& tree, const edit::NodePose& before, const edit::NodePose& after,
                 f32 eps = 1e-3f) {
    const std::vector<f32> was = Lengths(tree, before);
    const std::vector<f32> is = Lengths(tree, after);
    for (u32 n = 0; n < tree.size(); ++n) {
        CAPTURE(tree.nodes[n].name);
        CHECK(std::abs(was[n] - is[n]) <= eps);
    }
}

struct BipedNodes {
    u32 pelvis, lThigh, lKnee, lFoot, rThigh, rKnee, rFoot, turret, chest, upper, lower, hand;
    u32 tail[5];
    explicit BipedNodes(const wem::Document& d) {
        pelvis = NodeNamed(d, "pelvis_bind_jnt");
        lThigh = NodeNamed(d, "L_leg_01_bind_jnt");
        lKnee = NodeNamed(d, "L_leg_02_bind_jnt");
        lFoot = NodeNamed(d, "bone_leg_left");
        rThigh = NodeNamed(d, "R_leg_01_bind_jnt");
        rKnee = NodeNamed(d, "R_leg_02_bind_jnt");
        rFoot = NodeNamed(d, "bone_leg_right");
        turret = NodeNamed(d, "bone_turret");
        chest = NodeNamed(d, "bone_chest");
        upper = NodeNamed(d, "L_upr_arm_bind_jnt");
        lower = NodeNamed(d, "L_lwr_arm_bind_jnt");
        hand = NodeNamed(d, "bone_hand_left");
        for (u32 i = 0; i < 5; ++i)
            tail[i] = NodeNamed(d, "tail_0" + std::to_string(i + 1) + "_bind_jnt");
    }
};

} // namespace

TEST_CASE("Auto IK reads the rig record for what a press does", "[anim][auto-ik]") {
    // §4's table, over the record detection wrote when the session opened.
    const edit::EditSession session = BipedSession();
    const wem::NodeTree& tree = session.Document().models[0].nodes;
    const BipedNodes b(session.Document());
    using A = edit::AutoIkAction;
    using T = edit::TransformTool;
    CHECK(edit::ActionOf(tree, b.lFoot, T::Move) == A::Reach);
    CHECK(edit::ActionOf(tree, b.hand, T::Move) == A::Reach);
    CHECK(edit::ActionOf(tree, b.lKnee, T::Move) == A::Swivel);
    CHECK(edit::ActionOf(tree, b.lThigh, T::Move) == A::Swivel);
    CHECK(edit::ActionOf(tree, b.pelvis, T::Move) == A::Body);
    CHECK(edit::ActionOf(tree, b.tail[4], T::Move) == A::ChainReach);
    CHECK(edit::ActionOf(tree, b.chest, T::Move) == A::ChainReach);
    // Rotate is FK everywhere but on the Body, which turns the figure.
    CHECK(edit::ActionOf(tree, b.lFoot, T::Rotate) == A::Fk);
    CHECK(edit::ActionOf(tree, b.lKnee, T::Rotate) == A::Fk);
    CHECK(edit::ActionOf(tree, b.pelvis, T::Rotate) == A::Body);
    CHECK(edit::ActionOf(tree, b.pelvis, T::Scale) == A::Fk);
    // The figure is both Body roots; a chain never climbs past the Body.
    std::vector<u32> figure = edit::FigureOf(tree, b.pelvis);
    std::sort(figure.begin(), figure.end());
    CHECK(figure == std::vector<u32>{std::min(b.pelvis, b.turret), std::max(b.pelvis, b.turret)});
    CHECK(edit::ChainAbove(tree, b.tail[4], 3) == std::vector<u32>{b.tail[1], b.tail[2], b.tail[3]});
    CHECK(edit::ChainAbove(tree, b.tail[1], 8) == std::vector<u32>{b.tail[0]});
    const std::optional<edit::Limb> leg = edit::LimbOf(tree, b.lKnee);
    REQUIRE(leg);
    CHECK(leg->upper == b.lThigh);
    CHECK(leg->lower == b.lKnee);
    CHECK(leg->end == b.lFoot);
}

TEST_CASE("an Auto IK reach lands the End and holds its rotation", "[anim][auto-ik]") {
    edit::EditSession session = BipedSession();
    const u32 stand = ClipNamed(session.Document(), "Stand");
    const BipedNodes b(session.Document());
    const edit::PoseTime when{stand, 300, 300};
    const wem::Document before = session.Document();
    const edit::NodePose press = edit::PoseNodes(before, 0, when);
    const Vector3f step{4, 0, 6};
    Apply(session, Plan(session, {b.lFoot}, edit::TransformTool::Move, when), Matrix44f::translation(step));
    const edit::NodePose after = edit::PoseNodes(session.Document(), 0, when);
    CHECK((Origin(after.frame[b.lFoot]) - (Origin(press.frame[b.lFoot]) + step)).length() < 1e-3f);
    CHECK(DegreesApart(WorldTurn(after.frame[b.lFoot]), WorldTurn(press.frame[b.lFoot])) < 0.05f);
    LengthsKept(session.Document().models[0].nodes, press, after);
    // Rotation keys, on the thigh, the knee and the foot, and nothing else.
    auto changed = Changed(before, session.Document(), stand);
    std::sort(changed.begin(), changed.end());
    std::vector<std::pair<u32, u8>> expected = {{b.lThigh, edit::kTrsRotation},
                                                {b.lKnee, edit::kTrsRotation},
                                                {b.lFoot, edit::kTrsRotation}};
    std::sort(expected.begin(), expected.end());
    CHECK(changed == expected);
}

TEST_CASE("a limb stage poses the leg as the drag's reach does", "[anim][auto-ik][limb-setup]") {
    // EDIT_MODE_ANIMATION_NEXT_PLAN.md K1: one setup for the drag and the stage.
    edit::EditSession session = BipedSession();
    const u32 stand = ClipNamed(session.Document(), "Stand");
    const BipedNodes b(session.Document());
    const edit::PoseTime when{stand, 300, 300};
    const wem::Document before = session.Document();
    const edit::NodePose press = edit::PoseNodes(before, 0, when);
    const Vector3f step{4, 0, 6};
    Apply(session, Plan(session, {b.lFoot}, edit::TransformTool::Move, when), Matrix44f::translation(step));
    const edit::NodePose dragged = edit::PoseNodes(session.Document(), 0, when);

    // The same goal, as a stage: a helper standing where the drag sent the foot.
    wem::Document staged = before;
    wem::Model& model = staged.models[0];
    wem::Node goal;
    goal.name = "goal";
    goal.kind = wem::NodeKind::Helper;
    goal.pivot = Origin(press.frame[b.lFoot]) + step;
    const u32 helper = model.nodes.add(goal);
    wem::PoseStage stage;
    stage.id = 1;
    stage.name = "leg";
    stage.kind = wem::StageKind::LimbIk;
    stage.driven = {b.lThigh, b.lKnee, b.lFoot};
    stage.targets = {helper};
    model.poseStages.push_back(stage);
    const edit::NodePose played = edit::PoseNodes(staged, 0, when);
    f32 worstPlace = 0.0f, worstTurn = 0.0f;
    for (const u32 joint : {b.lThigh, b.lKnee, b.lFoot}) {
        worstPlace = std::max(worstPlace, (Origin(played.frame[joint]) - Origin(dragged.frame[joint])).length());
        worstTurn = std::max(worstTurn, DegreesApart(WorldTurn(played.frame[joint]), WorldTurn(dragged.frame[joint])));
    }
    INFO("worst place " << worstPlace << ", worst turn " << worstTurn << " deg");
    CHECK(worstPlace < 1e-3f);
    CHECK(worstTurn < 0.01f);
}

TEST_CASE("an Auto IK swivel swings the knee and keeps the foot", "[anim][auto-ik]") {
    edit::EditSession session = BipedSession();
    const u32 stand = ClipNamed(session.Document(), "Stand");
    const BipedNodes b(session.Document());
    const edit::PoseTime when{stand, 300, 300};
    const edit::NodePose press = edit::PoseNodes(session.Document(), 0, when);
    Apply(session, Plan(session, {b.lKnee}, edit::TransformTool::Move, when),
          Matrix44f::translation(Vector3f{0, 5, 0}));
    const edit::NodePose after = edit::PoseNodes(session.Document(), 0, when);
    CHECK((Origin(after.frame[b.lFoot]) - Origin(press.frame[b.lFoot])).length() < 1e-3f);
    CHECK(DegreesApart(WorldTurn(after.frame[b.lFoot]), WorldTurn(press.frame[b.lFoot])) < 0.05f);
    // The knee went the way it was pulled.
    CHECK(Origin(after.frame[b.lKnee]).y > Origin(press.frame[b.lKnee]).y + 0.5f);
    LengthsKept(session.Document().models[0].nodes, press, after);
}

TEST_CASE("an Auto IK Body move moves both Body roots and nothing else", "[anim][auto-ik]") {
    // A3's row, before plants: both feet set Free, so the Body alone moves.
    edit::EditSession session = BipedSession();
    const u32 stand = ClipNamed(session.Document(), "Stand");
    const BipedNodes b(session.Document());
    wem::NodeTree& tree = session.Document().models[0].nodes;
    tree.nodes[b.lFoot].rig.plant = wem::RigPlant::Free;
    tree.nodes[b.rFoot].rig.plant = wem::RigPlant::Free;
    const edit::PoseTime when{stand, 300, 300};
    const wem::Document before = session.Document();
    const edit::NodePose press = edit::PoseNodes(before, 0, when);
    const Vector3f step{2, 1, -5};
    const edit::AutoIkDrag drag = Plan(session, {b.pelvis}, edit::TransformTool::Move, when);
    CHECK(drag.holds.empty());
    Apply(session, drag, Matrix44f::translation(step));
    const edit::NodePose after = edit::PoseNodes(session.Document(), 0, when);
    for (const u32 root : {b.pelvis, b.turret})
        CHECK((Origin(after.frame[root]) - (Origin(press.frame[root]) + step)).length() < 1e-3f);
    auto changed = Changed(before, session.Document(), stand);
    std::sort(changed.begin(), changed.end());
    std::vector<std::pair<u32, u8>> expected = {{b.pelvis, edit::kTrsTranslation},
                                                {b.turret, edit::kTrsTranslation}};
    std::sort(expected.begin(), expected.end());
    CHECK(changed == expected);
}

TEST_CASE("an Auto IK chain of three turns exactly three joints", "[anim][auto-ik]") {
    edit::EditSession session = BipedSession();
    const u32 stand = ClipNamed(session.Document(), "Stand");
    const BipedNodes b(session.Document());
    const edit::PoseTime when{stand, 300, 300};
    const wem::Document before = session.Document();
    const edit::NodePose press = edit::PoseNodes(before, 0, when);
    const Vector3f step{3, 6, 2};
    const edit::AutoIkDrag drag = Plan(session, {b.tail[4]}, edit::TransformTool::Move, when, 3);
    CHECK(drag.chain == std::vector<u32>{b.tail[1], b.tail[2], b.tail[3]});
    Apply(session, drag, Matrix44f::translation(step));
    const edit::NodePose after = edit::PoseNodes(session.Document(), 0, when);
    CHECK((Origin(after.frame[b.tail[4]]) - (Origin(press.frame[b.tail[4]]) + step)).length() < 0.05f);
    auto changed = Changed(before, session.Document(), stand);
    std::sort(changed.begin(), changed.end());
    std::vector<std::pair<u32, u8>> expected = {{b.tail[1], edit::kTrsRotation},
                                                {b.tail[2], edit::kTrsRotation},
                                                {b.tail[3], edit::kTrsRotation}};
    std::sort(expected.begin(), expected.end());
    CHECK(changed == expected);
    LengthsKept(session.Document().models[0].nodes, press, after);
}

TEST_CASE("Auto IK leaves Rotate on an End to FK, and a bone with nothing above it is refused",
          "[anim][auto-ik]") {
    edit::EditSession session = BipedSession();
    const u32 stand = ClipNamed(session.Document(), "Stand");
    const BipedNodes b(session.Document());
    const edit::PoseTime when{stand, 300, 300};
    CHECK(Plan(session, {b.lFoot}, edit::TransformTool::Rotate, when).action == edit::AutoIkAction::Fk);
    // The first tail joint hangs off the Body: a chain above it has nothing to
    // turn, and Auto IK never moves a bone off its parent instead.
    const edit::AutoIkDrag first = Plan(session, {b.tail[0]}, edit::TransformTool::Move, when);
    CHECK(first.action == edit::AutoIkAction::ChainReach);
    CHECK(first.chain.empty());
    wem::Document& document = session.Document();
    const wem::Document before = document;
    const edit::KeyDrag keys = edit::BeginKeyDrag(document, 0, stand);
    CHECK_FALSE(edit::ApplyAutoIk(document, 0, keys, first, Matrix44f::translation(Vector3f{0, 4, 0})));
    edit::CancelKeyDrag(document, 0, keys);
    CHECK(wem::SameReflected(document, before));
}

TEST_CASE("Auto IK with several nodes: Ends reach together, a Body holds them, a mix is FK",
          "[anim][auto-ik]") {
    // The plan's P9.
    edit::EditSession session = BipedSession();
    const u32 stand = ClipNamed(session.Document(), "Stand");
    const BipedNodes b(session.Document());
    const edit::PoseTime when{stand, 300, 300};
    {
        const edit::NodePose press = edit::PoseNodes(session.Document(), 0, when);
        const edit::AutoIkDrag drag = Plan(session, {b.lFoot, b.rFoot}, edit::TransformTool::Move, when);
        REQUIRE(drag.action == edit::AutoIkAction::Reach);
        REQUIRE(drag.limbs.size() == 2u);
        const Vector3f step{2, 0, 3};
        Apply(session, drag, Matrix44f::translation(step));
        const edit::NodePose after = edit::PoseNodes(session.Document(), 0, when);
        for (const u32 foot : {b.lFoot, b.rFoot})
            CHECK((Origin(after.frame[foot]) - (Origin(press.frame[foot]) + step)).length() < 1e-3f);
    }
    {
        // The pelvis with the hand: the Body moves and the hand holds, as if
        // planted Always, for this drag.
        const edit::NodePose press = edit::PoseNodes(session.Document(), 0, when);
        const edit::AutoIkDrag drag = Plan(session, {b.pelvis, b.hand}, edit::TransformTool::Move, when);
        REQUIRE(drag.action == edit::AutoIkAction::Body);
        Apply(session, drag, Matrix44f::translation(Vector3f{0, 0, -4}));
        const edit::NodePose after = edit::PoseNodes(session.Document(), 0, when);
        CHECK((Origin(after.frame[b.hand]) - Origin(press.frame[b.hand])).length() < 1e-3f);
        LengthsKept(session.Document().models[0].nodes, press, after);
    }
    CHECK(Plan(session, {b.lKnee, b.lFoot}, edit::TransformTool::Move, when).action ==
          edit::AutoIkAction::Fk);
    CHECK(Plan(session, {b.pelvis, b.chest}, edit::TransformTool::Move, when).action ==
          edit::AutoIkAction::Fk);
}

TEST_CASE("Auto IK's planted feet hold when the Body moves, and the legs bend", "[anim][auto-ik]") {
    // §6: a leg's End is On the ground by its role, and it holds its place and
    // its rotation while the Body moves above it.
    edit::EditSession session = BipedSession();
    const u32 stand = ClipNamed(session.Document(), "Stand");
    const BipedNodes b(session.Document());
    const edit::PoseTime when{stand, 300, 300};
    const edit::NodePose press = edit::PoseNodes(session.Document(), 0, when);
    const edit::AutoIkDrag drag = Plan(session, {b.pelvis}, edit::TransformTool::Move, when);
    CHECK(drag.holds.size() == 2u);
    Apply(session, drag, Matrix44f::translation(Vector3f{0, 0, -5}));
    const edit::NodePose after = edit::PoseNodes(session.Document(), 0, when);
    for (const u32 foot : {b.lFoot, b.rFoot}) {
        CHECK((Origin(after.frame[foot]) - Origin(press.frame[foot])).length() < 0.01f);
        CHECK(DegreesApart(WorldTurn(after.frame[foot]), WorldTurn(press.frame[foot])) < 0.1f);
    }
    // The knees bent forward, as a knee does.
    CHECK(Origin(after.frame[b.lKnee]).x > Origin(press.frame[b.lKnee]).x);
    LengthsKept(session.Document().models[0].nodes, press, after);
}

TEST_CASE("Auto IK holds only what is planted", "[anim][auto-ik]") {
    edit::EditSession session = BipedSession();
    const u32 stand = ClipNamed(session.Document(), "Stand");
    const BipedNodes b(session.Document());
    const edit::PoseTime when{stand, 300, 300};
    wem::Document& document = session.Document();
    wem::NodeTree& tree = document.models[0].nodes;
    const auto holds = [&](u32 foot) {
        const edit::AutoIkDrag drag = Plan(session, {b.pelvis}, edit::TransformTool::Move, when);
        for (const edit::Limb& limb : drag.holds)
            if (limb.end == foot)
                return true;
        return false;
    };
    // The left leg kicked forward at the playhead: its foot is off the ground.
    const edit::NodePose rest = edit::PoseNodes(document, 0, when);
    edit::KeyTurn(document, 0, stand, b.lThigh, when, rest,
                  edit::TurnAboutPoint(Quaternion::from_axis_angle(Vector3f{0, 1, 0}, -1.0f),
                                       Origin(rest.frame[b.lThigh])));
    CHECK_FALSE(holds(b.lFoot)); // lifted
    CHECK(holds(b.rFoot));       // still down
    // Always holds it off the ground; Free never holds one on it.
    tree.nodes[b.lFoot].rig.plant = wem::RigPlant::Always;
    tree.nodes[b.rFoot].rig.plant = wem::RigPlant::Free;
    CHECK(holds(b.lFoot));
    CHECK_FALSE(holds(b.rFoot));
    // A figure whose Ends are all high holds nothing On the ground.
    tree.nodes[b.lFoot].rig.plant = wem::RigPlant::ByRole;
    tree.nodes[b.rFoot].rig.plant = wem::RigPlant::ByRole;
    const edit::NodePose kicked = edit::PoseNodes(document, 0, when);
    for (const u32 root : {b.pelvis, b.turret})
        edit::KeyStep(document, 0, stand, root, when, kicked, Vector3f{0, 0, 20});
    CHECK_FALSE(holds(b.lFoot));
    CHECK_FALSE(holds(b.rFoot));
}

TEST_CASE("a planted End out of reach lifts off and nothing stretches", "[anim][auto-ik]") {
    edit::EditSession session = BipedSession();
    const u32 stand = ClipNamed(session.Document(), "Stand");
    const BipedNodes b(session.Document());
    const edit::PoseTime when{stand, 300, 300};
    const edit::NodePose press = edit::PoseNodes(session.Document(), 0, when);
    // Up 30: the hips are 74 from the ground and the legs are 44 long.
    Apply(session, Plan(session, {b.pelvis}, edit::TransformTool::Move, when),
          Matrix44f::translation(Vector3f{0, 0, 30}));
    const edit::NodePose after = edit::PoseNodes(session.Document(), 0, when);
    for (const u32 foot : {b.lFoot, b.rFoot}) {
        const Vector3f at = Origin(after.frame[foot]);
        CHECK(std::isfinite(at.x));
        CHECK(at.z > Origin(press.frame[foot]).z + 1.0f);
    }
    LengthsKept(session.Document().models[0].nodes, press, after);
}

namespace {

std::optional<wem::Document> ShippedMdx(const char* relative) {
    const std::string path = std::string("C:/Projects/WhiteoutLib/Corpus/MDL/") + relative;
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return std::nullopt;
    const std::vector<u8> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    wem::MdxConverter converter;
    wem::Result<wem::Document> imported = converter.importFromBytes(std::span<const u8>(bytes));
    if (!imported.ok())
        return std::nullopt;
    return std::move(*imported.value);
}

u32 ClipStarting(const wem::Document& d, const std::string& prefix) {
    for (u32 c = 0; c < d.clips.size(); ++c)
        if (d.clips[c].name.rfind(prefix, 0) == 0)
            return c;
    return wem::kInvalidIndex;
}

} // namespace

TEST_CASE("Auto IK on a staged rig: the chain stops at the Body, and twist bones ride the forearm",
          "[anim][auto-ik]") {
    // The Body here is the pelvis on HD's `root_bind_jnt` stage, not a root,
    // so only its role keeps a chain from turning it. The arm is HD's: two
    // twist bones between the forearm and the hand.
    edit::EditSession session = SessionOf(Staged());
    const wem::Document& document = session.Document();
    const wem::NodeTree& tree = document.models[0].nodes;
    const u32 stage = NodeNamed(document, "root_bind_jnt");
    const u32 pelvis = NodeNamed(document, "pelvis_bind_jnt");
    const u32 upper = NodeNamed(document, "L_upr_arm_bind_jnt");
    const u32 lower = NodeNamed(document, "L_lwr_arm_bind_jnt");
    const u32 twist1 = NodeNamed(document, "L_lwr_arm_twist_01_bind_jnt");
    const u32 twist2 = NodeNamed(document, "L_lwr_arm_twist_02_bind_jnt");
    const u32 hand = NodeNamed(document, "bone_hand_left");
    std::vector<u32> tail;
    for (u32 i = 1; i <= 5; ++i)
        tail.push_back(NodeNamed(document, "tail_0" + std::to_string(i) + "_bind_jnt"));
    using A = edit::AutoIkAction;
    REQUIRE(tree.nodes[stage].rig.role == wem::RigRole::None);
    REQUIRE(tree.nodes[pelvis].rig.role == wem::RigRole::Body);
    CHECK(edit::ActionOf(tree, pelvis, edit::TransformTool::Move) == A::Body);
    CHECK(edit::ChainAbove(tree, tail[4], 8) == std::vector<u32>{tail[0], tail[1], tail[2], tail[3]});

    CHECK(edit::ActionOf(tree, hand, edit::TransformTool::Move) == A::Reach);
    const std::optional<edit::Limb> arm = edit::LimbOf(tree, hand);
    REQUIRE(arm);
    CHECK(arm->upper == upper);
    CHECK(arm->lower == lower);
    CHECK(std::find(arm->riders.begin(), arm->riders.end(), twist1) != arm->riders.end());
    CHECK(std::find(arm->riders.begin(), arm->riders.end(), twist2) != arm->riders.end());

    // And the hand reaches, turning no bone away from its parent.
    const edit::PoseTime when{ClipNamed(document, "Stand"), 300, 300};
    const edit::NodePose press = edit::PoseNodes(document, 0, when);
    const Vector3f step{3, -2, 4};
    Apply(session, Plan(session, {hand}, edit::TransformTool::Move, when), Matrix44f::translation(step));
    const edit::NodePose after = edit::PoseNodes(session.Document(), 0, when);
    CHECK((Origin(after.frame[hand]) - (Origin(press.frame[hand]) + step)).length() < 1e-3f);
    LengthsKept(session.Document().models[0].nodes, press, after);
}

TEST_CASE("a chain reach never holds the limb it turns, planted or not", "[anim][auto-ik]") {
    // A chain of three from the left toe turns the thigh, the knee and the
    // foot. That leg is planted and below the thigh, but it is the one the
    // drag moves: holding it would fight the reach.
    edit::EditSession session = SessionOf(Staged());
    const wem::Document& document = session.Document();
    const u32 thigh = NodeNamed(document, "L_leg_01_bind_jnt");
    const u32 knee = NodeNamed(document, "L_leg_02_bind_jnt");
    const u32 foot = NodeNamed(document, "bone_leg_left");
    const u32 toe = NodeNamed(document, "L_leg_04_bind_jnt");
    REQUIRE(document.models[0].nodes.nodes[toe].rig.role == wem::RigRole::Toe);
    const edit::PoseTime when{ClipNamed(document, "Stand"), 300, 300};
    const edit::NodePose press = edit::PoseNodes(document, 0, when);
    REQUIRE(edit::Planted(document.models[0].nodes, foot, press));
    const edit::AutoIkDrag drag = Plan(session, {toe}, edit::TransformTool::Move, when, 3);
    REQUIRE(drag.action == edit::AutoIkAction::ChainReach);
    CHECK(drag.chain == std::vector<u32>{thigh, knee, foot});
    for (const edit::Limb& held : drag.holds)
        CHECK(held.end != foot);
    const Vector3f step{4, 0, 3};
    Apply(session, drag, Matrix44f::translation(step));
    const edit::NodePose after = edit::PoseNodes(session.Document(), 0, when);
    CHECK((Origin(after.frame[toe]) - (Origin(press.frame[toe]) + step)).length() < 1e-2f);
    LengthsKept(session.Document().models[0].nodes, press, after);
}

TEST_CASE("a face riding a rider comes along with the mount, listed first or not", "[anim][auto-ik]") {
    // Riders are carried hosts first: the face rig after the rider it rides,
    // whatever order the file lists them in. Here the face comes first.
    edit::EditSession session = SessionOf(Mounted());
    const wem::Document& document = session.Document();
    const wem::NodeTree& tree = document.models[0].nodes;
    const u32 face = NodeNamed(document, "hd_anim_bind_jnt");
    const u32 head = NodeNamed(document, "bone_head");
    const u32 horse = NodeNamed(document, "mount_pelvis_bind_jnt");
    const u32 rider = NodeNamed(document, "pelvis_bind_jnt");
    REQUIRE(tree.nodes[face].rig.ridesWith == head);
    const u32 saddle = tree.nodes[rider].rig.ridesWith;
    REQUIRE(saddle < tree.size());
    REQUIRE(tree.nodes[saddle].name.rfind("mount_", 0) == 0);
    const edit::PoseTime when{ClipNamed(document, "Stand"), 300, 300};
    const edit::NodePose press = edit::PoseNodes(document, 0, when);
    const edit::AutoIkDrag drag = Plan(session, {horse}, edit::TransformTool::Move, when);
    REQUIRE(drag.action == edit::AutoIkAction::Body);
    for (const u32 carried : {face, rider}) {
        CAPTURE(tree.nodes[carried].name);
        CHECK(std::find(drag.riders.begin(), drag.riders.end(), carried) != drag.riders.end());
    }
    Apply(session, drag, Matrix44f::translation(Vector3f{0, 0, -8}));
    const edit::NodePose after = edit::PoseNodes(session.Document(), 0, when);
    CHECK(Origin(after.frame[horse]).z == Approx(Origin(press.frame[horse]).z - 8.0f).margin(1e-3));
    for (const auto& [carried, host] : {std::pair{rider, saddle}, std::pair{face, head}}) {
        CAPTURE(tree.nodes[carried].name);
        const Matrix44f was = press.frame[carried] * Matrix44f::inverse(press.frame[host]);
        const Matrix44f is = after.frame[carried] * Matrix44f::inverse(after.frame[host]);
        CHECK((Origin(is) - Origin(was)).length() < 0.01f);
    }
}

TEST_CASE("Reposing's Body move carries its riders, and its one entry takes them back", "[anim][auto-ik][repose]") {
    // The mount a keyed drag carries (§4), moved in the pending pose instead:
    // the rider and the face riding it keep their seats, and the gesture's
    // entry holds them with the horse.
    edit::EditSession session = SessionOf(Mounted());
    wem::Document& document = session.Document();
    const wem::NodeTree& tree = document.models[0].nodes;
    const u32 face = NodeNamed(document, "hd_anim_bind_jnt");
    const u32 head = NodeNamed(document, "bone_head");
    const u32 horse = NodeNamed(document, "mount_pelvis_bind_jnt");
    const u32 rider = NodeNamed(document, "pelvis_bind_jnt");
    const u32 saddle = tree.nodes[rider].rig.ridesWith;
    REQUIRE(saddle < tree.size());
    const edit::NodePose press = edit::PoseRepose(document, 0);
    edit::ReposeGesture gesture = edit::BeginReposeGesture(document, 0, std::span<const u32>(&horse, 1), horse,
                                                          edit::TransformTool::Move, 2, true, false);
    REQUIRE(gesture.drag.plan.action == edit::AutoIkAction::Body);
    for (const u32 carried : {face, rider}) {
        CAPTURE(tree.nodes[carried].name);
        CHECK(std::find(gesture.drag.plan.riders.begin(), gesture.drag.plan.riders.end(), carried) !=
              gesture.drag.plan.riders.end());
    }
    REQUIRE(edit::ApplyReposeIk(document, 0, gesture.drag, Matrix44f::translation(Vector3f{0, 0, -8})));
    const edit::NodePose after = edit::PoseRepose(document, 0);
    CHECK(Origin(after.frame[horse]).z == Approx(Origin(press.frame[horse]).z - 8.0f).margin(1e-3));
    for (const auto& [carried, host] : {std::pair{rider, saddle}, std::pair{face, head}}) {
        CAPTURE(tree.nodes[carried].name);
        const Matrix44f was = press.frame[carried] * Matrix44f::inverse(press.frame[host]);
        const Matrix44f is = after.frame[carried] * Matrix44f::inverse(after.frame[host]);
        CHECK((Origin(is) - Origin(was)).length() < 0.01f);
    }
    CHECK((Origin(after.frame[rider]) - Origin(press.frame[rider])).length() > 1.0f);
    edit::SkinSetupEdit entry = edit::EndReposeGesture(document, 0, gesture);
    REQUIRE_FALSE(entry.empty());
    edit::Undo(document, entry, 0);
    const edit::NodePose undone = edit::PoseRepose(document, 0);
    for (const u32 n : {horse, rider, face}) {
        CAPTURE(tree.nodes[n].name);
        CHECK((Origin(undone.frame[n]) - Origin(press.frame[n])).length() < 1e-4f);
    }
}

TEST_CASE("the HD Footman's pelvis down 10 bends the legs and keeps the ankles",
          "[anim][auto-ik][corpus]") {
    std::optional<wem::Document> footman = ShippedMdx("war3.w3mod/_hd.w3mod/units/human/footman/footman.mdx");
    if (!footman) {
        WARN("no HD Footman in the corpus");
        return;
    }
    edit::EditSession session(std::move(*footman), wem::ProfileId::Wc3Reforged);
    const wem::Document& document = session.Document();
    const u32 stand = ClipStarting(document, "Stand");
    REQUIRE(stand != wem::kInvalidIndex);
    const u32 pelvis = NodeNamed(document, "pelvis_bind_jnt");
    const u32 left = NodeNamed(document, "bone_leg_left");
    const u32 right = NodeNamed(document, "bone_leg_right");
    REQUIRE(pelvis != wem::kInvalidNode);
    const edit::PoseTime when{stand, 0, 0};
    const edit::NodePose press = edit::PoseNodes(document, 0, when);
    const edit::AutoIkDrag drag = Plan(session, {pelvis}, edit::TransformTool::Move, when);
    REQUIRE(drag.action == edit::AutoIkAction::Body);
    CHECK(drag.holds.size() >= 2u);
    Apply(session, drag, Matrix44f::translation(Vector3f{0, 0, -10}));
    const edit::NodePose after = edit::PoseNodes(session.Document(), 0, when);
    CHECK(Origin(after.frame[pelvis]).z == Approx(Origin(press.frame[pelvis]).z - 10.0f));
    for (const u32 ankle : {left, right}) {
        CAPTURE(document.models[0].nodes.nodes[ankle].name);
        CHECK((Origin(after.frame[ankle]) - Origin(press.frame[ankle])).length() < 0.01f);
        CHECK(DegreesApart(WorldTurn(after.frame[ankle]), WorldTurn(press.frame[ankle])) < 0.1f);
    }
    LengthsKept(session.Document().models[0].nodes, press, after, 1e-3f);
}

TEST_CASE("the HD Knight's horse carries its rider, until the rider leaves the saddle",
          "[anim][auto-ik][corpus]") {
    std::optional<wem::Document> knight = ShippedMdx("war3.w3mod/_hd.w3mod/units/human/knight/knight.mdx");
    if (!knight) {
        WARN("no HD Knight in the corpus");
        return;
    }
    edit::EditSession session(std::move(*knight), wem::ProfileId::Wc3Reforged);
    const u32 stand = ClipStarting(session.Document(), "Stand");
    REQUIRE(stand != wem::kInvalidIndex);
    const u32 horse = NodeNamed(session.Document(), "mount_pelvis_bind_jnt");
    const u32 rider = NodeNamed(session.Document(), "pelvis_bind_jnt");
    REQUIRE(horse != wem::kInvalidNode);
    REQUIRE(rider != wem::kInvalidNode);
    const wem::NodeTree& tree = session.Document().models[0].nodes;
    const u32 host = tree.nodes[rider].rig.ridesWith;
    REQUIRE(host < tree.size());
    INFO("the rider rides " << tree.nodes[host].name);
    const auto carries = [&](const edit::AutoIkDrag& drag) {
        return std::find(drag.riders.begin(), drag.riders.end(), rider) != drag.riders.end();
    };

    const edit::PoseTime when{stand, 0, 0};
    const edit::NodePose press = edit::PoseNodes(session.Document(), 0, when);
    const Matrix44f offsetBefore = press.frame[rider] * Matrix44f::inverse(press.frame[host]);
    const edit::AutoIkDrag drag = Plan(session, {horse}, edit::TransformTool::Move, when);
    REQUIRE(carries(drag));
    Apply(session, drag, Matrix44f::translation(Vector3f{0, 0, -8}));
    const edit::NodePose after = edit::PoseNodes(session.Document(), 0, when);
    CHECK(Origin(after.frame[host]).z < Origin(press.frame[host]).z - 1.0f);
    const Matrix44f offsetAfter = after.frame[rider] * Matrix44f::inverse(after.frame[host]);
    CHECK((Origin(offsetAfter) - Origin(offsetBefore)).length() < 0.01f);
    // And what rides the rider comes too, carried after its own host: the
    // face rig rides the rider's neck, so the horse carries it at one remove.
    const u32 face = NodeNamed(session.Document(), "hd_anim_bind_jnt");
    if (face != wem::kInvalidNode && tree.nodes[face].rig.ridesWith < tree.size() &&
        std::find(drag.riders.begin(), drag.riders.end(), face) != drag.riders.end()) {
        const u32 neck = tree.nodes[face].rig.ridesWith;
        INFO("the face rides " << tree.nodes[neck].name);
        const Matrix44f was = press.frame[face] * Matrix44f::inverse(press.frame[neck]);
        const Matrix44f is = after.frame[face] * Matrix44f::inverse(after.frame[neck]);
        CHECK((Origin(is) - Origin(was)).length() < 0.01f);
    } else {
        WARN("the Knight's face is not carried with its rider");
    }

    // A clip where the rider has left its seat, looked for in the Knight's own
    // animations (Death, where it tumbles off); a copy of Stand keyed out of
    // the saddle when none has one.
    REQUIRE(session.Undo());
    const wem::Document& document = session.Document();
    bool found = false;
    for (u32 c = 0; c < document.clips.size() && !found; ++c) {
        if (document.clips[c].model != 0 || edit::IsGlobalLoop(document.clips[c]))
            continue;
        for (u32 ms = 0; ms <= edit::ClipMs(document.clips[c]) && !found; ms += 250) {
            const edit::PoseTime at{c, ms, static_cast<i32>(ms)};
            if (!carries(Plan(session, {horse}, edit::TransformTool::Move, at))) {
                found = true;
                INFO("not carried in " << document.clips[c].name << " at " << ms << " ms");
                CHECK_FALSE(carries(Plan(session, {horse}, edit::TransformTool::Move, at)));
            }
        }
    }
    if (!found) {
        WARN("no Knight clip throws the rider: keyed out of the saddle in Stand instead");
        wem::Document& writable = session.Document();
        const edit::PoseTime at{stand, 500, 500};
        const edit::NodePose there = edit::PoseNodes(writable, 0, at);
        for (const u32 root : edit::FigureOf(writable.models[0].nodes, rider))
            edit::KeyStep(writable, 0, stand, root, at, there, Vector3f{0, 0, 40});
        CHECK_FALSE(carries(Plan(session, {horse}, edit::TransformTool::Move, at)));
    }
}

TEST_CASE("Blend fades a drag across the keys either side and holds the feet at each",
          "[anim][auto-ik][blend][corpus]") {
    // §7 on the HD Footman's baked Walk: no key outside the window changes, the
    // playhead takes the whole change, and the planted feet hold at every key
    // time inside the window.
    std::optional<wem::Document> footman = ShippedMdx("war3.w3mod/_hd.w3mod/units/human/footman/footman.mdx");
    if (!footman) {
        WARN("no HD Footman in the corpus");
        return;
    }
    edit::EditSession session(std::move(*footman), wem::ProfileId::Wc3Reforged);
    const u32 walk = ClipStarting(session.Document(), "Walk");
    REQUIRE(walk != wem::kInvalidIndex);
    // The drag's first key detaches Walk (§1.5), which moves its keys off the
    // model's shared timeline onto the clip's own; the copy compared against
    // is detached the same way, which leaves its picture as it was.
    wem::Document before = session.Document();
    edit::Detach(before, 0, walk);
    REQUIRE(walk != wem::kInvalidIndex);
    const u32 pelvis = NodeNamed(before, "pelvis_bind_jnt");
    const u32 left = NodeNamed(before, "bone_leg_left");
    const u32 right = NodeNamed(before, "bone_leg_right");
    const u32 centre = edit::ClipMs(before.clips[walk]) / 2;
    constexpr u32 kHalf = 200;
    const edit::PoseTime when{walk, centre, static_cast<i32>(centre)};
    const edit::AutoIkDrag drag = Plan(session, {pelvis}, edit::TransformTool::Move, when);
    REQUIRE(drag.action == edit::AutoIkAction::Body);
    const edit::NodePose press = edit::PoseNodes(before, 0, when);
    Apply(session, drag, Matrix44f::translation(Vector3f{0, 0, -10}), kHalf);
    const wem::Document& after = session.Document();

    // The playhead's change is whole.
    const edit::NodePose moved = edit::PoseNodes(after, 0, when);
    CHECK(Origin(moved.frame[pelvis]).z == Approx(Origin(press.frame[pelvis]).z - 10.0f).margin(1e-3));

    // No key outside the window changes, byte for byte.
    const wem::NodeTree& tree = after.models[0].nodes;
    std::vector<u32> inside;
    for (u32 n = 0; n < tree.size(); ++n) {
        for (const u8 kind : {edit::kTrsTranslation, edit::kTrsRotation, edit::kTrsScale}) {
            const wem::SubTrack* a = TrackOf(before, walk, n, kind);
            const wem::SubTrack* b = TrackOf(after, walk, n, kind);
            if (!a || !b)
                continue;
            const auto keyAt = [](const wem::SubTrack& track, usize k) {
                const usize stride = track.values.size() / std::max<usize>(track.times.size(), 1);
                return std::vector<u8>(track.values.begin() + k * stride, track.values.begin() + (k + 1) * stride);
            };
            for (usize k = 0; k < a->times.size(); ++k) {
                const u32 ms = edit::Milliseconds(a->times[k]);
                if (ms + kHalf > centre && ms < centre + kHalf) {
                    inside.push_back(ms);
                    continue;
                }
                const auto match = std::find(b->times.begin(), b->times.end(), a->times[k]);
                REQUIRE(match != b->times.end());
                CAPTURE(tree.nodes[n].name, ms);
                CHECK(keyAt(*a, k) == keyAt(*b, static_cast<usize>(match - b->times.begin())));
            }
        }
    }
    // The feet hold at every key time in the window.
    std::sort(inside.begin(), inside.end());
    inside.erase(std::unique(inside.begin(), inside.end()), inside.end());
    REQUIRE_FALSE(inside.empty());
    for (const u32 ms : inside) {
        const edit::PoseTime at{walk, ms, static_cast<i32>(ms)};
        const edit::NodePose was = edit::PoseNodes(before, 0, at);
        const edit::NodePose is = edit::PoseNodes(after, 0, at);
        for (const u32 ankle : {left, right}) {
            if (!edit::Planted(tree, ankle, was))
                continue;
            CAPTURE(ms, tree.nodes[ankle].name);
            CHECK((Origin(is.frame[ankle]) - Origin(was.frame[ankle])).length() < 0.01f);
        }
    }
}

TEST_CASE("Blend fades an FK drag across the window's keys and nothing past them",
          "[anim][blend]") {
    // §7 for a plain key drag: the key at the playhead takes the whole drag,
    // each of the window's own keys takes it weighed by a cosine of its
    // distance, and a key at or past the window's edge does not change. The
    // weight is 1 at the playhead and 0 at the edges.
    CHECK(edit::BlendWeight(400, 400, 300) == 1.0f);
    CHECK(edit::BlendWeight(700, 400, 300) == 0.0f);
    CHECK(edit::BlendWeight(100, 400, 300) == 0.0f);
    CHECK(edit::BlendWeight(600, 400, 300) == Approx(0.25f));
    CHECK(edit::BlendWeight(500, 400, 0) == 0.0f);

    edit::EditSession session = Session();
    wem::Document& document = session.Document();
    const u32 walk = ClipNamed(document, "Walk");
    const u32 plain = NodeNamed(document, "plain");
    // `plain` keys its translation at 0, 600 and 1000 ms of Walk.
    const edit::KeyDrag drag = edit::BeginKeyDrag(document, 0, walk);
    const std::vector<edit::BlendKey> keys =
        edit::BlendKeysOf(document, 0, walk, plain, edit::kTrsTranslation, 400, 300);
    REQUIRE(keys.size() == 1u);
    CHECK(keys[0].ms == 600u);
    // Nothing in the window at all when the window is 0.
    CHECK(edit::BlendKeysOf(document, 0, walk, plain, edit::kTrsTranslation, 400, 0).empty());

    const std::vector<u32> before = TimesOf(*TrackOf(document, walk, plain, edit::kTrsTranslation));
    const auto at = [&](u32 ms) {
        return Origin(edit::PoseNodes(document, 0, edit::PoseTime{walk, ms, static_cast<i32>(ms)}).frame[plain]);
    };
    const Vector3f was0 = at(0);
    const Vector3f was600 = at(600);
    const Vector3f was1000 = at(1000);
    const Vector3f step{4, -2, 6};
    const edit::PoseTime when{walk, 400, 400};
    const edit::NodeSolveFrame frame =
        edit::SolveFrameOf(document.models[0].nodes, edit::PoseNodes(document, 0, when), plain);
    std::vector<u8> was(sizeof(Vector3f));
    std::memcpy(was.data(), &frame.t, sizeof(Vector3f));
    const Vector3f was400 = at(400);
    edit::WriteKey(document, 0, walk, plain, edit::kTrsTranslation, 400,
                   edit::SolveKey(frame, edit::KeyTool::Move, Matrix44f::translation(step), Vector3f{1, 1, 1}),
                   was);
    edit::WriteBlendKeys(document, 0, walk, plain, edit::KeyTool::Move, keys, 400, 300,
                         Matrix44f::translation(step), Vector3f{1, 1, 1});
    CHECK((at(400) - (was400 + step)).length() < 1e-3f);
    CHECK((at(600) - (was600 + step * 0.25f)).length() < 1e-3f);
    CHECK((at(0) - was0).length() < 1e-4f);
    CHECK((at(1000) - was1000).length() < 1e-4f);
    // Only the playhead's key is new; the window's own key moved in place.
    std::vector<u32> expected = before;
    expected.push_back(400);
    std::sort(expected.begin(), expected.end());
    CHECK(TimesOf(*TrackOf(document, walk, plain, edit::kTrsTranslation)) == expected);
    edit::CancelKeyDrag(document, 0, drag);
}

TEST_CASE("Create Key writes the source's value and holds the destination's at 0", "[anim][a6]") {
    // Walk's pose at 600, keyed into Stand at 400 — where Stand does not key
    // `plain` yet, so A§5.3 brings a key at 0 as well. What that key holds is
    // the whole point of the second rule: what STAND showed before the paste,
    // not the pasted pose, or the animation would start already pasted.
    edit::EditSession session = Session();
    wem::Document& document = session.Document();
    const u32 walk = ClipNamed(document, "Walk");
    const u32 stand = ClipNamed(document, "Stand");
    const u32 plain = NodeNamed(document, "plain");
    const edit::NodePose source = edit::PoseNodes(document, 0, edit::PoseTime{walk, 600, 600});
    const edit::NodePose now = edit::PoseNodes(document, 0, edit::PoseTime{stand, 400, 400});
    REQUIRE((source.t[plain] - now.t[plain]).length() > 1e-3f);
    const std::vector<u32> nodes = {plain};

    const edit::AnimEdit edit = edit::CreateKeys(document, 0, stand, nodes, edit::kTrsTranslation,
                                                 400, source, now);
    REQUIRE_FALSE(edit.empty());
    const wem::SubTrack* track = TrackOf(document, stand, plain, edit::kTrsTranslation);
    REQUIRE(track != nullptr);
    const std::vector<u32> times = TimesOf(*track);
    const auto at = [&](u32 ms) {
        const auto it = std::find(times.begin(), times.end(), ms);
        REQUIRE(it != times.end());
        return ValueAt<Vector3f>(*track, static_cast<usize>(it - times.begin()));
    };
    // The pasted value, to the bit.
    const Vector3f pasted = at(400);
    CHECK(std::memcmp(&pasted, &source.t[plain], sizeof(Vector3f)) == 0);
    // And the key at 0 is the destination's, not the source's.
    const Vector3f held = at(0);
    CHECK(std::memcmp(&held, &now.t[plain], sizeof(Vector3f)) == 0);
}

TEST_CASE("Create Key moves the curve where Set Key would not", "[anim][a6]") {
    // The same value, at a time on the curve between two Hermite keys. Set Key
    // inserts by the exact split and the curve stays where it was; Create Key
    // inserts smooth, and a paste is meant to change the picture.
    const auto curveAfter = [](bool create) {
        edit::EditSession session = Session();
        wem::Document& document = session.Document();
        const u32 walk = ClipNamed(document, "Walk");
        const u32 plain = NodeNamed(document, "plain");
        const u32 channel = ChannelOf(document, plain, edit::kTrsTranslation);
        const std::vector<Vector3f> before = EveryMs(document, walk, channel);
        const edit::NodePose pose = edit::PoseNodes(document, 0, edit::PoseTime{walk, 300, 300});
        const std::vector<u32> nodes = {plain};
        if (create)
            edit::CreateKeys(document, 0, walk, nodes, edit::kTrsTranslation, 300, pose, pose);
        else
            edit::SetKeys(document, 0, walk, nodes, edit::kTrsTranslation, 300, pose);
        return WorstGap(before, EveryMs(document, walk, channel));
    };
    CHECK(curveAfter(false) < 1e-3f);
    CHECK(curveAfter(true) > 1e-3f);
}

TEST_CASE("no paste appends a channel", "[anim][a6]") {
    // A source pose differs from a node's rest only where some clip keys it,
    // so every channel Create Key writes already exists. Over the whole rig —
    // nodes keyed on all three, on one, and on none (the grandchild) — the
    // channel table is the same length afterwards.
    edit::EditSession session = Session();
    wem::Document& document = session.Document();
    const u32 walk = ClipNamed(document, "Walk");
    const u32 stand = ClipNamed(document, "Stand");
    std::vector<u32> every(document.models[0].nodes.size());
    for (u32 n = 0; n < every.size(); ++n)
        every[n] = n;
    const usize channels = document.models[0].animChannels.channels.size();
    const edit::AnimEdit edit = edit::CreateKeys(
        document, 0, stand, every, edit::kTrsAll, 400,
        edit::PoseNodes(document, 0, edit::PoseTime{walk, 600, 600}),
        edit::PoseNodes(document, 0, edit::PoseTime{stand, 400, 400}));
    CHECK_FALSE(edit.empty());
    CHECK(edit.appended.empty());
    CHECK(document.models[0].animChannels.channels.size() == channels);
}

TEST_CASE("a global loop is not a pose source", "[anim][a6]") {
    // It poses only the channels it runs, so a new animation cannot start
    // from one and the Sequences dialog does not offer it.
    edit::EditSession session = Session();
    wem::Document& document = session.Document();
    CHECK(edit::IsPoseSource(document, 0, ClipNamed(document, "Walk")));
    wem::Clip loop = document.clips[ClipNamed(document, "Walk")];
    loop.name = "Loop";
    loop.flags = loop.flags | wem::ClipFlags::AutoPlay | wem::ClipFlags::WorldClocked;
    document.clips.push_back(loop);
    CHECK_FALSE(edit::IsPoseSource(document, 0, static_cast<u32>(document.clips.size() - 1)));
    CHECK_FALSE(edit::IsPoseSource(document, 0, wem::kInvalidIndex));
}

TEST_CASE("Create Key copies a global loop on its own clock", "[anim][a6]") {
    // A clip poses the channels on its clock (§1.4): `plain` turns in the loop
    // and moves in Walk, so the loop gives its turn and Walk its move.
    edit::EditSession session = Session();
    wem::Document& document = session.Document();
    const u32 walk = ClipNamed(document, "Walk");
    const u32 stand = ClipNamed(document, "Stand");
    const u32 plain = NodeNamed(document, "plain");
    REQUIRE(session.Commit(edit::AddClip(document, 0, {"Blink", 1.0f, true, true})));
    const u32 loop = static_cast<u32>(document.clips.size() - 1);
    const Quaternion turned = Quaternion::from_axis_angle(Vector3f{0, 0, 1}, 0.3f);
    edit::WriteKey(document, 0, loop, plain, edit::kTrsRotation, 200, Bytes(turned), Bytes(Quaternion{0, 0, 0, 1}));
    CHECK(edit::PosesChannel(document, 0, loop, plain, edit::kTrsRotation));
    CHECK_FALSE(edit::PosesChannel(document, 0, loop, plain, edit::kTrsTranslation));
    CHECK(edit::PosesChannel(document, 0, walk, plain, edit::kTrsTranslation));
    CHECK_FALSE(edit::PosesChannel(document, 0, walk, plain, edit::kTrsRotation));

    // The loop at 200 with the playhead in Walk: its own clock moves there,
    // and the animations' stays where the playhead has it.
    const edit::PoseTime playhead{walk, 600, 0};
    const edit::NodePose source = edit::PoseNodes(document, 0, edit::SourceTime(document, 0, loop, 200, playhead));
    CHECK(Close(source.r[plain], turned, 1e-5f));
    CHECK((source.t[plain] - edit::PoseNodes(document, 0, playhead).t[plain]).length() < 1e-5f);

    // Keyed further along the loop, the turn alone.
    const std::vector<u32> nodes = {plain};
    const edit::NodePose now = edit::PoseNodes(document, 0, edit::PoseTime{loop, 700, 700});
    REQUIRE_FALSE(
        edit::CreateKeys(document, 0, loop, nodes, edit::kTrsAll, 700, source, now, std::nullopt, loop).empty());
    const wem::SubTrack* track = TrackOf(document, loop, plain, edit::kTrsRotation);
    REQUIRE(track != nullptr);
    const std::vector<u32> times = TimesOf(*track);
    const auto at = std::find(times.begin(), times.end(), 700u);
    REQUIRE(at != times.end());
    CHECK(Close(ValueAt<Quaternion>(*track, static_cast<usize>(at - times.begin())), turned, 1e-5f));

    // Stand cannot take the loop's turn, and the move in that pose is Walk's,
    // not the loop's to give. Nor does Walk's pose give the loop its turn.
    CHECK(edit::CreateKeys(document, 0, stand, nodes, edit::kTrsAll, 400, source,
                           edit::PoseNodes(document, 0, edit::PoseTime{stand, 400, 400}), std::nullopt, loop)
              .empty());
    CHECK(edit::CreateKeys(document, 0, loop, nodes, edit::kTrsAll, 400,
                           edit::PoseNodes(document, 0, edit::SourceTime(document, 0, walk, 600)),
                           edit::PoseNodes(document, 0, edit::PoseTime{loop, 400, 400}), std::nullopt, walk)
              .empty());
}

TEST_CASE("a mirrored Create Key writes on the pair, and nothing for a node with none",
          "[anim][a6]") {
    edit::EditSession session = Session();
    wem::Document& document = session.Document();
    wem::NodeTree& tree = document.models[0].nodes;
    const u32 walk = ClipNamed(document, "Walk");
    const u32 stand = ClipNamed(document, "Stand");
    // Two of the rig's bones renamed into a pair; `no_s` keeps a name with no
    // side in it and a pivot with no mirror, so it is the unmatched one.
    const u32 left = NodeNamed(document, "no_t");
    const u32 right = NodeNamed(document, "no_r");
    const u32 lone = NodeNamed(document, "no_s");
    tree.nodes[left].name = "arm_L";
    tree.nodes[right].name = "arm_R";
    const std::vector<u32> nodes = {left, lone};

    // Said before it is done.
    const edit::MirrorPlan plan = edit::PlanMirror(tree, nodes, edit::MirrorAxis::Y);
    CHECK(plan.pairs == std::vector<std::pair<u32, u32>>{{left, right}});
    CHECK(plan.unmatched == std::vector<u32>{lone});

    const edit::NodePose source = edit::PoseNodes(document, 0, edit::PoseTime{walk, 600, 600});
    const edit::NodePose now = edit::PoseNodes(document, 0, edit::PoseTime{stand, 400, 400});
    // What Stand SHOWS for the two, over its length. Not the sub-tracks'
    // bytes: the first write detaches the clip (§1.5), which rewrites every
    // one of them without changing what plays.
    const auto shown = [&](u32 node) {
        std::vector<Vector3f> out;
        for (const u32 ms : {0u, 250u, 400u, 700u, 1000u})
            out.push_back(edit::PoseNodes(document, 0, edit::PoseTime{stand, ms, static_cast<i32>(ms)}).t[node]);
        return out;
    };
    const std::vector<Vector3f> leftBefore = shown(left);
    const std::vector<Vector3f> loneBefore = shown(lone);
    edit::CreateKeys(document, 0, stand, nodes, edit::kTrsTranslation, 400, source, now,
                     edit::MirrorAxis::Y);

    // The pair holds the left arm's pose, reflected across Y.
    const wem::SubTrack* written = TrackOf(document, stand, right, edit::kTrsTranslation);
    REQUIRE(written != nullptr);
    const std::vector<u32> times = TimesOf(*written);
    const auto it = std::find(times.begin(), times.end(), 400u);
    REQUIRE(it != times.end());
    const Vector3f value = ValueAt<Vector3f>(*written, static_cast<usize>(it - times.begin()));
    const Vector3f want{source.t[left].x, -source.t[left].y, source.t[left].z};
    CHECK((value - want).length() < 1e-5f);
    // The left arm and the lone bone are exactly as they were.
    CHECK(WorstGap(shown(left), leftBefore) < 1e-5f);
    CHECK(WorstGap(shown(lone), loneBefore) < 1e-5f);
}

TEST_CASE("a pasted pose is the copied one at the new time, in one entry", "[anim][w3]") {
    // Pose ▸'s Copy and Paste (EDIT_MODE_READABILITY_DESIGN.md §11.2). What is
    // copied is the node's OWN transform — its local T, R and S — so at 700 it
    // holds exactly what it held at 250 relative to its parent, wherever the
    // animated root has taken that parent. And the paste undoes in one step.
    edit::EditSession session = Session();
    wem::Document& document = session.Document();
    const u32 walk = ClipNamed(document, "Walk");
    const u32 plain = NodeNamed(document, "plain");
    const std::vector<u32> nodes = {plain};
    const edit::PoseTime from{walk, 250, 250};
    const edit::PoseTime to{walk, 700, 700};
    const edit::PoseCopy copy{edit::PoseNodes(document, 0, from), nodes};
    const Vector3f was = Origin(edit::PoseNodes(document, 0, from).frame[plain]);
    REQUIRE((Origin(edit::PoseNodes(document, 0, to).frame[plain]) - was).length() > 1e-3f);
    const wem::Document before = document;

    edit::AnimEdit edit = edit::CreateKeys(document, 0, walk, copy.nodes, edit::kTrsAll, 700,
                                           copy.pose, edit::PoseNodes(document, 0, to));
    REQUIRE_FALSE(edit.empty());
    const edit::NodePose pasted = edit::PoseNodes(document, 0, to);
    CHECK((pasted.t[plain] - copy.pose.t[plain]).length() < 1e-4f);
    // Keyed at 700 and nowhere new beside it.
    CHECK(TimesOf(*TrackOf(document, walk, plain, edit::kTrsTranslation)) ==
          std::vector<u32>{0, 600, 700, 1000});

    REQUIRE(session.Commit(std::move(edit)));
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), before));
}

TEST_CASE("Multicopy Keys keys every place as Create Key would and undoes in one step", "[anim][a6]") {
    // Walk's pose at 600 onto Stand's two ends, a third animation's start and a
    // later time of Walk itself. Each place holds what Create Key writes there
    // alone, and the four are one entry.
    edit::EditSession session = Session();
    wem::Document& document = session.Document();
    const u32 walk = ClipNamed(document, "Walk");
    const u32 stand = ClipNamed(document, "Stand");
    const u32 plain = NodeNamed(document, "plain");
    REQUIRE(session.Commit(edit::AddClip(document, 0, {"Stand 2", 0.5f, false, true})));
    const u32 second = static_cast<u32>(document.clips.size() - 1);
    const std::vector<u32> nodes = {plain};
    const edit::NodePose source = edit::PoseNodes(document, 0, edit::SourceTime(document, 0, walk, 600));
    const std::vector<edit::KeyPlace> places = {{stand, 0}, {stand, 1000}, {second, 0}, {walk, 800}};
    const wem::Document before = document;

    wem::Document single = document;
    for (const edit::KeyPlace& place : places)
        edit::CreateKeys(single, 0, place.clip, nodes, edit::kTrsAll, place.ms, source,
                         edit::PoseNodes(single, 0, edit::PoseTime{place.clip, place.ms, static_cast<i32>(place.ms)}),
                         std::nullopt, walk);

    edit::AnimEdit edit = edit::CopyKeysTo(document, 0, places, nodes, edit::kTrsAll, source, std::nullopt, walk);
    REQUIRE_FALSE(edit.empty());
    CHECK(edit.clips.size() == 3u);
    CHECK(edit.appended.empty());
    CHECK(wem::SameReflected(document, single));
    for (const edit::KeyPlace& place : places) {
        const edit::NodePose there =
            edit::PoseNodes(document, 0, edit::PoseTime{place.clip, place.ms, static_cast<i32>(place.ms)});
        INFO(document.clips[place.clip].name << " at " << place.ms);
        CHECK((there.t[plain] - source.t[plain]).length() < 1e-4f);
    }

    REQUIRE(session.Commit(std::move(edit)));
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), before));
}

TEST_CASE("Multicopy Keys keeps a place within its clip and writes it once", "[anim][a6]") {
    // A time past the end is the end, so the end named twice is one key; a
    // clip that is not the model's is no place at all.
    edit::EditSession session = Session();
    wem::Document& document = session.Document();
    const u32 walk = ClipNamed(document, "Walk");
    const u32 stand = ClipNamed(document, "Stand");
    const u32 plain = NodeNamed(document, "plain");
    const std::vector<u32> nodes = {plain};
    const edit::NodePose source = edit::PoseNodes(document, 0, edit::SourceTime(document, 0, walk, 600));
    const edit::NodePose shown = edit::PoseNodes(document, 0, edit::PoseTime{stand, 1000, 1000});
    REQUIRE((source.t[plain] - shown.t[plain]).length() > 1e-3f);

    const std::vector<edit::KeyPlace> nowhere = {{wem::kInvalidIndex, 0}};
    CHECK(edit::CopyKeysTo(document, 0, nowhere, nodes, edit::kTrsAll, source, std::nullopt, walk).empty());
    CHECK(edit::CopyKeysTo(document, 0, {}, nodes, edit::kTrsAll, source, std::nullopt, walk).empty());

    const std::vector<edit::KeyPlace> places = {{stand, 5000}, {stand, 1000}, {wem::kInvalidIndex, 0}};
    REQUIRE_FALSE(
        edit::CopyKeysTo(document, 0, places, nodes, edit::kTrsTranslation, source, std::nullopt, walk).empty());
    const wem::SubTrack* track = TrackOf(document, stand, plain, edit::kTrsTranslation);
    REQUIRE(track != nullptr);
    // The end, and the key at 0 a first key away from it brings: what Stand
    // showed there before.
    REQUIRE(TimesOf(*track) == std::vector<u32>{0, 1000});
    const Vector3f held = ValueAt<Vector3f>(*track, 0);
    const Vector3f pasted = ValueAt<Vector3f>(*track, 1);
    CHECK(std::memcmp(&held, &shown.t[plain], sizeof(Vector3f)) == 0);
    CHECK(std::memcmp(&pasted, &source.t[plain], sizeof(Vector3f)) == 0);
}

TEST_CASE("a trail dot's drag keys the dot's millisecond and not the playhead's",
          "[anim][a3]") {
    // G-A3, EDIT_MODE_READABILITY_DESIGN.md §10.3: the existing key drag with the
    // time taken from the dot. The playhead is left well away from it, so a
    // drag that wrote at the playhead instead could not pass by accident.
    edit::EditSession session = Session();
    wem::Document& document = session.Document();
    const u32 walk = ClipNamed(document, "Walk");
    const u32 plain = NodeNamed(document, "plain");
    session.Timeline().clip = walk;
    session.Timeline().ms = 100;
    const u32 dot = 600;
    const edit::PoseTime atDot{walk, dot, static_cast<i32>(dot)};
    const Vector3f pressed = Origin(edit::PoseNodes(document, 0, atDot).frame[plain]);
    const std::vector<u32> times = TimesOf(*TrackOf(document, walk, plain, edit::kTrsTranslation));
    REQUIRE(times == std::vector<u32>{0, 600, 1000});
    const wem::Document before = document;

    // Two frames of one gesture: the second REPLACES the first, because each is
    // written over the press's base, so the node ends 5 up and not 7.
    const edit::KeyDrag drag = edit::BeginKeyDrag(document, 0, walk);
    edit::DragTrailKey(document, 0, drag, plain, dot, Matrix44f::translation(Vector3f{0, 0, 2}));
    const Matrix44f last = Matrix44f::translation(Vector3f{0, 0, 5});
    edit::DragTrailKey(document, 0, drag, plain, dot, last);
    edit::AnimEdit edit = edit::EndTrailDrag(document, 0, drag, last);
    REQUIRE_FALSE(edit.empty());

    // Keyed at the dot and nowhere else: the same three times, none at 100.
    CHECK(TimesOf(*TrackOf(document, walk, plain, edit::kTrsTranslation)) == times);
    const Vector3f moved = Origin(edit::PoseNodes(document, 0, atDot).frame[plain]);
    CHECK((moved - (pressed + Vector3f{0, 0, 5})).length() < 1e-3f);

    // One entry for the whole gesture: one undo takes all of it back.
    REQUIRE(session.Commit(std::move(edit)));
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), before));
}

TEST_CASE("a trail dot dragged away and back commits nothing", "[anim][a3]") {
    // The first write detaches a Warcraft III clip (§1.5), so a diff of the
    // gesture would not come out empty on its own: the release decides on the
    // VALUE, and a dot that ended where it began leaves the document as it
    // was on the press and no entry to undo.
    edit::EditSession session = Session();
    wem::Document& document = session.Document();
    const u32 walk = ClipNamed(document, "Walk");
    const u32 plain = NodeNamed(document, "plain");
    const wem::Document press = document;

    const edit::KeyDrag drag = edit::BeginKeyDrag(document, 0, walk);
    edit::DragTrailKey(document, 0, drag, plain, 600, Matrix44f::translation(Vector3f{0, 0, 3}));
    edit::DragTrailKey(document, 0, drag, plain, 600, Matrix44f::identity());
    const edit::AnimEdit edit = edit::EndTrailDrag(document, 0, drag, Matrix44f::identity());
    CHECK(edit.empty());
    CHECK(wem::SameReflected(session.Document(), press));
}

TEST_CASE("a key on the footman's head survives a save and Walk does not move", "[anim][a2][corpus]") {
    const char* path = "C:/Projects/WhiteoutLib/Corpus/MDL/war3.w3mod/_hd.w3mod/units/human/footman/footman.mdx";
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        WARN("no footman at " << path);
        return;
    }
    const std::vector<u8> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    wem::MdxConverter converter;
    wem::Result<wem::Document> imported = converter.importFromBytes(std::span<const u8>(bytes));
    REQUIRE(imported.ok());
    wem::Document document = std::move(*imported.value);
    const auto clipStarting = [](const wem::Document& d, const std::string& prefix) {
        for (u32 c = 0; c < d.clips.size(); ++c)
            if (d.clips[c].name.rfind(prefix, 0) == 0)
                return c;
        return wem::kInvalidIndex;
    };
    const auto lower = [](std::string s) {
        for (char& ch : s)
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        return s;
    };
    const u32 stand = clipStarting(document, "Stand");
    const u32 walk = clipStarting(document, "Walk");
    REQUIRE(stand != wem::kInvalidIndex);
    REQUIRE(walk != wem::kInvalidIndex);
    const wem::NodeTree& tree = document.models[0].nodes;
    u32 head = wem::kInvalidNode;
    for (u32 n = 0; n < tree.size() && head == wem::kInvalidNode; ++n)
        if (lower(tree.nodes[n].name).find("head") != std::string::npos)
            head = n;
    REQUIRE(head != wem::kInvalidNode);
    INFO("head is " << tree.nodes[head].name);

    // Walk's first frame before the edit, by node name.
    const auto framesByName = [](const wem::Document& d, u32 clip) {
        std::map<std::string, Matrix44f> frames;
        const edit::NodePose pose = edit::PoseNodes(d, 0, {clip, 0, 0});
        for (u32 n = 0; n < d.models[0].nodes.size(); ++n)
            frames[d.models[0].nodes.nodes[n].name] = pose.frame[n];
        return frames;
    };
    const std::map<std::string, Matrix44f> walkBefore = framesByName(document, walk);

    // Turn the head half a radian about the vertical, at 0.5 s of Stand.
    const edit::PoseTime at{stand, 500, 500};
    const edit::NodePose pose = edit::PoseNodes(document, 0, at);
    const edit::NodeSolveFrame solve = edit::SolveFrameOf(tree, pose, head);
    const Vector3f origin{pose.frame[head].data[3][0], pose.frame[head].data[3][1], pose.frame[head].data[3][2]};
    const Matrix44f r = Matrix44f::rotation(Quaternion::from_axis_angle(Vector3f{0, 0, 1}, 0.5f)).transpose();
    Matrix44f linear = Matrix44f::identity();
    for (i32 i = 0; i < 3; ++i)
        for (i32 j = 0; j < 3; ++j)
            linear.data[i][j] = r.data[i][j];
    const Matrix44f delta = Matrix44f::translation(-origin) * linear * Matrix44f::translation(origin);
    const std::vector<u8> value = edit::SolveKey(solve, edit::KeyTool::Rotate, delta, Vector3f{1, 1, 1});
    edit::WriteKey(document, 0, stand, head, edit::kTrsRotation, 500, value, Bytes(solve.r));
    Quaternion written{};
    std::memcpy(&written, value.data(), sizeof(Quaternion));

    const wem::Result<std::vector<u8>> saved = converter.exportToBytes(document, wem::ProfileId::Wc3Reforged, 0);
    REQUIRE(saved.ok());
    const wem::Result<wem::Document> reopened =
        converter.importFromBytes(std::span<const u8>(saved.value->data(), saved.value->size()));
    REQUIRE(reopened.ok());

    // The key is there, at 0.5 s of Stand, with the value written.
    const u32 stand2 = clipStarting(*reopened.value, "Stand");
    const u32 walk2 = clipStarting(*reopened.value, "Walk");
    REQUIRE(stand2 != wem::kInvalidIndex);
    REQUIRE(walk2 != wem::kInvalidIndex);
    u32 head2 = wem::kInvalidNode;
    const wem::NodeTree& tree2 = reopened->models[0].nodes;
    for (u32 n = 0; n < tree2.size(); ++n)
        if (tree2.nodes[n].name == tree.nodes[head].name)
            head2 = n;
    REQUIRE(head2 != wem::kInvalidNode);
    const wem::AnimChannel* channel = edit::TrsChannel(reopened->models[0], head2, edit::kTrsRotation);
    REQUIRE(channel != nullptr);
    const std::vector<u32> times = edit::KeyTimes(*reopened.value, stand2, channel->id);
    CHECK(std::find(times.begin(), times.end(), 500u) != times.end());
    const std::vector<edit::CurveKey<Quaternion>> keys =
        edit::DecodeKeys<Quaternion>(*edit::FindSubTrack(reopened->clips[stand2], channel->id));
    bool found = false;
    for (const edit::CurveKey<Quaternion>& key : keys)
        if (key.time > 0.0f && edit::Milliseconds(key.time) == 500u) {
            found = true;
            CHECK(std::abs(std::abs(key.value.normalized().dot(written.normalized())) - 1.0f) < 1e-5f);
        }
    CHECK(found);

    // And Walk's first frame has not moved: no bracket key of the edited Stand
    // came back into it.
    const std::map<std::string, Matrix44f> walkAfter = framesByName(*reopened.value, walk2);
    u32 compared = 0;
    for (const auto& [name, frame] : walkBefore) {
        const auto after = walkAfter.find(name);
        if (after == walkAfter.end())
            continue;
        INFO("node " << name);
        CHECK(Close(frame, after->second, 1e-3f));
        ++compared;
    }
    CHECK(compared == walkBefore.size());
}

TEST_CASE("an explicit rig's key lands where the gizmo put it, on a channel its clip did not key",
          "[anim][a4][sc2]") {
    // EDIT_MODE_SC2_PROFILE_PLAN.md G-S3b, device-free: a StarCraft II rig
    // composes each node's whole local under its parent's frame, and a child
    // no clip keys yet takes its first key from the solve.
    wem::Document document;
    document.declare(wem::ProfileId::Sc2);
    document.defaultProfile = wem::ProfileId::Sc2;
    wem::Model& model = document.models.emplace_back();
    model.nodes.rig = wem::RigConvention::ExplicitBind;
    const auto add = [&](const char* name, u32 parent, const wem::Transform& local) {
        wem::Node node;
        node.name = name;
        node.parent = parent;
        node.kind = wem::NodeKind::Bone;
        node.resetPayloadForKind();
        node.local = local;
        return model.nodes.add(std::move(node));
    };
    wem::Transform hipRest;
    hipRest.translation = Vector3f{0, 0, 0.6f};
    hipRest.rotation = Quaternion::from_axis_angle(Vector3f{0, 0, 1}, 0.4f);
    hipRest.scale = Vector3f{0.8f, 0.8f, 0.8f};
    wem::Transform thighRest;
    thighRest.translation = Vector3f{0.1f, 0, -0.2f};
    thighRest.rotation = Quaternion::from_axis_angle(Vector3f{1, 0, 0}, -0.3f);
    const u32 root = add("Root", wem::kInvalidNode, wem::Transform{});
    const u32 hip = add("Hip", root, hipRest);
    const u32 thigh = add("Thigh", hip, thighRest);

    wem::AnimChannel turn;
    turn.id = model.animChannels.nextFreeId();
    turn.target.kind = wem::TrackTarget::Kind::Node;
    turn.target.node = hip;
    turn.target.channel = wem::Channel::Rotation;
    turn.valueType = wem::geom::AttrType::Quat;
    model.animChannels.add(turn);
    wem::Clip walk;
    walk.name = "Walk";
    walk.model = 0;
    walk.duration = 1.0f;
    // Read as the game reads it, as the `.m3` import states every clip, and
    // looping: a StarCraft II track wraps at its own last key.
    walk.readRule = wem::ReadRule::Sc2;
    walk.looping = true;
    wem::SubTrack track;
    track.channel = turn.id;
    track.interp = wem::Interpolation::Slerp;
    track.times = {0.0f, 1.0f};
    // Held: a turn the StarCraft II rule lerps raw between two keys is no
    // rotation at all between them, and no key turns a child exactly under it.
    for (const f32 angle : {0.64f, 0.64f}) {
        const std::vector<u8> bytes = Bytes(Quaternion::from_axis_angle(Vector3f{0, 0, 1}, angle));
        track.values.insert(track.values.end(), bytes.begin(), bytes.end());
    }
    walk.containers.emplace_back().subTracks.push_back(track);
    document.clips.push_back(walk);

    for (const edit::KeyTool tool : {edit::KeyTool::Move, edit::KeyTool::Rotate}) {
        INFO("tool " << static_cast<int>(tool));
        wem::Document keyed = document;
        const u32 ms = 300;
        const edit::PoseTime at{0, ms, static_cast<i32>(ms)};
        const edit::NodePose pose = edit::PoseNodes(keyed, 0, at);
        const edit::NodeSolveFrame solve = edit::SolveFrameOf(keyed.models[0].nodes, pose, thigh);
        const Matrix44f frame = pose.frame[thigh];
        // The solve composes the node as the Animator does.
        CHECK(Close(edit::ComposeNodeOf(keyed.models[0].nodes, pose, thigh, pose.t[thigh], pose.r[thigh],
                                        pose.s[thigh])
                        .frame,
                    frame, 1e-4f));
        const Matrix44f delta = tool == edit::KeyTool::Move
                                    ? Matrix44f::translation(Vector3f{0.05f, -0.03f, 0.02f})
                                    : TurnAbout(Origin(frame), Vector3f{0.2f, 0.9f, 0.4f}.normalized(), 0.5f);
        const std::vector<u8> value = edit::SolveKey(solve, tool, delta, Vector3f{1, 1, 1});
        const std::vector<u8> shown = tool == edit::KeyTool::Rotate ? Bytes(solve.r) : Bytes(solve.t);
        edit::WriteKey(keyed, 0, 0, thigh, edit::KindOf(tool), ms, value, shown);
        const edit::NodePose moved = edit::PoseNodes(keyed, 0, at);
        CHECK(Close(moved.frame[thigh], frame * delta, 1e-4f));
        // The track's first key keys the clip's end too, or the track would
        // wrap at the playhead and play what it held before.
        const wem::AnimChannel* channel = edit::TrsChannel(keyed.models[0], thigh, edit::KindOf(tool));
        REQUIRE(channel != nullptr);
        const wem::SubTrack* written = edit::FindSubTrack(keyed.clips[0], channel->id);
        REQUIRE(written != nullptr);
        CHECK(written->times.back() == Approx(1.0f));
    }
}

TEST_CASE("a still playhead on a StarCraft II track's last key shows it and a drag there", "[anim][a4][sc2]") {
    // A user's looping Pose 01 (3 s) with its end keys deleted: the arm keyed
    // at 0 and 1.7 s. A looping StarCraft II track wraps at its own last key,
    // so the paused playhead on 1.7 s read the key at 0 and a rotate there
    // changed a key the view never showed.
    wem::Document document;
    document.declare(wem::ProfileId::Sc2);
    document.defaultProfile = wem::ProfileId::Sc2;
    wem::Model& model = document.models.emplace_back();
    model.nodes.rig = wem::RigConvention::ExplicitBind;
    wem::Node bone;
    bone.name = "Bone ARM R";
    bone.kind = wem::NodeKind::Bone;
    bone.resetPayloadForKind();
    bone.local.translation = Vector3f{0, 0.15f, 0};
    const u32 arm = model.nodes.add(std::move(bone));

    wem::AnimChannel turn;
    turn.id = model.animChannels.nextFreeId();
    turn.target.kind = wem::TrackTarget::Kind::Node;
    turn.target.node = arm;
    turn.target.channel = wem::Channel::Rotation;
    turn.valueType = wem::geom::AttrType::Quat;
    model.animChannels.add(turn);
    const Quaternion first = Quaternion::from_axis_angle(Vector3f{0, 0, 1}, 0.2f);
    const Quaternion last = Quaternion::from_axis_angle(Vector3f{1, 0, 0}, 0.9f);
    wem::Clip clip;
    clip.name = "Pose 01";
    clip.model = 0;
    clip.duration = 3.0f;
    clip.readRule = wem::ReadRule::Sc2;
    clip.looping = true;
    wem::SubTrack track;
    track.channel = turn.id;
    track.interp = wem::Interpolation::Linear;
    track.times = {0.0f, 1.7f};
    for (const Quaternion& q : {first, last}) {
        const std::vector<u8> bytes = Bytes(q);
        track.values.insert(track.values.end(), bytes.begin(), bytes.end());
    }
    clip.containers.emplace_back().subTracks.push_back(track);
    document.clips.push_back(clip);

    const auto still = [](u32 ms) {
        edit::PoseTime at{0, ms, static_cast<i32>(ms)};
        at.holdTrackEnds = true;
        return at;
    };
    // A play keeps the game's wrap; only a still playhead holds, and only on
    // the wrap itself.
    CHECK(Close(edit::PoseNodes(document, 0, edit::PoseTime{0, 1700, 1700}).r[arm], first, 1e-5f));
    CHECK(Close(edit::PoseNodes(document, 0, still(1700)).r[arm], last, 1e-5f));
    CHECK(Close(edit::PoseNodes(document, 0, still(2050)).r[arm],
                edit::PoseNodes(document, 0, edit::PoseTime{0, 2050, 2050}).r[arm], 1e-5f));
    // The timeline's mix carries it too.
    wem::Mix mix;
    mix.plays.push_back(wem::Play{0, 1.7f, 1.0f, true});
    mix.worldSeconds = 1.7f;
    edit::PoseTime mixed = still(1700);
    mixed.mix = &mix;
    CHECK(Close(edit::PoseNodes(document, 0, mixed).r[arm], last, 1e-5f));
    // The panel's field reads the same key.
    std::vector<u8> field = edit::SampleChannel(document, 0, turn, still(1700));
    REQUIRE(field.size() == sizeof(Quaternion));
    Quaternion read{};
    std::memcpy(&read, field.data(), sizeof(Quaternion));
    CHECK(Close(read, last, 1e-5f));

    // On the last key, and past it, where the drag's key becomes the last.
    for (const u32 ms : {1700u, 2050u}) {
        INFO("ms " << ms);
        wem::Document keyed = document;
        const edit::NodePose pose = edit::PoseNodes(keyed, 0, still(ms));
        const edit::NodeSolveFrame solve = edit::SolveFrameOf(keyed.models[0].nodes, pose, arm);
        const Matrix44f frame = pose.frame[arm];
        const Matrix44f delta = TurnAbout(Origin(frame), Vector3f{1, 0, 0}, -0.8f);
        const std::vector<u8> value = edit::SolveKey(solve, edit::KeyTool::Rotate, delta, Vector3f{1, 1, 1});
        edit::WriteKey(keyed, 0, 0, arm, edit::kTrsRotation, ms, value, Bytes(solve.r));
        const edit::NodePose moved = edit::PoseNodes(keyed, 0, still(ms));
        // The key the drag wrote is the track's last, and the picture.
        const wem::SubTrack* written = edit::FindSubTrack(keyed.clips[0], turn.id);
        REQUIRE(written != nullptr);
        REQUIRE(written->times.back() == Approx(static_cast<f32>(ms) / 1000.0f));
        Quaternion key{};
        std::memcpy(&key, written->values.data() + written->values.size() - sizeof(Quaternion), sizeof(Quaternion));
        CHECK(Close(moved.r[arm], key, 1e-5f));
        // From a key it lands where the gizmo put it. Between keys it starts
        // from the raw lerp, which is no rotation (as G-S3b's case above says).
        if (ms == 1700)
            CHECK(Close(moved.frame[arm], frame * delta, 1e-4f));
    }
}

TEST_CASE("a rotation key goes in its neighbours' hemisphere, which the raw lerp plays", "[anim][a4][sc2]") {
    // A user's marine: Bone Stomach rests near a half turn, where a key's sign
    // is the decomposition's choice. Rotated at 300 ms, its key came out in the
    // other hemisphere from the keys either side; StarCraft II lerps the stored
    // components, so the body squashed and spun through both spans.
    wem::Document document;
    document.declare(wem::ProfileId::Sc2);
    document.defaultProfile = wem::ProfileId::Sc2;
    wem::Model& model = document.models.emplace_back();
    model.nodes.rig = wem::RigConvention::ExplicitBind;
    wem::Node bone;
    bone.name = "Bone Stomach";
    bone.kind = wem::NodeKind::Bone;
    bone.resetPayloadForKind();
    const u32 stomach = model.nodes.add(std::move(bone));

    wem::AnimChannel turn;
    turn.id = model.animChannels.nextFreeId();
    turn.target.kind = wem::TrackTarget::Kind::Node;
    turn.target.node = stomach;
    turn.target.channel = wem::Channel::Rotation;
    turn.valueType = wem::geom::AttrType::Quat;
    model.animChannels.add(turn);
    const Quaternion rest = Quaternion{0.009f, 0.707f, -0.707f, 0.009f}.normalized();
    wem::Clip attack;
    attack.name = "Attack";
    attack.model = 0;
    attack.duration = 1.0f;
    attack.readRule = wem::ReadRule::Sc2;
    attack.looping = true;
    wem::SubTrack track;
    track.channel = turn.id;
    track.interp = wem::Interpolation::Slerp;
    track.times = {0.0f, 0.5f, 1.0f};
    for (usize k = 0; k < track.times.size(); ++k) {
        const std::vector<u8> bytes = Bytes(rest);
        track.values.insert(track.values.end(), bytes.begin(), bytes.end());
    }
    attack.containers.emplace_back().subTracks.push_back(track);
    document.clips.push_back(attack);

    // 53 degrees from the rest, written with the sign the file got.
    const Quaternion turned = Quaternion{0.3205f, 0.6022f, -0.6649f, -0.3043f}.normalized();
    for (const u32 ms : {300u, 500u}) {
        INFO((ms == 300u ? "inserted" : "replaced") << " at " << ms);
        wem::Document keyed = document;
        edit::WriteKey(keyed, 0, 0, stomach, edit::kTrsRotation, ms, Bytes(-turned), Bytes(rest));
        const std::vector<edit::CurveKey<Quaternion>> keys =
            edit::DecodeKeys<Quaternion>(*edit::FindSubTrack(keyed.clips[0], turn.id));
        REQUIRE(keys.size() == 3u + (ms == 300u ? 1u : 0u));
        for (usize k = 1; k < keys.size(); ++k)
            CHECK(keys[k].value.dot(keys[k - 1].value) > 0.0f);
        // Halfway into the span, as sampled: a 53 degree span costs the raw lerp
        // cos(13°) of its length, where the flipped pair fell to 0.23.
        const edit::NodePose pose = edit::PoseNodes(keyed, 0, edit::PoseTime{0, ms / 2, static_cast<i32>(ms / 2)});
        CHECK(pose.r[stomach].length() > 0.95f);
    }
}

TEST_CASE("a long turn keyed from both its ends has one sign throughout", "[anim][a4][sc2]") {
    // As a goal's fit keys it: the ends, then the worst sample between. Past a
    // half turn the two runs of keys meet on opposite signs, and the zergling's
    // rear feet spun half round for a frame at each such seam.
    wem::Document document;
    document.declare(wem::ProfileId::Sc2);
    document.defaultProfile = wem::ProfileId::Sc2;
    wem::Model& model = document.models.emplace_back();
    model.nodes.rig = wem::RigConvention::ExplicitBind;
    wem::Node bone;
    bone.name = "goal";
    bone.kind = wem::NodeKind::Bone;
    bone.resetPayloadForKind();
    const u32 goal = model.nodes.add(std::move(bone));
    wem::AnimChannel turn;
    turn.id = model.animChannels.nextFreeId();
    turn.target.kind = wem::TrackTarget::Kind::Node;
    turn.target.node = goal;
    turn.target.channel = wem::Channel::Rotation;
    turn.valueType = wem::geom::AttrType::Quat;
    model.animChannels.add(turn);
    wem::Clip clip;
    clip.name = "Stand";
    clip.model = 0;
    clip.duration = 1.0f;
    clip.readRule = wem::ReadRule::Sc2;
    wem::SubTrack track;
    track.channel = turn.id;
    track.interp = wem::Interpolation::Slerp;
    // What the file shipped past the turn: a pair on opposite signs, its own.
    const auto at = [](f32 degrees) {
        const Quaternion q = Quaternion::from_axis_angle(Vector3f{0, 0, 1}, degrees * 3.14159265f / 180.0f);
        return q.w < 0.0f ? -q : q;
    };
    track.times = {0.9f, 1.0f};
    for (const Quaternion& q : {at(10.0f), -at(12.0f)}) {
        const std::vector<u8> bytes = Bytes(q);
        track.values.insert(track.values.end(), bytes.begin(), bytes.end());
    }
    clip.containers.emplace_back().subTracks.push_back(track);
    document.clips.push_back(clip);

    for (const u32 ms : {0u, 800u, 400u, 200u, 600u, 100u, 300u, 500u, 700u})
        edit::WriteKey(document, 0, 0, goal, edit::kTrsRotation, ms, Bytes(at(0.4f * static_cast<f32>(ms))),
                       Bytes(at(0.0f)));
    const std::vector<edit::CurveKey<Quaternion>> keys =
        edit::DecodeKeys<Quaternion>(*edit::FindSubTrack(document.clips[0], turn.id));
    REQUIRE(keys.size() == 11);
    for (usize k = 1; k + 1 < keys.size(); ++k) {
        INFO("key " << k);
        CHECK(keys[k].value.dot(keys[k - 1].value) > 0.0f);
    }
    CHECK(keys[10].value.dot(keys[9].value) < 0.0f);
    for (u32 ms = 0; ms <= 800; ms += 10)
        CHECK(edit::PoseNodes(document, 0, edit::PoseTime{0, ms, static_cast<i32>(ms)}).r[goal].length() > 0.95f);
}

// ---- Tween (EDIT_MODE_ANIMATION_NEXT_PLAN.md P1) -------------------------------------

namespace {

/// The key of @p track at @p ms, its index, or none.
std::optional<usize> KeyIndexAt(const wem::SubTrack& track, u32 ms) {
    for (usize k = 0; k < track.times.size(); ++k)
        if (std::lround(track.times[k] * 1000.0f) == static_cast<long>(ms))
            return k;
    return std::nullopt;
}

} // namespace

TEST_CASE("Tween keys a breakdown part of the way between the keys either side", "[anim][tween]") {
    edit::EditSession session = Session();
    wem::Document& document = session.Document();
    const u32 stand = ClipNamed(document, "Stand");
    const u32 root = NodeNamed(document, "root");
    const wem::SubTrack* before = TrackOf(document, stand, root, edit::kTrsRotation);
    REQUIRE(before != nullptr);
    const Quaternion a = Quaternion::from_axis_angle(Vector3f{0, 0, 1}, 0.6f);
    const Quaternion b = Quaternion::from_axis_angle(Vector3f{0.3f, 0.8f, 0.52f}.normalized(), 1.1f);
    const f32 apart = DegreesApart(a, b);
    const std::vector<u32> nodes{root};

    // Halfway: the slerp's half, as far from each key.
    const wem::Document start = document;
    edit::TweenCount count;
    REQUIRE(session.Commit(edit::TweenKeys(document, 0, stand, nodes, edit::kTrsRotation, 500, 0.5f, &count)));
    CHECK(count.written == 1u);
    CHECK(count.skipped == 0u);
    const wem::SubTrack* half = TrackOf(document, stand, root, edit::kTrsRotation);
    REQUIRE(half != nullptr);
    const std::optional<usize> at = KeyIndexAt(*half, 500);
    REQUIRE(at.has_value());
    const Quaternion mid = ValueAt<Quaternion>(*half, *at);
    CHECK(DegreesApart(mid, a) == Approx(apart * 0.5f).margin(0.01));
    CHECK(DegreesApart(mid, b) == Approx(apart * 0.5f).margin(0.01));
    // One entry, which undoes to the byte.
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), start));

    // Past the second key by a fifth of the turn.
    REQUIRE(session.Commit(edit::TweenKeys(document, 0, stand, nodes, edit::kTrsRotation, 500, 1.2f)));
    const wem::SubTrack* over = TrackOf(document, stand, root, edit::kTrsRotation);
    const Quaternion past = ValueAt<Quaternion>(*over, *KeyIndexAt(*over, 500));
    CHECK(DegreesApart(past, b) == Approx(apart * 0.2f).margin(0.01));
    CHECK(DegreesApart(past, a) == Approx(apart * 1.2f).margin(0.01));
}

TEST_CASE("Tween skips a channel keyed on one side, and a key at the time keeps its tangents", "[anim][tween]") {
    edit::EditSession session = Session();
    wem::Document& document = session.Document();
    const u32 walk = ClipNamed(document, "Walk");
    const u32 plain = NodeNamed(document, "plain");
    const std::vector<u32> nodes{plain};

    // At the clip's last key there is nothing after it.
    edit::TweenCount count;
    const edit::AnimEdit none = edit::TweenKeys(document, 0, walk, nodes, edit::kTrsTranslation, 1000, 0.5f, &count);
    CHECK(none.empty());
    CHECK(count.skipped == 1u);
    CHECK(count.written == 0u);

    // The Hermite key at 600 ms between 0 and 1000: its value moves, its own
    // tangents stay.
    const wem::SubTrack* was = TrackOf(document, walk, plain, edit::kTrsTranslation);
    REQUIRE(was != nullptr);
    REQUIRE(was->interp == wem::Interpolation::Hermite);
    const usize k = *KeyIndexAt(*was, 600);
    const Vector3f first = ValueAt<Vector3f>(*was, *KeyIndexAt(*was, 0));
    const Vector3f last = ValueAt<Vector3f>(*was, *KeyIndexAt(*was, 1000));
    const Vector3f in = ValueAt<Vector3f>(*was, k, 1);
    const Vector3f out = ValueAt<Vector3f>(*was, k, 2);
    const usize keys = was->times.size();
    REQUIRE(session.Commit(edit::TweenKeys(document, 0, walk, nodes, edit::kTrsTranslation, 600, 0.25f)));
    const wem::SubTrack* now = TrackOf(document, walk, plain, edit::kTrsTranslation);
    CHECK(now->times.size() == keys);
    const usize j = *KeyIndexAt(*now, 600);
    const Vector3f want = first + (last - first) * 0.25f;
    CHECK((ValueAt<Vector3f>(*now, j) - want).length() < 1e-4f);
    CHECK((ValueAt<Vector3f>(*now, j, 1) - in).length() < 1e-5f);
    CHECK((ValueAt<Vector3f>(*now, j, 2) - out).length() < 1e-5f);
}

// ---- Followers, foot roll, mirror drag, head hold, Blend whole -------------------
// EDIT_MODE_ANIMATION_NEXT_PLAN.md K5, K6, K7 and P4.

namespace {

/// Staged() with a left foot that has a sole: a heel at x -3, a toe tip at 9,
/// all on the ground, weighted to the foot and its toe, and an instep above.
mdx::Model SoledStaged() {
    mdx::Model model = Staged();
    mdx::Geoset foot = model.geosets[0];
    foot.lodName = "foot";
    foot.vertexPositions = {Vector3f{-3, 10, 0}, Vector3f{3, 8, 0},  Vector3f{3, 12, 0},
                            Vector3f{9, 10, 0},  Vector3f{0, 10, 6}, Vector3f{6, 10, 3}};
    foot.vertexNormals.assign(foot.vertexPositions.size(), Vector3f{0, 0, 1});
    foot.textureCoordinateSets = {std::vector<Vector2f>(foot.vertexPositions.size(), Vector2f{0, 0})};
    foot.faces = {0, 1, 4, 0, 4, 2, 1, 3, 5, 5, 3, 2};
    // The heel, the sides and the instep ride the foot (bone 4), the tip and
    // the ball's top the toe (bone 5).
    foot.vertexGroups = {0, 0, 0, 1, 0, 1};
    foot.matrixGroups = {1, 1};
    foot.matrixIndices = {4, 5};
    model.geosets.push_back(foot);
    return model;
}

/// Biped() with a neck and a head on the chest.
mdx::Model HeadedBiped() {
    mdx::Model model = Biped();
    const u32 chest = 8;
    const u32 neck = static_cast<u32>(model.bones.size());
    mdx::Bone bone;
    bone.node = MakeNode("neck_bind_jnt", neck, chest);
    model.bones.push_back(bone);
    model.pivotPoints.push_back(Vector3f{0, 0, 95});
    bone.node = MakeNode("bone_head", neck + 1, neck);
    model.bones.push_back(bone);
    model.pivotPoints.push_back(Vector3f{0, 0, 100});
    return model;
}

/// Of the two turns about @p axis by @p radians either way round @p pivot,
/// the one that lifts @p point.
Matrix44f Lifting(const Vector3f& axis, f32 radians, const Vector3f& pivot, const Vector3f& point) {
    const Matrix44f a = edit::TurnAboutPoint(Quaternion::from_axis_angle(axis, radians), pivot);
    const Matrix44f b = edit::TurnAboutPoint(Quaternion::from_axis_angle(axis, -radians), pivot);
    return ::whiteout::transform_point(point, a).z > ::whiteout::transform_point(point, b).z ? a : b;
}

} // namespace

TEST_CASE("a reach on a rig whose clips never turn its twist bones keys what it did before",
          "[anim][auto-ik][twist]") {
    edit::EditSession session = SessionOf(Staged());
    const wem::Document& document = session.Document();
    const u32 upper = NodeNamed(document, "L_upr_arm_bind_jnt");
    const u32 lower = NodeNamed(document, "L_lwr_arm_bind_jnt");
    const u32 hand = NodeNamed(document, "bone_hand_left");
    const std::vector<f32>& shares = edit::TwistShares(session);
    CHECK(std::all_of(shares.begin(), shares.end(), [](f32 s) { return s == 0.0f; }));
    const u32 stand = ClipNamed(document, "Stand");
    const edit::PoseTime when{stand, 300, 300};
    const wem::Document before = session.Document();
    edit::AutoIkDrag drag = Plan(session, {hand}, edit::TransformTool::Move, when);
    drag.twistShares = shares;
    Apply(session, drag, Matrix44f::translation(Vector3f{3, -2, 4}));
    auto changed = Changed(before, session.Document(), stand);
    std::sort(changed.begin(), changed.end());
    std::vector<std::pair<u32, u8>> expected = {
        {upper, edit::kTrsRotation}, {lower, edit::kTrsRotation}, {hand, edit::kTrsRotation}};
    std::sort(expected.begin(), expected.end());
    CHECK(changed == expected);
}

TEST_CASE("a hand turned about the forearm spreads its twist over the twist bones", "[anim][auto-ik][twist]") {
    edit::EditSession session = SessionOf(Staged());
    const wem::Document& document = session.Document();
    const wem::NodeTree& tree = document.models[0].nodes;
    const u32 lower = NodeNamed(document, "L_lwr_arm_bind_jnt");
    const u32 twist1 = NodeNamed(document, "L_lwr_arm_twist_01_bind_jnt");
    const u32 twist2 = NodeNamed(document, "L_lwr_arm_twist_02_bind_jnt");
    const u32 hand = NodeNamed(document, "bone_hand_left");
    REQUIRE(tree.nodes[twist1].rig.role == wem::RigRole::Twist);
    REQUIRE(tree.nodes[twist2].rig.role == wem::RigRole::Twist);
    // Shares set on the bones win over the clips' (which show none here).
    wem::Model& model = session.Document().models[0];
    const u32 first[] = {twist1};
    const u32 second[] = {twist2};
    REQUIRE(session.Commit(edit::SetTwistShare(model, first, 1.0f / 3.0f)));
    REQUIRE(session.Commit(edit::SetTwistShare(model, second, 2.0f / 3.0f)));
    const std::vector<f32> shares = edit::TwistShares(session);
    CHECK(shares[twist1] == Approx(1.0f / 3.0f));
    CHECK(shares[twist2] == Approx(2.0f / 3.0f));

    const u32 stand = ClipNamed(document, "Stand");
    const edit::PoseTime when{stand, 300, 300};
    const edit::NodePose press = edit::PoseNodes(document, 0, when);
    const Vector3f along = (Origin(press.frame[hand]) - Origin(press.frame[lower])).normalized();
    const Quaternion turned =
        (Quaternion::from_axis_angle(along, 1.5707963f) * WorldTurn(press.frame[hand])).normalized();
    const wem::Document before = session.Document();
    edit::AutoIkDrag drag = Plan(session, {hand}, edit::TransformTool::Move, when);
    drag.twistShares = shares;
    drag.endOrientation = turned;
    Apply(session, drag, Matrix44f::translation(Vector3f{1, 0, 1}));
    const edit::NodePose after = edit::PoseNodes(session.Document(), 0, when);
    CHECK((Origin(after.frame[hand]) - (Origin(press.frame[hand]) + Vector3f{1, 0, 1})).length() < 0.01f);
    CHECK(DegreesApart(WorldTurn(after.frame[hand]), turned) < 0.01f);
    // Both twist bones keyed, a third and two thirds of the hand's twist.
    const std::optional<edit::Limb> arm = edit::LimbOf(tree, hand);
    REQUIRE(arm);
    const std::vector<Matrix44f> rest = wem::RestFrames(tree);
    const f32 whole = wem::ForearmTwist(after.frame, rest, *arm, hand);
    CHECK(std::abs(whole) > 1.4f);
    CHECK(wem::ForearmTwist(after.frame, rest, *arm, twist1) == Approx(whole / 3.0f).margin(0.01));
    CHECK(wem::ForearmTwist(after.frame, rest, *arm, twist2) == Approx(whole * 2.0f / 3.0f).margin(0.01));
    const auto changed = Changed(before, session.Document(), stand);
    for (const u32 twist : {twist1, twist2})
        CHECK(std::find(changed.begin(), changed.end(), std::make_pair(twist, edit::kTrsRotation)) != changed.end());
}

TEST_CASE("a foot rolls about its toe tip, its ball and its heel, and the leg follows",
          "[anim][auto-ik][foot-roll]") {
    edit::EditSession session = SessionOf(SoledStaged());
    const wem::Document& document = session.Document();
    const wem::NodeTree& tree = document.models[0].nodes;
    const u32 foot = NodeNamed(document, "bone_leg_left");
    const u32 toe = NodeNamed(document, "L_leg_04_bind_jnt");
    REQUIRE(tree.nodes[toe].rig.role == wem::RigRole::Toe);
    REQUIRE(edit::ToeOf(tree, foot) == toe);
    const std::optional<edit::FootPivots> pivots = edit::FootPivotsOf(document, 0, foot);
    REQUIRE(pivots);
    const u32 stand = ClipNamed(document, "Stand");
    const edit::PoseTime when{stand, 300, 300};
    const edit::NodePose press = edit::PoseNodes(document, 0, when);
    const Vector3f heel = edit::PivotAt(tree, press.frame, foot, pivots->heel);
    const Vector3f ball = edit::PivotAt(tree, press.frame, foot, pivots->ball);
    const Vector3f tip = edit::PivotAt(tree, press.frame, foot, pivots->toe);
    CHECK((heel - Vector3f{-3, 10, 0}).length() < 1e-3f);
    CHECK((ball - Vector3f{6, 10, 0}).length() < 1e-3f);
    CHECK((tip - Vector3f{9, 10, 0}).length() < 1e-3f);
    const wem::Document unrolled = session.Document();
    constexpr f32 k30 = 0.5235988f;

    SECTION("about the toe tip: the tip stays and the ankle travels its arc") {
        edit::AutoIkDrag drag;
        drag.when = when;
        REQUIRE(edit::PlanFootRoll(tree, drag, foot, tip, false));
        const Matrix44f delta = Lifting(Vector3f{0, 1, 0}, k30, tip, heel);
        Apply(session, drag, delta);
        const edit::NodePose after = edit::PoseNodes(session.Document(), 0, when);
        CHECK((edit::PivotAt(tree, after.frame, foot, pivots->toe) - tip).length() < 0.01f);
        CHECK((Origin(after.frame[foot]) - ::whiteout::transform_point(Origin(press.frame[foot]), delta)).length() <
              0.01f);
        LengthsKept(tree, press, after);
    }
    SECTION("at the ball with the toes held, the toe keeps its world turn") {
        edit::AutoIkDrag drag;
        drag.when = when;
        REQUIRE(edit::PlanFootRoll(tree, drag, foot, ball, true));
        Apply(session, drag, Lifting(Vector3f{0, 1, 0}, k30, ball, heel));
        const edit::NodePose after = edit::PoseNodes(session.Document(), 0, when);
        CHECK((edit::PivotAt(tree, after.frame, foot, pivots->ball) - ball).length() < 0.01f);
        CHECK(DegreesApart(WorldTurn(after.frame[toe]), WorldTurn(press.frame[toe])) < 0.1f);
        LengthsKept(tree, press, after);
    }
    SECTION("a roll the leg cannot follow stops short and stretches nothing") {
        // Down about the heel: the ankle drops past what the near-straight
        // leg can reach.
        edit::AutoIkDrag drag;
        drag.when = when;
        REQUIRE(edit::PlanFootRoll(tree, drag, foot, heel, false));
        const Matrix44f lift = Lifting(Vector3f{0, 1, 0}, k30, heel, tip);
        const Matrix44f down = edit::TurnAboutPoint(wem::FromMatrix(lift).rotation.normalized().inverse(), heel);
        wem::Document& doc = session.Document();
        const edit::KeyDrag keys = edit::BeginKeyDrag(doc, 0, stand);
        bool reached = true;
        REQUIRE(edit::ApplyAutoIk(doc, 0, keys, drag, down, 0, &reached));
        CHECK_FALSE(reached);
        LengthsKept(tree, press, edit::PoseNodes(doc, 0, when));
        edit::CancelKeyDrag(doc, 0, keys);
    }
    SECTION("a drag taken back to the press gives back the press") {
        edit::AutoIkDrag drag;
        drag.when = when;
        REQUIRE(edit::PlanFootRoll(tree, drag, foot, tip, false));
        wem::Document& doc = session.Document();
        const edit::KeyDrag keys = edit::BeginKeyDrag(doc, 0, stand);
        REQUIRE(edit::ApplyAutoIk(doc, 0, keys, drag, Lifting(Vector3f{0, 1, 0}, k30, tip, heel)));
        REQUIRE(edit::ApplyAutoIk(doc, 0, keys, drag, Matrix44f::translation(Vector3f{0, 0, 0})));
        const edit::NodePose back = edit::PoseNodes(doc, 0, when);
        for (u32 n = 0; n < tree.size(); ++n) {
            CAPTURE(tree.nodes[n].name);
            CHECK((Origin(back.frame[n]) - Origin(press.frame[n])).length() < 1e-3f);
        }
        edit::CancelKeyDrag(doc, 0, keys);
        CHECK(wem::SameReflected(doc, unrolled));
    }
}

TEST_CASE("Mirror Drag reaches the partner limb to the reflected place", "[anim][auto-ik][mirror]") {
    edit::EditSession session = BipedSession();
    const BipedNodes b(session.Document());
    const u32 stand = ClipNamed(session.Document(), "Stand");
    const edit::PoseTime when{stand, 300, 300};
    const wem::Document before = session.Document();
    const edit::NodePose press = edit::PoseNodes(before, 0, when);
    const Vector3f step{4, 2, 6};
    const std::vector<u32> nodes{b.lFoot};

    SECTION("on, the right foot takes the step seen across the hips") {
        const edit::AutoIkDrag drag =
            edit::PlanAutoIk(before, 0, nodes, b.lFoot, edit::TransformTool::Move, 2, when, true, true);
        REQUIRE(drag.mirrored.size() == 1u);
        CHECK(drag.mirrored[0].end == b.rFoot);
        CHECK(std::abs(drag.across.y) > 0.99f);
        Apply(session, drag, Matrix44f::translation(step));
        const edit::NodePose after = edit::PoseNodes(session.Document(), 0, when);
        CHECK((Origin(after.frame[b.lFoot]) - (Origin(press.frame[b.lFoot]) + step)).length() < 0.01f);
        const Vector3f reflected{step.x, -step.y, step.z};
        CHECK((Origin(after.frame[b.rFoot]) - (Origin(press.frame[b.rFoot]) + reflected)).length() < 0.01f);
        LengthsKept(session.Document().models[0].nodes, press, after);
    }
    SECTION("off, nothing on the other side is keyed") {
        Apply(session, Plan(session, nodes, edit::TransformTool::Move, when), Matrix44f::translation(step));
        for (const auto& [node, kind] : Changed(before, session.Document(), stand))
            CHECK((node != b.rThigh && node != b.rKnee && node != b.rFoot));
    }
}

TEST_CASE("a head planted Always keeps its world turn when the body turns", "[anim][auto-ik][head-hold]") {
    edit::EditSession session = SessionOf(HeadedBiped());
    const wem::Document& document = session.Document();
    const wem::NodeTree& tree = document.models[0].nodes;
    const u32 pelvis = NodeNamed(document, "pelvis_bind_jnt");
    const u32 head = NodeNamed(document, "bone_head");
    REQUIRE(tree.nodes[head].rig.role == wem::RigRole::Head);
    const u32 stand = ClipNamed(document, "Stand");
    const edit::PoseTime when{stand, 300, 300};
    const edit::NodePose press = edit::PoseNodes(document, 0, when);
    const Matrix44f turn =
        edit::TurnAboutPoint(Quaternion::from_axis_angle(Vector3f{0, 0, 1}, 0.3490659f), Vector3f{0, 0, 0});

    SECTION("by role, the head turns with the body as before") {
        Apply(session, Plan(session, {pelvis}, edit::TransformTool::Rotate, when), turn);
        const edit::NodePose after = edit::PoseNodes(session.Document(), 0, when);
        CHECK(DegreesApart(WorldTurn(after.frame[head]), WorldTurn(press.frame[head])) == Approx(20.0f).margin(0.1));
    }
    SECTION("Always, it holds") {
        const u32 one[] = {head};
        REQUIRE(session.Commit(edit::SetRig(session.Document().models[0], one, edit::RigField::Plant,
                                            static_cast<u32>(wem::RigPlant::Always))));
        const edit::AutoIkDrag drag = Plan(session, {pelvis}, edit::TransformTool::Rotate, when);
        CHECK(std::find(drag.turnHolds.begin(), drag.turnHolds.end(), head) != drag.turnHolds.end());
        Apply(session, drag, turn);
        const edit::NodePose after = edit::PoseNodes(session.Document(), 0, when);
        CHECK(DegreesApart(WorldTurn(after.frame[head]), WorldTurn(press.frame[head])) < 0.1f);
    }
}

TEST_CASE("Blend over the whole animation moves every key time by the whole drag, the feet held",
          "[anim][auto-ik][blend]") {
    edit::EditSession session = BipedSession();
    wem::Document& document = session.Document();
    const BipedNodes b(document);
    const u32 stand = ClipNamed(document, "Stand");
    // Stand keys the pelvis at 0 and 1000; a third key, up 2, at 500.
    edit::WriteKey(document, 0, stand, b.pelvis, edit::kTrsTranslation, 500, Bytes(Vector3f{0, 0, 2}),
                   Bytes(Vector3f{0, 0, 0}));
    const wem::Document before = document;
    const wem::NodeTree& tree = document.models[0].nodes;
    const edit::PoseTime when{stand, 300, 300};
    const edit::AutoIkDrag drag = Plan(session, {b.pelvis}, edit::TransformTool::Move, when);
    REQUIRE(drag.action == edit::AutoIkAction::Body);
    CHECK(edit::BlendWeight(0, 300, edit::kBlendWhole) == 1.0f);
    Apply(session, drag, Matrix44f::translation(Vector3f{0, 0, -5}), edit::kBlendWhole);
    for (const u32 ms : {0u, 300u, 500u, 1000u}) {
        CAPTURE(ms);
        const edit::PoseTime at{stand, ms, static_cast<i32>(ms)};
        const edit::NodePose was = edit::PoseNodes(before, 0, at);
        const edit::NodePose is = edit::PoseNodes(session.Document(), 0, at);
        CHECK(Origin(is.frame[b.pelvis]).z == Approx(Origin(was.frame[b.pelvis]).z - 5.0f).margin(1e-3));
        for (const u32 ankle : {b.lFoot, b.rFoot}) {
            REQUIRE(edit::Planted(tree, ankle, was));
            CHECK((Origin(is.frame[ankle]) - Origin(was.frame[ankle])).length() < 0.01f);
        }
    }
}

// ---- The pose library (EDIT_MODE_ANIMATION_NEXT_PLAN.md P3) ------------------

TEST_CASE("a saved pose keys back whole and part of the way, each one entry", "[anim][poses]") {
    edit::EditSession session = Session();
    wem::Document& document = session.Document();
    const u32 stand = ClipNamed(document, "Stand");
    const u32 root = NodeNamed(document, "root");
    const Quaternion a = Quaternion::from_axis_angle(Vector3f{0, 0, 1}, 0.6f);
    const Quaternion b = Quaternion::from_axis_angle(Vector3f{0.3f, 0.8f, 0.52f}.normalized(), 1.1f);
    const f32 apart = DegreesApart(a, b);

    // Saved at the second key: one entry, which takes the pose away again.
    const edit::NodePose up = edit::PoseNodes(document, 0, edit::PoseTime{stand, 1000, 1000});
    REQUIRE(session.Commit(edit::SavePose(document, 0, "up", std::vector<u32>{root}, up)));
    REQUIRE(document.models[0].poses.size() == 1u);
    REQUIRE(session.Undo());
    CHECK(session.Document().models[0].poses.empty());
    REQUIRE(session.Redo());
    const wem::SavedPose saved = session.Document().models[0].poses[0];
    CHECK(saved.nodes == std::vector<u32>{root});

    // At 100 % the root stands as it did at the second key.
    const wem::Document start = session.Document();
    REQUIRE(session.Commit(edit::ApplyPose(document, 0, stand, 500, saved, {}, 1.0f, std::nullopt)));
    const edit::NodePose whole = edit::PoseNodes(document, 0, edit::PoseTime{stand, 500, 500});
    CHECK(DegreesApart(whole.r[root], b) < 0.01f);
    CHECK((whole.t[root] - up.t[root]).length() < 1e-4f);
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), start));

    // At 50 % halfway from what 500 showed (the slerp's half) to the pose.
    REQUIRE(session.Commit(edit::ApplyPose(document, 0, stand, 500, saved, {}, 0.5f, std::nullopt)));
    const edit::NodePose half = edit::PoseNodes(document, 0, edit::PoseTime{stand, 500, 500});
    CHECK(DegreesApart(half.r[root], b) == Approx(apart * 0.25f).margin(0.05));
}

TEST_CASE("a saved pose never appends a channel a node lacks", "[anim][poses]") {
    edit::EditSession session = Session();
    wem::Document& document = session.Document();
    const u32 stand = ClipNamed(document, "Stand");
    const u32 grandchild = NodeNamed(document, "grandchild");
    REQUIRE(edit::TrsChannel(document.models[0], grandchild, edit::kTrsRotation) == nullptr);
    std::vector<u32> every(document.models[0].nodes.size());
    for (u32 n = 0; n < every.size(); ++n)
        every[n] = n;
    const edit::NodePose at = edit::PoseNodes(document, 0, edit::PoseTime{stand, 1000, 1000});
    REQUIRE(session.Commit(edit::SavePose(document, 0, "all", every, at)));
    const edit::AnimEdit keyed =
        edit::ApplyPose(document, 0, stand, 250, document.models[0].poses[0], {}, 1.0f, std::nullopt);
    CHECK(keyed.appended.empty());
    for (const u8 kind : {edit::kTrsTranslation, edit::kTrsRotation, edit::kTrsScale})
        CHECK(edit::TrsChannel(document.models[0], grandchild, kind) == nullptr);
}

TEST_CASE("a mirrored saved pose keys the other side, and only that", "[anim][poses]") {
    edit::EditSession session = BipedSession();
    wem::Document& document = session.Document();
    const u32 stand = ClipNamed(document, "Stand");
    const u32 lThigh = NodeNamed(document, "L_leg_01_bind_jnt");
    const u32 rThigh = NodeNamed(document, "R_leg_01_bind_jnt");
    const u32 lFoot = NodeNamed(document, "bone_leg_left");
    const u32 rFoot = NodeNamed(document, "bone_leg_right");
    // Both thighs keyed, the left swung forward.
    const Quaternion still{0, 0, 0, 1};
    const Quaternion swing = Quaternion::from_axis_angle(Vector3f{0, 1, 0}, 0.5f);
    edit::WriteKey(document, 0, stand, rThigh, edit::kTrsRotation, 0, Bytes(still), Bytes(still));
    edit::WriteKey(document, 0, stand, lThigh, edit::kTrsRotation, 0, Bytes(swing), Bytes(still));
    const edit::NodePose swung = edit::PoseNodes(document, 0, edit::PoseTime{stand, 0, 0});
    REQUIRE(session.Commit(edit::SavePose(document, 0, "step", std::vector<u32>{lThigh}, swung)));
    const usize leftKeys = TrackOf(document, stand, lThigh, edit::kTrsRotation)->times.size();

    REQUIRE(session.Commit(edit::ApplyPose(document, 0, stand, 500, document.models[0].poses[0], {}, 1.0f,
                                           edit::MirrorAxis::Y)));
    const edit::NodePose is = edit::PoseNodes(document, 0, edit::PoseTime{stand, 500, 500});
    const Vector3f left = Origin(swung.frame[lFoot]);
    const Vector3f right = Origin(is.frame[rFoot]);
    // The right foot stands where the left one did, across Y.
    CHECK((right - Vector3f{left.x, -left.y, left.z}).length() < 0.01f);
    CHECK(TrackOf(document, stand, lThigh, edit::kTrsRotation)->times.size() == leftKeys);
    // Narrowed to the left side, a mirrored pose has nothing to key.
    CHECK(edit::PoseTargets(document.models[0], document.models[0].poses[0], std::vector<u32>{lThigh},
                            edit::MirrorAxis::Y)
              .empty());
}

// ---- The HD Footman, out of the game's storage (EDIT_MODE_ANIMATION_NEXT_PLAN.md) --
//
// The plan's gates on a shipped rig. Hidden, and skipped where no Warcraft III
// install is found; each prints what it measured for the plan's As built.

namespace {

std::optional<wem::Document> StorageModel(io::FileContentProvider& provider, const std::string& path,
                                          Wc3ArtTier tier) {
    provider.SetArtTier(tier);
    const std::optional<std::vector<u8>> bytes = provider.ReadFile(path);
    if (!bytes || bytes->empty())
        return std::nullopt;
    wem::Result<wem::Document> result =
        wem::MdxConverter{}.importFromBytes(std::span<const u8>(bytes->data(), bytes->size()));
    if (!result.ok() || !result.value)
        return std::nullopt;
    wem::Document document = std::move(*result.value);
    for (wem::Model& model : document.models)
        wem::EnsureRig(model);
    return document;
}

std::optional<wem::Document> HdFootman() {
    io::FileContentProvider provider;
    provider.SetGame(ProductId::Wc3);
    if (!provider.HasCasc())
        return std::nullopt;
    return StorageModel(provider, "units\\human\\footman\\footman.mdx", Wc3ArtTier::Reforged);
}

f64 MsSince(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - start).count();
}

/// The Footman's joints by the record, its clips by name, and its height.
struct Footman {
    u32 body = wem::kInvalidNode, head = wem::kInvalidNode;
    u32 lHand = wem::kInvalidNode, rHand = wem::kInvalidNode, lFoot = wem::kInvalidNode, rFoot = wem::kInvalidNode;
    u32 stand = wem::kInvalidIndex, walk = wem::kInvalidIndex, attack = wem::kInvalidIndex,
        death = wem::kInvalidIndex;
    f32 height = 0.0f;

    explicit Footman(const wem::Document& document) {
        const wem::NodeTree& tree = document.models[0].nodes;
        const auto end = [&](wem::RigLimb limb, wem::RigSide side) {
            for (u32 n = 0; n < tree.size(); ++n)
                if (tree.nodes[n].rig.role == wem::RigRole::End && tree.nodes[n].rig.limb == limb &&
                    tree.nodes[n].rig.side == side)
                    return n;
            return wem::kInvalidNode;
        };
        for (u32 n = 0; n < tree.size(); ++n) {
            if (body == wem::kInvalidNode && tree.nodes[n].rig.role == wem::RigRole::Body)
                body = n;
            if (head == wem::kInvalidNode && tree.nodes[n].rig.role == wem::RigRole::Head)
                head = n;
        }
        lHand = end(wem::RigLimb::Arm, wem::RigSide::Left);
        rHand = end(wem::RigLimb::Arm, wem::RigSide::Right);
        lFoot = end(wem::RigLimb::Leg, wem::RigSide::Left);
        rFoot = end(wem::RigLimb::Leg, wem::RigSide::Right);
        const auto starting = [&](const char* prefix) {
            for (u32 c = 0; c < document.clips.size(); ++c)
                if (document.clips[c].model == 0 && document.clips[c].name.rfind(prefix, 0) == 0)
                    return c;
            return wem::kInvalidIndex;
        };
        stand = starting("Stand");
        walk = starting("Walk");
        attack = starting("Attack");
        death = starting("Death");
        f32 low = 1e30f, high = -1e30f;
        for (const Matrix44f& frame : wem::RestFrames(tree)) {
            low = std::min(low, Origin(frame).z);
            high = std::max(high, Origin(frame).z);
        }
        height = high - low;
    }

    bool whole() const {
        return body != wem::kInvalidNode && head != wem::kInvalidNode && lHand != wem::kInvalidNode &&
               rHand != wem::kInvalidNode && lFoot != wem::kInvalidNode && rFoot != wem::kInvalidNode &&
               stand != wem::kInvalidIndex && walk != wem::kInvalidIndex && attack != wem::kInvalidIndex &&
               death != wem::kInvalidIndex;
    }
};

std::vector<edit::NodePose> Every33(const wem::Document& document, u32 clip) {
    std::vector<edit::NodePose> poses;
    const u32 duration = edit::ClipMs(document.clips[clip]);
    for (u32 t = 0; t <= duration; t += 33)
        poses.push_back(edit::PoseNodes(document, 0, edit::PoseTime{clip, t, static_cast<i32>(t)}));
    return poses;
}

/// The farthest an End and the largest a Lower's world turn strays from
/// @p want over @p clip, every 33 ms.
std::pair<f32, f32> LimbStray(const wem::Document& document, u32 clip, const std::vector<edit::NodePose>& want,
                              std::span<const u32> ends) {
    const wem::NodeTree& tree = document.models[0].nodes;
    f32 move = 0.0f, turn = 0.0f;
    for (usize i = 0; i < want.size(); ++i) {
        const u32 t = static_cast<u32>(i) * 33u;
        const edit::NodePose now = edit::PoseNodes(document, 0, edit::PoseTime{clip, t, static_cast<i32>(t)});
        for (const u32 end : ends) {
            move = std::max(move, (Origin(now.frame[end]) - Origin(want[i].frame[end])).length());
            if (const std::optional<edit::Limb> limb = edit::LimbOf(tree, end))
                turn = std::max(turn, DegreesApart(WorldTurn(now.frame[limb->lower]),
                                                   WorldTurn(want[i].frame[limb->lower])));
        }
    }
    return {move, turn};
}

u32 TransformKeys(const wem::Document& document, u32 clip, u32 node) {
    u32 count = 0;
    for (const u8 kind : {edit::kTrsTranslation, edit::kTrsRotation})
        if (const wem::AnimChannel* channel = edit::TrsChannel(document.models[0], node, kind))
            count += static_cast<u32>(edit::KeyTimes(document, clip, channel->id).size());
    return count;
}

} // namespace

TEST_CASE("HD Footman: goals fitted on four limbs play Walk, Attack and Death, and bake back",
          "[.hd-footman][ik-goals]") {
    std::optional<wem::Document> loaded = HdFootman();
    if (!loaded)
        SKIP("no Warcraft III storage");
    const Footman f(*loaded);
    REQUIRE(f.whole());
    edit::EditSession session(std::move(*loaded), wem::ProfileId::Wc3Reforged);
    wem::Document& document = session.Document();
    const u32 clips[] = {f.walk, f.attack, f.death};
    std::vector<std::vector<edit::NodePose>> want;
    for (const u32 clip : clips)
        want.push_back(Every33(document, clip));
    const u32 ends[] = {f.lFoot, f.rFoot, f.lHand, f.rHand};
    const u32 first = static_cast<u32>(document.models[0].poseStages.size());
    for (const u32 end : ends)
        REQUIRE(session.Commit(edit::AddIkForLimb(document, 0, end, "goal", "pole")));
    std::vector<u32> stages;
    for (u32 s = first; s < document.models[0].poseStages.size(); ++s)
        stages.push_back(s);
    REQUIRE(stages.size() == 4u);
    std::vector<u32> goals;
    for (const u32 s : stages)
        goals.push_back(document.models[0].poseStages[s].targets[0]);
    const auto goalKeys = [&](u32 clip) {
        u32 keys = 0;
        for (const u32 goal : goals)
            keys += TransformKeys(document, clip, goal);
        return keys;
    };

    const edit::FitOptions fewest;
    const f32 tolerance = fewest.tolerance * f.height;
    auto start = std::chrono::steady_clock::now();
    REQUIRE(session.Commit(edit::FitIkGoals(document, 0, stages, clips, fewest)));
    const f64 fitMs = MsSince(start);
    std::vector<u32> fewestKeys;
    for (usize c = 0; c < std::size(clips); ++c) {
        const auto [move, turn] = LimbStray(document, clips[c], want[c], ends);
        fewestKeys.push_back(goalKeys(clips[c]));
        WARN("fit, fewest: " << document.clips[clips[c]].name << " End within " << move << " (tolerance "
                             << tolerance << "), Lower within " << turn << " deg, goal keys " << fewestKeys.back());
        // Each limb apart: where its Lower stands, and how far it turns.
        for (const u32 end : ends) {
            const u32 lower = edit::LimbOf(document.models[0].nodes, end)->lower;
            f32 place = 0.0f, roll = 0.0f;
            u32 worstAt = 0;
            for (usize i = 0; i < want[c].size(); ++i) {
                const u32 t = static_cast<u32>(i) * 33u;
                const edit::NodePose now = edit::PoseNodes(document, 0, edit::PoseTime{clips[c], t, static_cast<i32>(t)});
                place = std::max(place, (Origin(now.frame[lower]) - Origin(want[c][i].frame[lower])).length());
                const f32 off = DegreesApart(WorldTurn(now.frame[lower]), WorldTurn(want[c][i].frame[lower]));
                if (off > roll) {
                    roll = off;
                    worstAt = t;
                }
            }
            WARN("  " << document.models[0].nodes.nodes[end].name << ": its Lower stands within " << place
                      << ", turns up to " << roll << " deg (at " << worstAt << " ms)");
        }
        CHECK(move < tolerance * 1.5f);
        CHECK(turn < 1.0f);
    }
    REQUIRE(session.Undo());
    edit::FitOptions asAnimation;
    asAnimation.keys = edit::FitKeys::AsAnimation;
    REQUIRE(session.Commit(edit::FitIkGoals(document, 0, stages, clips, asAnimation)));
    for (usize c = 0; c < std::size(clips); ++c) {
        const u32 keys = goalKeys(clips[c]);
        WARN("goal keys, fewest / as the animation: " << document.clips[clips[c]].name << " " << fewestKeys[c]
                                                       << " / " << keys);
        CHECK(fewestKeys[c] <= keys);
    }
    REQUIRE(session.Undo());

    // Fitted, then baked: the clips' own poses back, within the tolerance.
    REQUIRE(session.Commit(edit::FitIkGoals(document, 0, stages, clips, fewest)));
    start = std::chrono::steady_clock::now();
    REQUIRE(session.Commit(edit::BakeIkToBones(document, 0, stages, clips, fewest)));
    const f64 bakeMs = MsSince(start);
    for (usize c = 0; c < std::size(clips); ++c) {
        const auto [move, turn] = LimbStray(document, clips[c], want[c], ends);
        WARN("baked: " << document.clips[clips[c]].name << " End within " << move << ", Lower within " << turn
                       << " deg");
        CHECK(move < tolerance * 2.0f);
        CHECK(turn < 1.0f);
    }
    WARN("height " << f.height << "; fit of 4 limbs over 3 clips " << fitMs << " ms, bake " << bakeMs << " ms");
}

TEST_CASE("HD Footman: the left foot held from 200 to 600 ms of Walk", "[.hd-footman][hold]") {
    std::optional<wem::Document> loaded = HdFootman();
    if (!loaded)
        SKIP("no Warcraft III storage");
    const Footman f(*loaded);
    REQUIRE(f.whole());
    edit::EditSession session(std::move(*loaded), wem::ProfileId::Wc3Reforged);
    wem::Document& document = session.Document();
    const wem::Document before = document;
    const wem::NodeTree& tree = document.models[0].nodes;
    const std::optional<edit::Limb> leg = edit::LimbOf(tree, f.lFoot);
    REQUIRE(leg);
    const u32 ends[] = {f.lFoot};
    const auto length = [](const edit::NodePose& pose, u32 a, u32 b) {
        return (Origin(pose.frame[a]) - Origin(pose.frame[b])).length();
    };
    // How far the foot itself travels from @p from over @p span ms of @p clip.
    const auto travel = [&](u32 clip, u32 from, u32 span) {
        const Vector3f at = Origin(edit::PoseNodes(before, 0, edit::PoseTime{clip, from, static_cast<i32>(from)}).frame[f.lFoot]);
        f32 most = 0.0f;
        for (u32 t = from; t <= from + span; t += 33)
            most = std::max(most, (Origin(edit::PoseNodes(before, 0, edit::PoseTime{clip, t, static_cast<i32>(t)}).frame[f.lFoot]) - at).length());
        return most;
    };

    // One hold, measured: the plan's numbers, every key outside the range.
    const auto hold = [&](u32 clip, u32 from, u32 to, bool gate) {
        const edit::NodePose anchor = edit::PoseNodes(document, 0, edit::PoseTime{clip, from, static_cast<i32>(from)});
        edit::HoldOptions options;
        options.tolerance = 0.01f / f.height; // the plan's 0.01, as a share of the height
        edit::HoldReport report;
        const auto start = std::chrono::steady_clock::now();
        REQUIRE(session.Commit(edit::HoldEnds(document, 0, clip, ends, from, to, options, &report)));
        const f64 ms = MsSince(start);
        f32 move = 0.0f, turn = 0.0f, stretch = 0.0f;
        for (u32 t = from; t <= to; t += 33) {
            const edit::PoseTime at{clip, t, static_cast<i32>(t)};
            const edit::NodePose now = edit::PoseNodes(document, 0, at);
            const edit::NodePose was = edit::PoseNodes(before, 0, at);
            move = std::max(move, (Origin(now.frame[f.lFoot]) - Origin(anchor.frame[f.lFoot])).length());
            turn = std::max(turn, DegreesApart(WorldTurn(now.frame[f.lFoot]), WorldTurn(anchor.frame[f.lFoot])));
            stretch = std::max({stretch,
                                std::abs(length(now, leg->upper, leg->lower) - length(was, leg->upper, leg->lower)),
                                std::abs(length(now, leg->lower, f.lFoot) - length(was, leg->lower, f.lFoot))});
        }
        u32 outside = 0, changed = 0;
        for (const wem::AnimChannel& channel : before.models[0].animChannels.channels)
            for (const u32 t : edit::KeyTimes(before, clip, channel.id)) {
                if (t >= from && t <= to)
                    continue;
                ++outside;
                const std::optional<edit::KeyView> a = edit::ReadKey(before, 0, clip, {channel.id, t});
                const std::optional<edit::KeyView> b = edit::ReadKey(document, 0, clip, {channel.id, t});
                if (!a || !b || a->value != b->value || a->in != b->in || a->out != b->out)
                    ++changed;
            }
        WARN(document.clips[clip].name << " " << from << "-" << to << " ms (the foot itself travels "
                                       << travel(clip, from, to - from) << "): ankle strays " << move << ", turns "
                                       << turn << " deg, bones stretch " << stretch << "; " << report.keys
                                       << " key times in " << ms << " ms; " << changed << " of " << outside
                                       << " keys outside the range changed; " << report.outOfReach.size()
                                       << " stretches out of reach");
        CHECK(stretch < 1e-3f);
        CHECK(changed == 0u);
        if (gate) {
            CHECK(report.outOfReach.empty());
            CHECK(move < 0.01f);
            CHECK(turn < 0.1f);
        }
        REQUIRE(session.Undo());
        CHECK(wem::SameReflected(session.Document(), before));
    };

    // The plan's range: a walk in place slides the planted foot back under a
    // still pelvis, so no leg holds it there; the hold says so and stretches
    // nothing.
    hold(f.walk, 200, 600, false);
    // The gate where a foot stands: the 400 ms of Stand, Walk or Attack it
    // moves least.
    u32 bestClip = f.walk, bestFrom = 0;
    f32 least = 1e30f;
    for (const u32 clip : {f.stand, f.walk, f.attack}) {
        const u32 duration = edit::ClipMs(before.clips[clip]);
        for (u32 from = 0; from + 400 <= duration; from += 33)
            if (const f32 moved = travel(clip, from, 400); moved < least) {
                least = moved;
                bestClip = clip;
                bestFrom = from;
            }
    }
    hold(bestClip, bestFrom, bestFrom + 400, true);
}

TEST_CASE("HD rigs: how their twist bones share the hand's turn, and how many carry pads",
          "[.hd-footman][twist-census]") {
    io::FileContentProvider provider;
    provider.SetGame(ProductId::Wc3);
    if (!provider.HasCasc())
        SKIP("no Warcraft III storage");
    std::vector<std::string> paths;
    for (const std::string& path : provider.ListFiles("", true)) {
        std::string lower = path;
        for (char& ch : lower)
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        if (lower.size() > 4 && lower.compare(lower.size() - 4, 4, ".mdx") == 0)
            paths.push_back(path);
    }
    u32 rigs = 0, twisted = 0, twists = 0, padded = 0, pads = 0;
    std::vector<f32> steady;
    const auto start = std::chrono::steady_clock::now();
    for (const std::string& path : paths) {
        provider.SetArtTier(Wc3ArtTier::Classic);
        const std::optional<std::vector<u8>> classic = provider.ReadFile(path);
        provider.SetArtTier(Wc3ArtTier::Reforged);
        const std::optional<std::vector<u8>> hd = provider.ReadFile(path);
        if (!hd || hd->empty() || (classic && *classic == *hd))
            continue; // no HD model of its own
        const std::optional<wem::Document> document = StorageModel(provider, path, Wc3ArtTier::Reforged);
        if (!document || document->models.empty())
            continue;
        ++rigs;
        const wem::NodeTree& tree = document->models[0].nodes;
        std::vector<u32> twistNodes;
        u32 padNodes = 0;
        for (u32 n = 0; n < tree.size(); ++n) {
            if (tree.nodes[n].rig.role == wem::RigRole::Twist)
                twistNodes.push_back(n);
            padNodes += tree.nodes[n].rig.role == wem::RigRole::Pad ? 1u : 0u;
        }
        pads += padNodes;
        padded += padNodes != 0 ? 1u : 0u;
        if (twistNodes.empty())
            continue;
        ++twisted;
        twists += static_cast<u32>(twistNodes.size());
        const std::vector<f32> shares = edit::TwistSharesOf(*document, 0);
        for (const u32 n : twistNodes)
            if (n < shares.size() && shares[n] != 0.0f)
                steady.push_back(shares[n]);
    }
    std::sort(steady.begin(), steady.end());
    const auto at = [&](f32 q) { return steady.empty() ? 0.0f : steady[static_cast<usize>(q * (steady.size() - 1))]; };
    WARN(paths.size() << " .mdx listed, " << rigs << " HD models of their own, " << twisted
                      << " with twist bones (" << twists << " bones, " << steady.size()
                      << " with a steady share: min " << at(0.0f) << ", quartiles " << at(0.25f) << " / "
                      << at(0.5f) << " / " << at(0.75f) << ", max " << at(1.0f) << "); " << padded
                      << " carry a pad (" << pads << " pads); " << MsSince(start) / 1000.0 << " s");
}

TEST_CASE("HD Footman: a reach with the wrist turned keys both forearm twist bones", "[.hd-footman][twist]") {
    std::optional<wem::Document> loaded = HdFootman();
    if (!loaded)
        SKIP("no Warcraft III storage");
    const Footman f(*loaded);
    REQUIRE(f.whole());
    edit::EditSession session(std::move(*loaded), wem::ProfileId::Wc3Reforged);
    const wem::Document& document = session.Document();
    const wem::NodeTree& tree = document.models[0].nodes;
    const std::optional<edit::Limb> arm = edit::LimbOf(tree, f.lHand);
    REQUIRE(arm);
    std::vector<u32> twists;
    for (const u32 rider : arm->riders)
        if (tree.nodes[rider].rig.role == wem::RigRole::Twist)
            twists.push_back(rider);
    REQUIRE(twists.size() >= 2u);
    std::vector<f32> shares = edit::TwistShares(session);
    std::ostringstream measured;
    for (const u32 twist : twists)
        measured << tree.nodes[twist].name << " " << shares[twist] << "; ";
    WARN("the clips' shares: " << measured.str());

    const edit::PoseTime when{f.stand, 300, 300};
    const edit::NodePose press = edit::PoseNodes(document, 0, when);
    const Vector3f along = (Origin(press.frame[f.lHand]) - Origin(press.frame[arm->lower])).normalized();
    const Quaternion turned =
        (Quaternion::from_axis_angle(along, 1.5707963f) * WorldTurn(press.frame[f.lHand])).normalized();
    const wem::Document before = session.Document();
    edit::AutoIkDrag drag = Plan(session, {f.lHand}, edit::TransformTool::Move, when);
    drag.twistShares = shares;
    drag.endOrientation = turned;
    Apply(session, drag, Matrix44f::translation(Vector3f{1, 0, 1}));
    const edit::NodePose after = edit::PoseNodes(session.Document(), 0, when);
    const f32 miss = (Origin(after.frame[f.lHand]) - (Origin(press.frame[f.lHand]) + Vector3f{1, 0, 1})).length();
    WARN("the wrist lands within " << miss << ", turned within "
                                   << DegreesApart(WorldTurn(after.frame[f.lHand]), turned) << " deg");
    CHECK(miss < 0.01f);
    const auto changed = Changed(before, session.Document(), f.stand);
    for (const u32 twist : twists) {
        CAPTURE(tree.nodes[twist].name, shares[twist]);
        CHECK(std::find(changed.begin(), changed.end(), std::make_pair(twist, edit::kTrsRotation)) != changed.end());
    }
}

TEST_CASE("HD Footman: the pelvis turned 20 degrees with the head held", "[.hd-footman][head-hold]") {
    std::optional<wem::Document> loaded = HdFootman();
    if (!loaded)
        SKIP("no Warcraft III storage");
    const Footman f(*loaded);
    REQUIRE(f.whole());
    edit::EditSession session(std::move(*loaded), wem::ProfileId::Wc3Reforged);
    const edit::PoseTime when{f.stand, 300, 300};
    const edit::NodePose press = edit::PoseNodes(session.Document(), 0, when);
    const Matrix44f turn = edit::TurnAboutPoint(Quaternion::from_axis_angle(Vector3f{0, 0, 1}, 0.3490659f),
                                                Origin(press.frame[f.body]));
    const u32 one[] = {f.head};
    REQUIRE(session.Commit(edit::SetRig(session.Document().models[0], one, edit::RigField::Plant,
                                        static_cast<u32>(wem::RigPlant::Always))));
    const edit::AutoIkDrag drag = Plan(session, {f.body}, edit::TransformTool::Rotate, when);
    CHECK(std::find(drag.turnHolds.begin(), drag.turnHolds.end(), f.head) != drag.turnHolds.end());
    Apply(session, drag, turn);
    const edit::NodePose after = edit::PoseNodes(session.Document(), 0, when);
    const f32 off = DegreesApart(WorldTurn(after.frame[f.head]), WorldTurn(press.frame[f.head]));
    WARN("the head's world turn moves " << off << " deg; the body's "
                                        << DegreesApart(WorldTurn(after.frame[f.body]), WorldTurn(press.frame[f.body])));
    CHECK(off < 0.1f);
}

TEST_CASE("HD Footman: Blend over the whole of Walk, the release timed", "[.hd-footman][blend]") {
    std::optional<wem::Document> loaded = HdFootman();
    if (!loaded)
        SKIP("no Warcraft III storage");
    const Footman f(*loaded);
    REQUIRE(f.whole());
    edit::EditSession session(std::move(*loaded), wem::ProfileId::Wc3Reforged);
    wem::Document& document = session.Document();
    const wem::Document before = document;
    const wem::NodeTree& tree = document.models[0].nodes;
    const edit::PoseTime when{f.walk, 300, 300};
    const edit::AutoIkDrag drag = Plan(session, {f.body}, edit::TransformTool::Move, when);
    REQUIRE(drag.action == edit::AutoIkAction::Body);
    const edit::KeyDrag keys = edit::BeginKeyDrag(document, 0, f.walk);
    const auto start = std::chrono::steady_clock::now();
    REQUIRE(edit::ApplyAutoIk(document, 0, keys, drag, Matrix44f::translation(Vector3f{0, 0, -5}), edit::kBlendWhole));
    const f64 ms = MsSince(start);
    REQUIRE(session.Commit(edit::DiffClips(document, 0, keys.before)));
    // The feet planted at each of the body's key times hold there.
    f32 worst = 0.0f;
    u32 held = 0, times = 0;
    if (const wem::AnimChannel* channel = edit::TrsChannel(document.models[0], f.body, edit::kTrsTranslation))
        for (const u32 t : edit::KeyTimes(before, f.walk, channel->id)) {
            ++times;
            const edit::PoseTime at{f.walk, t, static_cast<i32>(t)};
            const edit::NodePose was = edit::PoseNodes(before, 0, at);
            const edit::NodePose is = edit::PoseNodes(document, 0, at);
            for (const u32 ankle : {f.lFoot, f.rFoot})
                if (edit::Planted(tree, ankle, was)) {
                    ++held;
                    worst = std::max(worst, (Origin(is.frame[ankle]) - Origin(was.frame[ankle])).length());
                }
        }
    WARN("release over " << times << " key times in " << ms << " ms; " << held << " planted feet held within "
                         << worst);
    CHECK(worst < 0.01f);
}

TEST_CASE("HD Footman: outline ghosts, their lines and their cost", "[.hd-footman][ghost-outline]") {
    std::optional<wem::Document> loaded = HdFootman();
    if (!loaded)
        SKIP("no Warcraft III storage");
    const Footman f(*loaded);
    REQUIRE(f.whole());
    const wem::Document& document = *loaded;
    const wem::Model& model = document.models[0];
    const wem::NodeTree& tree = model.nodes;
    auto start = std::chrono::steady_clock::now();
    const std::vector<std::vector<u32>> edges = edit::ModelFeatureEdges(model);
    const f64 findMs = MsSince(start);
    usize total = 0;
    for (const std::vector<u32>& mesh : edges)
        total += mesh.size() / 2;
    // A whole-body ghost (the Body's subtree) and an arm's (its Upper's).
    const auto subtree = [&](u32 top) {
        std::vector<u8> mask(tree.size(), 0);
        for (u32 n = 0; n < tree.size(); ++n)
            for (u32 up = n; up != wem::kInvalidNode; up = tree.nodes[up].parent)
                if (up == top) {
                    mask[n] = 1;
                    break;
                }
        return mask;
    };
    const std::optional<edit::Limb> arm = edit::LimbOf(tree, f.lHand);
    REQUIRE(arm);
    for (const auto& [label, top] : {std::pair{"body", f.body}, std::pair{"arm", arm->upper}}) {
        const std::vector<std::vector<u32>> outline = edit::OutlineEdges(model, edges, subtree(top));
        usize lines = 0;
        for (const std::vector<u32>& mesh : outline)
            lines += mesh.size() / 2;
        for (const u32 ghosts : {2u, 8u}) {
            std::vector<f64> pose, skin;
            for (int run = 0; run < 20; ++run) {
                std::vector<edit::NodePose> poses;
                start = std::chrono::steady_clock::now();
                for (u32 g = 0; g < ghosts; ++g)
                    poses.push_back(edit::PoseNodes(document, 0, edit::PoseTime{f.walk, 100 * g, static_cast<i32>(100 * g)}));
                pose.push_back(MsSince(start));
                std::vector<Vector3f> ends;
                start = std::chrono::steady_clock::now();
                for (const edit::NodePose& p : poses) {
                    ends.clear();
                    edit::SkinOutline(model, outline, p.skin, ends);
                }
                skin.push_back(MsSince(start));
            }
            std::sort(pose.begin(), pose.end());
            std::sort(skin.begin(), skin.end());
            WARN(label << ": " << lines << " lines a ghost; " << ghosts << " ghosts posed in " << pose[10]
                       << " ms (the bone ghosts' own), outlines skinned in " << skin[10] << " ms (median)");
            if (ghosts == 2)
                CHECK(skin[10] < 1.0);
        }
    }
    WARN(total << " feature edges in " << edges.size() << " meshes, found in " << findMs << " ms (once a commit)");
}

TEST_CASE("HD Footman: the dope sheet's rows over Walk, timed", "[.hd-footman][dope]") {
    std::optional<wem::Document> loaded = HdFootman();
    if (!loaded)
        SKIP("no Warcraft III storage");
    const Footman f(*loaded);
    REQUIRE(f.whole());
    const wem::Document& document = *loaded;
    std::vector<f64> build, frame;
    usize rowCount = 0, marks = 0;
    for (int run = 0; run < 30; ++run) {
        // Once an edit generation: the rows and every row's times.
        auto start = std::chrono::steady_clock::now();
        const std::vector<edit::DopeRow> rows = edit::DopeRowsOf(document, 0, f.walk, {}, {});
        std::vector<std::vector<u32>> times;
        for (const edit::DopeRow& row : rows)
            times.push_back(edit::RowKeyTimes(document, f.walk, row));
        build.push_back(MsSince(start));
        rowCount = rows.size();
        // Each frame: the marks of 20 rows, each looked up in a selection.
        const std::vector<edit::KeyRef> chosen;
        start = std::chrono::steady_clock::now();
        marks = 0;
        for (usize r = 0; r < std::min<usize>(20, rows.size()); ++r)
            for (const u32 ms : times[r]) {
                const bool selected = std::any_of(rows[r].channels.begin(), rows[r].channels.end(), [&](u32 channel) {
                    return std::binary_search(chosen.begin(), chosen.end(), edit::KeyRef{channel, ms});
                });
                marks += selected ? 2 : 1;
            }
        frame.push_back(MsSince(start));
    }
    std::sort(build.begin(), build.end());
    std::sort(frame.begin(), frame.end());
    WARN(rowCount << " rows; built in " << build[15] << " ms (once a commit); 20 rows' " << marks
                  << " marks in " << frame[15] << " ms a frame (median), before ImGui draws them");
    CHECK(frame[15] < 1.0);
}

// ---- EDIT_MODE_LIMB_IK_DESIGN.md L4: one handle -------------------------------------

namespace {

/// The Biped with IK on its left arm and a pole beside the elbow. Fitted, its
/// goal follows Stand and the weight is 1 there; not, the weight is 0.
struct ArmIk {
    edit::EditSession session = BipedSession();
    BipedNodes b{session.Document()};
    u32 stand = ClipNamed(session.Document(), "Stand");
    edit::PoseTime when{stand, 300, 300};
    u32 goal = wem::kInvalidNode;
    u32 pole = wem::kInvalidNode;

    explicit ArmIk(bool fitted) {
        wem::Document& document = session.Document();
        REQUIRE(session.Commit(edit::AddIkForLimb(document, 0, b.hand, "IK Goal", "IK Pole")));
        REQUIRE(document.models[0].poseStages.size() == 1u);
        wem::PoseStage& stage = document.models[0].poseStages[0];
        REQUIRE(stage.targets.size() == 2u);
        goal = stage.targets[0];
        pole = stage.targets[1];
        stage.restWeight = 0.0f;
        if (fitted) {
            const u32 stages[] = {0};
            const u32 clips[] = {stand};
            REQUIRE(session.Commit(edit::FitIkGoals(document, 0, stages, clips, {})));
        }
    }

    f32 Reach(const edit::NodePose& pose) const {
        return (Origin(pose.frame[b.lower]) - Origin(pose.frame[b.upper])).length() +
               (Origin(pose.frame[b.hand]) - Origin(pose.frame[b.lower])).length();
    }
};

/// Where @p node stands at @p when with the stages that read it off: its own
/// keys' place.
Vector3f OwnPlace(wem::Document& document, u32 node, const edit::PoseTime& when) {
    const u32 one[] = {0};
    const edit::StagesOff off(document, 0, one);
    return Origin(edit::PoseNodes(document, 0, when).frame[node]);
}

} // namespace

TEST_CASE("a drag on a hand under IK keys its goal, and the hand follows", "[anim][auto-ik][ik-handle]") {
    // F3: at weight 1 the arm's own keys do not show, so the goal is keyed.
    ArmIk arm(true);
    wem::Document& document = arm.session.Document();
    REQUIRE(edit::IkWeightAt(document, 0, 0, arm.stand, 300) == 1.0f);
    const edit::NodePose press = edit::PoseNodes(document, 0, arm.when);
    const edit::AutoIkDrag drag = Plan(arm.session, {arm.b.hand}, edit::TransformTool::Move, arm.when);
    REQUIRE(drag.ik);
    CHECK(drag.ik->part == edit::IkPart::End);
    CHECK(drag.ik->keysControls);
    CHECK_FALSE(drag.ik->keysBones);
    const wem::Document before = document;
    const Vector3f step{6, 0, 10};
    Apply(arm.session, drag, Matrix44f::translation(step));
    const edit::NodePose after = edit::PoseNodes(document, 0, arm.when);
    CHECK((Origin(after.frame[arm.b.hand]) - (Origin(press.frame[arm.b.hand]) + step)).length() < 1e-3f);
    CHECK(DegreesApart(WorldTurn(after.frame[arm.b.hand]), WorldTurn(press.frame[arm.b.hand])) < 0.05f);
    LengthsKept(document.models[0].nodes, press, after);
    CHECK(Changed(before, document, arm.stand) == std::vector<std::pair<u32, u8>>{{arm.goal, edit::kTrsTranslation}});
}

TEST_CASE("a drag on a hand half under IK lands it on the pointer, both sides keyed", "[anim][auto-ik][ik-handle]") {
    ArmIk arm(true);
    wem::Document& document = arm.session.Document();
    REQUIRE(arm.session.Commit(edit::SetIkWeight(document, 0, 0, arm.stand, 300, 0.5f, false)));
    REQUIRE(std::abs(edit::IkWeightAt(document, 0, 0, arm.stand, 300) - 0.5f) < 1e-6f);
    const edit::NodePose press = edit::PoseNodes(document, 0, arm.when);
    const edit::AutoIkDrag drag = Plan(arm.session, {arm.b.hand}, edit::TransformTool::Move, arm.when);
    REQUIRE(drag.ik);
    CHECK(drag.ik->keysControls);
    CHECK(drag.ik->keysBones);
    const wem::Document before = document;
    const Vector3f step{6, 0, 10};
    Apply(arm.session, drag, Matrix44f::translation(step));
    const edit::NodePose after = edit::PoseNodes(document, 0, arm.when);
    const f32 miss = (Origin(after.frame[arm.b.hand]) - (Origin(press.frame[arm.b.hand]) + step)).length();
    INFO("hand off the pointer by " << miss);
    CHECK(miss < 1e-3f * arm.Reach(press));
    LengthsKept(document.models[0].nodes, press, after);
    const auto changed = Changed(before, document, arm.stand);
    const auto has = [&](u32 node, u8 kind) {
        return std::find(changed.begin(), changed.end(), std::pair{node, kind}) != changed.end();
    };
    CHECK(has(arm.goal, edit::kTrsTranslation));
    CHECK(has(arm.b.upper, edit::kTrsRotation));
    CHECK(has(arm.b.lower, edit::kTrsRotation));
}

TEST_CASE("a goal dragged where IK is off keys the arm, and stays on the hand", "[anim][auto-ik][ik-handle]") {
    ArmIk arm(false);
    wem::Document& document = arm.session.Document();
    REQUIRE(edit::IkWeightAt(document, 0, 0, arm.stand, 300) == 0.0f);
    const edit::NodePose press = edit::PoseNodes(document, 0, arm.when);
    CHECK((Origin(press.frame[arm.goal]) - Origin(press.frame[arm.b.hand])).length() < 1e-4f);
    const edit::AutoIkDrag drag = Plan(arm.session, {arm.goal}, edit::TransformTool::Move, arm.when);
    REQUIRE(drag.ik);
    CHECK(drag.ik->part == edit::IkPart::Goal);
    CHECK_FALSE(drag.ik->keysControls);
    CHECK(drag.ik->keysBones);
    CHECK(drag.action == edit::AutoIkAction::Reach);
    const wem::Document before = document;
    const Vector3f step{6, 0, 10};
    Apply(arm.session, drag, Matrix44f::translation(step));
    const edit::NodePose after = edit::PoseNodes(document, 0, arm.when);
    CHECK((Origin(after.frame[arm.b.hand]) - (Origin(press.frame[arm.b.hand]) + step)).length() < 1e-3f);
    CHECK((Origin(after.frame[arm.goal]) - Origin(after.frame[arm.b.hand])).length() < 1e-4f);
    for (const auto& [node, kind] : Changed(before, document, arm.stand)) {
        CAPTURE(document.models[0].nodes.nodes[node].name);
        CHECK(node != arm.goal);
        CHECK(node != arm.pole);
    }
}

TEST_CASE("a hand dragged far past its reach keys the goal where the reach runs out", "[anim][auto-ik][ik-handle]") {
    ArmIk arm(true);
    wem::Document& document = arm.session.Document();
    const edit::NodePose press = edit::PoseNodes(document, 0, arm.when);
    const f32 length = arm.Reach(press);
    const Vector3f upper = Origin(press.frame[arm.b.upper]);
    const Vector3f hand = Origin(press.frame[arm.b.hand]);
    const Vector3f out = upper + (hand - upper).normalized() * (3.0f * length);
    const wem::Document before = document;
    Apply(arm.session, Plan(arm.session, {arm.b.hand}, edit::TransformTool::Move, arm.when),
          Matrix44f::translation(out - hand));
    const f32 cap = wem::AskedReach(length, (hand - upper).length(), length);
    const Vector3f keyed = OwnPlace(document, arm.goal, arm.when);
    CHECK(std::abs((keyed - upper).length() - cap) < 1e-3f * length);
    // The hand where a goal left at the pointer would have had it.
    wem::Document far = before;
    edit::KeyControlAt(far, 0, arm.stand, arm.goal, 300, out, std::nullopt);
    const Vector3f reaching = Origin(edit::PoseNodes(far, 0, arm.when).frame[arm.b.hand]);
    const Vector3f landed = Origin(edit::PoseNodes(document, 0, arm.when).frame[arm.b.hand]);
    INFO("hand apart by " << (landed - reaching).length() << " on a limb of " << length);
    CHECK((landed - reaching).length() < 1e-4f * length);
}

TEST_CASE("an elbow dragged under IK keys the pole, and the elbow swings to the pointer", "[anim][auto-ik][ik-handle]") {
    ArmIk arm(true);
    wem::Document& document = arm.session.Document();
    const edit::NodePose press = edit::PoseNodes(document, 0, arm.when);
    const edit::AutoIkDrag drag = Plan(arm.session, {arm.b.lower}, edit::TransformTool::Move, arm.when);
    REQUIRE(drag.ik);
    CHECK(drag.ik->part == edit::IkPart::Lower);
    CHECK(drag.ik->keysControls);
    CHECK_FALSE(drag.ik->keysBones);
    CHECK(drag.action == edit::AutoIkAction::Swivel);
    const wem::Document before = document;
    const Vector3f step{0, 6, 0};
    Apply(arm.session, drag, Matrix44f::translation(step));
    CHECK(Changed(before, document, arm.stand) == std::vector<std::pair<u32, u8>>{{arm.pole, edit::kTrsTranslation}});
    const edit::NodePose after = edit::PoseNodes(document, 0, arm.when);
    CHECK((Origin(after.frame[arm.b.hand]) - Origin(press.frame[arm.b.hand])).length() < 1e-3f);
    // The elbow's side of the shoulder-to-hand line is the pointer's.
    const Vector3f top = Origin(press.frame[arm.b.upper]);
    const Vector3f axis = (Origin(press.frame[arm.b.hand]) - top).normalized();
    const auto across = [&](const Vector3f& p) { return (p - top) - axis * (p - top).dot(axis); };
    const Vector3f want = across(Origin(press.frame[arm.b.lower]) + step).normalized();
    const Vector3f got = across(Origin(after.frame[arm.b.lower])).normalized();
    INFO("elbow's side off the pointer's by " << std::acos(std::clamp(want.dot(got), -1.0f, 1.0f)) * 57.29578f << " deg");
    CHECK(want.dot(got) > std::cos(1.0f * 3.14159265f / 180.0f));
}

// ---- EDIT_MODE_IK_SOLVERS_DESIGN.md §4.5, §6.3: a held chain's handles, an Aim's ----

namespace {

/// The Biped with a held Chain stage on its tail, three controls, or with the
/// Spline *Add IK* makes there. Fitted, the controls follow Stand and the
/// weight is 1 there; not, the weight is 0.
struct TailIk {
    edit::EditSession session = BipedSession();
    BipedNodes b{session.Document()};
    u32 stand = ClipNamed(session.Document(), "Stand");
    edit::PoseTime when{stand, 300, 300};
    u32 goal = wem::kInvalidNode;
    /// The controls along the tail, top first, and the joint each holds (an
    /// held Chain's alone).
    std::vector<u32> inner;
    std::vector<u32> held;

    explicit TailIk(bool fitted, bool curve = false) {
        wem::Document& document = session.Document();
        REQUIRE(session.Commit(edit::AddIkForLimb(document, 0, b.tail[4], "IK Goal", "IK Pole")));
        REQUIRE(document.models[0].poseStages.size() == 1u);
        REQUIRE(document.models[0].poseStages[0].kind == wem::StageKind::SplineIk);
        if (!curve)
            REQUIRE(edit::SetIkKind(session, 0, wem::StageKind::ChainIk, "IK Pole", "IK Goal", "Chain"));
        const wem::PoseStage& stage = document.models[0].poseStages[0];
        REQUIRE(stage.driven == std::vector<u32>(std::begin(b.tail), std::end(b.tail)));
        REQUIRE(stage.targets.size() == 3u);
        goal = stage.targets[0];
        inner = {stage.targets[1], stage.targets[2]};
        if (!curve) {
            // One bone, two bones, one bone between them.
            REQUIRE(stage.holds == std::vector<u32>{1, 3});
            held = {stage.driven[1], stage.driven[3]};
        }
        if (fitted) {
            const u32 stages[] = {0};
            const u32 clips[] = {stand};
            REQUIRE(session.Commit(edit::FitIkGoals(document, 0, stages, clips, {})));
        }
    }

    f32 Length(const edit::NodePose& pose) const {
        f32 length = 0.0f;
        for (u32 i = 0; i + 1 < 5; ++i)
            length += (Origin(pose.frame[b.tail[i + 1]]) - Origin(pose.frame[b.tail[i]])).length();
        return length;
    }
};

/// A step that brings the tail's second control nearer the first, and aside:
/// its span of two bones can stand there.
const Vector3f kTailStep{3, 4, 0};

} // namespace

TEST_CASE("a control of a held Chain dragged under IK keys that control, and its joint follows",
          "[anim][auto-ik][ik-handle][ik-held]") {
    TailIk tail(true);
    wem::Document& document = tail.session.Document();
    REQUIRE(edit::IkWeightAt(document, 0, 0, tail.stand, 300) == 1.0f);
    const edit::NodePose press = edit::PoseNodes(document, 0, tail.when);
    // The control itself, the joint it holds, and the joint before it: one handle.
    for (const u32 grabbed : {tail.inner[1], tail.held[1], tail.b.tail[2]}) {
        CAPTURE(document.models[0].nodes.nodes[grabbed].name);
        const edit::AutoIkDrag drag = Plan(tail.session, {grabbed}, edit::TransformTool::Move, tail.when);
        REQUIRE(drag.ik);
        CHECK(drag.ik->part == (grabbed == tail.inner[1]  ? edit::IkPart::Goal
                                : grabbed == tail.held[1] ? edit::IkPart::End
                                                          : edit::IkPart::Between));
        CHECK(drag.ik->control == tail.inner[1]);
        CHECK(drag.ik->held == tail.held[1]);
        CHECK(drag.ik->keysControls);
        CHECK_FALSE(drag.ik->keysBones);
        const wem::Document before = document;
        Apply(tail.session, drag, Matrix44f::translation(kTailStep));
        const edit::NodePose after = edit::PoseNodes(document, 0, tail.when);
        const f32 miss = (Origin(after.frame[tail.held[1]]) - (Origin(press.frame[tail.held[1]]) + kTailStep)).length();
        INFO("joint off the pointer by " << miss);
        CHECK(miss < 1e-3f * tail.Length(press));
        CHECK((Origin(after.frame[tail.b.tail[0]]) - Origin(press.frame[tail.b.tail[0]])).length() < 1e-4f);
        CHECK((Origin(after.frame[tail.held[0]]) - Origin(press.frame[tail.held[0]])).length() < 1e-3f);
        LengthsKept(document.models[0].nodes, press, after);
        CHECK(Changed(before, document, tail.stand) ==
              std::vector<std::pair<u32, u8>>{{tail.inner[1], edit::kTrsTranslation}});
        REQUIRE(tail.session.Undo());
    }
    // The tip is the goal's handle.
    const edit::AutoIkDrag tip = Plan(tail.session, {tail.b.tail[4]}, edit::TransformTool::Move, tail.when);
    REQUIRE(tip.ik);
    CHECK(tip.ik->part == edit::IkPart::End);
    CHECK(tip.ik->control == tail.goal);
    // The top joint is none: it is the chain's own to turn.
    CHECK_FALSE(Plan(tail.session, {tail.b.tail[0]}, edit::TransformTool::Move, tail.when).ik);
}

TEST_CASE("a control of a held Chain dragged where IK is off keys the tail, and stays on its joint",
          "[anim][auto-ik][ik-handle][ik-held]") {
    TailIk tail(false);
    wem::Document& document = tail.session.Document();
    REQUIRE(edit::IkWeightAt(document, 0, 0, tail.stand, 300) == 0.0f);
    const edit::NodePose press = edit::PoseNodes(document, 0, tail.when);
    CHECK((Origin(press.frame[tail.inner[1]]) - Origin(press.frame[tail.held[1]])).length() < 1e-4f);
    const edit::AutoIkDrag drag = Plan(tail.session, {tail.inner[1]}, edit::TransformTool::Move, tail.when);
    REQUIRE(drag.ik);
    CHECK(drag.ik->part == edit::IkPart::Goal);
    CHECK_FALSE(drag.ik->keysControls);
    CHECK(drag.ik->keysBones);
    const wem::Document before = document;
    Apply(tail.session, drag, Matrix44f::translation(kTailStep));
    const edit::NodePose after = edit::PoseNodes(document, 0, tail.when);
    const f32 miss = (Origin(after.frame[tail.held[1]]) - (Origin(press.frame[tail.held[1]]) + kTailStep)).length();
    INFO("joint off the pointer by " << miss);
    CHECK(miss < 1e-3f * tail.Length(press));
    CHECK((Origin(after.frame[tail.inner[1]]) - Origin(after.frame[tail.held[1]])).length() < 1e-4f);
    LengthsKept(document.models[0].nodes, press, after);
    const auto changed = Changed(before, document, tail.stand);
    CHECK_FALSE(changed.empty());
    for (const auto& [node, kind] : changed) {
        CAPTURE(document.models[0].nodes.nodes[node].name);
        CHECK(kind == edit::kTrsRotation);
        CHECK(std::find(std::begin(tail.b.tail), std::end(tail.b.tail), node) != std::end(tail.b.tail));
    }
}

TEST_CASE("a control of a held Chain dragged half under IK lands its joint on the pointer, both sides keyed",
          "[anim][auto-ik][ik-handle][ik-held]") {
    TailIk tail(true);
    wem::Document& document = tail.session.Document();
    REQUIRE(tail.session.Commit(edit::SetIkWeight(document, 0, 0, tail.stand, 300, 0.5f, false)));
    const edit::NodePose press = edit::PoseNodes(document, 0, tail.when);
    const edit::AutoIkDrag drag = Plan(tail.session, {tail.inner[1]}, edit::TransformTool::Move, tail.when);
    REQUIRE(drag.ik);
    CHECK(drag.ik->keysControls);
    CHECK(drag.ik->keysBones);
    const wem::Document before = document;
    Apply(tail.session, drag, Matrix44f::translation(kTailStep));
    const edit::NodePose after = edit::PoseNodes(document, 0, tail.when);
    const f32 miss = (Origin(after.frame[tail.held[1]]) - (Origin(press.frame[tail.held[1]]) + kTailStep)).length();
    INFO("joint off the pointer by " << miss);
    CHECK(miss < 1e-3f * tail.Length(press));
    LengthsKept(document.models[0].nodes, press, after);
    const auto changed = Changed(before, document, tail.stand);
    const auto has = [&](u32 node, u8 kind) {
        return std::find(changed.begin(), changed.end(), std::pair{node, kind}) != changed.end();
    };
    CHECK(has(tail.inner[1], edit::kTrsTranslation));
    CHECK(has(tail.b.tail[1], edit::kTrsRotation));
    // Both sides show the pose: at either end of the weight it stands as now.
    for (const f32 weight : {0.0f, 1.0f}) {
        const edit::NodePose side = edit::PoseAtIkWeight(document, 0, 0, tail.when, weight);
        CHECK((Origin(side.frame[tail.held[1]]) - Origin(after.frame[tail.held[1]])).length() <
              1e-3f * tail.Length(press));
    }
}

TEST_CASE("a control of a held Chain dragged past what its span reaches is keyed where its joint stands",
          "[anim][auto-ik][ik-handle][ik-held]") {
    TailIk tail(true);
    wem::Document& document = tail.session.Document();
    const edit::NodePose press = edit::PoseNodes(document, 0, tail.when);
    const edit::AutoIkDrag drag = Plan(tail.session, {tail.inner[1]}, edit::TransformTool::Move, tail.when);
    REQUIRE(drag.ik);
    const Vector3f far{-30, 25, 10};
    Apply(tail.session, drag, Matrix44f::translation(far));
    const edit::NodePose after = edit::PoseNodes(document, 0, tail.when);
    const f32 length = tail.Length(press);
    // Two bones cannot stand that far from the first control.
    const f32 short_by = (Origin(after.frame[tail.held[1]]) - (Origin(press.frame[tail.held[1]]) + far)).length();
    CHECK(short_by > 0.1f * length);
    CHECK((OwnPlace(document, tail.inner[1], tail.when) - Origin(after.frame[tail.held[1]])).length() < 1e-3f * length);
    LengthsKept(document.models[0].nodes, press, after);
}

TEST_CASE("a point of a Spline's curve dragged under IK keys that point, and the tail bends along its curve",
          "[anim][auto-ik][ik-handle][ik-spline]") {
    TailIk tail(true, true);
    wem::Document& document = tail.session.Document();
    REQUIRE(edit::IkWeightAt(document, 0, 0, tail.stand, 300) == 1.0f);
    const edit::NodePose press = edit::PoseNodes(document, 0, tail.when);
    const f32 length = tail.Length(press);
    // The point itself, then the joints of the chain nearest it: one handle.
    for (const u32 grabbed : {tail.inner[1], tail.b.tail[2], tail.b.tail[3]}) {
        CAPTURE(document.models[0].nodes.nodes[grabbed].name);
        const edit::AutoIkDrag drag = Plan(tail.session, {grabbed}, edit::TransformTool::Move, tail.when);
        REQUIRE(drag.ik);
        CHECK(drag.ik->part == (grabbed == tail.inner[1] ? edit::IkPart::Goal : edit::IkPart::Between));
        CHECK(drag.ik->control == tail.inner[1]);
        CHECK(drag.ik->keysControls);
        CHECK_FALSE(drag.ik->keysBones);
        const wem::Document before = document;
        Apply(tail.session, drag, Matrix44f::translation(kTailStep));
        const edit::NodePose after = edit::PoseNodes(document, 0, tail.when);
        // The point goes with the pointer, and the tail to the curve through it.
        CHECK((Origin(after.frame[tail.inner[1]]) - (Origin(press.frame[tail.inner[1]]) + kTailStep)).length() <
              1e-3f * length);
        CHECK((Origin(after.frame[tail.b.tail[0]]) - Origin(press.frame[tail.b.tail[0]])).length() < 1e-4f);
        CHECK((Origin(after.frame[tail.b.tail[3]]) - Origin(press.frame[tail.b.tail[3]])).length() > 0.05f * length);
        LengthsKept(document.models[0].nodes, press, after);
        CHECK(Changed(before, document, tail.stand) ==
              std::vector<std::pair<u32, u8>>{{tail.inner[1], edit::kTrsTranslation}});
        REQUIRE(tail.session.Undo());
    }
    // The joint under the top takes the first point; the tip is the goal's.
    const edit::AutoIkDrag first = Plan(tail.session, {tail.b.tail[1]}, edit::TransformTool::Move, tail.when);
    REQUIRE(first.ik);
    CHECK(first.ik->part == edit::IkPart::Between);
    CHECK(first.ik->control == tail.inner[0]);
    const edit::AutoIkDrag tip = Plan(tail.session, {tail.b.tail[4]}, edit::TransformTool::Move, tail.when);
    REQUIRE(tip.ik);
    CHECK(tip.ik->part == edit::IkPart::End);
    CHECK(tip.ik->control == tail.goal);
    // The top joint is none: it is the chain's own to turn.
    CHECK_FALSE(Plan(tail.session, {tail.b.tail[0]}, edit::TransformTool::Move, tail.when).ik);
}

TEST_CASE("a point of a Spline's curve dragged where IK is off keys the tail along the curve it leaves",
          "[anim][auto-ik][ik-handle][ik-spline]") {
    TailIk tail(false, true);
    wem::Document& document = tail.session.Document();
    REQUIRE(edit::IkWeightAt(document, 0, 0, tail.stand, 300) == 0.0f);
    const edit::NodePose press = edit::PoseNodes(document, 0, tail.when);
    const edit::AutoIkDrag drag = Plan(tail.session, {tail.inner[1]}, edit::TransformTool::Move, tail.when);
    REQUIRE(drag.ik);
    CHECK(drag.ik->part == edit::IkPart::Goal);
    CHECK_FALSE(drag.ik->keysControls);
    CHECK(drag.ik->keysBones);
    const wem::Document before = document;
    Apply(tail.session, drag, Matrix44f::translation(kTailStep));
    const edit::NodePose after = edit::PoseNodes(document, 0, tail.when);
    CHECK((Origin(after.frame[tail.b.tail[0]]) - Origin(press.frame[tail.b.tail[0]])).length() < 1e-4f);
    CHECK((Origin(after.frame[tail.b.tail[3]]) - Origin(press.frame[tail.b.tail[3]])).length() >
          0.05f * tail.Length(press));
    LengthsKept(document.models[0].nodes, press, after);
    // Only the tail's own turns are keyed.
    const auto changed = Changed(before, document, tail.stand);
    CHECK_FALSE(changed.empty());
    for (const auto& [node, kind] : changed) {
        CAPTURE(document.models[0].nodes.nodes[node].name);
        CHECK(kind == edit::kTrsRotation);
        CHECK(std::find(std::begin(tail.b.tail), std::end(tail.b.tail), node) != std::end(tail.b.tail));
    }
}

namespace {

/// The headed Biped with an Aim stage on its head. Fitted, the target follows
/// Stand and the weight is 1 there; not, the weight is 0.
struct HeadAim {
    edit::EditSession session = SessionOf(HeadedBiped());
    u32 head = NodeNamed(session.Document(), "bone_head");
    u32 stand = ClipNamed(session.Document(), "Stand");
    edit::PoseTime when{stand, 300, 300};
    u32 target = wem::kInvalidNode;
    std::vector<u32> chain;

    explicit HeadAim(bool fitted) {
        wem::Document& document = session.Document();
        REQUIRE(document.models[0].nodes.nodes[head].rig.role == wem::RigRole::Head);
        REQUIRE(session.Commit(edit::AddAim(document, 0, head, "Aim Target")));
        REQUIRE(document.models[0].poseStages.size() == 1u);
        const wem::PoseStage& stage = document.models[0].poseStages[0];
        REQUIRE(stage.kind == wem::StageKind::AimIk);
        REQUIRE(stage.driven.size() >= 2u);
        REQUIRE(stage.driven.back() == head);
        REQUIRE(stage.targets.size() == 1u);
        target = stage.targets[0];
        chain = stage.driven;
        if (fitted) {
            const u32 stages[] = {0};
            const u32 clips[] = {stand};
            REQUIRE(session.Commit(edit::FitIkGoals(document, 0, stages, clips, {})));
        }
    }

    /// Where the head looks in @p pose.
    Vector3f Sight(const edit::NodePose& pose) const {
        const wem::PoseStage& stage = session.Document().models[0].poseStages[0];
        return WorldTurn(pose.frame[head]).rotate_vector(stage.axis).normalized();
    }
};

f32 DegreesBetween(const Vector3f& a, const Vector3f& b) {
    return std::atan2(cross(a, b).length(), a.dot(b)) * 57.29578f;
}

} // namespace

TEST_CASE("an Aim's target dragged under IK keys the target, and the head looks at it",
          "[anim][auto-ik][ik-handle][ik-aim]") {
    HeadAim aim(true);
    wem::Document& document = aim.session.Document();
    REQUIRE(edit::IkWeightAt(document, 0, 0, aim.stand, 300) == 1.0f);
    const edit::NodePose press = edit::PoseNodes(document, 0, aim.when);
    CHECK(DegreesBetween(aim.Sight(press), Origin(press.frame[aim.target]) - Origin(press.frame[aim.head])) < 0.05f);
    const edit::AutoIkDrag drag = Plan(aim.session, {aim.target}, edit::TransformTool::Move, aim.when);
    REQUIRE(drag.ik);
    CHECK(drag.ik->part == edit::IkPart::Goal);
    CHECK(drag.ik->keysControls);
    CHECK_FALSE(drag.ik->keysBones);
    const wem::Document before = document;
    const Vector3f step{-5, 14, 8};
    Apply(aim.session, drag, Matrix44f::translation(step));
    const edit::NodePose after = edit::PoseNodes(document, 0, aim.when);
    const Vector3f to = Origin(press.frame[aim.target]) + step;
    CHECK((Origin(after.frame[aim.target]) - to).length() < 1e-3f);
    CHECK(DegreesBetween(aim.Sight(after), to - Origin(after.frame[aim.head])) < 0.05f);
    // Every joint of it turned a part of the way.
    for (const u32 joint : aim.chain) {
        CAPTURE(document.models[0].nodes.nodes[joint].name);
        CHECK(DegreesApart(WorldTurn(after.frame[joint]), WorldTurn(press.frame[joint])) > 1.0f);
    }
    LengthsKept(document.models[0].nodes, press, after);
    CHECK(Changed(before, document, aim.stand) ==
          std::vector<std::pair<u32, u8>>{{aim.target, edit::kTrsTranslation}});
    // Under Move the head is no handle of it; under Rotate the target is none.
    CHECK_FALSE(Plan(aim.session, {aim.head}, edit::TransformTool::Move, aim.when).ik);
    CHECK_FALSE(Plan(aim.session, {aim.target}, edit::TransformTool::Rotate, aim.when).ik);
}

TEST_CASE("a head turned under an Aim keys the target out on the new line of sight",
          "[anim][auto-ik][ik-handle][ik-aim]") {
    HeadAim aim(true);
    wem::Document& document = aim.session.Document();
    const edit::NodePose press = edit::PoseNodes(document, 0, aim.when);
    const edit::AutoIkDrag drag = Plan(aim.session, {aim.head}, edit::TransformTool::Rotate, aim.when);
    REQUIRE(drag.ik);
    CHECK(drag.ik->part == edit::IkPart::End);
    CHECK(drag.ik->keysControls);
    CHECK_FALSE(drag.ik->keysBones);
    const wem::Document before = document;
    const Quaternion turn = Quaternion::from_axis_angle(Vector3f{0, 0, 1}, 0.3490659f);
    Apply(aim.session, drag, edit::TurnAboutPoint(turn, Origin(press.frame[aim.head])));
    const edit::NodePose after = edit::PoseNodes(document, 0, aim.when);
    const f32 away = (Origin(press.frame[aim.target]) - Origin(press.frame[aim.head])).length();
    CHECK((OwnPlace(document, aim.target, aim.when) -
           (Origin(press.frame[aim.head]) + turn.rotate_vector(aim.Sight(press)) * away))
              .length() < 1e-3f * away);
    // The head looks at where the target was put.
    CHECK(DegreesBetween(aim.Sight(after), Origin(after.frame[aim.target]) - Origin(after.frame[aim.head])) < 0.05f);
    CHECK(DegreesBetween(aim.Sight(after), aim.Sight(press)) > 10.0f);
    CHECK(Changed(before, document, aim.stand) ==
          std::vector<std::pair<u32, u8>>{{aim.target, edit::kTrsTranslation}});
}

TEST_CASE("an Aim's target dragged where IK is off keys the joints, and stays on the line of sight",
          "[anim][auto-ik][ik-handle][ik-aim]") {
    HeadAim aim(false);
    wem::Document& document = aim.session.Document();
    REQUIRE(edit::IkWeightAt(document, 0, 0, aim.stand, 300) == 0.0f);
    const edit::NodePose press = edit::PoseNodes(document, 0, aim.when);
    CHECK(DegreesBetween(aim.Sight(press), Origin(press.frame[aim.target]) - Origin(press.frame[aim.head])) < 0.05f);
    const edit::AutoIkDrag drag = Plan(aim.session, {aim.target}, edit::TransformTool::Move, aim.when);
    REQUIRE(drag.ik);
    CHECK(drag.ik->part == edit::IkPart::Goal);
    CHECK_FALSE(drag.ik->keysControls);
    CHECK(drag.ik->keysBones);
    const wem::Document before = document;
    const Vector3f step{-5, 14, 8};
    Apply(aim.session, drag, Matrix44f::translation(step));
    const edit::NodePose after = edit::PoseNodes(document, 0, aim.when);
    const Vector3f to = Origin(press.frame[aim.target]) + step;
    CHECK(DegreesBetween(aim.Sight(after), to - Origin(after.frame[aim.head])) < 0.05f);
    CHECK(DegreesBetween(aim.Sight(after), Origin(after.frame[aim.target]) - Origin(after.frame[aim.head])) < 0.05f);
    const auto changed = Changed(before, document, aim.stand);
    CHECK_FALSE(changed.empty());
    for (const auto& [node, kind] : changed) {
        CAPTURE(document.models[0].nodes.nodes[node].name);
        CHECK(kind == edit::kTrsRotation);
        CHECK(std::find(aim.chain.begin(), aim.chain.end(), node) != aim.chain.end());
    }
}

// ---- Spline and Aim on shipped rigs (EDIT_MODE_IK_SOLVERS_DESIGN.md S3, A2) ----
//
// Hidden, and skipped where no Warcraft III install is found. Every tip *Add
// IK* makes a Spline stage for, and the head under an Aim, fitted in every
// animation; prints how far each chain strays from the clips it was fitted to.

TEST_CASE("Shipped rigs: a Spline on every long run and an Aim on the head, fitted in every animation",
          "[.ik-shipped]") {
    io::FileContentProvider provider;
    provider.SetGame(ProductId::Wc3);
    if (!provider.HasCasc())
        SKIP("no Warcraft III storage");
    struct Unit {
        const char* path;
        Wc3ArtTier tier;
    };
    const Unit units[] = {
        {"units\\naga\\nagamyrmidon\\nagamyrmidon.mdx", Wc3ArtTier::Classic},
        {"units\\naga\\nagamyrmidon\\nagamyrmidon.mdx", Wc3ArtTier::Reforged},
        {"units\\naga\\nagasiren\\nagasiren.mdx", Wc3ArtTier::Classic},
        {"units\\naga\\windserpent\\windserpent.mdx", Wc3ArtTier::Classic},
        {"units\\undead\\frostwyrm\\frostwyrm.mdx", Wc3ArtTier::Classic},
        {"units\\undead\\frostwyrm\\frostwyrm.mdx", Wc3ArtTier::Reforged},
        {"units\\creeps\\hydra\\hydra.mdx", Wc3ArtTier::Classic},
        {"units\\creeps\\forgottenone\\forgottenonetentacle.mdx", Wc3ArtTier::Classic},
        {"units\\nightelf\\chimaera\\chimaera.mdx", Wc3ArtTier::Classic},
        {"units\\human\\footman\\footman.mdx", Wc3ArtTier::Classic},
        {"units\\human\\footman\\footman.mdx", Wc3ArtTier::Reforged},
    };
    // WDX_IK_SHIPPED: only the units whose label holds it.
    const char* only = std::getenv("WDX_IK_SHIPPED");
    // WDX_IK_SHIPPED_CHAIN: each run as a held Chain, which plays an animation exactly.
    const bool held = std::getenv("WDX_IK_SHIPPED_CHAIN") != nullptr;
    // WDX_IK_SHIPPED_CONTROLS: each Spline with this many controls, the goal counted.
    const char* controls = std::getenv("WDX_IK_SHIPPED_CONTROLS");
    // WDX_IK_SHIPPED_TIP: the joint of this name alone, whatever hangs from it.
    const char* named = std::getenv("WDX_IK_SHIPPED_TIP");
    u32 splines = 0, aims = 0;
    for (const Unit& unit : units) {
        const bool hd = unit.tier != Wc3ArtTier::Classic;
        const std::string label = std::string(unit.path) + (hd ? " (HD)" : " (SD)");
        if (only && label.find(only) == std::string::npos)
            continue;
        std::optional<wem::Document> loaded = StorageModel(provider, unit.path, unit.tier);
        if (!loaded || loaded->models.empty()) {
            WARN(label << ": not in the storage");
            continue;
        }
        edit::EditSession session(std::move(*loaded),
                                  hd ? wem::ProfileId::Wc3Reforged : wem::ProfileId::Wc3Classic);
        wem::Document& document = session.Document();
        const auto tree = [&]() -> const wem::NodeTree& { return document.models[0].nodes; };
        std::vector<u32> clips;
        for (u32 c = 0; c < document.clips.size(); ++c)
            if (document.clips[c].model == 0)
                clips.push_back(c);
        std::vector<std::vector<edit::NodePose>> want;
        for (const u32 clip : clips)
            want.push_back(Every33(document, clip));
        const f32 tolerance = edit::FitOptions{}.tolerance * edit::RigHeight(tree());

        // A tip: a joint no joint hangs from. A classic rig hangs a mesh bone
        // off every joint of a tail (the Naga Siren's `Object04`): there the tip
        // is the joint the last of them hangs from, and the others are none.
        const u32 count = tree().size();
        std::vector<bool> carries(count, false);
        for (u32 n = 0; n < count; ++n)
            if (wem::IsJoint(tree(), n) && tree().nodes[n].parent < count)
                carries[tree().nodes[n].parent] = true;
        // Whether a joint beside @p but hangs bare from @p parent, or, with
        // @p bare false, one that carries its own.
        const auto beside = [&](u32 parent, u32 but, bool bare) {
            for (u32 s = 0; s < count; ++s)
                if (s != but && tree().nodes[s].parent == parent && wem::IsJoint(tree(), s) && carries[s] != bare)
                    return true;
            return false;
        };
        std::vector<bool> isTip(count, false);
        for (u32 n = 0; n < count; ++n) {
            if (!wem::IsJoint(tree(), n) || carries[n])
                continue;
            const u32 parent = tree().nodes[n].parent;
            const bool mesh = parent < count && tree().nodes[parent].parent < count &&
                              beside(tree().nodes[parent].parent, parent, true);
            if (!mesh)
                isTip[n] = true;
            else if (!beside(parent, n, false))
                isTip[parent] = true;
        }
        u32 head = wem::kInvalidNode;
        for (u32 n = 0; n < count && head == wem::kInvalidNode; ++n)
            if (tree().nodes[n].rig.role == wem::RigRole::Head)
                head = n;

        if (named) {
            std::string joints;
            bool found = false;
            for (u32 n = 0; n < count; ++n) {
                if (!wem::IsJoint(tree(), n))
                    continue;
                found |= tree().nodes[n].name == named;
                joints += " " + tree().nodes[n].name;
            }
            if (!found)
                WARN(label << ": no joint " << named << " among" << joints);
        }
        std::vector<u32> stages;
        for (u32 tip = 0; tip < count; ++tip) {
            const bool asked = named && tree().nodes[tip].name == named;
            if ((named ? !asked : !isTip[tip]) || !wem::IsJoint(tree(), tip))
                continue;
            if (!edit::CanAddIk(document, 0, tip) ||
                !session.Commit(edit::AddIkForLimb(document, 0, tip, "goal", "pole"))) {
                if (asked)
                    WARN(label << ": Add IK makes nothing on " << named);
                continue;
            }
            const std::vector<u32> made = edit::IkStagesOf(document, 0, tip);
            if (made.empty() || document.models[0].poseStages[made.back()].kind != wem::StageKind::SplineIk) {
                if (asked) {
                    // Why: each joint above it, and what else that carries.
                    std::string above;
                    for (u32 up = tree().nodes[tip].parent, below = tip, steps = 0; up < count && steps < 8;
                         below = up, up = tree().nodes[up].parent, ++steps) {
                        above += "\n    " + tree().nodes[up].name + " (" + wem::ToString(tree().nodes[up].rig.role) + "):";
                        for (u32 n = 0; n < count; ++n)
                            if (n != below && tree().nodes[n].parent == up && !tree().nodes[n].removed)
                                above += " " + tree().nodes[n].name + " (" + wem::ToString(tree().nodes[n].rig.role) + ")";
                    }
                    WARN(label << ": Add IK on " << named << " makes no Spline, a "
                               << wem::ToString(document.models[0].poseStages[made.back()].kind) << " over "
                               << document.models[0].poseStages[made.back()].driven.size() << " joints; above it" << above);
                }
                REQUIRE(session.Undo());
                continue;
            }
            if (held)
                REQUIRE(edit::SetIkKind(session, made.back(), wem::StageKind::ChainIk, "pole", "goal", "Chain"));
            else if (controls) {
                // A curve's list says only how many; the count it has already changes nothing.
                std::vector<u32> list;
                for (int k = 1; k < std::atoi(controls); ++k)
                    list.push_back(static_cast<u32>(k));
                edit::SetIkControls(session, made.back(), list, "goal", "Controls");
            }
            stages.push_back(made.back());
            ++splines;
        }
        if (head != wem::kInvalidNode && edit::CanAddAim(document, 0, head) &&
            session.Commit(edit::AddAim(document, 0, head, "target"))) {
            const std::vector<u32> made = edit::IkStagesOf(document, 0, head);
            REQUIRE_FALSE(made.empty());
            stages.push_back(made.back());
            ++aims;
        }
        if (stages.empty()) {
            WARN(label << ": no run for a Spline and no head for an Aim");
            continue;
        }

        const auto start = std::chrono::steady_clock::now();
        REQUIRE(session.Commit(edit::FitIkGoals(document, 0, stages, clips, {})));
        const f64 fitMs = MsSince(start);
        // The worst of each, with where and when, and the smallest scale
        // the joint's frame has there: a turn read off a joint scaled to
        // nothing means nothing.
        struct Worst {
            f32 move = 0.0f, turn = 0.0f, moveScale = 1.0f, turnScale = 1.0f;
            u32 moveClip = 0, turnClip = 0, moveMs = 0, turnMs = 0, moveNode = 0, turnNode = 0, keys = 0;
        };
        const auto scaleOf = [](const Matrix44f& frame) {
            f32 least = 1e30f;
            for (int r = 0; r < 3; ++r)
                least = std::min(least, Axis(frame, r).length());
            return least;
        };
        std::vector<Worst> worst(stages.size());
        for (usize c = 0; c < clips.size(); ++c) {
            const std::vector<edit::NodePose> now = Every33(document, clips[c]);
            REQUIRE(now.size() == want[c].size());
            for (usize s = 0; s < stages.size(); ++s) {
                const wem::PoseStage& stage = document.models[0].poseStages[stages[s]];
                for (usize i = 0; i < now.size(); ++i)
                    for (const u32 node : stage.driven) {
                        const f32 move = (Origin(now[i].frame[node]) - Origin(want[c][i].frame[node])).length();
                        const f32 turn =
                            DegreesApart(WorldTurn(now[i].frame[node]), WorldTurn(want[c][i].frame[node]));
                        const u32 ms = static_cast<u32>(i) * 33u;
                        const f32 scale = scaleOf(want[c][i].frame[node]);
                        if (move > worst[s].move)
                            worst[s] = Worst{move, worst[s].turn, scale, worst[s].turnScale, clips[c],
                                             worst[s].turnClip, ms, worst[s].turnMs, node, worst[s].turnNode,
                                             worst[s].keys};
                        if (turn > worst[s].turn)
                            worst[s] = Worst{worst[s].move, turn, worst[s].moveScale, scale, worst[s].moveClip,
                                             clips[c], worst[s].moveMs, ms, worst[s].moveNode, node,
                                             worst[s].keys};
                    }
                for (const u32 control : stage.targets)
                    worst[s].keys += TransformKeys(document, clips[c], control);
            }
        }
        WARN(label << ": " << clips.size() << " animations, height " << edit::RigHeight(tree()) << ", tolerance "
                   << tolerance << ", fitted in " << fitMs << " ms");
        for (usize s = 0; s < stages.size(); ++s) {
            const wem::PoseStage& stage = document.models[0].poseStages[stages[s]];
            const bool aim = stage.kind == wem::StageKind::AimIk;
            const bool curve = stage.kind == wem::StageKind::SplineIk;
            f32 length = 0.0f;
            const std::vector<Matrix44f> rest = wem::RestFrames(tree());
            for (usize j = 1; j < stage.driven.size(); ++j)
                length += (Origin(rest[stage.driven[j]]) - Origin(rest[stage.driven[j - 1]])).length();
            WARN("  " << (aim ? "Aim" : curve ? "Spline" : "Chain") << " to " << tree().nodes[stage.driven.back()].name
                      << " from " << tree().nodes[stage.driven.front()].name << ", chain " << length << " long, "
                      << stage.driven.size() << " joints, " << stage.targets.size() << " control(s): within "
                      << worst[s].move << " (" << tree().nodes[worst[s].moveNode].name << ", "
                      << document.clips[worst[s].moveClip].name << " at " << worst[s].moveMs << " ms, scale "
                      << worst[s].moveScale << ") and " << worst[s].turn << " deg ("
                      << tree().nodes[worst[s].turnNode].name << ", " << document.clips[worst[s].turnClip].name
                      << " at " << worst[s].turnMs << " ms, scale " << worst[s].turnScale << "), " << worst[s].keys
                      << " keys");
            // A curve through a few points comes near an animation and does
            // not reproduce it (EDIT_MODE_IK_SOLVERS_DESIGN.md §14.3): how near
            // is the chain's to say (a tail 2 %, a neck that ends in a jaw 30 %),
            // so it is printed and not held to a line. `ik_goals_test
            // "[ik-spline]"` holds the fit to one, on a tail.
            if (curve)
                continue;
            CHECK(worst[s].move < tolerance * 1.5f);
            CHECK(worst[s].turn < 1.0f);
        }
    }
    WARN(splines << " Spline stages and " << aims << " Aim stages in all");
    CHECK(splines + aims > 0u);
}

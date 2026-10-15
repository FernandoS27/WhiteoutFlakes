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
#include "edit/anim_pose.h"
#include "edit/anim_curves.h"
#include "edit/anim_edits.h"
#include "edit/anim_sample.h"
#include "edit/edit_session.h"
#include "edit/repose_edits.h"
#include "edit/timeline_state.h"

#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/reflect_bytes.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <span>
#include <cctype>
#include <cmath>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <string>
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

edit::EditSession Session() {
    wem::MdxConverter converter;
    wem::Result<wem::Document> result = converter.fromMdx(Rig());
    REQUIRE(result.ok());
    return edit::EditSession(std::move(*result.value), wem::ProfileId::Wc3Classic);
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
    edit::EditSession session = Session();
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
    edit::EditSession hermite = Session();
    edit::EditSession tcb = Session();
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
    for (const f32 continuity : {0.0f, 0.5f}) {
        INFO("continuity " << continuity);
        edit::EditSession session = Session();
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
    edit::EditSession session = Session();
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
    for (const edit::Controller to : {edit::Controller::Hermite, edit::Controller::Tcb}) {
        INFO("controller " << static_cast<int>(to));
        edit::EditSession session = Session();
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
    edit::EditSession session = Session();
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

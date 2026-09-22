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

#include "edit/anim_chain.h"
#include "edit/anim_pose.h"
#include "edit/ik_solve.h"
#include "edit/anim_curves.h"
#include "edit/anim_edits.h"
#include "edit/anim_sample.h"
#include "edit/edit_session.h"

#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/reflect_bytes.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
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

TEST_CASE("a chain drag's two keys put the tip where the solve said", "[anim][a5]") {
    // G-A4's last line: the turns written as ordinary rotation keys and posed
    // again through `PoseNodes` land the tip on the target — the whole chain
    // from the solve through `SolveKey` and `WriteKey` back to the picture.
    // The root carries a scale (1.5 to 1.2 over Walk), so A§5.1's nearest
    // rotation is exercised over two joints rather than assumed.
    edit::EditSession session = Session();
    wem::Document& document = session.Document();
    const u32 walk = ClipNamed(document, "Walk");
    const u32 root = NodeNamed(document, "root");
    const u32 plain = NodeNamed(document, "plain");
    const u32 tip = NodeNamed(document, "grandchild");
    const edit::PoseTime when{walk, 300, 300};
    const edit::NodePose before = edit::PoseNodes(document, 0, when);
    const Vector3f r = Origin(before.frame[root]);
    const Vector3f m = Origin(before.frame[plain]);
    const Vector3f t = Origin(before.frame[tip]);
    // A fifth of the way in toward the root and a little aside: inside the
    // chain's reach, so the solve's answer IS the target. (This rig is nearly
    // straight, and a target pushed outward would be clamped short of it.)
    const Vector3f target = t + (r - t) * 0.2f + Vector3f{1.5f, -1.0f, 0.5f};
    const edit::TwoBoneSolve solve = edit::SolveTwoBone(r, m, t, target);
    REQUIRE(solve.ok);
    REQUIRE((solve.tip - target).length() < 1e-3f);

    const edit::KeyDrag drag = edit::BeginKeyDrag(document, 0, walk);
    REQUIRE(edit::DragChain(document, 0, drag, edit::ChainNodes{root, plain}, tip, when, target));
    const edit::NodePose after = edit::PoseNodes(document, 0, when);
    // Where the solve said, joint by joint: the keys are the solve and nothing
    // was lost turning world turns into local rotations.
    CHECK((Origin(after.frame[plain]) - solve.mid).length() < 1e-3f);
    CHECK((Origin(after.frame[tip]) - solve.tip).length() < 1e-3f);
    // Only rotations were written, and only on the two it turns.
    CHECK(TrackOf(document, walk, root, edit::kTrsRotation) != nullptr);
    CHECK(TrackOf(document, walk, plain, edit::kTrsRotation) != nullptr);
    CHECK(TimesOf(*TrackOf(document, walk, plain, edit::kTrsRotation)) ==
          std::vector<u32>{0, 300});

    // The same drag twice over the base is the same answer, not twice the turn.
    REQUIRE(edit::DragChain(document, 0, drag, edit::ChainNodes{root, plain}, tip, when, target));
    CHECK((Origin(edit::PoseNodes(document, 0, when).frame[tip]) - target).length() < 1e-3f);
}

TEST_CASE("a chain dragged past its reach points at the target and stops short", "[anim][a5]") {
    // The same rig with the tip pushed OUTWARD: past a + b, so the chain
    // straightens toward the target and the tip ends on the line to it, a
    // chain's length from the root — not on it, and not a NaN.
    edit::EditSession session = Session();
    wem::Document& document = session.Document();
    const u32 walk = ClipNamed(document, "Walk");
    const u32 root = NodeNamed(document, "root");
    const u32 plain = NodeNamed(document, "plain");
    const u32 tip = NodeNamed(document, "grandchild");
    const edit::PoseTime when{walk, 300, 300};
    const edit::NodePose before = edit::PoseNodes(document, 0, when);
    const Vector3f r = Origin(before.frame[root]);
    const f32 a = (Origin(before.frame[plain]) - r).length();
    const f32 b = (Origin(before.frame[tip]) - Origin(before.frame[plain])).length();
    const Vector3f target = r + (Origin(before.frame[tip]) - r).normalized() * (a + b) * 2.0f;

    const edit::KeyDrag drag = edit::BeginKeyDrag(document, 0, walk);
    REQUIRE(edit::DragChain(document, 0, drag, edit::ChainNodes{root, plain}, tip, when, target));
    const Vector3f landed = Origin(edit::PoseNodes(document, 0, when).frame[tip]);
    CHECK(std::isfinite(landed.x));
    CHECK(std::abs((landed - r).length() - (a + b)) < (a + b) * 1e-3f);
    CHECK(((landed - r).normalized() - (target - r).normalized()).length() < 1e-3f);
}

TEST_CASE("a chain is two unbranched joints above the tip, then one, then nothing",
          "[anim][a5]") {
    const edit::EditSession session = Session();
    const wem::NodeTree& tree = session.Document().models[0].nodes;
    const u32 root = NodeNamed(session.Document(), "root");
    const u32 plain = NodeNamed(session.Document(), "plain");
    const u32 tip = NodeNamed(session.Document(), "grandchild");
    // root branches into four, so the grandchild's chain is `plain` alone:
    // turning root would swing its three other children.
    REQUIRE(tree.children(root).size() == 4u);
    const std::optional<edit::ChainNodes> one = edit::ChainOf(tree, tip);
    REQUIRE(one);
    CHECK_FALSE(one->TwoBone());
    CHECK(one->mid == plain);
    // A node whose parent branches, and a root, have nothing to turn.
    CHECK_FALSE(edit::ChainOf(tree, plain));
    CHECK_FALSE(edit::ChainOf(tree, root));
}

TEST_CASE("what rides a joint does not branch it", "[anim][a5]") {
    // upper -> fore -> hand, with an attachment point on the forearm and an
    // emitter on the upper arm: the Warcraft III arm as shipped. Those two go
    // where their joint goes and are not a second way it could point, so the
    // hand's chain is the whole arm. A helper IS a limb, and does branch.
    wem::NodeTree tree;
    const auto add = [&](const char* name, u32 parent, wem::NodeKind kind) {
        wem::Node node;
        node.name = name;
        node.parent = parent;
        node.kind = kind;
        node.resetPayloadForKind();
        return tree.add(std::move(node));
    };
    const u32 upper = add("upper", wem::kInvalidNode, wem::NodeKind::Bone);
    const u32 fore = add("fore", upper, wem::NodeKind::Bone);
    const u32 hand = add("hand", fore, wem::NodeKind::Bone);
    add("Hand Right Ref", fore, wem::NodeKind::Attachment);
    add("glow", upper, wem::NodeKind::Wc3ParticleEmitter2);
    const std::optional<edit::ChainNodes> arm = edit::ChainOf(tree, hand);
    REQUIRE(arm);
    CHECK(arm->root == upper);
    CHECK(arm->mid == fore);

    add("Helper Elbow", upper, wem::NodeKind::Helper);
    const std::optional<edit::ChainNodes> shorter = edit::ChainOf(tree, hand);
    REQUIRE(shorter);
    CHECK_FALSE(shorter->TwoBone());
    CHECK(shorter->mid == fore);
}

TEST_CASE("a chain of one turns the parent and keeps the tip's reach", "[anim][a5]") {
    // The drag the Chain tool used to answer with a MOVE, which pulled the tip
    // off its parent: now a rotation key on the parent, and only that, with
    // the tip pointed at the target one bone's length out.
    edit::EditSession session = Session();
    wem::Document& document = session.Document();
    const u32 walk = ClipNamed(document, "Walk");
    const u32 plain = NodeNamed(document, "plain");
    const u32 tip = NodeNamed(document, "grandchild");
    const edit::PoseTime when{walk, 300, 300};
    const edit::NodePose before = edit::PoseNodes(document, 0, when);
    const Vector3f pivot = Origin(before.frame[plain]);
    const f32 length = (Origin(before.frame[tip]) - pivot).length();
    const Vector3f target = pivot + Vector3f{3.0f, -8.0f, 1.0f};

    const edit::KeyDrag drag = edit::BeginKeyDrag(document, 0, walk);
    REQUIRE(edit::DragChain(document, 0, drag, edit::ChainNodes{wem::kInvalidNode, plain}, tip,
                            when, target));
    const edit::NodePose after = edit::PoseNodes(document, 0, when);
    const Vector3f landed = Origin(after.frame[tip]);
    CHECK((Origin(after.frame[plain]) - pivot).length() < 1e-3f);
    CHECK(std::abs((landed - pivot).length() - length) < length * 1e-3f);
    CHECK(((landed - pivot).normalized() - (target - pivot).normalized()).length() < 1e-3f);
    // A rotation on the parent and nothing on the tip: the grandchild keys no
    // translation, so it cannot have been moved away from `plain`.
    CHECK(TrackOf(document, walk, plain, edit::kTrsRotation) != nullptr);
    CHECK(TrackOf(document, walk, tip, edit::kTrsTranslation) == nullptr);
    CHECK(TrackOf(document, walk, tip, edit::kTrsRotation) == nullptr);
}

// ---- G-A5: Create Key (EDIT_MODE_READABILITY_DESIGN.md §10.7) ---------------------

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
    // It runs on the world clock through every animation: there is no one time
    // to read it at, so the dialog does not offer it.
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

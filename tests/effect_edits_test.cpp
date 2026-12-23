// G6 (EDIT_MODE_EFFECTS_PLAN.md §7): an effect's number edited the way a gizmo
// drags it. A plain field is one journal entry and Esc puts it back; a keyed
// one moves as its whole track — every key of every clip holding it, the
// tangents, the rest value and the channel's initValue — detaches no clip,
// and one undo restores the document byte for byte. Aim (P7) writes its turn
// through Turn Frame, in the parent's basis. Headless.

#include "edit/anim_sample.h"
#include "edit/edit_session.h"
#include "edit/effect_edits.h"
#include "edit/effect_field_edit.h"
#include "edit/model_create.h"
#include "edit/scene_edits.h"

#include <whiteout/models/wem/reflect_bytes.h>
#include <whiteout/models/wem/scene_ops.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cstring>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
using Catch::Approx;

namespace {

struct Effect {
    edit::EditSession session;
    u32 node = 0;
};

Effect NewEffect() {
    edit::NewModelSpec spec;
    spec.profile = wem::ProfileId::Wc3Reforged;
    Effect out{edit::EditSession(edit::NewModelDocument(spec), spec.profile)};
    edit::NodeAddEdit add = edit::NewEffect(*out.session.Nodes(), edit::CreateTool::Particle2, wem::kInvalidNode);
    REQUIRE(!add.empty());
    out.node = add.node;
    out.session.Commit(std::move(add));
    return out;
}

std::vector<u8> Bytes(const std::vector<f32>& floats) {
    std::vector<u8> out(floats.size() * sizeof(f32));
    std::memcpy(out.data(), floats.data(), out.size());
    return out;
}

std::vector<f32> Floats(const std::vector<u8>& bytes) {
    std::vector<f32> out(bytes.size() / sizeof(f32));
    std::memcpy(out.data(), bytes.data(), out.size() * sizeof(f32));
    return out;
}

wem::SubTrack Track(u32 channel, wem::Interpolation interp, std::vector<f32> times, std::vector<f32> values) {
    wem::SubTrack track;
    track.channel = channel;
    track.interp = interp;
    track.times = std::move(times);
    track.values = Bytes(values);
    return track;
}

wem::Clip Clip(const char* name, f32 duration, wem::ClipFlags flags = wem::ClipFlags::None) {
    wem::Clip clip;
    clip.name = name;
    clip.model = 0;
    clip.duration = duration;
    clip.flags = flags;
    clip.containers.emplace_back();
    return clip;
}

/// @p property of the effect keyed as an import lays it: a Hermite animation
/// with tangents, a Bezier one with handles and a bracket key past its window,
/// a clip holding only a bracket key, and a linear global loop.
u32 Key(Effect& e, u32 property, f32 initial) {
    wem::Document& document = e.session.Document();
    wem::Model& model = document.models[0];
    wem::AnimChannel channel;
    channel.id = model.animChannels.nextFreeId();
    channel.target.kind = wem::TrackTarget::Kind::Node;
    channel.target.node = e.node;
    channel.target.channel = wem::Channel::EmitterProperty;
    channel.target.sub = wem::EmitterPropertySub(property);
    channel.valueType = wem::geom::AttrType::F32;
    channel.initValue = Bytes({initial});
    model.animChannels.add(channel);

    wem::Clip stand = Clip("Stand", 1.0f);
    // value, in, out per key
    stand.containers[0].subTracks.push_back(
        Track(channel.id, wem::Interpolation::Hermite, {0.0f, 0.5f, 1.0f}, {10, 1, 2, 20, 3, 4, 10, 5, 6}));
    wem::Clip walk = Clip("Walk", 2.0f);
    walk.containers[0].subTracks.push_back(
        Track(channel.id, wem::Interpolation::Bezier, {0.0f, 2.0f, 2.5f}, {8, 7, 9, 12, 11, 13, 30, 29, 31}));
    wem::Clip death = Clip("Death", 1.0f);
    death.containers[0].subTracks.push_back(Track(channel.id, wem::Interpolation::Linear, {-0.5f}, {12}));
    wem::Clip loop = Clip("loop", 3.0f, wem::ClipFlags::AutoPlay | wem::ClipFlags::WorldClocked);
    loop.containers[0].subTracks.push_back(Track(channel.id, wem::Interpolation::Linear, {0.0f, 3.0f}, {5, 15}));
    document.clips = {stand, walk, death, loop};
    return channel.id;
}

const wem::SubTrack& TrackIn(const wem::Document& document, u32 clip, u32 channel) {
    for (const wem::SubTrack& track : document.clips[clip].containers[0].subTracks)
        if (track.channel == channel)
            return track;
    FAIL("no track");
    return document.clips[clip].containers[0].subTracks.front();
}

f32& Speed(Effect& e) {
    return std::get<wem::Wc3ParticleEmitter2Payload>(e.session.Nodes()->nodes[e.node].payload).speed;
}

/// A rotation channel on @p node: @p keys in `Stand`, a one-key `Walk`.
u32 KeyRotation(wem::Document& document, u32 node, const std::vector<Quaternion>& keys) {
    wem::Model& model = document.models[0];
    wem::AnimChannel channel;
    channel.id = model.animChannels.nextFreeId();
    channel.target.kind = wem::TrackTarget::Kind::Node;
    channel.target.node = node;
    channel.target.channel = wem::Channel::Rotation;
    channel.valueType = wem::geom::AttrType::Quat;
    channel.initValue = std::vector<u8>(sizeof(Quaternion));
    const Quaternion identity{0, 0, 0, 1};
    std::memcpy(channel.initValue.data(), &identity, sizeof(Quaternion));
    model.animChannels.add(channel);
    const auto track = [&](std::vector<Quaternion> values) {
        wem::SubTrack t;
        t.channel = channel.id;
        t.interp = wem::Interpolation::Slerp;
        for (usize k = 0; k < values.size(); ++k)
            t.times.push_back(static_cast<f32>(k) * 0.5f);
        t.values.resize(values.size() * sizeof(Quaternion));
        std::memcpy(t.values.data(), values.data(), t.values.size());
        return t;
    };
    // Two animations of the test's own, made by the first call.
    if (document.clips.size() != 2 || document.clips[0].name != "Stand")
        document.clips = {Clip("Stand", 1.0f), Clip("Walk", 1.0f)};
    document.clips[0].containers[0].subTracks.push_back(track(keys));
    document.clips[1].containers[0].subTracks.push_back(track({keys.front()}));
    return channel.id;
}

std::vector<Quaternion> Quats(const std::vector<u8>& bytes) {
    std::vector<Quaternion> out(bytes.size() / sizeof(Quaternion));
    std::memcpy(out.data(), bytes.data(), out.size() * sizeof(Quaternion));
    return out;
}

/// Equal as turns: q and −q are the same one.
bool SameTurn(const Quaternion& a, const Quaternion& b) {
    const f32 dot = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    return std::abs(std::abs(dot) - 1.0f) < 1e-4f;
}

Quaternion About(const Vector3f& axis, f32 degrees) {
    return Quaternion::from_axis_angle(axis * (1.0f / axis.length()), degrees * 3.14159265358979323846f / 180.0f);
}

/// The row-vector world turn a gizmo hands over for @p q.
Matrix44f WorldTurn(const Quaternion& q) {
    return Matrix44f::rotation(q).transpose();
}

/// An Aim drag: a capture at the grab, each frame from it, one entry on release.
void Aim(Effect& e, const Matrix44f& delta, const edit::PoseTime& when = {}) {
    wem::Document& document = e.session.Document();
    edit::ScenePlaceEdit capture = edit::BeginPlacementCapture(document, 0, {e.node});
    const edit::NodePose pose = edit::PoseNodes(document, 0, when, {}, /*constrain=*/false);
    const edit::NodeSolveFrame frame = edit::SolveFrameOf(document.models[0].nodes, pose, e.node);
    edit::PlaceEffectFrom(document, capture, e.node, edit::AimTurn(frame, WorldTurn(About({0, 0, 1}, 30.0f))), 1.0f);
    edit::PlaceEffectFrom(document, capture, e.node, edit::AimTurn(frame, delta), 1.0f);
    edit::EndPlacementCapture(capture, document);
    e.session.Commit(std::move(capture));
}

Vector3f AxisRow(const Matrix44f& m, int row) {
    const Vector3f v{m.data[row][0], m.data[row][1], m.data[row][2]};
    return v * (1.0f / v.length());
}

const edit::EffectField& Field(const char* name) {
    const edit::EffectField* field = edit::FindEffectField(wem::NodeKind::Wc3ParticleEmitter2, name);
    REQUIRE(field != nullptr);
    return *field;
}

} // namespace

TEST_CASE("A plain drag is one journal entry, and Esc puts the field back", "[effects][g6]") {
    Effect e = NewEffect();
    const std::vector<u8> before = wem::ReflectBytes(e.session.Document());
    const usize entries = e.session.JournalSize();

    {
        edit::EffectFieldEdit drag(e.session, e.node, Field("speed"), Speed(e));
        CHECK_FALSE(drag.Keyed());
        for (const f32 value : {10.0f, 20.0f, 35.0f})
            drag.Set(value);
        CHECK(Speed(e) == 35.0f);
        drag.Commit();
    }
    CHECK(e.session.JournalSize() == entries + 1);
    const std::vector<u8> after = wem::ReflectBytes(e.session.Document());
    REQUIRE(e.session.Undo());
    CHECK(wem::ReflectBytes(e.session.Document()) == before);
    REQUIRE(e.session.Redo());
    CHECK(wem::ReflectBytes(e.session.Document()) == after);

    // Esc: the field as it was, and nothing journalled.
    const usize cursor = e.session.JournalCursor();
    {
        edit::EffectFieldEdit drag(e.session, e.node, Field("speed"), Speed(e));
        drag.Set(99.0f);
        drag.Cancel();
    }
    CHECK(wem::ReflectBytes(e.session.Document()) == after);
    CHECK(e.session.JournalCursor() == cursor);

    // A drag that ends where it began journals nothing.
    {
        edit::EffectFieldEdit drag(e.session, e.node, Field("speed"), Speed(e));
        drag.Set(50.0f);
        drag.Set(35.0f);
        drag.Commit();
    }
    CHECK(e.session.JournalCursor() == cursor);

    // An area corner: both sides in one entry.
    {
        edit::EffectFieldEdit drag(e.session, e.node, Field("width"), 5.0f);
        drag.Set(12.0f);
        drag.SetAlso(Field("length"), 7.0f);
        drag.Commit();
    }
    CHECK(e.session.JournalCursor() == cursor + 1);
    REQUIRE(e.session.Undo());
    CHECK(wem::ReflectBytes(e.session.Document()) == after);
}

TEST_CASE("A keyed drag scales the whole track, detaches no clip, and undoes byte for byte", "[effects][g6]") {
    Effect e = NewEffect();
    const u32 channel = Key(e, static_cast<u32>(wem::Wc3Particle2Property::Speed), 10.0f);
    Speed(e) = 10.0f;
    const std::vector<u8> before = wem::ReflectBytes(e.session.Document());
    const std::vector<wem::Clip> clipsBefore = e.session.Document().clips;
    const usize cursor = e.session.JournalCursor();

    edit::EffectFieldEdit drag(e.session, e.node, Field("speed"), 20.0f);
    REQUIRE(drag.Keyed());
    CHECK_FALSE(drag.Offsetting());
    // Every frame maps from the grab: the last one is what stands.
    drag.Set(30.0f);
    drag.Set(50.0f); // ×2.5
    CHECK(drag.Factor() == Approx(2.5f));
    CHECK(drag.Keying().animations.size() == 2);
    CHECK(drag.Keying().loops.size() == 1);
    drag.Commit();
    CHECK(e.session.JournalCursor() == cursor + 1);

    const wem::Document& document = e.session.Document();
    for (u32 c = 0; c < clipsBefore.size(); ++c) {
        INFO("clip " << c);
        const wem::SubTrack& was = clipsBefore[c].containers[0].subTracks.front();
        const wem::SubTrack& now = TrackIn(document, c, channel);
        // No clip is detached: the window and the key times stand.
        CHECK(document.clips[c].duration == clipsBefore[c].duration);
        CHECK(document.clips[c].containers.size() == clipsBefore[c].containers.size());
        CHECK(now.times == was.times);
        CHECK(now.interp == was.interp);
        // Values, tangents and handles alike, bracket keys included.
        const std::vector<f32> a = Floats(was.values), b = Floats(now.values);
        REQUIRE(a.size() == b.size());
        for (usize i = 0; i < a.size(); ++i)
            CHECK(b[i] == Approx(a[i] * 2.5f));
    }
    CHECK(Floats(document.models[0].animChannels.find(channel)->initValue).front() == Approx(25.0f));
    CHECK(Speed(e) == Approx(25.0f));

    const std::vector<u8> after = wem::ReflectBytes(document);
    REQUIRE(e.session.Undo());
    CHECK(wem::ReflectBytes(e.session.Document()) == before);
    REQUIRE(e.session.Redo());
    CHECK(wem::ReflectBytes(e.session.Document()) == after);
}

TEST_CASE("A keyed angle, or a value at 0, moves by an offset", "[effects][g6]") {
    Effect e = NewEffect();
    const u32 channel = Key(e, static_cast<u32>(wem::Wc3Particle2Property::Latitude), 10.0f);
    const std::vector<wem::Clip> clipsBefore = e.session.Document().clips;
    {
        edit::EffectFieldEdit drag(e.session, e.node, Field("latitude"), 20.0f);
        REQUIRE(drag.Offsetting());
        drag.Set(40.0f);
        drag.Set(35.0f); // +15 from the grab, not +35
        CHECK(drag.Delta() == Approx(15.0f));
        drag.Commit();
    }
    // Hermite tangents are slopes and stay; Bezier handles are positions and move.
    const std::vector<f32> stand = Floats(TrackIn(e.session.Document(), 0, channel).values);
    const std::vector<f32> standWas = Floats(clipsBefore[0].containers[0].subTracks.front().values);
    for (usize i = 0; i < stand.size(); ++i)
        CHECK(stand[i] == Approx(i % 3 == 0 ? standWas[i] + 15.0f : standWas[i]));
    const std::vector<f32> walk = Floats(TrackIn(e.session.Document(), 1, channel).values);
    const std::vector<f32> walkWas = Floats(clipsBefore[1].containers[0].subTracks.front().values);
    for (usize i = 0; i < walk.size(); ++i)
        CHECK(walk[i] == Approx(walkWas[i] + 15.0f));

    // A keyed length grabbed at 0 cannot be scaled, so it offsets too.
    Effect z = NewEffect();
    Key(z, static_cast<u32>(wem::Wc3Particle2Property::Speed), 0.0f);
    edit::EffectFieldEdit drag(z.session, z.node, Field("speed"), 0.0f);
    REQUIRE(drag.Keyed());
    CHECK(drag.Offsetting());
}

TEST_CASE("The field names are the form's", "[effects][g6]") {
    for (const edit::EffectField& field : edit::EffectFields()) {
        INFO(field.name);
        CHECK(edit::FindEffectField(field.kind, field.name) == &field);
        CHECK(edit::FindEffectField(field.kind, std::string("edit.field.") + field.name) == &field);
    }
    CHECK(edit::FindEffectField(wem::NodeKind::Wc3RibbonEmitter, "speed") == nullptr);
    CHECK(edit::FindEffectField(wem::NodeKind::Wc3ParticleEmitter2, "nonsense") == nullptr);
}

TEST_CASE("An Aim on an unkeyed effect is one key on the frames loop, and undo takes the loop back out", "[effects][g6][aim]") {
    Effect e = NewEffect();
    const std::vector<u8> before = wem::ReflectBytes(e.session.Document());
    const usize clips = e.session.Document().clips.size();
    const usize cursor = e.session.JournalCursor();
    const Quaternion yaw = About({0, 0, 1}, 90.0f);
    Aim(e, WorldTurn(yaw));
    CHECK(e.session.JournalCursor() == cursor + 1);

    const wem::Document& document = e.session.Document();
    REQUIRE(document.clips.size() == clips + 1);
    const wem::Clip& loop = document.clips.back();
    CHECK(loop.name == wem::kFrameLoopName);
    CHECK(wem::hasFlag(loop.flags, wem::ClipFlags::AutoPlay | wem::ClipFlags::WorldClocked));
    REQUIRE(loop.containers.size() == 1);
    REQUIRE(loop.containers[0].subTracks.size() == 1);
    const wem::SubTrack& key = loop.containers[0].subTracks[0];
    CHECK(key.times == std::vector<f32>{0.0f});
    // Nothing above it turns: the key is the turn itself, not the 30° frame before it.
    REQUIRE(Quats(key.values).size() == 1);
    CHECK(SameTurn(Quats(key.values)[0], yaw));

    REQUIRE(e.session.Undo());
    CHECK(e.session.Document().clips.size() == clips);
    CHECK(wem::ReflectBytes(e.session.Document()) == before);
}

TEST_CASE("An Aim on a keyed effect turns every key and adds no loop", "[effects][g6][aim]") {
    Effect e = NewEffect();
    const std::vector<Quaternion> keys = {About({1, 0, 0}, 20.0f), About({0, 1, 0}, 45.0f), About({1, 1, 0}, 70.0f)};
    const u32 channel = KeyRotation(e.session.Document(), e.node, keys);
    const usize clips = e.session.Document().clips.size();
    const Quaternion turn = About({0, 0, 1}, 90.0f);
    Aim(e, WorldTurn(turn));
    const wem::Document& document = e.session.Document();
    CHECK(document.clips.size() == clips);
    const std::vector<Quaternion> stand = Quats(TrackIn(document, 0, channel).values);
    REQUIRE(stand.size() == keys.size());
    for (usize k = 0; k < keys.size(); ++k) {
        INFO("key " << k);
        CHECK(SameTurn(stand[k], turn * keys[k]));
    }
    CHECK(SameTurn(Quats(TrackIn(document, 1, channel).values).front(), turn * keys.front()));
    CHECK(SameTurn(Quats(document.models[0].animChannels.find(channel)->initValue).front(), turn));
}

TEST_CASE("A 90 degree yaw sends the effect's +Y where the world turn sends it, under a turned parent", "[effects][g6][aim]") {
    // A parent turned 90° about X, the effect keyed 90° about Z under it: its
    // +Y is world −X. Yawed 90° about world Z, it must point at world −Y; the
    // turn composed in the wrong order, or outside the parent's basis, sends
    // it elsewhere.
    edit::NewModelSpec spec;
    spec.profile = wem::ProfileId::Wc3Reforged;
    Effect e{edit::EditSession(edit::NewModelDocument(spec), spec.profile)};
    edit::NodeAddEdit parent = edit::NewEffect(*e.session.Nodes(), edit::CreateTool::Helper, wem::kInvalidNode);
    REQUIRE(!parent.empty());
    const u32 bone = parent.node;
    e.session.Commit(std::move(parent));
    edit::NodeAddEdit add = edit::NewEffect(*e.session.Nodes(), edit::CreateTool::Particle2, bone);
    REQUIRE(!add.empty());
    e.node = add.node;
    e.session.Commit(std::move(add));
    KeyRotation(e.session.Document(), bone, {About({1, 0, 0}, 90.0f)});
    KeyRotation(e.session.Document(), e.node, {About({0, 0, 1}, 90.0f)});

    edit::PoseTime when;
    when.clip = 0;
    const auto frameOf = [&] {
        return edit::PoseNodes(e.session.Document(), 0, when, {}, /*constrain=*/false).frame[e.node];
    };
    const Matrix44f was = frameOf();
    const Vector3f y0 = AxisRow(was, 1);
    CHECK(y0.x == Approx(-1.0f).margin(1e-4f));
    const Matrix44f yaw = WorldTurn(About({0, 0, 1}, 90.0f));
    Aim(e, yaw, when);
    const Matrix44f now = frameOf();
    const Vector3f y1 = AxisRow(now, 1);
    CHECK(y1.x == Approx(0.0f).margin(1e-4f));
    CHECK(y1.y == Approx(-1.0f).margin(1e-4f));
    CHECK(y1.z == Approx(0.0f).margin(1e-4f));
    // Every axis: the frame turned by the world turn.
    for (int row = 0; row < 3; ++row) {
        INFO("row " << row);
        const Vector3f want = transform_normal(AxisRow(was, row), yaw);
        const Vector3f got = AxisRow(now, row);
        CHECK((got - want).length() < 1e-4f);
    }
}

TEST_CASE("X2: a keyed Height drag scales that component alone in every clip, and undoes", "[effects][x2]") {
    edit::NewModelSpec spec;
    spec.profile = wem::ProfileId::Sc2;
    Effect e{edit::EditSession(edit::NewModelDocument(spec), spec.profile)};
    edit::NodeAddEdit add = edit::NewEffect(*e.session.Nodes(), edit::CreateTool::Sc2Particle, wem::kInvalidNode);
    REQUIRE(!add.empty());
    e.node = add.node;
    e.session.Commit(std::move(add));
    auto& p = std::get<wem::Sc2ParticleEmitterPayload>(e.session.Nodes()->nodes[e.node].payload);
    p.emitterShape = wem::Sc2EmitterShape::Box;
    p.shapeOuter.initValue = {1, 2, 4};

    // The extents keyed in two clips, three components a key.
    wem::Document& document = e.session.Document();
    wem::Model& model = document.models[0];
    wem::AnimChannel channel;
    channel.id = model.animChannels.nextFreeId();
    channel.target.kind = wem::TrackTarget::Kind::Node;
    channel.target.node = e.node;
    channel.target.channel = wem::Channel::EmitterProperty;
    channel.target.sub = wem::EmitterPropertySub(static_cast<u32>(wem::Sc2ParticleProperty::ShapeOuter));
    channel.valueType = wem::geom::AttrType::F32x3;
    channel.initValue = Bytes({1, 2, 4});
    model.animChannels.add(channel);
    wem::Clip stand = Clip("Stand", 1.0f);
    stand.containers[0].subTracks.push_back(
        Track(channel.id, wem::Interpolation::Linear, {0.0f, 1.0f}, {1, 2, 4, 3, 5, 8}));
    wem::Clip walk = Clip("Walk", 2.0f);
    walk.containers[0].subTracks.push_back(
        Track(channel.id, wem::Interpolation::Linear, {0.0f, 1.0f, 2.0f}, {1, 1, 2, 2, 2, 6, 3, 3, 10}));
    document.clips = {stand, walk};
    const std::vector<wem::Clip> clipsBefore = document.clips;
    const std::vector<u8> before = wem::ReflectBytes(document);

    const edit::EffectField* height = edit::FindEffectField(wem::NodeKind::Sc2ParticleEmitter, "shape_outer_z");
    REQUIRE(height);
    edit::EffectFieldEdit drag(e.session, e.node, *height, 4.0f);
    REQUIRE(drag.Keyed());
    drag.Set(5.0f); // x1.25
    drag.Commit();
    for (u32 c = 0; c < clipsBefore.size(); ++c) {
        INFO("clip " << c);
        const std::vector<f32> was = Floats(clipsBefore[c].containers[0].subTracks.front().values);
        const std::vector<f32> now = Floats(TrackIn(e.session.Document(), c, channel.id).values);
        REQUIRE(was.size() == now.size());
        for (usize i = 0; i < was.size(); ++i)
            CHECK(now[i] == Approx(i % 3 == 2 ? was[i] * 1.25f : was[i]));
    }
    CHECK(Floats(e.session.Document().models[0].animChannels.find(channel.id)->initValue) ==
          std::vector<f32>{1, 2, 5});
    const auto& rest = std::get<wem::Sc2ParticleEmitterPayload>(e.session.Nodes()->nodes[e.node].payload);
    CHECK(rest.shapeOuter.initValue.x == 1.0f);
    CHECK(rest.shapeOuter.initValue.y == 2.0f);
    CHECK(rest.shapeOuter.initValue.z == Approx(5.0f));
    REQUIRE(e.session.Undo());
    CHECK(wem::ReflectBytes(e.session.Document()) == before);
}

TEST_CASE("X2: a keyed spline point's drag offsets its whole track, beside a plain one, as one step",
          "[effects][x2]") {
    edit::NewModelSpec spec;
    spec.profile = wem::ProfileId::Sc2;
    Effect e{edit::EditSession(edit::NewModelDocument(spec), spec.profile)};
    edit::NodeAddEdit add = edit::NewEffect(*e.session.Nodes(), edit::CreateTool::Sc2Particle, wem::kInvalidNode);
    REQUIRE(!add.empty());
    e.node = add.node;
    e.session.Commit(std::move(add));
    auto& p = std::get<wem::Sc2ParticleEmitterPayload>(e.session.Nodes()->nodes[e.node].payload);
    p.emitterShape = wem::Sc2EmitterShape::Spline;
    REQUIRE(edit::AddSplineSegment(p));
    // Point 1 keyed in one clip; point 2 plain.
    wem::Document& document = e.session.Document();
    wem::AnimChannel channel;
    channel.id = document.models[0].animChannels.nextFreeId();
    channel.target.kind = wem::TrackTarget::Kind::Node;
    channel.target.node = e.node;
    channel.target.channel = wem::Channel::EmitterProperty;
    channel.target.sub = wem::EmitterPropertySub(static_cast<u32>(wem::Sc2ParticleProperty::SplinePoint), 1);
    channel.valueType = wem::geom::AttrType::F32x3;
    channel.initValue = Bytes({0.5f, 0, 0});
    document.models[0].animChannels.add(channel);
    wem::Clip stand = Clip("Stand", 1.0f);
    stand.containers[0].subTracks.push_back(
        Track(channel.id, wem::Interpolation::Linear, {0.0f, 1.0f}, {0.5f, 0, 0, 0.5f, 1, 0}));
    document.clips = {stand};
    const std::vector<u8> before = wem::ReflectBytes(document);

    edit::SplinePointsDrag drag(e.session, e.node, {1, 2});
    REQUIRE(drag.Keyed() == 1);
    const Vector3f moved[] = {Vector3f{0.5f, 0, 2}, Vector3f{1, 0, 3}};
    drag.Set(moved);
    drag.Set(moved); // every frame from the grab
    drag.Commit();
    CHECK(Floats(TrackIn(e.session.Document(), 0, channel.id).values) == std::vector<f32>{0.5f, 0, 2, 0.5f, 1, 2});
    const auto& now = std::get<wem::Sc2ParticleEmitterPayload>(e.session.Nodes()->nodes[e.node].payload);
    CHECK(now.splinePoints[1].initValue == Vector3f{0.5f, 0, 2});
    CHECK(now.splinePoints[2].initValue == Vector3f{1, 0, 3});
    REQUIRE(e.session.Undo());
    CHECK(wem::ReflectBytes(e.session.Document()) == before);
}

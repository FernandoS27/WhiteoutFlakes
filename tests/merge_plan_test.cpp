// ============================================================================
// The Scene Merger's options (EDIT_MODE_SCENE_MERGER_DESIGN.md,
// EDIT_MODE_SCENE_MERGER_PLAN.md): the pieces it shares with the other tools
// (the mirror rule, the equivalence, a donor read from an open tab), the
// plan's defaults and visibility grid, and the merge the plan runs, judged by
// the sampler and the export.
//
// Device-free.
// ============================================================================

#include "edit/anim_clip_read.h"
#include "edit/anim_clips.h"
#include "edit/anim_mirror.h"
#include "edit/anim_transfer.h"
#include "edit/merge_plan.h"
#include "edit/scene_edits.h"
#include "edit/workshop_donor.h"
#include "scene_fixtures.h"

#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/validate.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

using namespace scene_fixtures;
using Catch::Approx;

namespace {

using MirrorAxis = wem::skinning::MirrorAxis;

/// A unit: Root and Spine on the XZ plane, Arm_L and Arm_R either side of it,
/// a Head on it and a Spike with no mirror; Stand, Walk, Attack and Death; a
/// body, the arms, and a corpse geoset whose alpha is 0 outside Death, as the
/// Spider's "gutz" is; an Origin Ref.
mdx::Model UnitWithCorpse() {
    mdx::Model model;
    model.version = 800;
    model.modelName = "unit";
    for (const auto& [name, start, end] : {std::tuple{"Stand", 0u, 1000u}, std::tuple{"Walk", 2000u, 3000u},
                                           std::tuple{"Attack", 4000u, 5000u}, std::tuple{"Death", 6000u, 8000u}}) {
        mdx::Sequence sequence;
        sequence.name = name;
        sequence.intervalStart = start;
        sequence.intervalEnd = end;
        model.sequences.push_back(sequence);
    }
    Texture(model, "textures/unit.blp");
    Texture(model, "textures/gutz.blp");
    model.geosets.push_back(Geoset("body",
                                   {Vector3f{-5, 0, 0}, Vector3f{5, 0, 0}, Vector3f{5, 0, 50}, Vector3f{-5, 0, 50}},
                                   {0, 0, 1, 1}, 0));
    model.geosets.push_back(Geoset("arms",
                                   {Vector3f{0, 10, 40}, Vector3f{0, 20, 40}, Vector3f{0, -20, 40}, Vector3f{0, -10, 40}},
                                   {2, 2, 3, 3}, 0));
    model.geosets.push_back(Geoset("gutz",
                                   {Vector3f{-8, -8, 1}, Vector3f{8, -8, 1}, Vector3f{8, 8, 1}, Vector3f{-8, 8, 1}},
                                   {0, 0, 0, 0}, 1));
    mdx::GeosetAnimation gutz;
    gutz.geosetId = 2;
    gutz.alphaTracks = MakeTrack<f32>({0, 2000, 4000, 6000}, {0.0f, 0.0f, 0.0f, 1.0f});
    gutz.alphaTracks.interpolationType = mdx::InterpolationType::None;
    model.geosetAnimations.push_back(gutz);

    const auto bone = [&](const std::string& name, u32 id, u32 parent) {
        mdx::Bone b;
        b.node = MakeNode(name, id, parent);
        model.bones.push_back(b);
        return model.bones.size() - 1;
    };
    bone("Root", 0, mdx::Node::NO_PARENT);
    bone("Spine", 1, 0);
    const usize armL = bone("Arm_L", 2, 1);
    bone("Arm_R", 3, 1);
    const usize head = bone("Head", 4, 1);
    const usize spike = bone("Spike", 5, 0);
    // Attack: the left arm turns about Z and swings out on a Hermite curve
    // whose tangents leave the plane; the head nods; the spike slides.
    model.bones[armL].node.rotationTracks = MakeTrack<Quaternion>(
        {4000, 5000}, {Quaternion::identity(), Quaternion::from_axis_angle(Vector3f{0, 0, 1}, 0.8f)});
    model.bones[armL].node.translationTracks =
        MakeTrack<Vector3f>({4000, 5000}, {Vector3f{0, 0, 0}, Vector3f{0, 9, 0}, Vector3f{0, 9, 0},
                                           Vector3f{0, 6, 2}, Vector3f{0, 9, 0}, Vector3f{0, 9, 0}});
    model.bones[armL].node.translationTracks.interpolationType = mdx::InterpolationType::Hermite;
    model.bones[head].node.rotationTracks = MakeTrack<Quaternion>(
        {4000, 5000}, {Quaternion::identity(), Quaternion::from_axis_angle(Vector3f{1, 0, 0}, 0.5f)});
    model.bones[spike].node.translationTracks =
        MakeTrack<Vector3f>({4000, 5000}, {Vector3f{0, 0, 0}, Vector3f{0, 4, 0}});

    mdx::Attachment origin;
    origin.node = MakeNode("Origin Ref", 6, 0);
    model.attachments.push_back(origin);
    model.pivotPoints = {Vector3f{0, 0, 0},  Vector3f{0, 0, 30}, Vector3f{0, 10, 40}, Vector3f{0, -10, 40},
                         Vector3f{0, 0, 50}, Vector3f{-20, 7, 10}, Vector3f{0, 0, 0}};
    return model;
}

const wem::AnimChannel* ChannelOf(const wem::Model& model, u32 node, wem::Channel channel) {
    for (const wem::AnimChannel& c : model.animChannels.channels)
        if (c.target.kind == wem::TrackTarget::Kind::Node && c.target.node == node && c.target.channel == channel)
            return &c;
    return nullptr;
}

/// @p node's @p channel in @p clip at @p ms, or nothing where the clip keys it not.
std::optional<std::vector<u8>> Read(const wem::Document& document, u32 clip, u32 node, wem::Channel channel, u32 ms) {
    const wem::AnimChannel* c = ChannelOf(document.models[0], node, channel);
    if (!c)
        return std::nullopt;
    const wem::SubTrack* track = wem::FindSubTrack(document.clips[clip], c->id);
    if (!track || track->times.empty())
        return std::nullopt;
    return wem::ReadTrack(document.clips[clip], *track, c->valueType, wem::ClipWindow(document.clips[clip], ms, -1));
}

Quaternion ReadQuat(const wem::Document& document, u32 clip, u32 node, u32 ms) {
    const std::optional<std::vector<u8>> value = Read(document, clip, node, wem::Channel::Rotation, ms);
    REQUIRE(value);
    REQUIRE(value->size() == sizeof(Quaternion));
    Quaternion q;
    std::memcpy(&q, value->data(), sizeof(Quaternion));
    return q;
}

Vector3f ReadVec(const wem::Document& document, u32 clip, u32 node, u32 ms) {
    const std::optional<std::vector<u8>> value = Read(document, clip, node, wem::Channel::Translation, ms);
    REQUIRE(value);
    REQUIRE(value->size() == sizeof(Vector3f));
    Vector3f v;
    std::memcpy(&v, value->data(), sizeof(Vector3f));
    return v;
}

bool SameTurn(const Quaternion& a, const Quaternion& b, f32 tolerance) {
    return std::abs(std::abs(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w) - 1.0f) <= tolerance;
}

/// An effect, as the recording's acid is: a ring and a skull, each a mesh on
/// its own bone; a splash the Birth switches off at 900 ms and a glow that
/// blinks on a 500 ms loop; an event at 600 ms; an Origin Ref; a camera. The
/// skull rises in Birth and its mesh fades out by 800 ms.
mdx::Model EffectDonor() {
    mdx::Model model;
    model.version = 800;
    model.modelName = "acid";
    mdx::Sequence birth;
    birth.name = "Birth";
    birth.intervalStart = 0;
    birth.intervalEnd = 1000;
    model.sequences.push_back(birth);
    model.globalSequences = {500};
    Texture(model, "textures/acid.blp");
    model.geosets.push_back(Geoset("ring",
                                   {Vector3f{-20, -20, 0}, Vector3f{20, -20, 0}, Vector3f{20, 20, 0}, Vector3f{-20, 20, 0}},
                                   {0, 0, 0, 0}, 0));
    model.geosets.push_back(Geoset("skull",
                                   {Vector3f{-5, 0, 25}, Vector3f{5, 0, 25}, Vector3f{5, 0, 35}, Vector3f{-5, 0, 35}},
                                   {1, 1, 1, 1}, 0));
    mdx::GeosetAnimation fade;
    fade.geosetId = 1;
    // Held at 0 to the end: past its last key a sequence wraps toward its first.
    fade.alphaTracks = MakeTrack<f32>({0, 800, 1000}, {1.0f, 0.0f, 0.0f});
    model.geosetAnimations.push_back(fade);

    mdx::Bone ring;
    ring.node = MakeNode("Outer Ring", 0, mdx::Node::NO_PARENT);
    ring.node.scalingTracks = MakeTrack<Vector3f>({0, 1000}, {Vector3f{1, 1, 1}, Vector3f{2, 2, 2}});
    model.bones.push_back(ring);
    mdx::Bone skull;
    skull.node = MakeNode("Skull", 1, 0);
    skull.node.translationTracks = MakeTrack<Vector3f>({0, 1000}, {Vector3f{0, 0, 0}, Vector3f{0, 0, 40}});
    model.bones.push_back(skull);
    const auto emitter = [](const std::string& name, u32 id) {
        mdx::ParticleEmitter2 pe2;
        pe2.node = MakeNode(name, id, 0);
        pe2.speed = 40.0f;
        pe2.width = 6.0f;
        pe2.length = 6.0f;
        pe2.lifespan = 0.6f;
        pe2.emissionRate = 20.0f;
        return pe2;
    };
    mdx::ParticleEmitter2 splash = emitter("Splash", 2);
    splash.visibilityTracks = MakeTrack<f32>({0, 900}, {1.0f, 0.0f});
    splash.visibilityTracks.interpolationType = mdx::InterpolationType::None;
    model.particleEmitters2.push_back(splash);
    mdx::ParticleEmitter2 glow = emitter("Glow", 3);
    glow.visibilityTracks = MakeTrack<f32>({0, 250}, {1.0f, 0.0f}, 0);
    glow.visibilityTracks.interpolationType = mdx::InterpolationType::None;
    model.particleEmitters2.push_back(glow);
    mdx::EventObject event;
    event.node = MakeNode("SNDxTEST", 4, 0);
    event.eventTrackTimes = {600};
    model.eventObjects.push_back(event);
    mdx::Attachment origin;
    origin.node = MakeNode("Origin Ref", 5, 0);
    model.attachments.push_back(origin);
    mdx::Camera camera;
    camera.name = "Portrait";
    camera.position = Vector3f{120, 0, 30};
    camera.targetPosition = Vector3f{0, 0, 20};
    camera.fieldOfView = 0.9f;
    model.cameras.push_back(camera);
    model.pivotPoints = {Vector3f{0, 0, 0},  Vector3f{0, 0, 30}, Vector3f{0, 0, 5},
                         Vector3f{0, 0, 10}, Vector3f{0, 0, 0},  Vector3f{0, 0, 0}};
    return model;
}

edit::DonorModel Donor(const mdx::Model& model, const std::string& name) {
    edit::DonorModel donor = edit::DonorFromDocument(Import(model), name, false);
    REQUIRE(donor.ok());
    return donor;
}

u32 UseOf(const edit::MergePlan& plan, const wem::Document& donor, const std::string& clip) {
    for (u32 u = 0; u < plan.clips.size(); ++u)
        if (donor.clips[plan.clips[u].donorClip].name == clip)
            return u;
    FAIL("no use of " << clip);
    return wem::kInvalidIndex;
}

/// @p mesh's section alpha in @p clip, as its keys say there, or nothing.
std::optional<f32> SectionAlpha(const wem::Document& document, u32 clip, u32 mesh, u32 ms) {
    for (const wem::AnimChannel& channel : document.models[0].animChannels.channels) {
        if (channel.target.kind != wem::TrackTarget::Kind::Section || channel.target.mesh != mesh ||
            channel.target.channel != wem::Channel::Alpha)
            continue;
        const wem::SubTrack* track = wem::FindSubTrack(document.clips[clip], channel.id);
        if (!track || track->times.empty())
            return std::nullopt;
        const std::optional<std::vector<u8>> value = wem::ReadTrack(
            document.clips[clip], *track, channel.valueType, wem::ClipWindow(document.clips[clip], ms, -1));
        if (!value || value->size() != sizeof(f32))
            return std::nullopt;
        f32 v;
        std::memcpy(&v, value->data(), sizeof(f32));
        return v;
    }
    return std::nullopt;
}

u32 RowOf(const edit::VisibilityGrid& grid, bool donor, bool mesh, u32 index) {
    for (u32 r = 0; r < grid.rows.size(); ++r)
        if (grid.rows[r].key.donor == donor && grid.rows[r].key.mesh == mesh && grid.rows[r].key.index == index)
            return r;
    FAIL("no such row");
    return 0;
}

u32 ColumnNamed(const edit::VisibilityGrid& grid, const std::string& name) {
    for (u32 c = 0; c < grid.columnNames.size(); ++c)
        if (grid.columnNames[c] == name)
            return c;
    FAIL("no column " << name);
    return 0;
}

} // namespace

// ---- P0: the pieces the Merger shares ---------------------------------------

TEST_CASE("MirrorClip swaps a pair and reflects it", "[merge-plan][mirror]") {
    wem::Document document = Import(UnitWithCorpse());
    wem::Model& model = document.models[0];
    const u32 armL = NodeNamed(model, "Arm_L");
    const u32 armR = NodeNamed(model, "Arm_R");
    const u32 attack = ClipNamed(document, "Attack");
    CHECK(edit::DeclareMirrorPairs(model, MirrorAxis::Y) > 0);
    REQUIRE(ChannelOf(model, armR, wem::Channel::Rotation) != nullptr);

    const edit::AnimEdit edit = edit::MirrorClip(document, 0, attack, MirrorAxis::Y);
    CHECK_FALSE(edit.empty());
    // The left arm's turn about Z is the right arm's, the other way round.
    const Quaternion end = ReadQuat(document, attack, armR, 1000);
    CHECK(SameTurn(end, Quaternion::from_axis_angle(Vector3f{0, 0, 1}, -0.8f), 1e-4f));
    // And the left arm, which the right one never moved, is left unkeyed.
    CHECK_FALSE(Read(document, attack, armL, wem::Channel::Rotation, 1000).has_value());
}

TEST_CASE("MirrorClip reflects a node on the plane in place and leaves an unpaired one", "[merge-plan][mirror]") {
    wem::Document document = Import(UnitWithCorpse());
    wem::Model& model = document.models[0];
    const u32 head = NodeNamed(model, "Head");
    const u32 spike = NodeNamed(model, "Spike");
    const u32 attack = ClipNamed(document, "Attack");
    edit::DeclareMirrorPairs(model, MirrorAxis::Y);
    edit::MirrorClip(document, 0, attack, MirrorAxis::Y);
    CHECK(SameTurn(ReadQuat(document, attack, head, 1000),
                   Quaternion::from_axis_angle(Vector3f{1, 0, 0}, -0.5f), 1e-4f));
    CHECK(Near(ReadVec(document, attack, spike, 1000), Vector3f{0, 4, 0}, 1e-4f));
}

TEST_CASE("MirrorClip reflects a Hermite key's tangents", "[merge-plan][mirror]") {
    wem::Document unmirrored = Import(UnitWithCorpse());
    wem::Document document = unmirrored;
    const wem::Model& model = document.models[0];
    const u32 armL = NodeNamed(model, "Arm_L");
    const u32 armR = NodeNamed(model, "Arm_R");
    const u32 attack = ClipNamed(document, "Attack");
    edit::Detach(unmirrored, 0, attack);
    edit::DeclareMirrorPairs(document.models[0], MirrorAxis::Y);
    edit::MirrorClip(document, 0, attack, MirrorAxis::Y);
    // Off the keys, where only the tangents say where the curve goes.
    for (const u32 ms : {250u, 500u, 750u}) {
        const Vector3f before = ReadVec(unmirrored, attack, armL, ms);
        const Vector3f after = ReadVec(document, attack, armR, ms);
        CHECK(Near(after, Vector3f{before.x, -before.y, before.z}, 1e-4f));
    }
}

TEST_CASE("EquivalenceWithManual lays a manual pick over the match", "[merge-plan][match]") {
    const wem::Document ours = Import(UnitWithCorpse());
    const wem::Document donor = Import(UnitWithCorpse());
    const wem::Model& a = ours.models[0];
    const wem::Model& b = donor.models[0];
    const edit::NodeEquivalence plain = edit::EquivalenceWithManual(a, b, {});
    CHECK(plain.source[NodeNamed(a, "Arm_L")] == NodeNamed(b, "Arm_L"));
    CHECK(plain.how[NodeNamed(a, "Arm_L")] == edit::NodeMatch::Name);

    const std::vector<std::pair<std::string, u32>> manual{{"Arm_L", NodeNamed(b, "Arm_R")}, {"Head", 9999u}};
    const edit::NodeEquivalence map = edit::EquivalenceWithManual(a, b, manual);
    CHECK(map.source[NodeNamed(a, "Arm_L")] == NodeNamed(b, "Arm_R"));
    CHECK(map.how[NodeNamed(a, "Arm_L")] == edit::NodeMatch::Manual);
    CHECK(map.source[NodeNamed(a, "Head")] == wem::kInvalidNode);
    CHECK(map.how[NodeNamed(a, "Head")] == edit::NodeMatch::None);
    CHECK(map.source[NodeNamed(a, "Spine")] == plain.source[NodeNamed(a, "Spine")]);
}

TEST_CASE("DonorFromDocument copies an edit buffer, unsaved edits included", "[merge-plan][donor]") {
    wem::Document buffer = Import(UnitWithCorpse());
    buffer.models[0].nodes.nodes[NodeNamed(buffer.models[0], "Head")].name = "Noggin";
    const edit::DonorModel donor = edit::DonorFromDocument(buffer, "Unit");
    REQUIRE(donor.ok());
    CHECK(donor.name == "Unit");
    const wem::Model& model = donor.document->models[donor.model];
    CHECK(NodeNamed(model, "Noggin") < model.nodes.size());
    // A copy: the buffer goes on being edited without it.
    buffer.models[0].nodes.nodes[0].name = "Moved";
    CHECK(model.nodes.nodes[0].name == "Root");
}

// ---- P2: Anim Transfer into a clip of ours ----------------------------------

TEST_CASE("A transfer's destination keeps its events, window, name and undriven channels", "[merge-plan][transfer]") {
    wem::Document ours = Import(UnitWithCorpse());
    const wem::Document donor = Import(UnitWithCorpse());
    const u32 death = ClipNamed(ours, "Death");
    wem::ClipEvent footstep;
    footstep.time = 0.25f;
    footstep.node = NodeNamed(ours.models[0], "Origin Ref");
    ours.clips[death].events.push_back(footstep);
    const wem::Clip before = ours.clips[death];
    const u32 gutz = 2;
    const std::optional<f32> gutzBefore = SectionAlpha(ours, death, gutz, 1500);

    edit::AnimTransferOptions options;
    options.clips = {ClipNamed(donor, "Attack")};
    options.into = {death};
    options.carryInto = {0};
    const edit::NodeEquivalence map = edit::EquivalenceWithManual(ours.models[0], donor.models[0], {});
    const edit::AnimTransferReport report = edit::TransferAnimations(ours, 0, donor, 0, map, options);
    REQUIRE(report.ok());
    REQUIRE(report.landed == std::vector<u32>{death});
    CHECK(report.added == 0);
    const wem::Clip& after = ours.clips[death];
    CHECK(after.name == "Death");
    CHECK(after.duration == Approx(before.duration));
    CHECK(wem::KeepsWindow(after) == wem::KeepsWindow(before));
    REQUIRE(after.events.size() == before.events.size());
    CHECK(SectionAlpha(ours, death, gutz, 1500) == gutzBefore);
    // The left arm now turns as the donor's Attack does, held past its second.
    CHECK(SameTurn(ReadQuat(ours, death, NodeNamed(ours.models[0], "Arm_L"), 1000),
                   Quaternion::from_axis_angle(Vector3f{0, 0, 1}, 0.8f), 1e-2f));
}

TEST_CASE("A transfer with visibility carried off leaves alpha unkeyed in a new clip", "[merge-plan][transfer]") {
    for (const bool carry : {false, true}) {
        wem::Document ours = Import(UnitWithCorpse());
        const wem::Document donor = Import(UnitWithCorpse());
        edit::NewClip spec;
        spec.name = "Fresh";
        spec.duration = 1.0f;
        edit::AddClip(ours, 0, spec);
        const u32 fresh = static_cast<u32>(ours.clips.size() - 1);
        edit::AnimTransferOptions options;
        options.clips = {ClipNamed(donor, "Attack")};
        options.into = {fresh};
        options.carryInto = {1};
        options.carryVisibility = carry;
        const edit::NodeEquivalence map = edit::EquivalenceWithManual(ours.models[0], donor.models[0], {});
        REQUIRE(edit::TransferAnimations(ours, 0, donor, 0, map, options).ok());
        CHECK(SectionAlpha(ours, fresh, 2, 0).has_value() == carry);
    }
}

// ---- P3: the plan's defaults and its grid -----------------------------------

TEST_CASE("Merge plan defaults: an effect into a unit", "[merge-plan][defaults]") {
    const wem::Document ours = Import(UnitWithCorpse());
    const edit::DonorModel donor = Donor(EffectDonor(), "acid");
    const edit::MergePlan plan = edit::DefaultMergePlan(ours, 0, donor, edit::MergeIntent::Everything);
    const wem::Model& their = donor.document->models[donor.model];
    CHECK(plan.group == "acid");
    // Not our rig: every bone its own.
    CHECK(plan.nodes[NodeNamed(their, "Outer Ring")].action == wem::MergeNodeAction::Add);
    CHECK(plan.nodes[NodeNamed(their, "Skull")].action == wem::MergeNodeAction::Add);
    // Birth is new; the camera stays; the attachment and the event are ours by name.
    const u32 birth = UseOf(plan, *donor.document, "Birth");
    CHECK(plan.clips[birth].becomes == edit::ClipBecomes::New);
    CHECK(plan.clips[birth].name == "Birth");
    CHECK(plan.nodes[NodeNamed(their, "Portrait")].action == wem::MergeNodeAction::Skip);
    const edit::MergeNodeChoice& origin = plan.nodes[NodeNamed(their, "Origin Ref")];
    CHECK(origin.action == wem::MergeNodeAction::Into);
    CHECK(origin.into == "Origin Ref");
    CHECK(plan.nodes[NodeNamed(their, "SNDxTEST")].action == wem::MergeNodeAction::Add);
    CHECK(plan.nodes[NodeNamed(their, "SNDxTEST")].keepName);
    for (const edit::MergeMeshChoice& mesh : plan.meshes)
        CHECK(mesh.bring);
}

TEST_CASE("Merge plan defaults: a rig that shares a name or two is not ours", "[merge-plan][defaults]") {
    // A rider's root is called what the mount's is; its other bones are not.
    mdx::Model rider = EffectDonor();
    rider.bones[0].node.name = "Root";
    const wem::Document ours = Import(UnitWithCorpse());
    const edit::DonorModel donor = Donor(rider, "rider");
    const edit::MergePlan plan = edit::DefaultMergePlan(ours, 0, donor, edit::MergeIntent::Everything);
    CHECK(plan.nodes[NodeNamed(donor.document->models[donor.model], "Root")].action == wem::MergeNodeAction::Add);
    // Asked for animations alone, it is paired after all, as Anim Transfer pairs.
    const edit::MergePlan animations = edit::DefaultMergePlan(ours, 0, donor, edit::MergeIntent::AnimationsOnly);
    CHECK(animations.nodes[NodeNamed(donor.document->models[donor.model], "Root")].action ==
          wem::MergeNodeAction::Into);
}

TEST_CASE("Merge plan defaults: our own rig, every intent", "[merge-plan][defaults]") {
    const wem::Document ours = Import(UnitWithCorpse());
    const edit::DonorModel donor = Donor(UnitWithCorpse(), "variant");
    const wem::Model& their = donor.document->models[donor.model];
    const edit::MergePlan everything = edit::DefaultMergePlan(ours, 0, donor, edit::MergeIntent::Everything);
    const edit::MergeNodeChoice& arm = everything.nodes[NodeNamed(their, "Arm_L")];
    CHECK(arm.action == wem::MergeNodeAction::Into);
    CHECK(arm.into == "Arm_L");
    CHECK(arm.motion == edit::MergeMotion::Transfer);
    CHECK(arm.tier == edit::NodeMatch::Name);
    const u32 attack = UseOf(everything, *donor.document, "Attack");
    CHECK(everything.clips[attack].becomes == edit::ClipBecomes::Into);
    CHECK(everything.clips[attack].into == "Attack");
    CHECK(everything.clips[attack].fit == edit::ClipFit::Stretch);

    const edit::MergePlan animations = edit::DefaultMergePlan(ours, 0, donor, edit::MergeIntent::AnimationsOnly);
    for (const edit::MergeMeshChoice& mesh : animations.meshes)
        CHECK_FALSE(mesh.bring);
    CHECK(animations.nodes[NodeNamed(their, "Spike")].action == wem::MergeNodeAction::Into);

    const edit::MergePlan parts = edit::DefaultMergePlan(ours, 0, donor, edit::MergeIntent::PartsOnly);
    for (const edit::MergeClipUse& use : parts.clips)
        CHECK(use.becomes == edit::ClipBecomes::Skip);
}

TEST_CASE("Merge plan: a change of intent keeps a hand's choice", "[merge-plan][defaults]") {
    const wem::Document ours = Import(UnitWithCorpse());
    const edit::DonorModel donor = Donor(EffectDonor(), "acid");
    edit::MergePlan plan = edit::DefaultMergePlan(ours, 0, donor, edit::MergeIntent::Everything);
    const u32 skull = NodeNamed(donor.document->models[donor.model], "Skull");
    plan.nodes[skull].action = wem::MergeNodeAction::Add;
    plan.nodes[skull].byDefault = false;
    plan.meshes[1].bring = true;
    plan.meshes[1].byDefault = false;
    const edit::MergePlan again = edit::DefaultMergePlan(ours, 0, donor, edit::MergeIntent::AnimationsOnly, &plan);
    CHECK(again.intent == edit::MergeIntent::AnimationsOnly);
    CHECK(again.nodes[skull].action == wem::MergeNodeAction::Add);
    CHECK(again.meshes[1].bring);
    CHECK_FALSE(again.meshes[0].bring);
}

TEST_CASE("Merge plan presets: stretch and add, stretch alone, none", "[merge-plan][defaults]") {
    mdx::Model variant = UnitWithCorpse();
    variant.sequences[2].name = "Slam"; // Attack, under a name we lack
    const wem::Document ours = Import(UnitWithCorpse());
    const edit::DonorModel donor = Donor(variant, "variant");
    const wem::Document& theirs = *donor.document;
    const usize animations = static_cast<usize>(std::count_if(
        theirs.clips.begin(), theirs.clips.end(),
        [&](const wem::Clip& clip) { return clip.model == donor.model && !wem::IsGlobalLoop(clip); }));
    edit::MergePlan plan = edit::DefaultMergePlan(ours, 0, donor, edit::MergeIntent::Everything);
    CHECK(plan.clipPreset == edit::ClipPreset::StretchAndAdd);
    CHECK(plan.clips[UseOf(plan, theirs, "Slam")].becomes == edit::ClipBecomes::New);
    CHECK(plan.clips[UseOf(plan, theirs, "Death")].becomes == edit::ClipBecomes::Into);

    // A preset sets every row: a hand's choice and a second row go.
    edit::MergeClipUse& hand = plan.clips[UseOf(plan, theirs, "Death")];
    hand.reverse = true;
    hand.byDefault = false;
    plan.clips.push_back(plan.clips.front());
    edit::ApplyClipPreset(ours, 0, donor, plan, edit::ClipPreset::StretchOnly);
    CHECK(plan.clipPreset == edit::ClipPreset::StretchOnly);
    CHECK(plan.clips.size() == animations);
    CHECK(plan.clips[UseOf(plan, theirs, "Slam")].becomes == edit::ClipBecomes::Skip);
    const edit::MergeClipUse& death = plan.clips[UseOf(plan, theirs, "Death")];
    CHECK(death.becomes == edit::ClipBecomes::Into);
    CHECK(death.into == "Death");
    CHECK(death.fit == edit::ClipFit::Stretch);
    CHECK_FALSE(death.reverse);

    // A change of intent derives by the preset marked.
    const edit::MergePlan again = edit::DefaultMergePlan(ours, 0, donor, edit::MergeIntent::AnimationsOnly, &plan);
    CHECK(again.clipPreset == edit::ClipPreset::StretchOnly);
    CHECK(again.clips[UseOf(again, theirs, "Slam")].becomes == edit::ClipBecomes::Skip);

    edit::ApplyClipPreset(ours, 0, donor, plan, edit::ClipPreset::None);
    for (const edit::MergeClipUse& use : plan.clips)
        CHECK(use.becomes == edit::ClipBecomes::Skip);

    // Parts only leaves every row behind, whatever the preset.
    edit::MergePlan parts = edit::DefaultMergePlan(ours, 0, donor, edit::MergeIntent::PartsOnly);
    edit::ApplyClipPreset(ours, 0, donor, parts, edit::ClipPreset::StretchAndAdd);
    CHECK(parts.clipPreset == edit::ClipPreset::StretchAndAdd);
    for (const edit::MergeClipUse& use : parts.clips)
        CHECK(use.becomes == edit::ClipBecomes::Skip);
}

TEST_CASE("Merge plan presets: none leaves the global loops brought", "[merge-plan][defaults]") {
    const wem::Document ours = Import(UnitWithCorpse());
    const edit::DonorModel donor = Donor(EffectDonor(), "acid");
    edit::MergePlan plan = edit::DefaultMergePlan(ours, 0, donor, edit::MergeIntent::Everything);
    const std::vector<u8> loops = plan.loops;
    REQUIRE(std::count(loops.begin(), loops.end(), 1) == 1);
    edit::ApplyClipPreset(ours, 0, donor, plan, edit::ClipPreset::None);
    CHECK(plan.loops == loops);
    CHECK(plan.clips[UseOf(plan, *donor.document, "Birth")].becomes == edit::ClipBecomes::Skip);
}

TEST_CASE("Merge plan grid: the acid only where Birth lands, gore as in Stand", "[merge-plan][grid]") {
    const wem::Document ours = Import(UnitWithCorpse());
    const edit::DonorModel donor = Donor(EffectDonor(), "acid");
    edit::MergePlan plan = edit::DefaultMergePlan(ours, 0, donor, edit::MergeIntent::Everything);
    const u32 birth = UseOf(plan, *donor.document, "Birth");

    // Birth as a clip of its own: the unit's gore hidden in it, its body shown.
    {
        const edit::VisibilityGrid grid = edit::ResolveVisibility(ours, 0, donor, plan);
        const u32 column = ColumnNamed(grid, "Birth");
        CHECK(grid.at(RowOf(grid, false, true, 2), column).state == edit::VisState::Hidden);
        CHECK(grid.at(RowOf(grid, false, true, 0), column).state == edit::VisState::Shown);
        CHECK(grid.at(RowOf(grid, true, true, 1), column).state == edit::VisState::Own);
        CHECK(grid.at(RowOf(grid, true, true, 1), ColumnNamed(grid, "Stand")).state == edit::VisState::Hidden);
    }
    // Birth into Death: the acid there, and nowhere else.
    plan.clips[birth].becomes = edit::ClipBecomes::Into;
    plan.clips[birth].into = "Death";
    const edit::VisibilityGrid grid = edit::ResolveVisibility(ours, 0, donor, plan);
    for (u32 c = 0; c < grid.columns.size(); ++c) {
        const edit::VisState want =
            grid.columnNames[c] == "Death" ? edit::VisState::Own : edit::VisState::Hidden;
        CHECK(grid.at(RowOf(grid, true, true, 0), c).state == want);
        CHECK(grid.at(RowOf(grid, true, true, 1), c).state == want);
        CHECK(grid.at(RowOf(grid, false, true, 2), c).state == edit::VisState::Own);
    }
    // The glow blinks on a loop: no cell of it can be set.
    const u32 glow = RowOf(grid, true, false, NodeNamed(donor.document->models[donor.model], "Glow"));
    CHECK(grid.rows[glow].disabled != nullptr);
    // An override wins over the policy.
    plan.overrides[{grid.rows[RowOf(grid, true, true, 0)].key, grid.columns[ColumnNamed(grid, "Stand")]}] =
        edit::VisOverride{edit::VisState::Shown, {}};
    const edit::VisibilityGrid overridden = edit::ResolveVisibility(ours, 0, donor, plan);
    const edit::VisCell& cell = overridden.at(RowOf(overridden, true, true, 0), ColumnNamed(overridden, "Stand"));
    CHECK(cell.state == edit::VisState::Shown);
    CHECK(cell.overridden);
}

TEST_CASE("Merge plan grid: a prop that brings no animation shows everywhere", "[merge-plan][grid]") {
    const wem::Document ours = Import(UnitWithCorpse());
    const edit::DonorModel donor = Donor(EffectDonor(), "acid");
    edit::MergePlan plan = edit::DefaultMergePlan(ours, 0, donor, edit::MergeIntent::Everything);
    for (edit::MergeClipUse& use : plan.clips)
        use.becomes = edit::ClipBecomes::Skip;
    const edit::VisibilityGrid grid = edit::ResolveVisibility(ours, 0, donor, plan);
    for (u32 c = 0; c < grid.columns.size(); ++c)
        CHECK(grid.at(RowOf(grid, true, true, 0), c).state == edit::VisState::Shown);
}

// ---- P4: the merge ----------------------------------------------------------

TEST_CASE("Merge plan T1: an effect's Birth stretched into the unit's Death", "[merge-plan][apply]") {
    wem::Document ours = Import(UnitWithCorpse());
    const edit::DonorModel donor = Donor(EffectDonor(), "acid");
    edit::MergePlan plan = edit::DefaultMergePlan(ours, 0, donor, edit::MergeIntent::Everything);
    const u32 birth = UseOf(plan, *donor.document, "Birth");
    plan.clips[birth].becomes = edit::ClipBecomes::Into;
    plan.clips[birth].into = "Death";
    const usize clips = ours.clips.size();

    const edit::MergeOutcome outcome = edit::ApplyMergePlanTo(ours, 0, donor, plan);
    REQUIRE(outcome.ok);
    const u32 death = ClipNamed(ours, "Death");
    CHECK(outcome.landed[birth] == death);
    // Death is still Death, two seconds long; Birth's one second laid over it.
    CHECK(ours.clips[death].duration == Approx(2.0f));
    const u32 skull = NodeNamed(ours.models[0], "acid Skull");
    CHECK(Near(ReadVec(ours, death, skull, 1000), Vector3f{0, 0, 20}, 1e-3f));
    CHECK(Near(ReadVec(ours, death, skull, 2000), Vector3f{0, 0, 40}, 1e-3f));
    // The skull's mesh: hidden in Stand by a key, fading in Death on its own.
    const u32 skullMesh = outcome.parts.meshOf[1];
    REQUIRE(skullMesh != wem::kInvalidIndex);
    const std::optional<f32> inStand = SectionAlpha(ours, ClipNamed(ours, "Stand"), skullMesh, 500);
    REQUIRE(inStand);
    CHECK(*inStand == Approx(0.0f));
    const std::optional<f32> late = SectionAlpha(ours, death, skullMesh, 1800);
    REQUIRE(late);
    CHECK(*late == Approx(0.0f));
    const std::optional<f32> early = SectionAlpha(ours, death, skullMesh, 0);
    REQUIRE(early);
    CHECK(*early == Approx(1.0f));
    // Its event fires in Death, on our timing.
    const u32 event = NodeNamed(ours.models[0], "SNDxTEST");
    bool fired = false;
    for (const wem::ClipEvent& e : ours.clips[death].events)
        fired = fired || (e.node == event && std::abs(e.time - 1.2f) < 1e-3f);
    CHECK(fired);
    // No clip added: Birth landed in Death; the camera stayed behind.
    CHECK(ours.clips.size() == clips + 1); // The glow's loop.
    for (const wem::Node& node : ours.models[0].nodes.nodes)
        CHECK(node.kind != wem::NodeKind::Camera);
    CHECK_FALSE(wem::Validate(ours, wem::ValidateLevel::Structural).hasErrors());

    // The export lays no window over another, and the event keeps its code.
    const mdx::Model exported = Export(ours);
    for (usize a = 0; a < exported.sequences.size(); ++a)
        for (usize b = a + 1; b < exported.sequences.size(); ++b)
            CHECK((exported.sequences[a].intervalEnd < exported.sequences[b].intervalStart ||
                   exported.sequences[b].intervalEnd < exported.sequences[a].intervalStart));
    for (const mdx::EventObject& e : exported.eventObjects)
        CHECK(e.node.name.rfind("SNDx", 0) == 0);
}

TEST_CASE("Merge plan T3: one clip of our rig, new and mirrored, the gore hidden in it", "[merge-plan][apply]") {
    for (const edit::MergeMotion motion : {edit::MergeMotion::Transfer, edit::MergeMotion::Pair}) {
        wem::Document ours = Import(UnitWithCorpse());
        const edit::DonorModel donor = Donor(UnitWithCorpse(), "variant");
        edit::MergePlan plan = edit::DefaultMergePlan(ours, 0, donor, edit::MergeIntent::AnimationsOnly);
        for (edit::MergeNodeChoice& choice : plan.nodes)
            choice.motion = motion;
        for (edit::MergeClipUse& use : plan.clips)
            use.becomes = edit::ClipBecomes::Skip;
        const u32 attack = UseOf(plan, *donor.document, "Attack");
        plan.clips[attack].becomes = edit::ClipBecomes::New;
        plan.clips[attack].name = "Attack Left";
        plan.clips[attack].mirror = true;
        const usize meshes = ours.models[0].meshes.size();

        const edit::MergeOutcome outcome = edit::ApplyMergePlanTo(ours, 0, donor, plan);
        REQUIRE(outcome.ok);
        const u32 left = ClipNamed(ours, "Attack Left");
        CHECK(outcome.landed[attack] == left);
        CHECK(ours.models[0].meshes.size() == meshes);
        // The right arm turns the left arm's turn, the other way.
        CHECK(SameTurn(ReadQuat(ours, left, NodeNamed(ours.models[0], "Arm_R"), 1000),
                       Quaternion::from_axis_angle(Vector3f{0, 0, 1}, -0.8f), 1e-2f));
        // The gore stays out of it, as in Stand.
        const std::optional<f32> gore = SectionAlpha(ours, left, 2, 500);
        REQUIRE(gore);
        CHECK(*gore == Approx(0.0f));
    }
}

TEST_CASE("Merge plan: a reversed clip plays its alpha backwards too", "[merge-plan][apply]") {
    wem::Document ours = Import(UnitWithCorpse());
    const edit::DonorModel donor = Donor(EffectDonor(), "acid");
    edit::MergePlan plan = edit::DefaultMergePlan(ours, 0, donor, edit::MergeIntent::Everything);
    const u32 birth = UseOf(plan, *donor.document, "Birth");
    plan.clips[birth].reverse = true;
    const edit::MergeOutcome outcome = edit::ApplyMergePlanTo(ours, 0, donor, plan);
    REQUIRE(outcome.ok);
    const u32 clip = outcome.landed[birth];
    REQUIRE(clip < ours.clips.size());
    const u32 skullMesh = outcome.parts.meshOf[1];
    const std::optional<f32> first = SectionAlpha(ours, clip, skullMesh, 0);
    const std::optional<f32> last = SectionAlpha(ours, clip, skullMesh, 1000);
    REQUIRE(first);
    REQUIRE(last);
    CHECK(*first == Approx(0.0f));
    CHECK(*last == Approx(1.0f));
}

TEST_CASE("Merge plan: As is from an offset, cut at our end", "[merge-plan][apply]") {
    wem::Document ours = Import(UnitWithCorpse());
    const edit::DonorModel donor = Donor(EffectDonor(), "acid");
    edit::MergePlan plan = edit::DefaultMergePlan(ours, 0, donor, edit::MergeIntent::Everything);
    const u32 birth = UseOf(plan, *donor.document, "Birth");
    plan.clips[birth].becomes = edit::ClipBecomes::Into;
    plan.clips[birth].into = "Attack";
    plan.clips[birth].fit = edit::ClipFit::AsIs;
    plan.clips[birth].offset = 0.5f;
    const edit::MergeReview review = edit::ReviewMergePlan(ours, 0, donor, plan);
    bool cut = false;
    for (const edit::MergeWarning& warning : review.warnings)
        cut = cut || (warning.kind == edit::MergeWarningKind::Cut && std::abs(warning.amount - 0.5f) < 1e-3f);
    CHECK(cut);
    const edit::MergeOutcome outcome = edit::ApplyMergePlanTo(ours, 0, donor, plan);
    REQUIRE(outcome.ok);
    const u32 attack = ClipNamed(ours, "Attack");
    CHECK(ours.clips[attack].duration == Approx(1.0f));
    const u32 skull = NodeNamed(ours.models[0], "acid Skull");
    CHECK(Near(ReadVec(ours, attack, skull, 500), Vector3f{0, 0, 0}, 1e-3f));
    CHECK(Near(ReadVec(ours, attack, skull, 1000), Vector3f{0, 0, 20}, 1e-3f));
}

TEST_CASE("Merge plan: every object added, or none, merges and exports", "[merge-plan][apply]") {
    for (const wem::MergeNodeAction action : {wem::MergeNodeAction::Add, wem::MergeNodeAction::Skip}) {
        wem::Document ours = Import(UnitWithCorpse());
        const edit::DonorModel donor = Donor(EffectDonor(), "acid");
        edit::MergePlan plan = edit::DefaultMergePlan(ours, 0, donor, edit::MergeIntent::Everything);
        // What the Objects tab's Add All and Skip All write.
        for (edit::MergeNodeChoice& choice : plan.nodes) {
            choice.action = action;
            choice.byDefault = false;
        }
        for (edit::MergeMeshChoice& mesh : plan.meshes)
            mesh = {action == wem::MergeNodeAction::Add, false};
        const usize meshes = ours.models[0].meshes.size();
        const edit::MergeOutcome outcome = edit::ApplyMergePlanTo(ours, 0, donor, plan);
        REQUIRE(outcome.ok);
        const wem::Model& model = ours.models[0];
        u32 cameras = 0;
        u32 donors = 0;
        for (const wem::Node& node : model.nodes.nodes) {
            cameras += !node.removed && node.kind == wem::NodeKind::Camera;
            donors += !node.removed && node.name.rfind("acid ", 0) == 0;
        }
        if (action == wem::MergeNodeAction::Add) {
            CHECK(model.meshes.size() == meshes + 2);
            CHECK(cameras == 1); // the portrait camera too, as a camera
            CHECK(donors >= 4);
        } else {
            CHECK(model.meshes.size() == meshes);
            CHECK(cameras == 0);
            CHECK(donors == 0);
        }
        CHECK_FALSE(wem::Validate(ours, wem::ValidateLevel::Structural).hasErrors());
        CHECK(Export(ours).sequences.size() >= 4);
    }
}

TEST_CASE("Merge plan: the merge undoes to the byte", "[merge-plan][apply]") {
    wem::Document ours = Import(UnitWithCorpse());
    const std::vector<u8> before = Bytes(ours);
    const edit::DonorModel donor = Donor(EffectDonor(), "acid");
    const edit::MergePlan plan = edit::DefaultMergePlan(ours, 0, donor, edit::MergeIntent::Everything);
    edit::MergeOutcome outcome;
    const edit::SceneImageEdit step = edit::ApplyMergePlan(ours, 0, donor, plan, &outcome);
    REQUIRE(outcome.ok);
    REQUIRE_FALSE(step.empty());
    const std::vector<u8> after = Bytes(ours);
    CHECK(after != before);
    edit::Undo(ours, step, 0);
    CHECK(Bytes(ours) == before);
    edit::Redo(ours, step, 0);
    CHECK(Bytes(ours) == after);
}

TEST_CASE("Merge plan: Remove ours nothing lands on", "[merge-plan][apply]") {
    wem::Document ours = Import(UnitWithCorpse());
    const edit::DonorModel donor = Donor(EffectDonor(), "acid");
    edit::MergePlan plan = edit::DefaultMergePlan(ours, 0, donor, edit::MergeIntent::Everything);
    const u32 birth = UseOf(plan, *donor.document, "Birth");
    plan.clips[birth].becomes = edit::ClipBecomes::Into;
    plan.clips[birth].into = "Death";
    plan.clearUnfed = true;
    const edit::MergeOutcome outcome = edit::ApplyMergePlanTo(ours, 0, donor, plan);
    REQUIRE(outcome.ok);
    CHECK(outcome.removed == 3);
    u32 animations = 0;
    for (const wem::Clip& clip : ours.clips)
        animations += clip.model == 0 && !wem::IsGlobalLoop(clip);
    CHECK(animations == 1);
    CHECK(ours.clips[outcome.landed[birth]].name == "Death");
}

// By hand, on real files (`[.merge-corpus]`): WDX_MERGE_DONOR merged into
// WDX_MERGE_TARGET on the window's defaults, each read as the Workshop reads a
// model. Says what the plan chose, and holds the result to the structural
// rules, the `.mdx` export, windows that do not overlap, and event codes.
TEST_CASE("Merge plan merges real files on its defaults", "[.merge-corpus]") {
    const char* target = std::getenv("WDX_MERGE_TARGET");
    const char* from = std::getenv("WDX_MERGE_DONOR");
    if (!target || !*target || !from || !*from)
        SKIP("set WDX_MERGE_TARGET and WDX_MERGE_DONOR");
    const edit::DonorModel ours = edit::LoadDonorModel(target, nullptr, false);
    const edit::DonorModel donor = edit::LoadDonorModel(from, nullptr, false);
    REQUIRE(ours.ok());
    REQUIRE(donor.ok());
    wem::Document document = *ours.document;
    const edit::MergePlan plan = edit::DefaultMergePlan(document, ours.model, donor, edit::MergeIntent::Everything);
    const edit::MergeReview review = edit::ReviewMergePlan(document, ours.model, donor, plan);
    std::printf("plan: %u added, %u into, %u skipped; %u meshes; %u new, %u into, %u left; %u loops; "
                "%u hidden by policy; %zu warnings\n",
                review.nodesAdded, review.nodesInto, review.nodesSkipped, review.meshes, review.clipsNew,
                review.clipsInto, review.clipsSkipped, review.loops, review.hiddenByPolicy, review.warnings.size());
    const edit::MergeOutcome outcome = edit::ApplyMergePlanTo(document, ours.model, donor, plan);
    for (const wem::Diagnostic& d : outcome.parts.diagnostics.all())
        std::printf("  [%d] %s\n", static_cast<int>(d.severity), d.message.c_str());
    REQUIRE(outcome.ok);
    std::printf("merged: %u nodes, %u meshes, %u clips, %u loops, %u transferred keys, %u visibility keys\n",
                outcome.parts.nodes, outcome.parts.meshes, outcome.parts.clips, outcome.parts.loops,
                outcome.transferredKeys, outcome.visibilityKeys);
    CHECK_FALSE(wem::Validate(document, wem::ValidateLevel::Structural).hasErrors());
    wem::MdxConverter converter;
    const wem::Result<mdx::Model> exported = converter.toMdx(document, document.defaultProfile);
    REQUIRE(exported.ok());
    const std::vector<mdx::Sequence>& sequences = exported.value->sequences;
    for (usize a = 0; a < sequences.size(); ++a)
        for (usize b = a + 1; b < sequences.size(); ++b)
            CHECK((sequences[a].intervalEnd < sequences[b].intervalStart ||
                   sequences[b].intervalEnd < sequences[a].intervalStart));
    for (const mdx::EventObject& event : exported.value->eventObjects)
        CHECK(event.node.name.size() >= 4);
}

// ============================================================================
// The M2 global and bone flags the 12.1 client acts on (`WOW_M2_FLAGS.md`),
// through the real adapter.
//
// Pure: hand-built `wm2::Model`s, no device, no corpus. Each case sets up the
// same model with and without the flag, so what is pinned is the flag's effect
// rather than a value that would hold either way.
// ============================================================================

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "io/m2/m2_model_adapter.h"
#include "whiteout/flakes/pose_request.h"

#include <cmath>
#include <functional>
#include <span>
#include <utility>
#include <vector>

using Catch::Approx;
using whiteout::Matrix44f;
using whiteout::Vector3f;
using whiteout::f32;
using whiteout::u32;
using whiteout::flakes::renderer::model::FrameState;
namespace wm2 = whiteout::m2;
namespace io = whiteout::flakes::io;

namespace {

wm2::Model OneSequence() {
    wm2::Model m;
    wm2::Sequence seq;
    seq.duration = 1000;
    m.sequences.push_back(seq);
    wm2::Bone root;
    root.parentBoneId = -1;
    root.pivot = {0.0f, 0.0f, 0.0f}; // no default initializer
    m.bones.push_back(root);
    return m;
}

template <typename T>
void Key(wm2::AnimationTrack<T>& track, const T& value) {
    track.interpolationType = wm2::InterpolationType::Linear;
    track.timestamps = {{0u}};
    track.values = {{value}};
}

FrameState EvaluateListed(const io::M2ModelAdapter& adapter, whiteout::i32 listed) {
    whiteout::flakes::ClipRef clip{};
    clip.sequence = listed;
    const whiteout::flakes::ClipRef clips[] = {clip};
    whiteout::flakes::PoseRequest req{};
    req.clips = clips;
    return adapter.Evaluate(req);
}

FrameState Evaluate(wm2::Model model) {
    io::M2ModelAdapter adapter(std::move(model));
    whiteout::flakes::ClipRef clip{};
    clip.sequence = 0;
    const whiteout::flakes::ClipRef clips[] = {clip};
    whiteout::flakes::PoseRequest req{};
    req.clips = clips;
    return adapter.Evaluate(req);
}

} // namespace

TEST_CASE("a Kinematic bone with keys animates when nothing claims it", "[m2][flags]") {
    // 12.1 replaces a bone's animation only when the file's 0x400 meets the runtime bit a live
    // dynamic body sets. Without a body the bone animates like any other, and it has keys to
    // animate with: ten such bones in `moargbrute_boss` used to be frozen at bind.
    wm2::Model m = OneSequence();
    wm2::Bone bone;
    bone.pivot = {0.0f, 0.0f, 0.0f};
    bone.parentBoneId = 0;
    bone.flags = static_cast<u32>(wm2::BoneFlag::Transformed | wm2::BoneFlag::Kinematic);
    Key(bone.translation, Vector3f{0.0f, 0.0f, 1.0f});
    m.bones.push_back(bone);

    const FrameState fs = Evaluate(m);
    REQUIRE(fs.boneWorldMatrices.size() == 2);
    CHECK(fs.boneWorldMatrices[1].data[3][2] == Approx(1.0f));
}

TEST_CASE("point lights attenuate by the client's constants unless the model opts in",
          "[m2][flags]") {
    // Global flag 0x8000: with it a point light reads its two attenuation tracks, and an end
    // before the start is pushed a unit past it; without it the client uses 1.6666 and 5.2666602
    // times the model scale. `WOW_M2_FLAGS.md` reads the bit as a ribbon one; the 156-byte
    // record its loop walks is the light.
    wm2::Model m = OneSequence();
    wm2::Light point;
    point.type = 1;
    Key(point.attenuationStart, 2.0f);
    Key(point.attenuationEnd, 7.0f);
    m.lights.push_back(point);
    wm2::Light backwards = point;
    Key(backwards.attenuationStart, 4.0f);
    Key(backwards.attenuationEnd, 3.0f);
    m.lights.push_back(backwards);

    const FrameState constants = Evaluate(m);
    REQUIRE(constants.lights.size() == 2);
    for (const auto& light : constants.lights) {
        CHECK(light.attenStart == Approx(1.6666f));
        CHECK(light.attenEnd == Approx(5.2666602f));
    }

    m.globalFlags.value = wm2::GlobalFlag::LightAttenuationTracks;
    const FrameState tracked = Evaluate(m);
    REQUIRE(tracked.lights.size() == 2);
    CHECK(tracked.lights[0].attenStart == Approx(2.0f));
    CHECK(tracked.lights[0].attenEnd == Approx(7.0f));
    CHECK(tracked.lights[1].attenStart == Approx(4.0f));
    CHECK(tracked.lights[1].attenEnd == Approx(5.0f));
}

TEST_CASE("a ribbon takes its texture transform only from a model that asks", "[m2][flags]") {
    // Global flag 0x20000 gates the ribbon's textureTransformIndex. Without it the index is
    // ignored, and that matters: it is 0 on every corpus ribbon of such a model, and 0 names a
    // real combo. `WOW_M2_FLAGS.md` reads this one as a particle bit; the 176-byte record is the
    // ribbon.
    wm2::Model m = OneSequence();
    wm2::TextureTransform scroll;
    Key(scroll.translation, Vector3f{0.25f, 0.0f, 0.0f});
    Key(scroll.scaling, Vector3f{2.0f, 3.0f, 1.0f});
    m.textureTransforms.push_back(scroll);
    m.textureTransformCombos = {0, 0xFFFF, 0};
    wm2::RibbonEmitter ribbon;
    ribbon.textureIndices = {0, 1, 2};
    ribbon.boneId = 0;
    ribbon.textureTransformIndex = 0;
    m.ribbonEmitters.push_back(ribbon);

    const FrameState plain = Evaluate(m);
    REQUIRE(plain.ribbonStates.size() == 1);
    CHECK(plain.ribbonStates[0].uvScroll[0].x == 0.0f);
    CHECK(plain.ribbonStates[0].uvScale[0].x == 1.0f);

    m.globalFlags.value = wm2::GlobalFlag::RibbonTextureTransforms;
    const FrameState scrolled = Evaluate(m);
    REQUIRE(scrolled.ribbonStates.size() == 1);
    // One entry a texture, from the index on, and none where the combo names none.
    const auto& ribbonState = scrolled.ribbonStates[0];
    for (const int k : {0, 2}) {
        CHECK(ribbonState.uvScroll[k].x == Approx(0.25f));
        CHECK(ribbonState.uvScale[k].x == Approx(2.0f));
        CHECK(ribbonState.uvScale[k].y == Approx(3.0f));
    }
    CHECK(ribbonState.uvScroll[1].x == 0.0f);
    CHECK(ribbonState.uvScale[1].x == 1.0f);
}

TEST_CASE("per-skin vertex blocks start a profile at its own base", "[m2][flags]") {
    // Global flag 0x2000: a skin's vertex indices count from its lodVertexBase. Clear, every
    // profile indexes from vertex 0 whatever the base says. Six vertices, the first three
    // fully weighted and the last three not, so both the geometry and the weights show which
    // block was read.
    wm2::Model m = OneSequence();
    for (int i = 0; i < 6; ++i) {
        wm2::Vertex v;
        v.position = {static_cast<f32>(i), 0.0f, 0.0f};
        v.boneWeights = {static_cast<whiteout::u8>(i < 3 ? 255 : 51), 0, 0, 0};
        m.vertices.push_back(v);
    }
    wm2::SkinProfile skin;
    skin.vertices = {0, 1, 2};
    skin.indices = {0, 1, 2};
    wm2::SkinSection section;
    section.vertexCount = 3;
    section.indexCount = 3;
    skin.submeshes.push_back(section);
    skin.lodVertexBase = 3;
    m.skinProfiles.push_back(skin);

    const auto read = [](wm2::Model model) {
        io::M2ModelAdapter adapter(std::move(model));
        const auto meshes = adapter.GetMeshes();
        const auto weights = adapter.GetSkinWeights();
        REQUIRE(meshes.size() == 1);
        REQUIRE(weights.size() == 1);
        REQUIRE(meshes[0].positions.size() == 3);
        REQUIRE(weights[0].influences.size() == 3);
        return std::make_pair(meshes[0].positions[0].x, weights[0].influences[0].weight[0]);
    };

    const auto [fromZero, weightFromZero] = read(m);
    CHECK(fromZero == 0.0f);
    CHECK(weightFromZero == Approx(1.0f));

    m.globalFlags.value = wm2::GlobalFlag::PerSkinVertexBlocks;
    const auto [fromBase, weightFromBase] = read(m);
    CHECK(fromBase == 3.0f);
    CHECK(weightFromBase == Approx(0.2f));
}

TEST_CASE("an SKPD parent's sequences play on the child's bones", "[m2][flags][skel]") {
    // 12.1 lists an animation from the parent table only when the child lacks its id and PABC
    // does not block it, and plays it with the parent's bone of the same index: its tracks and
    // flags over the child's pivot and 16-bit flags. The model's own tracks sit at defaults.
    wm2::Model m = OneSequence(); // child: Stand (id 0), one bone with no animation bit
    m.bones[0].pivot = {0.0f, 1.0f, 0.0f};
    wm2::Bone leaf; // a second bone keeps the model off the one-bone fast path
    leaf.pivot = {0.0f, 0.0f, 0.0f};
    leaf.parentBoneId = 0;
    m.bones.push_back(leaf);
    wm2::TextureTransform scroll;
    Key(scroll.translation, Vector3f{0.25f, 0.0f, 0.0f});
    m.textureTransforms.push_back(scroll);
    m.parentSequenceReplacements = {5};

    wm2::ParentSkeleton parent;
    parent.loaded = true;
    for (const whiteout::u16 id : {0, 4, 5}) {
        wm2::Sequence seq;
        seq.id = id;
        seq.duration = 1000;
        parent.sequences.push_back(seq);
    }
    wm2::Bone root;
    root.pivot = {0.0f, 0.0f, 0.0f};
    root.parentBoneId = -1;
    root.flags = static_cast<u32>(wm2::BoneFlag::Transformed);
    root.translation.interpolationType = wm2::InterpolationType::Linear;
    root.translation.timestamps = {{0u}, {0u}, {0u}};
    root.translation.values = {{Vector3f{0.0f, 0.0f, 0.0f}}, {Vector3f{0.0f, 0.0f, 2.0f}},
                               {Vector3f{0.0f, 0.0f, 0.0f}}};
    parent.bones.push_back(root);
    m.parentSkeleton = parent;

    io::M2ModelAdapter adapter(std::move(m));
    const auto sequences = adapter.GetSequences();
    REQUIRE(sequences.size() == 2);
    CHECK(sequences[0].name == "Stand");
    CHECK(sequences[1].name == "Walk");

    // The child's own Stand: its root has no animation bit, and the texture transform scrolls.
    const FrameState own = EvaluateListed(adapter, 0);
    CHECK(own.boneWorldMatrices[0].data[3][2] == Approx(0.0f));
    REQUIRE(own.texAnimMatrices.size() == 1);
    CHECK(own.texAnimMatrices[0].row0[3] == Approx(0.25f));

    // The parent's Walk: its 0x200 animates the child's root from its own keys, and the model's
    // texture transform, which indexes the child's sequences, holds its default.
    const FrameState walk = EvaluateListed(adapter, 1);
    CHECK(walk.boneWorldMatrices[0].data[3][2] == Approx(2.0f));
    REQUIRE(walk.texAnimMatrices.size() == 1);
    CHECK(walk.texAnimMatrices[0].row0[3] == Approx(0.0f));
}

TEST_CASE("bone 0x4 takes the identity basis, dropping the parent's scale", "[m2][flags]") {
    // 12.1 copies identity rows for `F & 6` in {4, 6} and normalises the parent's rows for 2
    // alone. The parent turns 90 degrees about Z and doubles, so each answer is distinct: the
    // identity, the unit rotated rows, or the rotated rows at twice their length.
    const auto childRow0 = [](u32 childFlags) {
        wm2::Model m = OneSequence();
        m.bones[0].flags = static_cast<u32>(wm2::BoneFlag::Transformed);
        Key(m.bones[0].scale, Vector3f{2.0f, 2.0f, 2.0f});
        wm2::CompatQuaternion quarter;
        const auto word = [](f32 c) {
            return static_cast<whiteout::u16>((c + 1.0f) * 32767.5f + 0.5f);
        };
        quarter.data[0] = word(0.0f);
        quarter.data[1] = word(0.0f);
        quarter.data[2] = word(0.70710678f);
        quarter.data[3] = word(0.70710678f);
        Key(m.bones[0].rotation, quarter);
        wm2::Bone child;
        child.pivot = {0.0f, 0.0f, 0.0f};
        child.parentBoneId = 0;
        child.flags = childFlags;
        m.bones.push_back(child);
        const FrameState fs = Evaluate(m);
        REQUIRE(fs.boneWorldMatrices.size() == 2);
        const auto& r = fs.boneWorldMatrices[1].data[0];
        return Vector3f{r[0], r[1], r[2]};
    };
    const Vector3f identity = childRow0(static_cast<u32>(wm2::BoneFlag::IgnoreParentRotation));
    CHECK(identity.x == Approx(1.0f).margin(1e-4f));
    CHECK(identity.y == Approx(0.0f).margin(1e-4f));
    const Vector3f both = childRow0(static_cast<u32>(wm2::BoneFlag::IgnoreParentRotation) |
                                    static_cast<u32>(wm2::BoneFlag::IgnoreParentScale));
    CHECK(both.x == Approx(1.0f).margin(1e-4f));
    const Vector3f unit = childRow0(static_cast<u32>(wm2::BoneFlag::IgnoreParentScale));
    CHECK(std::abs(unit.y) == Approx(1.0f).margin(1e-4f));
    CHECK(unit.x == Approx(0.0f).margin(1e-4f));
    const Vector3f inherited = childRow0(0);
    CHECK(std::abs(inherited.y) == Approx(2.0f).margin(1e-3f));
}

TEST_CASE("a one-bone model takes 12.1's fast path", "[m2][flags]") {
    // `CM2Model_InitializeLoaded` leaves bone 0 at identity and never animates it for a model with
    // one bone, one sequence, and no lights, cameras, ribbons, particles or colours, when the
    // root's 16-bit runtime flags miss 0x40002F8. The 16 bits cannot hold 0x4000000, so a lone
    // aim-at-camera root takes the path and does not billboard.
    wm2::Model m = OneSequence();
    m.bones[0].flags = 0x4000000u;
    m.bones[0].pivot = {0.0f, 0.0f, 1.0f};
    const auto posed = [](wm2::Model model) {
        io::M2ModelAdapter adapter(std::move(model));
        whiteout::flakes::ClipRef clip{};
        clip.sequence = 0;
        const whiteout::flakes::ClipRef clips[] = {clip};
        whiteout::flakes::PoseRequest req{};
        req.clips = clips;
        req.view = Matrix44f::look_at_rh({5.0f, 3.0f, 2.0f}, {0.0f, 0.0f, 0.0f},
                                         {0.0f, 0.0f, 1.0f});
        return adapter.Evaluate(req).boneWorldMatrices[0];
    };
    const auto isIdentity = [](const Matrix44f& b) {
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c)
                if (std::abs(b.data[r][c] - (r == c ? 1.0f : 0.0f)) > 1e-5f)
                    return false;
        return true;
    };
    CHECK(isIdentity(posed(m)));

    // A second sequence, or a particle emitter, takes the model off the path and the root aims.
    wm2::Model twoSequences = m;
    twoSequences.sequences.push_back(twoSequences.sequences[0]);
    CHECK_FALSE(isIdentity(posed(twoSequences)));
    wm2::Model withParticle = m;
    withParticle.particleEmitters.emplace_back();
    CHECK_FALSE(isIdentity(posed(withParticle)));
}

TEST_CASE("a bone-wind model sways its non-root palette slots and animates no bone",
          "[m2][flags][wind]") {
    // Global 0x40000 (M2_FLAGS_RE.md §3.14): every bone takes the static path, so keys are
    // ignored; each non-root slot the frame evaluates becomes (1,0,0,0) (S,0.325F,0.15F,0)
    // (M1,M0,M2,0) (P,P,P,1), and the phase advances once per such bone.
    wm2::Model m = OneSequence();
    m.globalFlags.value = wm2::GlobalFlag::BoneWind;
    wm2::Bone trunk;
    trunk.pivot = {0.0f, 0.0f, 0.0f};
    trunk.parentBoneId = 0;
    trunk.flags = static_cast<u32>(wm2::BoneFlag::Transformed);
    Key(trunk.translation, Vector3f{0.0f, 0.0f, 1.0f});
    m.bones.push_back(trunk);
    wm2::Bone crown;
    crown.pivot = {0.0f, 0.0f, 0.0f};
    crown.parentBoneId = 1;
    m.bones.push_back(crown);
    // One skin section over bones 1 and 2, so both are evaluated every frame.
    m.boneCombos = {1, 2};
    wm2::SkinProfile skin;
    wm2::SkinSection section;
    section.boneCount = 2;
    section.boneComboIndex = 0;
    section.boneInfluences = 2;
    skin.submeshes.push_back(section);
    m.skinProfiles.push_back(skin);

    io::M2ModelAdapter adapter(std::move(m));
    adapter.SetBoneWind({{2.0f, 3.0f, 4.0f}, 3500.0f});
    REQUIRE(adapter.WindEvaluationOrder() == std::vector<u32>{1, 2});

    f32 pool[3] = {0.0f, 0.0f, 0.0f};
    const auto evaluate = [&](f32 falloff, bool active) {
        whiteout::flakes::ClipRef clip{};
        clip.sequence = 0;
        const whiteout::flakes::ClipRef clips[] = {clip};
        whiteout::flakes::PoseRequest req{};
        req.clips = clips;
        req.wind.active = active;
        req.wind.falloff = falloff;
        req.wind.scale = 1.0f;
        req.wind.speed = 2.0f;
        req.wind.dtMs = 100;
        req.wind.phase = pool;
        return adapter.Evaluate(req);
    };

    const FrameState fs = evaluate(1.0f, true);
    // The keyed trunk does not animate: the pose everything else reads is static.
    CHECK(fs.boneWorldMatrices[1].data[3][2] == 0.0f);
    REQUIRE(fs.paletteOverride.size() == 3);
    const f32 step = 100.0f * 2.0f / 3500.0f;
    const Matrix44f& a = fs.paletteOverride[1];
    CHECK(a.data[1][0] == 1.0f);
    CHECK(a.data[1][1] == Approx(0.325f));
    CHECK(a.data[1][2] == Approx(0.15f));
    CHECK(a.data[2][0] == 3.0f);
    CHECK(a.data[2][1] == 2.0f);
    CHECK(a.data[3][0] == Approx(step));
    // Two non-root bones: two advances, and the second slot carries the second.
    CHECK(fs.paletteOverride[2].data[3][1] == Approx(2.0f * step));
    CHECK(pool[0] == Approx(2.0f * step));
    // The root keeps its own matrix.
    CHECK(fs.paletteOverride[0].data[1][0] == 0.0f);

    // Beyond 297.5 yd the phase freezes and the phase row is zero.
    const FrameState far = evaluate(0.0f, true);
    CHECK(pool[0] == Approx(2.0f * step));
    CHECK(far.paletteOverride[1].data[3][0] == 0.0f);
    CHECK(far.paletteOverride[1].data[1][1] == 0.0f);

    // A scene without wind (12.1's UI scenes) leaves the slots as static copies.
    const FrameState calm = evaluate(1.0f, false);
    CHECK(calm.paletteOverride[1].data[1][0] == 0.0f);
    CHECK(calm.paletteOverride[1].data[0][0] == 1.0f);
}

TEST_CASE("an m2 attachment rides its animated bone", "[m2][flags][attach]") {
    // `sub_1418C9750`: T(position) · palette[bone] · world, one slot per M2Attachment keyed by
    // its id, and its `animate` track shows or hides what hangs there.
    wm2::Model m = OneSequence();
    wm2::Bone arm;
    arm.pivot = {0.0f, 0.0f, 0.0f};
    arm.parentBoneId = 0;
    arm.flags = static_cast<u32>(wm2::BoneFlag::Transformed);
    Key(arm.translation, Vector3f{0.0f, 0.0f, 1.0f});
    m.bones.push_back(arm);
    wm2::Bone spare; // keeps the model off the one-bone fast path
    spare.parentBoneId = 0;
    spare.pivot = {0.0f, 0.0f, 0.0f};
    m.bones.push_back(spare);
    wm2::Attachment hand;
    hand.id = 1;
    hand.boneId = 1;
    hand.position = {1.0f, 0.0f, 0.0f};
    m.attachments.push_back(hand);
    wm2::Attachment hidden = hand;
    hidden.id = 2;
    Key(hidden.animate, whiteout::u8{0});
    m.attachments.push_back(hidden);

    io::M2ModelAdapter adapter(m);
    const auto configs = adapter.GetAttachmentConfigs();
    REQUIRE(configs.size() == 2);
    CHECK(configs[0].attachmentId == 1);
    CHECK(configs[1].attachmentId == 2);
    CHECK(configs[0].modelPath.empty());

    const FrameState fs = Evaluate(m);
    REQUIRE(fs.attachmentStates.size() == 2);
    const Matrix44f& at = fs.attachmentStates[0].transform;
    CHECK(at.data[3][0] == Approx(1.0f));
    CHECK(at.data[3][2] == Approx(1.0f)); // the bone's key carried it up
    CHECK(fs.attachmentStates[0].visibility == 1.0f);
    CHECK(fs.attachmentStates[1].visibility == 0.0f);
}

TEST_CASE("bone 0x80000 snaps once onto the ground below it", "[m2][flags][ground]") {
    // `sub_1418D72C0` (M2_FLAGS_RE.md §4.6): on the first frame every bone's pivot is traced from
    // 3.5 yd above to 11.5 below (a buried one snaps up), the model-space offset is latched, and
    // later frames take it off the flagged bones' final entries, children included. The pad grows
    // to twice the largest drop over every bone.
    constexpr u32 kSnap = static_cast<u32>(wm2::BoneFlag::GroundSnap);
    wm2::Model m = OneSequence();
    const auto bone = [&](whiteout::i16 parent, u32 flags, Vector3f pivot) {
        wm2::Bone b;
        b.parentBoneId = parent;
        b.flags = flags;
        b.pivot = pivot;
        m.bones.push_back(b);
    };
    bone(0, kSnap, {0.0f, 0.0f, 2.0f});   // 1: lands
    bone(1, 0, {0.0f, 0.0f, 2.0f});       // 2: its child, unflagged
    bone(0, kSnap, {0.0f, 0.0f, 20.0f});  // 3: out of reach
    bone(0, kSnap, {0.0f, 0.0f, -5.0f});  // 4: buried
    bone(0, 0, {0.0f, 0.0f, 3.0f});       // 5: unflagged, still grows the pad

    const std::function<bool(const Vector3f&, f32, f32, f32&)> ground =
        [](const Vector3f& pos, f32 up, f32 down, f32& outZ) {
            if (0.0f > pos.z + up || 0.0f < pos.z - down)
                return false;
            outZ = 0.0f;
            return true;
        };
    std::vector<Vector3f> offsets;
    bool latched = false;
    f32 pad = 4.0f;
    const auto frame = [&](const io::M2ModelAdapter& adapter) {
        whiteout::flakes::ClipRef clip{};
        clip.sequence = 0;
        const whiteout::flakes::ClipRef clips[] = {clip};
        whiteout::flakes::PoseRequest req{};
        req.clips = clips;
        req.groundSnap.ground = &ground;
        req.groundSnap.offsets = &offsets;
        req.groundSnap.latched = &latched;
        req.groundSnap.pad = &pad;
        return adapter.Evaluate(req);
    };
    const auto pivotZ = [&](const FrameState& fs, std::size_t i) {
        return whiteout::transform_point(m.bones[i].pivot, fs.boneWorldMatrices[i]).z;
    };

    io::M2ModelAdapter adapter(m);
    const FrameState first = frame(adapter);
    CHECK(latched);
    CHECK(pivotZ(first, 1) == Approx(2.0f)); // the first frame renders unsnapped
    CHECK(pad == Approx(10.0f));             // bone 4's 5-yard rise

    const FrameState later = frame(adapter);
    CHECK(pivotZ(later, 1) == Approx(0.0f));
    CHECK(pivotZ(later, 2) == Approx(0.0f)); // the child rides it
    CHECK(pivotZ(later, 3) == Approx(20.0f));
    CHECK(pivotZ(later, 4) == Approx(0.0f));
    CHECK(pivotZ(later, 5) == Approx(3.0f)); // unflagged: offset latched, never applied

    // A model on an external skeleton takes AnimateBoneST, which has no snap.
    wm2::Model skel = m;
    skel.globalFlags.value = wm2::GlobalFlag::ExternalSkeleton;
    offsets.clear();
    latched = false;
    io::M2ModelAdapter skeletal(skel);
    frame(skeletal);
    CHECK_FALSE(latched);
}

namespace {

// 90 degrees about an axis, as a row-vector matrix and as a CompatQuaternion key.
Matrix44f QuarterTurn(Vector3f axis) {
    const f32 h = 0.70710678f;
    return Matrix44f::rotation(whiteout::Quaternion{axis.x * h, axis.y * h, axis.z * h, h})
        .transpose();
}
wm2::CompatQuaternion QuarterTurnKey(Vector3f axis) {
    const auto word = [](f32 c) { return static_cast<whiteout::u16>((c + 1.0f) * 32767.5f + 0.5f); };
    const f32 h = 0.70710678f;
    wm2::CompatQuaternion q;
    q.data[0] = word(axis.x * h);
    q.data[1] = word(axis.y * h);
    q.data[2] = word(axis.z * h);
    q.data[3] = word(h);
    return q;
}

FrameState EvaluateWith(const wm2::Model& m, std::span<const f32> weights,
                        std::span<const whiteout::u8> absolute,
                        std::span<const whiteout::flakes::NodeOverride> overrides = {}) {
    io::M2ModelAdapter adapter(m);
    whiteout::flakes::ClipRef clip{};
    clip.sequence = 0;
    const whiteout::flakes::ClipRef clips[] = {clip};
    whiteout::flakes::PoseRequest req{};
    req.clips = clips;
    req.nodeWeights = weights;
    req.nodeAbsoluteWeights = absolute;
    req.overrides = overrides;
    return adapter.Evaluate(req);
}

} // namespace

TEST_CASE("the blend modificator scales a bone's deviation and is inherited", "[m2][flags][weight]") {
    // `0x1418CA842`: wEff = (F & 0x802000) ? own : parent.wEff · own, and the keyed deviation from
    // rest is slerp(I, q, w), 1 + (s-1)w, t·w; a weight of 0 takes the static path.
    wm2::Model m = OneSequence();
    wm2::Bone upper;
    upper.pivot = {0.0f, 0.0f, 0.0f};
    upper.parentBoneId = 0;
    upper.flags = static_cast<u32>(wm2::BoneFlag::Transformed);
    m.bones.push_back(upper);
    wm2::Bone lower;
    lower.pivot = {0.0f, 0.0f, 0.0f};
    lower.parentBoneId = 1;
    lower.flags = static_cast<u32>(wm2::BoneFlag::Transformed);
    Key(lower.rotation, QuarterTurnKey({0.0f, 0.0f, 1.0f}));
    Key(lower.translation, Vector3f{0.0f, 0.0f, 1.0f});
    m.bones.push_back(lower);

    const std::vector<f32> half = {1.0f, 0.5f, 1.0f};
    const FrameState inherited = EvaluateWith(m, half, {});
    // Half of a quarter turn: 45 degrees.
    CHECK(inherited.boneWorldMatrices[2].data[0][0] == Approx(0.70710678f).margin(1e-3f));
    CHECK(inherited.boneWorldMatrices[2].data[0][1] == Approx(0.70710678f).margin(1e-3f));

    // The absolute bit breaks the chain: the full quarter turn.
    const std::vector<whiteout::u8> absolute = {0, 0, 1};
    const FrameState own = EvaluateWith(m, half, absolute);
    CHECK(own.boneWorldMatrices[2].data[0][0] == Approx(0.0f).margin(1e-3f));
    CHECK(own.boneWorldMatrices[2].data[0][1] == Approx(1.0f).margin(1e-3f));

    // Weight 0: the keyed bone sits at rest.
    const std::vector<f32> zero = {1.0f, 1.0f, 0.0f};
    const FrameState rest = EvaluateWith(m, zero, {});
    CHECK(rest.boneWorldMatrices[2].data[0][0] == Approx(1.0f));
    CHECK(rest.boneWorldMatrices[2].data[3][2] == Approx(0.0f));
}

TEST_CASE("procedural bone matrices compose in local and model space", "[m2][flags][weight]") {
    // Bone 0x80 (`L = S·R·proc`, the proc's translation joining the pivot sum) and
    // 0x80 | 0x1000000 (rotate about the current pivot, translation discarded). A procedural
    // matrix also takes a bone without 0x200 off the static path (`(F & 0x280) == 0`).
    wm2::Model m = OneSequence();
    wm2::Bone keyed;
    keyed.pivot = {0.0f, 0.0f, 0.0f};
    keyed.parentBoneId = 0;
    keyed.flags = static_cast<u32>(wm2::BoneFlag::Transformed);
    Key(keyed.rotation, QuarterTurnKey({1.0f, 0.0f, 0.0f}));
    m.bones.push_back(keyed);
    wm2::Bone plain;
    plain.parentBoneId = 0;
    plain.pivot = {1.0f, 0.0f, 0.0f};
    m.bones.push_back(plain);

    using whiteout::flakes::NodeOverride;
    // Local, after the keyed rotation: x goes through Rx (unchanged), then Rz, landing on y.
    const NodeOverride local[] = {{1, QuarterTurn({0.0f, 0.0f, 1.0f}), false, NodeOverride::Space::Local}};
    const FrameState a = EvaluateWith(m, {}, {}, local);
    CHECK(a.boneWorldMatrices[1].data[0][0] == Approx(0.0f).margin(1e-3f));
    CHECK(a.boneWorldMatrices[1].data[0][1] == Approx(1.0f).margin(1e-3f));

    // Model space on an unanimated bone: turns about its pivot and ignores the translation.
    Matrix44f spinAndShift = QuarterTurn({0.0f, 0.0f, 1.0f});
    spinAndShift.data[3][0] = spinAndShift.data[3][1] = spinAndShift.data[3][2] = 5.0f;
    const NodeOverride model[] = {{2, spinAndShift, false, NodeOverride::Space::Model}};
    const FrameState b = EvaluateWith(m, {}, {}, model);
    const Vector3f pivot = whiteout::transform_point(Vector3f{1.0f, 0.0f, 0.0f}, b.boneWorldMatrices[2]);
    CHECK(pivot.x == Approx(1.0f).margin(1e-4f));
    CHECK(pivot.y == Approx(0.0f).margin(1e-4f));
    CHECK(pivot.z == Approx(0.0f).margin(1e-4f));
    CHECK(b.boneWorldMatrices[2].data[0][1] == Approx(1.0f).margin(1e-4f)); // it did turn

    // A local translation on the bone without 0x200 takes effect.
    Matrix44f lift = Matrix44f::identity();
    lift.data[3][2] = 3.0f;
    const NodeOverride up[] = {{2, lift, false, NodeOverride::Space::Local}};
    const FrameState c = EvaluateWith(m, {}, {}, up);
    CHECK(c.boneWorldMatrices[2].data[3][2] == Approx(3.0f));
}

TEST_CASE("a particle emitter sorts at its position plus its bone's translation",
          "[m2][flags][sort]") {
    // 12.1's particle key2 is |MV·(position + bone.row3)|² (M2_FLAGS_RE.md §3.3): the bone's
    // rotation is left out, so a turned bone sorts the emitter where it would stand unturned.
    wm2::Model m = OneSequence();
    wm2::Bone bone;
    bone.pivot = {0.0f, 0.0f, 0.0f};
    bone.parentBoneId = 0;
    bone.flags = static_cast<u32>(wm2::BoneFlag::Transformed);
    Key(bone.rotation, QuarterTurnKey({0.0f, 0.0f, 1.0f}));
    Key(bone.translation, Vector3f{0.0f, 0.0f, 2.0f});
    m.bones.push_back(bone);
    wm2::ParticleEmitter emitter;
    emitter.boneId = 1;
    emitter.position = {1.0f, 0.0f, 0.0f};
    emitter.blendingType = static_cast<wm2::ParticleBlending>(4); // Add
    m.particleEmitters.push_back(emitter);

    const FrameState fs = Evaluate(m);
    REQUIRE(fs.particleStates.size() == 1);
    const auto& st = fs.particleStates[0];
    REQUIRE(st.m2Sort.valid);
    CHECK(st.m2Sort.point.x == Approx(1.0f).margin(1e-4f));
    CHECK(st.m2Sort.point.y == Approx(0.0f).margin(1e-4f));
    CHECK(st.m2Sort.point.z == Approx(2.0f).margin(1e-4f));
    // The emitter itself stands where the turned bone puts it.
    CHECK(st.worldPosition.x == Approx(0.0f).margin(1e-3f));
    CHECK(st.worldPosition.y == Approx(1.0f).margin(1e-3f));
    // Add is additive, and the client stores it as gx blend 3.
    CHECK(st.m2Sort.additive);
    CHECK(st.m2Sort.gxBlend == 3);
}

namespace {

// A track with one constant key in each of the model's two sequences.
template <typename T>
void TwoSequenceKey(wm2::AnimationTrack<T>& track, const T& first, const T& second) {
    track.interpolationType = wm2::InterpolationType::Linear;
    track.timestamps = {{0u}, {0u}};
    track.values = {{first}, {second}};
}

// Bones: 0 root, 1 under 0, 2 under 1, 3 under 0. Bones 1 and 3 rise 1 in
// sequence 0 and 5 in sequence 1; bone 2 rises 10 and 20.
wm2::Model TwoClipModel() {
    wm2::Model m;
    for (int i = 0; i < 2; ++i) {
        wm2::Sequence seq;
        seq.duration = 1000;
        m.sequences.push_back(seq);
    }
    const whiteout::i16 parents[] = {-1, 0, 1, 0};
    for (const whiteout::i16 parent : parents) {
        wm2::Bone b;
        b.parentBoneId = parent;
        b.pivot = {0.0f, 0.0f, 0.0f};
        b.flags = static_cast<u32>(wm2::BoneFlag::Transformed);
        m.bones.push_back(b);
    }
    TwoSequenceKey(m.bones[1].translation, Vector3f{0.0f, 0.0f, 1.0f}, Vector3f{0.0f, 0.0f, 5.0f});
    TwoSequenceKey(m.bones[3].translation, Vector3f{0.0f, 0.0f, 1.0f}, Vector3f{0.0f, 0.0f, 5.0f});
    TwoSequenceKey(m.bones[2].translation, Vector3f{0.0f, 0.0f, 10.0f}, Vector3f{0.0f, 0.0f, 20.0f});
    wm2::TextureTransform tt;
    TwoSequenceKey(tt.translation, Vector3f{0.1f, 0.0f, 0.0f}, Vector3f{0.5f, 0.0f, 0.0f});
    m.textureTransforms.push_back(tt);
    m.textureTransformBoneMap = {1};
    return m;
}

FrameState EvaluateClips(const wm2::Model& m, std::span<const whiteout::flakes::ClipRef> clips,
                         std::span<const f32> weights = {}) {
    io::M2ModelAdapter adapter(m);
    whiteout::flakes::PoseRequest req{};
    req.clips = clips;
    req.nodeWeights = weights;
    return adapter.Evaluate(req);
}

} // namespace

TEST_CASE("a clip rooted at a key bone drives that bone's subtree and nothing else",
          "[m2][flags][boneseq]") {
    whiteout::flakes::ClipRef onBone{};
    onBone.sequence = 1;
    onBone.rootNode = 1;
    whiteout::flakes::ClipRef model{};
    model.sequence = 0;
    const whiteout::flakes::ClipRef clips[] = {onBone, model};
    const FrameState fs = EvaluateClips(TwoClipModel(), clips);
    REQUIRE(fs.boneWorldMatrices.size() == 4);
    CHECK(fs.boneWorldMatrices[1].data[3][2] == Approx(5.0f)); // the key bone's clip
    CHECK(fs.boneWorldMatrices[2].data[3][2] == Approx(25.0f)); // its child, on the same clock
    CHECK(fs.boneWorldMatrices[3].data[3][2] == Approx(1.0f)); // the model's clip
}

TEST_CASE("with 0x800 a texture transform runs on its mapped bone's clock", "[m2][flags][boneseq]") {
    whiteout::flakes::ClipRef onBone{};
    onBone.sequence = 1;
    onBone.rootNode = 1;
    whiteout::flakes::ClipRef model{};
    model.sequence = 0;
    const whiteout::flakes::ClipRef clips[] = {onBone, model};

    wm2::Model m = TwoClipModel();
    const FrameState bone0 = EvaluateClips(m, clips);
    REQUIRE(bone0.texAnimMatrices.size() == 1);
    CHECK(bone0.texAnimMatrices[0].row0[3] == Approx(0.1f));

    m.globalFlags.value = wm2::GlobalFlag::TextureTransformsUsesBoneSequences;
    const FrameState mapped = EvaluateClips(m, clips);
    CHECK(mapped.texAnimMatrices[0].row0[3] == Approx(0.5f));
}

TEST_CASE("a one-shot overlay starts at 0.75 and fades over its own duration",
          "[m2][flags][boneseq]") {
    whiteout::flakes::ClipRef primary{};
    primary.sequence = 0;
    whiteout::flakes::ClipRef overlay{};
    overlay.sequence = 1;
    overlay.overlay = true;
    whiteout::flakes::ClipRef clips[] = {primary, overlay};
    // 1 + 0.75 * (5 - 1)
    CHECK(EvaluateClips(TwoClipModel(), clips).boneWorldMatrices[3].data[3][2] == Approx(4.0f));
    // Half way: smoothstep(0.5) = 0.5, so a weight of 0.375.
    clips[1].elapsedMs = 500;
    CHECK(EvaluateClips(TwoClipModel(), clips).boneWorldMatrices[3].data[3][2] == Approx(2.5f));
}

TEST_CASE("a key bone owning a clip keeps its own weight", "[m2][flags][boneseq]") {
    whiteout::flakes::ClipRef onBone{};
    onBone.sequence = 1;
    onBone.rootNode = 1;
    whiteout::flakes::ClipRef model{};
    model.sequence = 0;
    const whiteout::flakes::ClipRef clips[] = {onBone, model};
    const f32 weights[] = {0.5f, 1.0f, 1.0f, 1.0f};
    const FrameState fs = EvaluateClips(TwoClipModel(), clips, weights);
    CHECK(fs.boneWorldMatrices[1].data[3][2] == Approx(5.0f)); // absolute: 1
    CHECK(fs.boneWorldMatrices[3].data[3][2] == Approx(0.5f)); // inherits 0.5
}

TEST_CASE("an attachment reads the clock of its own bone's owner", "[m2][flags][boneseq]") {
    wm2::Model m = TwoClipModel();
    wm2::Attachment att;
    att.boneId = 1;
    TwoSequenceKey(att.animate, whiteout::u8{1}, whiteout::u8{0}); // hidden in sequence 1
    m.attachments.push_back(att);

    whiteout::flakes::ClipRef onBone{};
    onBone.sequence = 1;
    onBone.rootNode = 1;
    whiteout::flakes::ClipRef model{};
    model.sequence = 0;
    const whiteout::flakes::ClipRef rooted[] = {onBone, model};
    const FrameState fs = EvaluateClips(m, rooted);
    REQUIRE(fs.attachmentStates.size() == 1);
    CHECK(fs.attachmentStates[0].visibility == 0.0f);

    const whiteout::flakes::ClipRef modelOnly[] = {model};
    CHECK(EvaluateClips(m, modelOnly).attachmentStates[0].visibility == 1.0f);
}

#pragma once

/// @file pose_request.h
/// @brief What to evaluate an animation source at — the parameter object
///        `IAnimationSource::Evaluate` takes.
///
/// A `(sequenceIdx, timeMs)` pair cannot express what the formats after
/// Warcraft III need. World of Warcraft blends two clips per bone and assigns
/// clips per *key bone*; StarCraft II blends an unbounded priority-ordered
/// layer list. Both need a list of clips with per-clip scope and weight.
///
/// **Warcraft III reads only each clip's time and weight**, and holds more than
/// one clip only while a sequence switch blends. The full shape lands anyway,
/// because the alternative is breaking the signature a second time later — and
/// later means four implementations instead of three, with no byte-identical
/// gate to check them against. Every field below is here because a specific
/// engine demands it; none is here for symmetry.
///
/// What the core deliberately does *not* offer is blending two `FrameState`s
/// after the fact. Blending belongs inside the adapter at track-sample time,
/// because that is the only place the semantics are known: SC2 slerps against
/// a running weight budget, WoW slerps toward identity by a hierarchical
/// modificator, and non-bone channels (emission rates, texture transforms,
/// event firing) have no meaningful blend at all.

#include "types.h"

#include <functional>
#include <span>
#include <vector>

namespace whiteout::flakes {

/// @brief How a clip behaves for a property it has no track for.
enum class ClipMask : u8 {
    /// @brief Contribute nothing and consume no weight budget, leaving it for
    ///        lower-priority layers. StarCraft II's abstain flag.
    Abstain = 0,
    /// @brief Contribute the animref default, which pulls the node toward bind
    ///        pose. The distinction from @ref Abstain is not cosmetic: getting
    ///        it wrong produces a subtly wrong pose rather than an obviously
    ///        broken one.
    FillDefault = 1,
};

/// @brief One clip in a pose request.
struct ClipRef {
    /// @brief Index into the source's sequence table. `-1` ⇒ bind pose.
    i32 sequence = -1;
    /// @brief Local time within that sequence, in ms.
    i32 timeMs = 0;
    /// @brief Milliseconds since this clip started, unwrapped and speed-scaled.
    ///
    /// Not derivable from @ref timeMs, which has already been folded into the
    /// sequence's window. StarCraft II loops each *track* by that track's own
    /// duration rather than by the sequence length, so a sampler handed only
    /// the windowed time would alias every track whose duration differs from
    /// its sequence's. Ignored by the MDX and M2 adapters.
    i32 elapsedMs = 0;
    /// @brief Blend weight against the other clips in the request. Warcraft III
    ///        and World of Warcraft read it as how far this clip has blended in
    ///        over the older clips after it.
    f32 weight = 1.0f;
    /// @brief Per-clip playback rate. Per-*bone* in WoW and per-*layer* in
    ///        SC2; both collapse to per-clip once @ref rootNode scopes it.
    f32 speed = 1.0f;
    bool loop = true;
    ClipMask mask = ClipMask::FillDefault;
    /// @brief The subtree this clip drives; `-1` ⇒ the whole skeleton.
    ///
    /// Expresses WoW's per-key-bone assignment without a per-bone weight
    /// array — a clip drives a subtree, exactly as `UpdateBonesSeq` propagates
    /// a sequence pointer down to bones that do not own one.
    i32 rootNode = -1;
    /// @brief World of Warcraft's one-shot secondary (`AttachSecondaryBoneSeq`):
    ///        the second clip on its @ref rootNode, shown at 0.75 and fading out
    ///        over its own duration. A second clip without it is the sequence a
    ///        switch is blending from.
    bool overlay = false;
    /// @brief Which of the sequence's sub-tracks to play; `-1` ⇒ all of them.
    ///
    /// StarCraft II splits one sequence across several sub-track containers —
    /// the Marine's `Cover` is `Cover_full` plus `Cover_Shield` — and a play
    /// normally starts every one of them. Naming a single container is how a
    /// host drives one prop or one body part from one sequence while the rest
    /// of the skeleton runs another. Indexes the source's own container list
    /// for this sequence, in the order it reports them. Inert for Warcraft III
    /// and World of Warcraft, which have nothing to split.
    i32 subtrack = -1;
    /// @brief Started by the source's global loops rather than by the host.
    ///        StarCraft II starts those with the animation state, so on a
    ///        priority tie they are its oldest players, whatever order a
    ///        sampler takes them in; no sampler reads it.
    bool global = false;
    /// @brief The play is fading out. StarCraft II marks such a player (flag 4,
    ///        `M3Anim_StopPlayer`) and its active-sequence lookup passes over
    ///        it; no sampler reads it.
    bool blendingOut = false;
};

/// @brief What becomes of the outgoing play when a sequence switch blends.
///
/// All three engines blend a switch, and each keeps the old animation in a
/// different way — which is why this is the source's to answer.
enum class TransitionStyle : u8 {
    /// @brief StarCraft II: the outgoing play keeps its clock and fades out on
    ///        its own envelope, and any number of plays overlap.
    Layered = 0,
    /// @brief World of Warcraft: the outgoing play keeps its clock and holds
    ///        its weight while the incoming one ramps over it, and a bone has
    ///        two slots. A switch that lands mid-blend restarts the ramp from
    ///        the current play only once that play outweighs the old one;
    ///        before then it replaces the current play and the ramp runs on
    ///        (`CM2Model::SetPrimaryBoneSequence`).
    TwoSlot = 1,
    /// @brief Warcraft III: the outgoing pose freezes where the switch found
    ///        it — clock and envelope — and the incoming play ramps over the
    ///        frozen pose (`TransformObjectView`'s `CAnimObjBlendStatus`).
    Snapshot = 2,
};

/// @brief How an incoming play's weight follows a switch's progress. Diablo
///        IV's `eBlendCurve`; every other format ramps linearly.
enum class BlendCurve : u8 {
    Linear = 0,
    QuadraticInOut = 1,
    CubicInOut = 2,
    ExponentialInOut = 3,
};

/// @brief A switch the format times by both of its ends.
struct SequencePairBlend {
    i32 from = 0;
    i32 to = 0;
    i32 ms = 0;
};

/// @brief What a bare sequence switch should do, answered by the source.
///
/// A property of how the format's content was authored, not of the render
/// profile: every engine's model layer blends a switch over a time its content
/// carries — the MDX model's `BlendTime`, each M2 sequence's `blendTimeIn`, and
/// StarCraft II's 150 ms default.
struct TransitionPolicy {
    bool crossFade = false;
    TransitionStyle style = TransitionStyle::Layered;
    /// @brief Ramp for the incoming play, ms. StarCraft II's default is 150.
    i32 blendInMs = 150;
    /// @brief Ramp for the outgoing play, ms. Only @ref TransitionStyle::Layered
    ///        fades an outgoing play.
    i32 blendOutMs = 150;
    /// @brief Ramp for an incoming play of each sequence, indexed like the
    ///        sequence table; a missing or negative entry falls back to
    ///        @ref blendInMs. World of Warcraft times a switch by the sequence
    ///        it switches *to*.
    std::vector<i32> sequenceBlendInMs;

    i32 BlendInFor(i32 sequence) const {
        return sequence >= 0 && static_cast<usize>(sequence) < sequenceBlendInMs.size() &&
                       sequenceBlendInMs[static_cast<usize>(sequence)] >= 0
                   ? sequenceBlendInMs[static_cast<usize>(sequence)]
                   : blendInMs;
    }

    /// @brief Ramp for an outgoing play of each sequence, the same way; a
    ///        missing or negative entry falls back to @ref blendOutMs.
    ///        StarCraft II fades each play out over a time of its own.
    std::vector<i32> sequenceBlendOutMs;

    i32 BlendOutFor(i32 sequence) const {
        return sequence >= 0 && static_cast<usize>(sequence) < sequenceBlendOutMs.size() &&
                       sequenceBlendOutMs[static_cast<usize>(sequence)] >= 0
                   ? sequenceBlendOutMs[static_cast<usize>(sequence)]
                   : blendOutMs;
    }

    /// @brief Ramps for a switch from one given sequence to another, ms; a
    ///        pair not listed falls back to the incoming sequence's. Diablo II
    ///        Resurrected's state machine times each pair of states.
    std::vector<SequencePairBlend> pairBlendInMs;

    i32 BlendInFor(i32 from, i32 to) const {
        for (const SequencePairBlend& p : pairBlendInMs)
            if (p.from == from && p.to == to)
                return p.ms;
        return BlendInFor(to);
    }

    /// @brief The shape of an incoming play's ramp, indexed like the sequence
    ///        table; a missing entry is linear.
    std::vector<BlendCurve> sequenceBlendCurve;

    BlendCurve CurveFor(i32 sequence) const {
        return sequence >= 0 && static_cast<usize>(sequence) < sequenceBlendCurve.size()
                   ? sequenceBlendCurve[static_cast<usize>(sequence)]
                   : BlendCurve::Linear;
    }
};

/// @brief A host-supplied transform applied to one node after its local TRS is
///        composed and before the parent multiply.
///
/// Half of the entire "post-track modifier" surface the renderer owes: turret
/// aim, look-at and IK are host concerns in both WoW and SC2, so the renderer
/// provides the hook and not the solver.
struct NodeOverride {
    /// @brief Where a composing (non-`replace`) override applies. World of
    ///        Warcraft's procedural bone matrix has both (bone flags 0x80 and
    ///        0x80 | 0x1000000).
    enum class Space : u8 {
        /// After the local scale and rotation, its translation added to the
        /// local one.
        Local,
        /// After the parent multiply, as a rotation about the node's current
        /// pivot; the override's translation is discarded.
        Model,
        /// WoW's vegetation push (bone 0x200000): the node's local transform
        /// with the override's translation added, and its parent discarded.
        Offset,
    };

    i32 node = -1;
    Matrix44f m = Matrix44f::identity();
    /// @brief Replace the sampled local transform rather than compose with it.
    bool replace = false;
    Space space = Space::Local;
};

/// @brief World of Warcraft bone wind (global flag 0x40000), filled per actor by
///        the host. Ignored by every source but `.m2`, and by a model without the
///        flag.
struct BoneWindInputs {
    /// @brief The scene has wind at all. 12.1 installs its wind hook in the world
    ///        scene only; without it every non-root slot stays a static copy.
    bool active = false;
    f32 falloff = 0.0f; ///< `F`, from the camera's distance to the model.
    f32 scale = 0.0f;   ///< `S`, the model's X-axis scale capped at 1.25.
    f32 speed = 0.0f;   ///< The zone's wind speed, `|Σ MapWind vectors|`.
    i32 dtMs = 0;       ///< This frame's step, whole milliseconds.
    /// @brief The actor's three phases (12.1 keeps them per model instance). The
    ///        source advances them once per non-root bone it evaluates.
    f32* phase = nullptr;
};

/// @brief World of Warcraft ground snap (bone flag 0x80000), filled per actor
///        by the host. Ignored by every source but `.m2`.
struct GroundSnapInputs {
    /// @brief The scene's ground in model units (the grid, unless a host has
    ///        terrain): the height within `[z - down, z + up]` of @p pos.
    const std::function<bool(const Vector3f& pos, f32 up, f32 down, f32& outZ)>* ground = nullptr;
    /// @brief Render units per model unit (the profile's world scale).
    f32 worldScale = 1.0f;
    /// @brief The actor's state (12.1 `CM2Model+0x698`, `+0x6A0`, `+0x740`): the
    ///        per-bone offsets, whether they are latched, and the projection
    ///        pad the snap grows. The source fills them once.
    std::vector<Vector3f>* offsets = nullptr;
    bool* latched = nullptr;
    f32* pad = nullptr;
};

/// @brief Everything an animation source needs to produce one `FrameState`.
struct PoseRequest {
    /// @brief The clips to evaluate. Warcraft III always passes exactly one.
    ///
    /// A view, not storage: the caller owns the clips and must keep them alive
    /// across the call. See @ref OneClip.
    std::span<const ClipRef> clips;

    /// @brief Wall-clock time for global-sequence tracks, in ms. `-1` ⇒ use
    ///        the primary clip's `timeMs`.
    ///
    /// Outside the clip list because global-sequence tracks never participate
    /// in blending in either engine — WoW skips the secondary block entirely
    /// when a track carries a global sequence id.
    i32 globalTimeMs = -1;

    /// @brief A global sequence @ref globalTimeMs stands at the end of (a whole
    ///        number of its lengths past 0) is read at its end, where the wrap
    ///        reads its start. For a host's still clock on a loop's last
    ///        frame; a running clock leaves it off. Warcraft III only.
    bool holdGlobalEnd = false;

    /// @brief The host loops sequences the source calls non-looping
    ///        (`Actor::ignoreNonLooping`): the window wraps although
    ///        `ClipRef::loop` reads false. Diablo III only.
    bool forceLoop = false;

    /// @brief Stable per actor and across runs: what a source draws its
    ///        per-instance choices from (Diablo III's permutations, speeds and
    ///        UV phases, which the client draws per actor). 0 for none.
    u32 instanceSeed = 0;

    /// @brief World-space root transform of the actor being evaluated.
    Matrix44f world = Matrix44f::identity();

    /// @brief Camera position in world space, for camera-anchored billboards.
    Vector3f cameraPos = {0.0f, 0.0f, 0.0f};

    /// @brief World-to-view matrix, for billboards that are screen-aligned
    ///        rather than point-at-eye.
    ///
    /// Warcraft III needs only `cameraPos`: its billboard aims a node's axis at
    /// the eye. WoW's mostly does not aim at anything — the client builds its
    /// bone palette in *view* space (a root bone's parent is `model x view`) and
    /// a billboard overwrites the bone's basis with one that is constant in that
    /// space, so reproducing it from a model-space palette needs the basis
    /// itself. (Its one aiming kind, 12.1's aim-at-camera bit, takes the eye
    /// from this matrix too.) Identity means "no camera", under which a WoW
    /// billboard aligns to model axes instead of the screen.
    Matrix44f view = Matrix44f::identity();

    /// @brief Per-node transforms applied after local TRS composition. For
    ///        Warcraft III only a `replace` override is honoured: the editor's
    ///        live mesh during a key drag.
    std::span<const NodeOverride> overrides;

    /// @brief Nodes the host drives entirely; the sampler skips them. Inert
    ///        for Warcraft III.
    std::span<const i32> externallyDriven;

    /// @brief Per-node blend modificator (World of Warcraft's `bone+0x80`); empty
    ///        means 1 for every node. It scales the node's animated deviation
    ///        from rest, and a node inherits its parent's multiplicatively.
    std::span<const f32> nodeWeights;
    /// @brief Nodes whose weight is their own, not their parent's times theirs
    ///        (WoW's runtime bone bit 0x800000); indexed like `nodeWeights`.
    std::span<const u8> nodeAbsoluteWeights;

    /// @brief See BoneWindInputs.
    BoneWindInputs wind;
    /// @brief See GroundSnapInputs.
    GroundSnapInputs groundSnap;

    /// @brief World of Warcraft's skin LOD this frame (M2_FLAGS_RE.md §3.18a):
    ///        the one the model draws, which culls its bone tiers, and the one
    ///        requested, which its particles read unclamped.
    i32 lod = 0;
    i32 requestedLod = 0;

    /// @brief The first clip, or a bind-pose `ClipRef` when there are none.
    ///
    /// What every single-clip adapter reads. "No clips" and "sequence -1" are
    /// the same request, so they resolve to the same value rather than making
    /// each adapter handle an empty span.
    ClipRef PrimaryClip() const {
        return clips.empty() ? ClipRef{} : clips.front();
    }

    /// @brief Build a one-clip request over a clip the caller owns.
    ///
    /// @p clip must outlive the request — `clips` is a view. The rvalue
    /// overload is deleted rather than left to dangle, so
    /// `OneClip(ClipRef{...})` is a compile error instead of a read of a
    /// destroyed temporary.
    static PoseRequest OneClip(const ClipRef& clip) {
        PoseRequest r;
        r.clips = std::span<const ClipRef>(&clip, 1);
        return r;
    }
    static PoseRequest OneClip(ClipRef&&) = delete;
};

} // namespace whiteout::flakes

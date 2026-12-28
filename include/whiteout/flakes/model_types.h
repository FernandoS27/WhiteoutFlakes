#pragma once

/// @file model_types.h
/// @brief Public canonical home for every value type the renderer's model
///        loader and per-frame evaluator exchange with hosts.
///
/// Covers meshes, textures, materials, skeletons, skinning, collision
/// shapes, attachment / PE1 / corn / event configs, particle and ribbon
/// configs, and `FrameState` (the per-frame evaluation output).
///
/// Types live in their original sub-namespaces (`renderer::model::*`,
/// `renderer::*`, `renderer::effects::*`) to keep all existing internal
/// source code compiling unchanged; the public top-level namespace
/// `whiteout::flakes` re-exports the consumer-facing names via
/// using-aliases at the bottom of the file.

#include "display.h"
#include "enums.h"
#include "gfx_types.h"
#include "types.h"
#include "util/replaceable_paths.h" // ReplaceableUse

#include <array>
#include <functional>
#include <string>
#include <span>
#include <utility>
#include <vector>

// ----------------------------------------------------------------------------
// Particle / ribbon emitter configs.
// Particle emitter SIMULATION state (ParticleEmitterState, RibbonEmitterState,
// RibbonSegment, RibbonEmitter, RibbonSystem) lives in src/renderer/particle.h
// and src/renderer/effects/ribbon.h — internal to the renderer.
// ----------------------------------------------------------------------------
namespace whiteout::flakes::renderer {

/// @brief Static description of one MDX ParticleEmitter2 (PE2) emitter.
///
/// Mirrors the on-disk PE2 chunk. Per-frame animated values
/// (emissionRate, speed, visibility, …) ride through the per-actor
/// `FrameState::particleStates`.
struct ParticleEmitterConfig {
    i32 textureId = -1;
    i32 filterMode = 0;     ///< @ref FilterMode.
    i32 rows = 1, cols = 1; ///< Sprite-sheet grid.
    bool unshaded = false;

    f32 lifeSpan = 1.0f;
    bool squirt = false;

    Vector3f startColor = {1, 1, 1};
    Vector3f midColor = {0.5f, 0.5f, 0.5f};
    Vector3f endColor = {0, 0, 0};
    f32 startAlpha = 255, midAlpha = 128, endAlpha = 0;
    f32 startScale = 10, midScale = 10, endScale = 10;
    f32 midTime = 0.5f;

    i32 particleType = 1;
    f32 tailLength = 1.0f;

    i32 headLifeStart = 0, headLifeEnd = 0, headLifeRepeat = 1;
    i32 headDecayStart = 0, headDecayEnd = 0, headDecayRepeat = 1;
    i32 tailLifeStart = 0, tailLifeEnd = 0, tailLifeRepeat = 1;
    i32 tailDecayStart = 0, tailDecayEnd = 0, tailDecayRepeat = 1;

    bool modelSpace = false;
    bool xyQuad = false;
    bool sortZ = false;
    bool lineEmitter = false;
    bool unfogged = false;

    i32 count = 0;
    i32 priorityPlane = 0;
    i32 replaceableId = 0;
};

/// @brief Static description of one `.m2` particle emitter.
///
/// Deliberately not folded into `ParticleEmitterConfig`: the two formats
/// describe genuinely different emitters (M2 has spawn generators, per-particle
/// spread, spin, twinkle, wind and drag; MDX has none of them), and widening
/// the MDX struct with two dozen always-default fields would make every WC3
/// call site carry them. Both translate into the same renderer-side
/// `EmitterDesc`, which is where the formats actually converge.
///
/// Animated values ride through `FrameState::particleStates` as usual.
struct M2ParticleEmitterConfig {
    /// Which generator produces spawn positions. Matches the on-disk
    /// `emitterType`: 1 Plane, 2 Sphere, 3 Spline, 4 Bone.
    enum class Generator : u8 { Plane = 1, Sphere = 2, Spline = 3, Bone = 4 };

    i32 textureId = -1;
    i32 filterMode = 0;     ///< The record's `blendingType`: the M2 material blend (0..7), not MDX's.
    i32 rows = 1, cols = 1; ///< Sprite-sheet grid.
    bool unshaded = false;
    bool unfogged = false;

    /// @brief Draw this emitter as a screen-space distortion instead of colour.
    ///
    /// The record's `Refraction` flag, and only when `MultiTexture` is clear —
    /// the loader tests the two together and lets MultiTexture win
    /// (`InitializeLoaded` @0x100f57550). See M2_REFRACTION_DESIGN.md.
    bool refraction = false;

    /// @brief Draw this emitter through the three-texture combiner.
    ///
    /// The record's `MultiTexture` flag. Such an emitter packs THREE 5-bit
    /// texture indices into the one 16-bit field a plain emitter uses whole
    /// (`InitializeLoaded` @0x100f57aa8 splits it into bits 0-4, 5-9 and
    /// 10-14), and its particles carry the two extra scrolling UV sets below.
    /// See M2_MULTITEX_DESIGN.md.
    bool multiTexture = false;

    /// Layers 1 and 2. Valid only when @ref multiTexture is set; @ref textureId
    /// is layer 0 either way.
    i32 textureId2 = -1;
    i32 textureId3 = -1;

    /// The two `CParticleMat` bits the client uses to pick between the four
    /// shared multi-texture shader effects (`SetMaterial` @0x1016a42c0):
    /// three colour layers instead of two, and Mod4 instead of Mod2.
    bool multiTexUse3Colors = false;
    bool multiTexModx4 = false;

    /// @brief The two extra texture layers a refraction (or multi-texture)
    ///        particle carries, in the runtime's own form.
    ///
    /// Each layer draws a random UV origin at birth and scrolls it at a random
    /// rate; the quad's own corner coordinate is then scaled by
    /// @ref multiTexScale. `mid` is the centre of the scroll-rate range and
    /// `range` its half-width, which is exactly how `SetMultiTexParams`
    /// @0x1016a45d0 stores the record's two fixed-point pairs.
    f32 multiTexScale[2] = {0.0f, 0.0f};
    Vector2f multiTexScrollMid[2] = {{0, 0}, {0, 0}};
    Vector2f multiTexScrollRange[2] = {{0, 0}, {0, 0}};
    /// EXPT/EXP2 `colorMult`: the multi-texture shader's colour gain (PS cb0
    /// c7.x, written by `SetupMaterial`); the single-texture shader reads a
    /// 1.0 beside it instead, so it scales nothing else. 1 without the
    /// extension. `alphaMult` is never drawn with.
    f32 colorMult = 1.0f;

    Generator generator = Generator::Plane;
    i32 boneId = 0;
    Vector3f position{0, 0, 0}; ///< Emitter offset in its bone's space.

    f32 lifeSpan = 1.0f;
    f32 lifespanVariation = 0.0f;
    f32 emissionRateVariation = 0.0f;

    bool hasHead = true;
    bool hasTail = false;
    f32 tailLength = 1.0f;

    // Spawn / motion flags, already decoded from the on-disk word.
    bool modelSpace = false;   ///< Cleared WorldSpace: particles follow the bone.
    bool sortZ = false;
    bool xyQuad = false;
    bool squirt = false;       ///< Burst on the emission-rate track's rising edge.
    bool hemisphereUp = false; ///< Sphere generator: force +Z velocity.
    /// Bone generator: spawn along the bone toward its parent (record flag
    /// 0x1000000, CBoneGeneratorBone) rather than at its joint.
    bool boneSegments = false;
    bool implosionFilter = false;
    /// ProjectParticle: a particle placed in the world drops onto the ground
    /// below it as it is born.
    bool projectToGround = false;
    bool followPosition = false;
    bool randomEmissionSpacing = false; ///< InheritPosition.
    bool inheritVelocity = false;
    bool lodIgnoreDistance = false;
    f32 inheritVelocityScale = 1.0f;

    // Appearance flags. All of these change how the quad is built rather than
    // where the particle is, so they are read by the geometry builder.
    bool velocityOrient = false;       ///< Align the head quad along the velocity.
    bool inheritBoneScale = false;     ///< Size scales with the emitter bone.
    bool negateSpinRandom = false;     ///< Odd-seeded particles spin the other way.
    bool clampTailToAge = false;       ///< Tail no longer than the particle is old.
    bool offsetHeadBySpin = false;     ///< Push the head quad along its spun up-axis.
    bool unscaledSizeVariation = false; ///< Draw X and Y size jitter separately.
    bool chooseRandomTexture = false;  ///< Random cell when the head track is empty.
    bool randFlipbookStart = false;    ///< Random per-emitter cell offset, drawn at load.
    /// The model's global 0x1000 (M2_FLAGS_RE.md §3.9): each particle fades
    /// where it meets the scene depth copy, over its own size. `softExempt`
    /// is an XYQuad that also projects onto the ground, which never fades.
    bool softEdge = false;
    bool softExempt = false;

    /// 2D billboard rotation, radians. `baseSpin` is the angle at birth and
    /// `spinSpeed` the rate; each has a symmetric per-particle variation drawn
    /// from the particle's own seed.
    f32 baseSpin = 0.0f, baseSpinVariation = 0.0f;
    f32 spinSpeed = 0.0f, spinSpeedVariation = 0.0f;

    /// Twinkle: particles blink and pulse in size on a shared 128-entry random
    /// table indexed by `(seed + age*speed) & 0x7F`. `twinkleScale` is the
    /// {min, max} of the size multiplier — note that a record asking for
    /// {0,0} really does scale its particles to nothing.
    f32 twinkleSpeed = 0.0f;
    f32 twinklePercent = 1.0f;
    Vector2f twinkleScale{1, 1};

    f32 drag = 0.0f;
    Vector3f windVector{0, 0, 0};

    /// Two (speed, scale) sample points defining the FollowPosition factor as a
    /// line in emitter speed. Kept in the record's own form; the runtime slope
    /// and bias are derived once when the desc is built.
    f32 followSpeed1 = 0.0f, followScale1 = 0.0f;
    f32 followSpeed2 = 0.0f, followScale2 = 0.0f;

    std::vector<Vector3f> splinePoints;

    /// @brief The `.m2` each particle *is*, instead of a billboard quad.
    ///
    /// From the record's `particleModelFilename`, or `#<fileDataID>` when the
    /// GPID chunk names it instead. Empty for a billboard emitter, which is
    /// nearly all of them.
    std::string geometryModelPath;

    /// @brief The `.m2` whose emitters trail every particle of this one.
    ///
    /// From the record's `childEmittersModelFilename`, or `#<fileDataID>` when
    /// the RPID chunk names it instead. Eight emitters in five models carry it.
    /// Unrelated to @ref geometryModelPath — see M2_TRAIL_EMITTER_DESIGN.md.
    std::string recursionModelPath;

    /// @brief The animated tracks sampled at the start of sequence 0.
    ///
    /// For an emitter nothing ever animates. A trail emitter belongs to a model
    /// the scene never places, so the client's per-frame `AnimateParticleST`
    /// never reaches it and it runs on whatever the loader left in its
    /// generator. Every shipped trail record has a single key on each of these,
    /// so "first key" and "animated" are the same values.
    struct InitialAnimatedState {
        f32 emissionRate = 0.0f;
        f32 speed = 0.0f;
        f32 variation = 0.0f;
        f32 coneAngle = 0.0f;
        f32 horizontalRange = 0.0f;
        f32 width = 0.0f;
        f32 length = 0.0f;
        f32 zSource = 0.0f;
        f32 lifeSpan = 1.0f;
        Vector3f gravityVector{0, 0, 0};
    } initial;

    /// @brief Per-particle angular velocity, radians/s, drawn between the two
    ///        (the record's `tumble` box). Model particles only — a billboard
    ///        spins in 2D off @ref baseSpin / @ref spinSpeed instead.
    Vector3f tumbleMin{0, 0, 0};
    Vector3f tumbleMax{0, 0, 0};

    /// Lifetime tracks over normalised particle age, already decompressed.
    /// Times are in [0,1]; a single key means "constant".
    std::vector<f32> colorTimes;
    std::vector<Vector3f> colorValues; ///< 0..1, already converted from 0..255.
    std::vector<f32> alphaTimes;
    std::vector<f32> alphaValues;
    /// EXPT/EXP2 alpha cutoff over the life: a pixel whose texture alpha (the
    /// layers' product, before its gain) is below it draws nothing. Empty: 0.
    std::vector<f32> alphaCutoffTimes;
    std::vector<f32> alphaCutoffValues;
    std::vector<f32> scaleTimes;
    std::vector<Vector2f> scaleValues;
    Vector2f scaleVariation{0, 0};
    std::vector<f32> headCellTimes;
    std::vector<f32> headCellValues;
    std::vector<f32> tailCellTimes;
    std::vector<f32> tailCellValues;

    i32 priorityPlane = 0;
};

/// @brief What a World of Warcraft skin says an emitter's colour keys are.
///
/// A creature's `CreatureDisplayInfo` row names a `ParticleColor` row, and that
/// row carries three colours for each of three slots. An emitter opts into a
/// slot with the record's `particleColorIndex`: 11, 12 and 13 are slots 0, 1
/// and 2 — the same numbering `M2Texture::type` 11/12/13 uses for the skin's
/// three textures.
///
/// `key[slot][k]` is start / mid / end, display-referred 0..1 exactly like
/// @ref M2ParticleEmitterConfig::colorValues. The row's alpha byte is dropped
/// because the client never reads it. See M2_SKIN_RECOLOR_DESIGN.md.
struct M2ParticleColorOverride {
    static constexpr u32 kSlots = 3;
    static constexpr u32 kKeys = 3;

    /// The `particleColorIndex` value slot 0 answers to. Slot *i* is
    /// `kFirstIndex + i`; anything else never matches, which is how the
    /// default 0 and the -1 sentinel stay inert.
    static constexpr u16 kFirstIndex = 11;

    Vector3f key[kSlots][kKeys] = {};

    /// Which slot @p particleColorIndex selects, or -1 for none.
    static constexpr i32 SlotOf(u16 particleColorIndex) {
        const i32 slot = static_cast<i32>(particleColorIndex) - kFirstIndex;
        return (slot >= 0 && slot < static_cast<i32>(kSlots)) ? slot : -1;
    }
};

} // namespace whiteout::flakes::renderer

namespace whiteout::flakes::renderer::effects {

/// @brief What World of Warcraft's ribbon program (`gpuribbon`) draws a strip
///        with beside its first texture: a second and a third multiplied over
///        it, and its own blend rule.
struct WowRibbonMaterial {
    bool used = false;
    /// The client draws all three textures or the first alone.
    i32 textureId2 = -1, textureId3 = -1;
    /// One/InvSrcAlpha: every blend but 2 and 4.
    bool premultiplied = false;
};

/// @brief Static description of one MDX ribbon emitter. Per-frame state
///        (above/below/alpha/colour) flows through
///        `FrameState::ribbonStates`.
struct RibbonEmitterConfig {
    i32 textureId = -1;
    i32 filterMode = 0;     ///< @ref FilterMode.
    i32 rows = 1, cols = 1; ///< Sprite-sheet grid.
    bool unshaded = false;
    bool twoSided = true;
    f32 emission = 10.0f; ///< Segments-per-second emission rate.
    f32 life = 1.0f;      ///< Segment lifetime in seconds.
    f32 gravity = 0.0f;

    i32 priorityPlane = 0;

    WowRibbonMaterial wow; ///< Filled by the `.m2` source alone.
};

/// @brief One `SRIB` spline segment's statics (SC2_RIBBON_RE.md §1.2: four
///        raw vec3s, a bone, two norm factors — only record 0 is ever used
///        by the runtime).
struct Sc2SplineRibbonConfig {
    Vector3f emissionOffset = {0, 0, 0}; ///< Bezier C0, emitter-local.
    Vector3f emissionVector = {0, 0, 0}; ///< Start tangent direction.
    Vector3f endTangent = {0, 0, 0};     ///< End tangent direction.
    Vector3f endOffset = {0, 0, 0};      ///< End point, in boneIndex node space.
    i32 boneIndex = 0;
    f32 emissionVectorNormFactor = 0.0f;
    f32 velocityNormFactor = 0.0f;
    /// Overlay-wave types for the spline's yaw / pitch / velocity variation
    /// (SRIB yawType/pitchType/velocityType). 0 = off; the amplitude/frequency
    /// are animated and arrive per frame in `RibbonFrameState::sc2`.
    u32 waveTypes[3] = {0, 0, 0};
};

/// @brief Static description of one StarCraft II `RIB_` ribbon emitter — the
///        fields the simulation reads once at load. Everything animated flows
///        per frame through `FrameState::RibbonFrameState::sc2`.
///
/// Field names follow the RUNTIME semantics settled by SC2_RIBBON_RE.md §1.1:
/// the adapter maps WhiteoutLib's older `emitterShape`/`ribbonType` labels
/// onto `ribbonType` (cross-section) / `cullMethod` here.
struct Sc2RibbonEmitterConfig {
    i32 boneIndex = 0;
    i32 materialIndex = -1; ///< `MATM` index; resolved to an M3 surface at load.

    u32 flags = 0;           ///< RIB_+0x1D8 (RE §1.3).
    u32 additionalFlags = 0; ///< RIB_+0x08; bit 3 = world space.
    /// The u32 at RIB_+0x174 — the localForcesFallback/worldForcesFallback
    /// u16 pair as one dword. This is the value `Ribbon_SelectSimTechnique`
    /// tests, NOT the primary pair at +0x170 (RE §3, oracle O1). It is also
    /// the channel mask the force-field collection matches.
    u32 forcesFallback = 0;
    /// The primary pair at RIB_+0x170: a world channel turns the world search
    /// on, and the whole word picks the local fields at load.
    u32 forces = 0;
    /// The model's `FOR_` fields this ribbon's local list holds (OP16b): those
    /// of local scope sharing a channel with @ref forces, in file order.
    std::vector<u16> localForceFields;

    u8 ribbonType = 0;  ///< Cross-section: 0 billboard / 1 planar / 2 cylinder / 3 star.
    u8 cullMethod = 0;  ///< 0 = time-based, 1 = length-based.
    f32 divisions = 20.0f; ///< Authored density (segments per lifetime / maxLength).
    i32 edges = 5;
    f32 innerRadius = 0.5f;

    f32 midTime[4] = {0.5f, 0.5f, 0.5f, 0.5f};  ///< size/color/alpha/rotation.
    f32 midHold[4] = {0, 0, 0, 0};
    u8 sizeSmoothing = 0;  ///< InterpolationMode, 0..4.
    u8 colorSmoothing = 0;

    f32 drag = 1.0f; ///< Static; the engine clamps ≥ 0.01 at load.
    f32 mass = 1.0f;
    Vector3f gravity3 = {0, 0, 0}; ///< Only .z reaches the analytic path.
    f32 friction = 1.0f; ///< Tangent RETENTION on collide (RE §3.3).
    f32 bounce = 0.0f;

    f32 noiseAmplitude = 0, noiseFrequency = 0, noiseCoherence = 0, noiseEdge = 1.0f;

    u8 lodReduce = 0; ///< Table ROW index, not a factor (RE §3.1).
    u8 lodCut = 0;

    /// Wave (overlay) channel types: yaw, pitch, speed, size, alpha. 0 = off;
    /// amplitudes/frequencies are animated and arrive per frame.
    u32 waveTypes[5] = {0, 0, 0, 0, 0};

    std::vector<Sc2SplineRibbonConfig> splines; ///< SRIB records (count gates SPLINE).

    /// Track initial values, for load-time derivations (catch-up bounds).
    f32 lifetimeInit = 1.0f;
    f32 maxLengthInit = 0.0f;
    f32 initialSpeedInit = 0.0f;

    /// Per sequence (the track table's columns), the reductions `CRibbon_Init`
    /// and the pre-roll read: `maxLength`'s peak (keys from zero; the init
    /// where the sequence holds no track), `lifetime`'s peak and
    /// `initialSpeed`'s trough.
    std::vector<f32> maxLengthPeaks;
    std::vector<f32> lifetimePeaks;
    std::vector<f32> speedTroughs;
};

/// @brief One authored `squirtAmount` key, with the container it lives in.
///
/// A squirt is not a rate: it is a burst that fires when the emitter's
/// animation clock STEPS OVER the key (RE §7b), so the key times have to
/// survive load rather than being sampled per frame like everything else. The
/// container id travels with the key because one emitter's bursts are authored
/// per sub-track container, and each playing container reads its own.
struct Sc2SquirtKey {
    u16 stc = 0;
    f32 timeMs = 0.0f;
    f32 amount = 0.0f;
    /// The key block's `endFrame`, the same on every key of one container. A
    /// looping player wraps its frame on it, and a block that ends at 0 is one
    /// the reader skips outright (`M3Anim_CollectCrossedKeys`, RE §16.7).
    i32 trackEnd = 0;
};

/// One emission slot's squirt table. `slot 0` is the `PAR_` itself; 1..n are
/// its `PARC` copies, each of which overrides the table.
using Sc2SquirtKeys = std::vector<Sc2SquirtKey>;

/// @brief Static description of one StarCraft II `PAR_` particle emitter — the
///        fields the simulation reads once at load. Everything animated flows
///        per frame through `FrameState::ParticleFrameState::sc2`.
///
/// This is the loader-facing shape; `DescFromSc2ParticleConfig` turns it into
/// the by-stage `particle::Sc2EmitterDesc` the kernels read. The two RE
/// corrections WhiteoutLib's labels predate — the shape 6/7 swap and rotation
/// keys being RADIANS — are applied in the ADAPTER, so everything downstream of
/// this struct sees settled semantics (the same place the ribbon adapter
/// absorbed its `emitterShape`/`ribbonType` swap).
struct Sc2ParticleEmitterConfig {
    i32 materialIndex = -1; ///< `MATM` index; resolved to an M3 surface at load.

    u32 flags = 0;           ///< PAR_ `ParticleFlag`.
    u32 additionalFlags = 0; ///< PAR_ `ParticleAdditionalFlag`; bit 3 = world space.
    u32 rotationFlags = 0;   ///< PAR_ `ParticleRotationFlag` (v18+).

    /// Both force pairs as `local | world << 16`. `CanUseGpuMotion` tests the
    /// FALLBACK one and the force-field collection matches it; the primary
    /// turns the world search on and picks the local fields at load.
    u32 forces = 0, forcesFallback = 0;
    /// The model's `FOR_` fields this emitter's local list holds (OP16b):
    /// those of local scope sharing a channel with @ref forces, in file order.
    std::vector<u16> localForceFields;

    // ---- emission ----
    u8 emitShape = 0;    ///< 0 Point … 5 Disc, 6 Spline, 7 Mesh — POST-swap.
    u32 velocityType = 0; ///< 0 cone, 1 radial, 2 axis, 3 random, 4 mesh normal.
    u32 maxParticles = 0;
    u8 lodReduce = 2, lodCut = 0; ///< Table ROW indices, not counts.
    std::vector<i32> shapeRegions;
    /// Bone per emission slot; `[0]` is this emitter's own bone and 1..n come
    /// from the `PARC` copies named by `copyIndices`.
    std::vector<i32> slotBones;
    /// One table per slot, index-parallel with @ref slotBones.
    std::vector<Sc2SquirtKeys> squirt;
    /// Per slot, index-parallel with @ref slotBones: 1 where the slot's rate
    /// reference is unbound (animId −1), whose count keeps a time scale of 1;
    /// every other rate takes the animation player's speed (second audit, Q1).
    std::vector<u8> slotRateFixedScale;

    bool sizeRandom = false, rotationRandom = false, colorRandom = false;

    /// Overlay-wave types, in the order the runtime groups them: yaw, pitch,
    /// speed, size, alpha, color, rotation, horizontal, vertical. 0 = off; the
    /// amplitudes and frequencies are animated and arrive per frame.
    u32 overlayType[9] = {};

    // ---- motion ----
    f32 drag = 0.0f, mass = 0.001f, massRandom = 1.0f;
    Vector3f gravity3 = {0, 0, 0}; ///< (gravityX, gravityY, gravity).
    f32 bounce = 0.0f, friction = 1.0f;
    u32 collisionDieBounce = 0;
    f32 killRadius = 0.0f, windMultiplier = 0.0f;
    f32 noiseAmplitude = 0, noiseFrequency = 0, noiseCoherence = 0, noiseEdge = 0;

    // ---- look ----
    u8 instanceType = 0;
    f32 midTime[4] = {0.5f, 0.5f, 0.5f, 0.5f}; ///< size/color/alpha/rotation.
    f32 midHold[4] = {0, 0, 0, 0};
    u8 sizeSmoothing = 0, colorSmoothing = 0, rotationSmoothing = 0;
    f32 flipbookMidTime = 0.0f;
    u16 flipbookColumns = 0, flipbookRows = 0;
    f32 flipbookColumnFraction = 0.0f, flipbookRowFraction = 0.0f;
    u8 flipbookStartInit = 0, flipbookStartStop = 0, flipbookEndInit = 0;
    f32 tailLength = 1.0f;
    Vector3f instanceAngle = {0, 0, 0};
    f32 instanceDistance = 1.0f;

    // ---- children ----
    i32 collisionSpawnIndex = -1;
    u32 collisionSpawnMin = 0, collisionSpawnMax = 0;
    f32 collisionSpawnChance = 0.0f, collisionSpawnEnergy = 0.0f;
    i32 trailLinkIndex = -1;
    f32 trailChance = 0.0f;
    i32 splatProjectorIndex = -1;
    f32 splatChance = 0.0f;
    /// `PAR_+0x5D0` / `+0x5D4`, which the ribbon campaign named
    /// `spawnRibbonOnBounceChance` / `ribbonLinkIndex`. This consumer reads
    /// them as a model-orientation preset and its variant (RE §16.16).
    f32 modelOrientPreset = 0.0f;
    i32 modelOrientVariant = -1;
    /// `SCHR`. A model particle picks an entry by LIST POSITION, not identity.
    std::vector<std::string> modelPaths;

    /// How far `SimulateInit` pre-rolls (RE §15.4, §16.33): the gated
    /// `Sc2PreRollPeak` of the lifetime track in each global container, or the
    /// init value where a container has none — and that init value alone for
    /// an unbound track. Retail picks the column with the active SEQUENCE's
    /// number. Derived at load because it needs the raw keys, which per-frame
    /// sampling has already collapsed.
    std::vector<f32> preRollPeaks;
    f32 preRollInit = 0.0f;
};

} // namespace whiteout::flakes::renderer::effects

namespace whiteout::flakes::renderer::model {

// CameraPreset / SequenceInfo are canonical in display.h; using-import them
// here so existing internal code that says
// `whiteout::flakes::renderer::model::CameraPreset` /
// `whiteout::flakes::renderer::model::SequenceInfo` keeps compiling.
using ::whiteout::flakes::CameraPreset;
using ::whiteout::flakes::SequenceInfo;

/// @brief Slot binding for an attachment point: which attachment-id this
///        node represents and the optional child MDX hooked into it.
struct AttachmentConfig {
    i32 attachmentId = 0;
    std::string modelPath;
};

/// @brief PE1 (legacy ParticleEmitter1) emitter — spawns a child MDX
///        whose own emitters drive the particle simulation.
struct PE1EmitterConfig {
    std::string modelPath;
    f32 lifespan = 1.0f;
    f32 scale = 1.0f;
};

/// @brief Static config for one CornFx (CornEmitter) MDX node.
///
/// Mirrors what `CParticleEmitterCornEffects` pulls out of MDLDATA at
/// load time: `.pkb` path, animation visibility guide, initial
/// multipliers, and the `cornEffectsScaling` node-flag bit. Used once at
/// registration; per-frame values flow through `FrameState::cornStates`.
struct CornEmitterInit {
    i32 emitterId = -1;              ///< Index into `model.cornEmitters`.
    std::string pkbPath;             ///< `CornEmitter::path` (`.pkb` / `.pkfx`).
    std::string animVisibilityGuide; ///< Anim-state gate (parsed by emitter).
    f32 defaultLifeSpan = 0.0f;
    f32 defaultEmissionRate = 0.0f;
    f32 defaultSpeed = 0.0f;
    Vector4f defaultColor = {1, 1, 1, 1};
    i32 replaceableId = 0;
    bool cornEffectsScaling = false; ///< Node flag bit 0x40000.
    /// Another game's effect, simulated in its own frame and drawn with that
    /// game's materials (Diablo II Resurrected's `.particles`, Y-up): @ref
    /// simAxes turns the effect's axes into the model's (row vectors), and one
    /// model unit is one sim unit. Unset: Warcraft III's.
    bool hasSimAxes = false;
    Matrix44f simAxes = Matrix44f::identity();
    /// World units per sim unit for such an effect; 0 takes the actor's world
    /// scale (a unit's effects are in its own units).
    f32 simWorldScale = 0.0f;
    /// Fired by its host, not always on (Diablo II Resurrected's timeline
    /// events): it plays from its first frame each time the frame's
    /// `CornFrameState::trigger` moves to a new non-zero count, riding its node
    /// after or, without @ref triggerFollows, staying where it fired.
    bool triggered = false;
    bool triggerFollows = true;
    /// Plays again once all of it has died out: a Diablo II Resurrected effect
    /// opened on its own, whose one-shots would otherwise show once.
    bool replayWhenDone = false;
};

/// @brief One MDX event-object (the prefix-keyed nodes that fire SPN /
///        SPL / UBR / FPT / SND effects on specific animation frames), or one
///        StarCraft II event a `.m3` fires (`Sc2`: @ref name is the event,
///        `Evt_Sound`, and @ref id its option string).
struct EventObjectConfig {
    enum class Kind : u8 { SPN, SPL, UBR, FPT, SND, Sc2, Unknown };

    std::string name;
    Kind kind = Kind::Unknown;
    std::string id; ///< Event id (e.g. "SPLBhfoo"); looked up via @ref FindSpn etc.
    i32 nodeIndex = -1;
    /// Where the event fires when no node carries it, in the model's space: a
    /// StarCraft II key's own matrix, which the game places by.
    Matrix44f placement = Matrix44f::identity();

    Vector3f pivot = {0, 0, 0};
    u32 globalSequenceId = 0xFFFFFFFFu; ///< Sentinel: not a global sequence.
    std::vector<u32> eventTrackTimes;   ///< Sample times in ms when the event fires.

    /// @brief The sequence this config belongs to, or `-1` for "every sequence".
    ///
    /// MDX and M2 events sit on one model-wide track that the active sequence's
    /// window slices, so they leave this at `-1` and behave as they always did.
    /// StarCraft II authors events *inside* a sub-track container, and every
    /// sequence's tracks restart at 0 — so without this an Attack container's
    /// footstep fires while the model is walking, because both windows begin at
    /// the same millisecond.
    i32 sequenceIndex = -1;
};

// Canonical filter mode + helpers + material flags + bone billboard flags
// live in enums.h. Re-export under this nested namespace so existing
// internal code that writes `whiteout::flakes::renderer::model::FILTER_BLEND`
// or `model::MapFilterMode(...)` keeps compiling.
using ::whiteout::flakes::FILTER_ADD_ALPHA;
using ::whiteout::flakes::FILTER_ADDITIVE;
using ::whiteout::flakes::FILTER_BLEND;
using ::whiteout::flakes::FILTER_MODULATE;
using ::whiteout::flakes::FILTER_MODULATE_2X;
using ::whiteout::flakes::FILTER_NONE;
using ::whiteout::flakes::FILTER_TRANSPARENT;
using ::whiteout::flakes::FilterMode;
using ::whiteout::flakes::MapFilterMode;
using ::whiteout::flakes::MapPE2BlendMode;

using ::whiteout::flakes::MAT_AMBIENT_OCCLUSION;
using ::whiteout::flakes::MAT_BACK_FACES_FOR_SHADOWS;
using ::whiteout::flakes::MAT_CONSTANT_COLOR;
using ::whiteout::flakes::MAT_NO_DEPTH_SET;
using ::whiteout::flakes::MAT_NO_DEPTH_TEST;
using ::whiteout::flakes::MAT_TWO_SIDED;
using ::whiteout::flakes::MAT_UNFOGGED;
using ::whiteout::flakes::MAT_UNSHADED;
using ::whiteout::flakes::MaterialFlags;

/// @brief What one attribute in a @ref MeshBuffer means.
///
/// Maps to a shader semantic name, not to a slot: the renderer pairs
/// `{semantic, semanticIndex}` with the element names its input layouts
/// use ("POSITION", "NORMAL", "TEXCOORD0", …).
enum class VertexSemantic : u8 {
    Position,
    Normal,
    Tangent,
    TexCoord,
    Color,
    BoneIndices,
    BoneWeights,
};

/// @brief How a value was written into an attribute's bytes, where its format
///        alone does not say: what a live write packs a record with
///        (`RenderService::SetGeosetGeometry`). The upload never reads it.
enum class VertexEncoding : u8 {
    /// The format's own meaning. A live write packs a float format of it and
    /// refuses any other.
    Format,
    /// `.m3`'s basis vector: UNORM8 of `v * 0.5 + 0.5` per axis. A normal's
    /// fourth byte is the tangent's handedness, a tangent's 255.
    M3Unit,
    /// `.m3`'s UV at the stock region pair: an i16 pair of `uv * 2048`.
    M3Uv,
};

/// @brief One attribute inside a @ref MeshBuffer's interleaved record.
struct VertexAttribute {
    VertexSemantic semantic = VertexSemantic::Position;
    u8 semanticIndex = 0;
    gfx::Format format = gfx::Format::Unknown;
    u16 offset = 0; ///< Byte offset within one vertex record.
    VertexEncoding encoding = VertexEncoding::Format;
};

/// @brief Vertex data an adapter hands over already GPU-ready.
///
/// The second shape geometry can reach the renderer in. `.m2` and `.m3`
/// both store a single interleaved blob that is already a valid vertex
/// buffer; decoding it into parallel arrays only to re-interleave it into
/// a different layout loses every attribute the target layout has no slot
/// for. So: `attributes` *describes* `data` and the renderer uploads it
/// verbatim, never decoding it.
///
/// Empty means "use the parallel-array path", which is every MDX mesh.
struct MeshBuffer {
    std::vector<u8> data;
    u32 stride = 0;
    std::vector<VertexAttribute> attributes;

    bool Valid() const {
        return stride != 0 && !attributes.empty() && !data.empty() &&
               data.size() % stride == 0;
    }
    u32 VertexCount() const {
        return stride ? static_cast<u32>(data.size() / stride) : 0;
    }
};

/// @brief One geoset of mesh data — vertex streams + index buffer.
///
/// Each MDX geoset becomes one `MeshData`; multiple LODs of the same
/// geoset all share `geosetId` and differ by `lod`. The `tangents` field
/// is `Vector4f` so the bitangent sign rides along in `w`.
struct MeshData {
    i32 geosetId;
    i32 materialId;

    u32 lod = 0; ///< LOD index (0 = highest detail).
    std::vector<Vector3f> positions;
    std::vector<Vector3f> normals;
    std::vector<Vector2f> uvs;
    std::vector<Vector2f> uvs1;     ///< Optional second UV channel (HD models).
    std::vector<Vector4f> tangents; ///< xyz = tangent, w = bitangent sign.
    std::vector<u32> indices;

    /// @brief Additional standalone UV sets, beyond the two `uvs`/`uvs1`
    ///        channels the interleaved WC3 vertex bakes in. Requested via
    ///        @ref VertexNeeds::uvSets; empty for every WC3 model, which
    ///        needs no standalone stream at all.
    ///
    ///        Additive, not a replacement: `positions`/`normals`/`uvs` still
    ///        feed the interleaved base buffer exactly as before.
    std::array<std::vector<Vector2f>, 5> uvSets;
    /// @brief Optional standalone per-vertex colour stream (BGRA8), for
    ///        formats whose colours are not folded into the base vertex.
    std::vector<u32> colors;

    /// @brief Already-interleaved, already-GPU-ready vertex data. When
    ///        valid it replaces the arrays above as the *upload* source.
    ///
    /// `positions` stays populated alongside it and is not redundant: it is
    /// the CPU-side copy, and two things read it that never touch the GPU
    /// buffer — @ref IModelSource::GetBounds's union-over-positions default,
    /// and the per-geoset sort centroid. Both adapters that fill `baked`
    /// already decode positions anyway, so it costs nothing; recovering them
    /// out of the blob instead would be the renderer decoding a buffer it
    /// just promised not to decode.
    MeshBuffer baked;

    /// @brief A second stream stepping once per instance: the mesh is drawn
    ///        instanced, `instances.VertexCount()` times. Invalid for every
    ///        other mesh.
    MeshBuffer instances;

    /// @brief A solver or a host rewrites this geoset's records, so the
    ///        renderer must keep the upload bytes to patch.
    ///
    /// Costs one retained CPU copy of the vertex stream per marked geoset and
    /// nothing at all for the rest, which is why it is opt-in rather than
    /// inferred: Diablo III's cloth sets it on the sub-objects that carry a
    /// `ClothStructure`, the editor's cloth on its geosets, and Edit Mode on
    /// every baked `.m3` region its live write patches.
    bool deformable = false;
};

/// @brief Sentinel layer-textureId meaning "synthesize the team-colour
///        texture at runtime" — used by the HD pipeline so adapters
///        don't have to ship a per-team .blp.
inline constexpr i32 kHdTeamColorActive = -2;

/// @brief Tightly-packed CPU-side texture data ready for GPU upload.
///
/// `sharedKey` is the renderer's content-addressed cache key — adapters
/// set it (e.g. to the source path or hash) so the same texture
/// referenced from multiple models uploads only once.
struct TextureData {
    i32 textureId;
    i32 replaceableId;

    std::vector<u8> pixels;
    gfx::Format format = gfx::Format::R8G8B8A8_UNORM;
    i32 width, height;
    i32 mipLevels = 1;
    u32 wrapFlags = 0x3; ///< Bit0 = repeat-U, Bit1 = repeat-V.
    /// @brief Decode this file into a cubemap. StarCraft II's environment
    ///        layer is the only user; see AssetManager's kTextureCubeSubKind
    ///        for why the request has to travel with the reference.
    bool cubeMap = false;
    /// @brief This texture holds linear data (a normal map), so it must not be
    ///        sampled through an sRGB view. Set by sources that know the
    ///        material slot a texture is bound to; left false by the ones that
    ///        do not, which leaves the filename guess in charge. See
    ///        AssetManager's kTextureLinearSubKind.
    bool linearData = false;
    /// @brief For a `replaceableId` from 11 up, which a file answers.
    io::ReplaceableUse replaceable;

    std::string sharedKey;
};

/// @brief One blend-stage of a material.
///
/// SD models use only `textureId` + `alpha` + `filterMode`; HD models
/// add the PBR slots (`normalMapId`, `ormMapId`, `emissiveMapId`,
/// `teamColorMapId`) plus fresnel coefficients and per-layer emissive gain.
struct MaterialLayerData {
    i32 filterMode; ///< @ref FilterMode.
    i32 textureId;
    f32 alpha;
    i32 flags;                   ///< @ref MaterialFlags.
    i32 textureAnimationId = -1; ///< `-1` if none.

    i32 coordId = 0;  ///< Which UV channel to sample (0 or 1).
    i32 shaderId = 0; ///< HD shader-permutation selector.

    i32 normalMapId = -1;
    i32 ormMapId = -1;
    i32 emissiveMapId = -1;
    i32 teamColorMapId = -1; ///< Or @ref kHdTeamColorActive for synth.

    f32 emissiveGain = 0.0f; ///< Multiplier on the emissive contribution.
    f32 fresnelOpacity = 0.0f;
    f32 fresnelTeamColor = 0.0f;
    Vector3f fresnelColor = {0.0f, 0.0f, 0.0f};
};

/// @brief A material is an ordered list of `MaterialLayerData` blended
///        top-down; `priorityPlane` + `sortOrder` resolve transparent
///        draw ordering between materials.
struct MaterialData {
    i32 materialId;
    std::vector<MaterialLayerData> layers;
    i32 priorityPlane;
    i32 sortOrder;
};

using ::whiteout::flakes::BONE_BILLBOARD_CAMERA_ANCHORED;
using ::whiteout::flakes::BONE_BILLBOARD_FULL;
using ::whiteout::flakes::BONE_BILLBOARD_LOCK_X;
using ::whiteout::flakes::BONE_BILLBOARD_LOCK_Y;
using ::whiteout::flakes::BONE_BILLBOARD_LOCK_Z;
using ::whiteout::flakes::BONE_BILLBOARD_NONE;
using ::whiteout::flakes::BoneBillboardFlag;

/// @brief Skeleton at bind pose.
///
/// `inverseBindMatrices` are the per-node bone-space-to-mesh-space
/// transforms used by the GPU skinning shader. `billboardFlags` is one
/// bitmask per node — see @ref BoneBillboardFlag.
struct SkeletonData {
    i32 nodeCount;
    std::vector<Matrix44f> inverseBindMatrices;
    std::vector<u32> billboardFlags;
    std::vector<Vector3f> nodePivots;
    std::vector<i32> nodeParents;
    /// @brief Each node's name, as a face rig binds it (`ActorView::FindNode`).
    ///        Empty where a format has none.
    std::vector<std::string> nodeNames;
    /// @brief `.mdx` only: each node's bind frame (`BPOS`), local to model,
    ///        row vectors. Empty for a model without one.
    std::vector<Matrix44f> nodeBinds;
    /// @brief The face rig the model names itself, as stored: `.mdx`'s first
    ///        `FAFX` entry. Empty where it names none.
    std::string faceRig;
};

/// @brief Up-to-4-bone skinning influence for one vertex.
///
/// `boneIdx[i]` indexes into the skeleton, `weight[i]` is in `[0,1]`.
/// Unused slots have weight 0; weights are pre-normalised by the loader.
struct VertexInfluence {
    i32 boneIdx[4] = {0, 0, 0, 0};
    f32 weight[4] = {0, 0, 0, 0};
};

/// @brief MDX "vertex group" record — averages a set of bones into a
///        single virtual slot.
struct GroupAverageRecord {
    i32 pseudoSlot;
    std::vector<i32> nodeIndices;
};

/// @brief Skinning data for one geoset.
struct SkinWeightData {
    i32 geosetId;
    /// @brief Per-vertex influences, when the source hands them over decoded.
    ///
    /// Left empty by a format that already carries `BoneWeights` /
    /// `BoneIndices` inside its baked vertex blob — see
    /// @ref paletteLocalVertexIndices. The loader builds the separate
    /// `BoneVertex` stream only when this is populated.
    std::vector<VertexInfluence> influences;
    std::vector<GroupAverageRecord> groupAverages;
    /// Bones-this-geoset-actually-touches subset (matrix-palette index ⇒
    /// global node index); enables a smaller per-geoset bone palette.
    std::vector<i32> subsetNodeIndices;

    /// @brief The vertex stream's bone indices are already palette-local
    ///        slots into @ref subsetNodeIndices, and must not be rewritten.
    ///
    /// `.m3` stores a vertex's bone as an index into its region's window of
    /// `MODL.boneLookup`, which is precisely a per-geoset palette — the format
    /// ships pre-coalesced for exactly this. Such a geoset has to stay on the
    /// per-geoset palette path: the per-actor path re-addresses every index to
    /// a global node slot, and with the indices living in a blob nobody
    /// decodes, that rewrite cannot happen and the vertices would read another
    /// region's bones.
    bool paletteLocalVertexIndices = false;

    /// @brief `influences[].boneIdx` are already GLOBAL node indices, so the
    ///        per-actor path must leave them alone.
    ///
    /// The third case, and the one that has no `subsetNodeIndices` at all:
    /// `.acr`/`.app` addresses the whole skeleton from every sub-object, so a
    /// D3 influence names a node directly and the Path A palette slot for a
    /// node IS its node index. Without this the rewrite finds every index
    /// out of range of an empty subset and points the whole mesh at node 0 —
    /// which draws a complete, correctly-textured model that simply never
    /// deforms, so nothing downstream reports a problem.
    bool globalVertexIndices = false;
};

/// @brief Shape encoding of @ref CollisionShapeData::type, mirroring MDX's
///        CLID chunk (`whiteout::mdx::CollisionShape::ShapeType`).
enum class CollisionShapeType : i32 {
    Box = 0,      ///< vertices[0/1] are two opposite corners.
    Plane = 1,    ///< vertices[0/1] are two opposite corners of a quad.
    Sphere = 2,   ///< vertices[0] is the centre, `radius` the radius.
    Cylinder = 3, ///< vertices[0/1] are the end-cap centres, `radius` the radius.
    /// `hullPoints` + `hullEdges`; `vertices`/`radius` unused. Not an MDX kind —
    /// StarCraft II's rigid bodies are convex hulls almost exclusively, and the
    /// bounding box of one is not a picture of what the solver collides with.
    Hull = 4,
    /// `vertices[0/1]` are the two **cap centres** and `radius` the radius, so
    /// the shape reaches `radius` past each of them. Also not an MDX kind, and
    /// deliberately not folded into @ref Cylinder: both `.phys` and `PHSH`
    /// author far more capsules than anything else, and a flat-capped tube
    /// drawn over one hides a radius of reach at either end — the exact margin
    /// that decides whether a collider covers the limb it drives.
    Capsule = 5,
};

/// @brief Per-actor collision primitive (used for ground-clamp /
///        attack-event hit-tests on the engine side; visualised as
///        wireframes when @ref DisplayFlags::showCollisions is on).
///
/// Vertices are in the space that the shape's node matrix
/// (@ref FrameState::collisionTransforms) maps to model space — i.e. the pivot
/// is already folded in, so consumers transform them directly. Sources are
/// responsible for normalising to that: MDX authors Box/Plane/Cylinder corners
/// *relative* to the pivot but a Sphere's centre in model space, and
/// MdxModelAdapter reconciles the two on load.
/// @brief How a shape's owning rigid body is driven, for @ref
///        CollisionShapeData::bodyKind.
///
/// `None` is a plain collision primitive with no body behind it — every MDX
/// CLID shape — and is what the *Collision Markers* overlay draws. The other
/// three belong to a physics rig and get their own overlay, one toggle and
/// colour per kind, because "which of these is the solver allowed to move" is
/// the first question asked of a rig that misbehaves.
enum class CollisionBodyKind : i32 {
    None = 0,      ///< Not a physics body.
    Static = 1,    ///< Never moves. No `.phys` version encodes one.
    Kinematic = 2, ///< Animation-driven; the solver reads it but never writes it.
    Dynamic = 3,   ///< Simulated, and written back over the animation.
};

struct CollisionShapeData {
    i32 type; ///< @ref CollisionShapeType.
    Vector3f vertices[2];
    f32 radius;
    Vector3f pivot = {0, 0, 0}; ///< Node pivot, informational — already applied.
    i32 bodyKind = 0;           ///< @ref CollisionBodyKind, as authored.
    /// @brief Which rigid body owns this shape — an index into
    ///        @ref FrameState::physicsBodyDynamic, or -1 for none.
    ///
    /// @ref bodyKind is what the file says at rest, and for StarCraft II that is
    /// only the opening frame: a body's type is a channel. The shape list is
    /// per-template and built once, so the *current* type has to be looked up
    /// per frame, and this is the key it is looked up by.
    i32 bodyIndex = -1;
    /// @name Convex hull (@ref CollisionShapeType::Hull only)
    /// Vertices, and index pairs into them, in the same space as @ref vertices.
    /// @{
    std::vector<Vector3f> hullPoints;
    std::vector<u16> hullEdges;
    /// @}
};

/// @brief One `PHCC` capsule a cloth collides against.
///
/// A **tapered** capsule along its own local +X — two end radii and a full
/// length — which is not a shape @ref CollisionShapeType::Capsule can carry,
/// and not a rigid body either: a cloth collider belongs to no `PHRB` and never
/// appears in the physics overlay. It is also the first thing to look at when a
/// cape passes through a shoulder, so it gets drawn.
struct ClothColliderData {
    i32 node = -1;   ///< Palette node it rides; -1 = model space.
    /// The collider's frame in that node's space, composed from the rotation
    /// and position the solver holds rather than from the authored matrix —
    /// the two differ by a scale the client re-applies, and the solver's is the
    /// one being drawn.
    Matrix44f local = Matrix44f::identity();
    f32 radius0 = 0.0f; ///< At the -X end.
    f32 radius1 = 0.0f; ///< At the +X end, which is why it is not a capsule.
    f32 length = 0.0f;  ///< Between the two end centres, in full.
};

/// @brief One cloth's debug wireframe: the particles, what holds them together,
///        and what they hang off.
///
/// Needs no per-frame channel of its own. A cloth's particles are appended to
/// the skinning palette after the real skeleton and each one carries a full
/// output frame (`sc2_cloth.h`), so a particle's live position is its node's
/// origin and the overlay reads it out of the same array the shader does.
struct ClothOverlayData {
    /// Palette node per particle, in the solver's particle order.
    std::vector<i32> particleNodes;
    /// Index pairs into @ref particleNodes, one per distance constraint. This
    /// is the picture: a cloth with its edges drawn shows where it is stretched
    /// and where it has collapsed, neither of which the skinned mesh admits to.
    std::vector<u16> links;
    /// Particles `[0, pinnedCount)` are pinned. The build reorders them first,
    /// and they are the ones the animation drives rather than the simulation —
    /// a cloth that hangs off the wrong ones is the common authoring failure.
    u32 pinnedCount = 0;
    std::vector<ClothColliderData> colliders;
    /// Index into @ref FrameState::clothActive, or -1 when the cloth is always
    /// on. A cloth whose channel is off is not stepped at all, which from the
    /// outside is indistinguishable from one that failed to build.
    i32 activeIndex = -1;
};

/// @brief What WoW 12.1's transparent sort reads off a particle emitter
///        (M2_FLAGS_RE.md §3.3). Only the `.m2` adapter sets it.
struct M2ParticleSort {
    bool valid = false;
    /// The emitter's position plus its bone's translation, world space. The
    /// client leaves the bone's rotation out.
    Vector3f point{0, 0, 0};
    u8 gxBlend = 0; ///< the blend as the client stores it, `s_gxBlend[blendingType]`
    bool additive = false;
};

/// @brief Per-frame evaluation output for one actor.
///
/// Returned by `IAnimationSource::Evaluate()`; the renderer applies it
/// to the actor's GPU state before the next draw.
struct FrameState {
    /// Bone palette uploaded to the skinning shader (one matrix per node).
    std::vector<Matrix44f> boneWorldMatrices;
    /// @brief Where the primary clip really stands, when that is the source's
    ///        to say: Diablo III plays a picked permutation per lap at a drawn
    ///        speed, so neither its frame nor its length is the host's window.
    ///        `variant` -1: the window is the whole truth.
    struct SourceCursor {
        i32 variant = -1;
        i32 sequence = -1;
        i32 lap = 0;
        i32 localMs = 0;
        i32 lengthMs = 0;
    };
    SourceCursor sourceCursor;
    /// When not empty, the palette the skinning shader gets instead, one entry
    /// per node, while `boneWorldMatrices` keeps the pose everything else reads.
    /// World of Warcraft's bone wind packs sway parameters into its non-root
    /// slots this way.
    std::vector<Matrix44f> paletteOverride;
    /// Optional per-geoset post-multiply (rarely non-identity outside
    /// billboarded geosets).
    std::vector<Matrix44f> geosetTransforms;
    /// Per-geoset opacity (KGAO track sample); used to gate full-geoset fades.
    std::vector<f32> geosetAlphas;
    /// Per-geoset "this submesh is not part of the model right now" — a
    /// character's unchosen hairstyles, the hand a glove replaces.
    ///
    /// Not the same thing as `geosetAlphas[i] == 0`, and it cannot be expressed
    /// as one: an additive batch draws at zero model alpha on purpose (it is
    /// premultiplied, and the client fades a model without dropping the light it
    /// adds), so an eye-glow geoset "hidden" by alpha stays on screen. The
    /// client's own `SetGeometryVisible` takes the submesh out of the draw list
    /// instead, which is what this is.
    std::vector<u8> geosetHidden;
    /// Per-geoset sort point in model space, for a format whose transparents
    /// sort by a bone rather than by the geometry (`.m3`: the region's root
    /// bone). Empty: every geoset sorts by its centroid.
    std::vector<Vector3f> geosetSortPoints;
    /// Per node: the clip poses this one itself, and a simulation that would swing it
    /// leaves it alone. Empty for none.
    std::vector<u8> heldNodes;
    /// Per-geoset RGB tint (KGAC); applied multiplicatively in the PS.
    std::vector<Vector3f> geosetColors;

    /// Per-geoset Diablo III dye row (0 undyed, 2..22 a `dye_ramp` row; 1 —
    /// hidden — never reaches here: it resolves to the naked look upstream).
    /// Empty for every other format and for an undyed D3 model.
    std::vector<i32> geosetDyes;

    /// @brief Per-PE2-emitter sampled state (one entry per emitter that
    ///        contributes this frame).
    struct ParticleFrameState {
        i32 emitterId;
        Matrix44f transform;
        f32 emissionRate, speed, variation, coneAngle;
        f32 gravity, width, length, visibility;
        bool squirting;

        // ---- `.m2` additions ----
        //
        // Defaulted so the MDX adapter is untouched and its emitters keep their
        // existing meaning. `coneAngle` carries the vertical range and
        // `width`/`length` the two area floats, which is the client's own reuse
        // rather than an economy taken here.

        /// Vector gravity. M2 animates a direction, not just a magnitude; the
        /// MDX path leaves this zero and keeps using the scalar `gravity`.
        Vector3f gravityVector{0, 0, 0};
        bool hasGravityVector = false;

        /// Animated lifespan. Re-read every frame for every live particle under
        /// the WoW dialect, so a keyframe resizes particles already in flight.
        f32 lifeSpan = 0.0f;
        /// Azimuth range, animated separately from the polar range.
        f32 horizontalRange = 0.0f;
        /// Velocity aims from (0,0,zSource) once above 0.001.
        f32 zSource = 0.0f;
        /// Model alpha. Multiplies particle alpha rather than gating emission.
        f32 modelAlpha = 1.0f;
        /// The `enabledIn` track. Drives emission; distinct from `visibility`,
        /// which decides whether the emitter is simulated at all.
        bool enabled = true;
        /// Emitter position in world space, for path-interpolated spawning and
        /// inherited emitter velocity.
        Vector3f worldPosition{0, 0, 0};
        /// Renderer units per model unit for this actor (`Actor::worldScale`,
        /// 100 for WoW). Particle sizes and forces are authored in model units
        /// while the emitter draws in renderer ones. MDX leaves it 1.
        f32 unitScale = 1.0f;
        /// This emitter spawns off a SOURCE model's skeleton (@ref BoneSpawn)
        /// rather than in an area on its own bone.
        bool boneGenerator = false;
        /// WoW global 0x100: the source follows the model to the nearest M2
        /// ancestor it is attached under, where without it only the direct
        /// parent can be one (M2_FLAGS_RE.md §3.6).
        bool boneSourceRelinks = false;
        /// This emitter's particles are models, not quads, so it lives in the
        /// service's ChildModel id space rather than the Billboard one.
        bool modelParticle = false;
        M2ParticleSort m2Sort;

        /// @brief The StarCraft II block — everything a `PAR_` animates.
        ///
        /// The WC3-family scalars above stay at their defaults for an SC2
        /// emitter: its stages read this instead. Sampled unconditionally
        /// because sampling is cheap and every gate that could skip a channel
        /// lives in PREP, where it can be tested against a golden.
        struct Sc2ParticleFrame {
            f32 speed = 0, speedRandom = 0;
            f32 yawDeg = 0, pitchDeg = 0; ///< DEGREES; converted at use.
            f32 horizontal = 0, vertical = 0;
            f32 lifetime = 1, lifetimeRandom = 1;
            Vector3f size3{0, 0, 0}, sizeRandom3{0, 0, 0};
            /// RADIANS end to end — no conversion exists anywhere in the
            /// pipeline, and the "degrees" reading is what made rotation keys
            /// spin 57× too fast.
            Vector3f rotation3{0, 0, 0}, rotationRandom3{0, 0, 0};
            /// start / mid / end, kept PACKED because the lifetime lerp between
            /// them is integer in the shipped code (RE §5.8) — unpacking to
            /// floats here would round it somewhere else.
            u32 colorBGRA[3] = {}, colorRandomBGRA[3] = {};
            Vector3f shapeOuter{0, 0, 0}, shapeInner{0, 0, 0};
            f32 outerRadius = 0, innerRadius = 0;
            /// `particleVelocity`, sampled only when inheriting.
            f32 parentVelocityScale = 0;
            f32 overlayAmp[9] = {}, overlayFreq[9] = {}, overlayPhase = 0;
            f32 trailEmissionRate = 0;
            f32 splineLower = 0, splineUpper = 1;
            /// A screen-space emitter's composite (bits 29/30): its alpha
            /// threshold out of 255, and bit 30's texture offset, angles
            /// (radians) and tiling.
            f32 alphaThreshold = 0;
            Vector2f screenUvOffset{0, 0};
            Vector3f screenUvAngle{0, 0, 0};
            Vector2f screenUvTiling{0, 0};
            /// Shape 6 ONLY; empty otherwise, and an empty vector does not
            /// allocate — which is what makes carrying it here acceptable.
            std::vector<Vector3f> splinePoints;

            /// `PARC` slots 1..n. Empty for the 96% of carriers with no copies.
            struct Slot {
                f32 emissionRate = 0;
                Matrix44f boneWorld;
            };
            std::vector<Slot> slots;

            f32 emissionRate = 0; ///< slot 0's rate; slots 1..n carry their own.
            bool active = true;   ///< emitter node visible and not culled.
        } sc2;
    };
    std::vector<ParticleFrameState> particleStates;

    /// @brief One bone of a WoW bone emitter's spawn table (12.1 `sub_141970E40`,
    ///        M2_FLAGS_RE.md §3.6).
    ///
    /// Built from the emitter's SOURCE model — the one it is attached under,
    /// never its own — by IAnimationSource::BoneSpawnTable, and handed to the
    /// emitter by the actor layer.
    struct BoneSpawn {
        Vector3f pos{0, 0, 0};       ///< The bone's pivot through its matrix and the source's world.
        Vector3f parentPos{0, 0, 0}; ///< Its parent's; equal to @ref pos when it has none.
        Vector3f axisA{1, 0, 0};     ///< The rest-pose scatter axes, both across the bone.
        Vector3f axisB{0, 0, 1};
        bool hasParent = false;
    };

    /// @brief One animation player as StarCraft II's squirt reader walks it.
    ///
    /// Per *model*, not per emitter: `M3Anim_CollectCrossedKeys` walks every
    /// live player of the model's animation state for every squirt track and
    /// resolves the track through that player's own container (RE §16.7), so a
    /// global loop playing above a sequence hides none of the sequence's keys.
    /// Read by the ACTOR layer, never by the emitter.
    struct Sc2AnimPlayer {
        u16 stc = 0;
        /// Unwrapped: the reader wraps a looping player on its TRACK's end,
        /// which only the key table knows.
        i32 timeMs = 0;
        bool loop = false;
        /// What the pre-roll's active-sequence lookup reads (RE §16.33): the
        /// play's sequence and the container's priority, whether a global
        /// loop started it, and whether it is fading out.
        u16 sequence = 0;
        u16 priority = 0;
        bool global = false;
        bool blendingOut = false;
    };
    /// In layer order; empty when nothing plays. Filled only by a model with
    /// `PAR_` emitters.
    std::vector<Sc2AnimPlayer> sc2AnimPlayers;

    /// @brief Per-ribbon sampled state. `slot` is the texture slot
    ///        selected by KRTX tracks (0..3 typically).
    struct RibbonFrameState {
        i32 emitterId;
        Matrix44f transform;
        f32 above, below, alpha;
        Vector3f color;
        f32 visibility;
        i32 slot;
        /// Renderer units per model unit, as on @ref ParticleFrameState. The
        /// simulation runs on positions the transform has already scaled, so
        /// `above`/`below`/`gravity` — authored in model units — need the same
        /// factor. MDX leaves it 1.
        f32 unitScale = 1.0f;
        /// World of Warcraft, per texture: the coordinates' scale, and how far
        /// they scroll a second. At rest when the record names no transform.
        Vector2f uvScale[3] = {{1, 1}, {1, 1}, {1, 1}};
        Vector2f uvScroll[3] = {{0, 0}, {0, 0}, {0, 0}};

        /// @brief StarCraft II sampled block (`RIB_`/`SRIB` tracks). Defaults
        ///        are inert; only the `.m3` source fills it. Two traps carried
        ///        from the RE, restated at the field: `rotation3` is RADIANS
        ///        end-to-end (no conversion exists anywhere for twist), and
        ///        `active == false` stops laying segments while the live trail
        ///        finishes its life.
        struct Sc2 {
            /// World transform of `SRIB.boneIndex`'s node (spline end frame).
            Matrix44f splineNodeTransform = Matrix44f::identity();
            f32 speed = 0;
            f32 yawDeg = 0, pitchDeg = 0; ///< Degrees; converted at use — the
                                          ///< ONLY deg→rad in the pipeline.
            f32 lifetime = 1.0f;
            f32 maxLength = 0;
            Vector3f size3 = {1, 1, 1};
            Vector4f color3[3] = {{1, 1, 1, 1}, {1, 1, 1, 1}, {1, 1, 1, 1}};
            Vector3f rotation3 = {0, 0, 0}; ///< Twist keys, RADIANS.
            f32 velocityBaseFactor = 1.0f, velocityEndFactor = 1.0f;
            f32 splineYawDeg = 0, splinePitchDeg = 0;
            bool active = true;             ///< Gates EMISSION only, never the trail.
            f32 parentVelocityScale = 0;    ///< flags & 0x10 inherit.
            /// The active sequence, whose peaks the spawn pre-roll budgets
            /// from; -1 when nothing plays.
            i32 sequence = -1;
            /// Overlay waves. `waveAmp`/`waveFreq` are the per-frame sampled
            /// amplitude/frequency for yaw/pitch/speed/size/alpha; the head
            /// applies `value += SampleWave(type, freq·overlayTime + phase, amp)`
            /// per channel whose static type (in the config) is nonzero.
            /// `overlayPhase` is the animated `RIB_.overlay` sample; overlayTime
            /// is the emitter clock (the emitter supplies it). The spline arrays
            /// are the SRIB yaw/pitch/velocity variation (RE §3.4).
            f32 waveAmp[5] = {0, 0, 0, 0, 0};
            f32 waveFreq[5] = {0, 0, 0, 0, 0};
            f32 overlayPhase = 0;
            f32 splineWaveAmp[3] = {0, 0, 0};
            f32 splineWaveFreq[3] = {0, 0, 0};
        } sc2;
    };
    std::vector<RibbonFrameState> ribbonStates;

    /// @brief One StarCraft II `FOR_` force field this frame, in file order:
    ///        its record's words and the four channels as the field's own
    ///        update samples them (width, height and length zero while the
    ///        strength is within 1.19e-7 of zero). Read by every SC2 particle
    ///        and ribbon in the scene, not just this model's.
    struct Sc2ForceField {
        u32 type = 0, shape = 0, flags = 0, channels = 0;
        f32 strength = 0, width = 0, height = 0, length = 0;
        /// The field's bone in world space, renderer units.
        Matrix44f transform = Matrix44f::identity();
        /// Renderer units per model unit, as on @ref ParticleFrameState.
        f32 unitScale = 1.0f;
        /// False for a field the runtime never updates (`0x102810C80`): its
        /// strength, or an extent its shape reads, a constant at its null value
        /// with nothing playing a track for it. It keeps its last values.
        bool live = true;
    };
    std::vector<Sc2ForceField> sc2Forces;

    /// Per-collision-shape node transforms, in model space — unlike the
    /// emitter/attachment states these do *not* bake the actor's
    /// worldTransform, so consumers must post-multiply it themselves.
    std::vector<Matrix44f> collisionTransforms;

    /// @brief Per-rigid-body "simulate me this frame", one entry per body in
    ///        file order. Empty for a format whose bodies do not animate it.
    ///
    /// StarCraft II authors a body's type as a *channel*, not a constant: a
    /// hero's collision proxies are animation-driven until a sequence keys them
    /// dynamic and the model goes limp. Only the sampler can read that channel —
    /// it needs the layer stack, and a pose stage sees a finished `FrameState` —
    /// so the source samples it here and the physics stage flips body types from
    /// what it finds.
    ///
    /// Indexed by body, not by bone: a body names its bone and not the reverse,
    /// and two bodies can share one.
    ///
    /// The source writes the *sampled channel*; the physics stage then resolves
    /// it in place, so what a consumer reads after the pose stages have run is
    /// the type each body actually has this frame — inherit chains followed,
    /// static bodies pinned, bodies with no link left alone.
    std::vector<u8> physicsBodyDynamic;

    /// @brief A play has passed an `Evt_Simulate` key: StarCraft II then
    ///        simulates every body @ref physicsBodyDynamic leaves kinematic,
    ///        but those flagged to sit the ragdoll out (`PHRB` 0x100).
    bool physicsSimulate = false;

    /// @brief The StarCraft II scene light a play's `Evt_Light` keys leave:
    ///        the `CLight` id the scene blends to, @ref sc2LightBlend of the
    ///        way from @ref sc2LightFrom (empty: the host's light). Empty
    ///        @ref sc2LightTo: the model sets no light.
    std::string sc2LightFrom;
    std::string sc2LightTo;
    f32 sc2LightBlend = 1.0f;

    /// @brief The screen fade a play's `Evt_Fade` keys leave: a colour over
    ///        the whole view, @p w its opacity (0: none).
    Vector4f screenFade = {0.0f, 0.0f, 0.0f, 0.0f};

    /// @brief Per-cloth "simulate me this frame", one entry per `PHCL` in file
    ///        order. Empty for a format whose cloths do not animate it.
    ///
    /// The same shape as @ref physicsBodyDynamic and for the same reason: only
    /// the source has the layer stack the channel is sampled against. 69 of the
    /// corpus's 392 cloth records key it, and in StarCraft II it gates the whole
    /// write-back — an inactive cloth stops feeding the mesh entirely rather
    /// than simulating into a hidden buffer.
    std::vector<u8> clothActive;

    /// @brief Per-cloth simulated particle positions, model space, in the same
    ///        order as the model's @ref ClothOverlayData list.
    ///
    /// Written by a pose stage whose solver does **not** put its particles on
    /// the palette. StarCraft II's does — a particle there *is* a bone, so the
    /// overlay reads the palette and this stays empty — but Diablo III's cloth
    /// vertices are free vertices the client turns into geometry by rebuilding
    /// the vertex stream, so there is no matrix to read them out of.
    std::vector<std::vector<Vector3f>> clothParticles;

    /// @brief A geoset whose vertices a solver has rebuilt this frame.
    ///
    /// Diablo III delivers cloth by rebuilding the sub-object's whole vertex
    /// stream on the CPU and drawing it **unskinned** — the positions are
    /// already posed, so skinning them again would apply the bones twice. That
    /// is what the renderer does with these: patch position and normal into the
    /// retained upload bytes, and drop the geoset's skinning for the draw.
    ///
    /// The spans point at storage the model source owns and are valid for this
    /// frame only, which is the whole reason this is a span and not a vector —
    /// a cape is a few thousand vertices and copying them twice per frame to
    /// hand them one function further along would be the expensive half of the
    /// feature.
    struct GeosetDeform {
        i32 geoset = -1;
        std::span<const Vector3f> positions;
        std::span<const Vector3f> normals;
    };
    std::vector<GeosetDeform> geosetDeforms;

    /// @brief Per-layer 2D texture-coord transform (offset / tile / rotation).
    struct TexAnimState {
        i32 materialId;
        i32 layerIndex;
        f32 uOff, vOff, uTile, vTile;
        f32 rotation;
    };
    std::vector<TexAnimState> texAnims;

    /// @brief MDX light type. Mirrors `mdx::Light::LightType`; only `Omni` is
    ///        positional — WC3 drives both `Directional` and `Ambient` through
    ///        its directional light path (`CreateLight_1`: omni iff type == 0).
    enum class LightKind : u8 { Directional = 0, Omni = 1, Ambient = 2 };
    /// @brief Per-MDX-light sampled state (KLAC / KLAI / KLBC / KLBI tracks).
    struct LightState {
        LightKind kind = LightKind::Directional;
        Vector3f worldPos = {0, 0, 0};
        Vector3f worldDir = {0, 0, -1};
        /// @brief KLAC colour premultiplied by KLAI intensity, shader-ready.
        Vector3f diffuse = {0, 0, 0};
        /// @brief Specular colour x multiplier, shader-ready. `.m3` lights
        ///        carry their own pair (LITE specularColor/specularMultiplier)
        ///        and SC2's deferred pass tints the highlight with it rather
        ///        than with `diffuse` (deferredlight.fx:220). MDX has no
        ///        equivalent, so WC3 leaves this zero with @ref useSpecular
        ///        false and the highlight is skipped, as it is today.
        Vector3f specular = {0, 0, 0};
        /// @brief The light contributes a specular highlight at all —
        ///        m3::LightFlag::Specular.
        bool useSpecular = false;
        /// @brief What an `.m3` light reaches (`LITE.flags` 0x8, 0x10).
        bool lightsOpaque = true;
        bool lightsTransparent = true;
        /// @brief `LITE.flags` 0x20: @ref diffuse is the intensity alone, for
        ///        the consumer to multiply by the actor's team colour.
        bool teamColored = false;
        /// @brief KLBC ambient colour, clamped 0..1. Only reaches the shader
        ///        through the SD-on-HD compensation term; see BuildLightPalette.
        Vector3f ambientColor = {0, 0, 0};
        f32 dirIntensity = 0.0f;
        f32 ambIntensity = 0.0f;
        /// @brief In model units, times the actor's world scale. An `.m3`
        ///        light's are in world units, its bone's scale in them.
        f32 attenStart = 0.0f;
        f32 attenEnd = 0.0f;
        /// @brief Reforged 3.0 falloff: `exp(-damping d^2) / (1 + linear d +
        ///        quadratic d^2)`. Static values only — SetLightValues never
        ///        evaluates KLQF / KLLF / KLDA, so neither do we. The defaults
        ///        are the ones the game substitutes for a pre-v1600 light.
        f32 quadraticFalloff = 0.0005f;
        f32 linearFalloff = 0.0f;
        f32 damping = 0.00001f;
        /// @brief MDLLIGHT+488 (CGxLight+28). On the main light it scales the
        ///        HD image-based lighting term (PS cb2[28].w).
        f32 shadowIntensity = 0.4f;
        bool shadowCasting = false;
        f32 shadowCastingStart = 0.0f;
        f32 shadowCastingEnd = 0.0f;
        /// @brief The light's node is named `Key_ShadowCast`: it takes a
        ///        point-shadow slot ahead of every other caster.
        bool shadowPriority = false;
        bool enabled = true;
        /// @brief `LITE.flags` 0x1: it casts shadows.
        bool castsShadow = false;
        /// @brief `LITE.flags` 0x4: the scene's AO darkens this light too.
        bool takesAo = false;
        /// @brief A spot's cone, as the cosines of its half angles along
        ///        @ref worldDir: full at @ref coneCosHot, out at
        ///        @ref coneCosFall. A fall below -1 is no cone (an omni).
        f32 coneCosHot = 1.0f;
        f32 coneCosFall = -2.0f;
    };
    std::vector<LightState> lights;

    /// @brief One of the source's cameras as the frame poses it, for a source
    ///        whose cameras ride its bones: one per `GetCameraPresets` entry,
    ///        in order. World space, lengths included.
    struct CameraPose {
        Vector3f eye = {0, 0, 0};
        Vector3f forward = {0, 1, 0};
        f32 roll = 0.0f; ///< As `CameraPreset::staticRoll`.
        /// Radians, across the view's height or its width; 0 is unstated.
        f32 fov = 0.0f;
        bool fovIsVertical = false;
        f32 zNear = 1.0f;
        f32 zFar = 10000.0f;
        CameraFocus focus;
    };
    std::vector<CameraPose> cameras;

    /// @brief One `.m3` projector (`PROJ`) that could draw: its box, which the
    ///        renderer lays on the ground and on the models in it as a splat in
    ///        the projector's material.
    ///
    /// The source states it on or off; the actor layer spawns, holds and fades
    /// its splats from that (`sc2_projector_life.h`), so on an actor's
    /// `activeProjectors` @ref alpha is the drawn one.
    struct ProjectorState {
        i32 projector = 0;                           ///< PROJ index
        Matrix44f transform = Matrix44f::identity(); ///< Box space to renderer space
        Vector3f boxMin = {-0.5f, -0.5f, -0.5f};     ///< boxOffset XLeft, YFront, ZBottom
        Vector3f boxMax = {0.5f, 0.5f, 0.5f};        ///< XRight, YBack, ZTop
        f32 alpha = 1.0f;       ///< alphaMid, the held alpha
        f32 attenuation = 0.0f; ///< PROJ attenuationDistance; below 0.001 no depth fade
        u32 layer = 0;          ///< Splat layer: 11 draws first, then 0 to 10, then 12
        bool terrainBake = false; ///< An STBM, which draws below every other splat
        bool on = true;           ///< `active` this frame
        bool isStatic = false;    ///< Flag 0x1: laid once, not carried by its bone
        f32 alphaInit = 0.0f;     ///< The alpha a splat spawns at
        f32 alphaEnd = 0.0f;      ///< The alpha a splat fades out to
        /// Seconds to fade in and out, each plus a random share of its "To".
        f32 attack = 0.0f, attackRandom = 0.0f, decay = 0.0f, decayRandom = 0.0f;
    };
    std::vector<ProjectorState> projectors;

    /// @brief Every `CMS_` section's multiplier this frame, clamped to [0,1]:
    ///        composite 0's sections first, then composite 1's, and so on.
    ///        An emitter drawing a composite scales each row's alpha by its
    ///        section's (a geoset's rides `geosetAlphas`).
    std::vector<f32> compositeWeights;

    /// @brief Every `VOL_` record's density this frame, in record order.
    std::vector<f32> volumeDensities;

    /// @brief Every `DIS_` record's strength this frame, in record order.
    std::vector<f32> displaceStrengths;

    /// @brief Every `REF_` record's animated values this frame, in record
    ///        order (4.8 `sub_1028CCDC0` samples the same five).
    struct ReflectionState {
        f32 strength = 1.0f;     ///< reflectionStrength
        f32 displacement = 0.0f; ///< displacementStrength
        f32 offset = 0.0f;       ///< reflectionOffset, game units
        f32 blurAngle = 0.0f;    ///< Degrees
        f32 blurDistance = 0.0f; ///< Tap spacing, texels
    };
    std::vector<ReflectionState> reflections;

    /// @brief Every `VON_` record's animated values this frame, in record
    ///        order. `scroll` is the scroll rate times the global clock in
    ///        seconds: the game scrolls the noise by game time.
    struct VolumeNoiseState {
        f32 density = 0.0f;
        f32 nearPlane = 0.0f;
        f32 falloff = 0.0f;
        Vector3f scroll = {0, 0, 0};
        Vector3f position = {0, 0, 0};
        Vector3f scale = {1, 1, 1};
        Vector3f rotation = {0, 0, 0}; ///< Radians, about x, then y, then z
    };
    std::vector<VolumeNoiseState> volumeNoises;

    /// @brief One `LFLR` lens flare this frame: a visible region whose
    ///        material is a lens flare, at the region's centre. The renderer
    ///        lays the record's sprites out from where it projects.
    struct LensFlareState {
        u32 record = 0;     ///< Index into the model's lens-flare records
        Vector3f position{0, 0, 0}; ///< World space
        f32 intensity = 1.0f;
        f32 hdr = 1.0f;
        f32 size = 1.0f;
        Vector4f color{1.0f, 1.0f, 1.0f, 1.0f}; ///< 0-1 RGBA
    };
    std::vector<LensFlareState> lensFlares;

    /// @brief Pre-baked 2x4 texture-coord matrix for fast per-vertex apply
    ///        (row0/row1 of the 3x3 affine matrix, stored as `vec4` so
    ///        the shader can mad it).
    struct TexAnimMatrix {
        i32 textureAnimId;
        f32 row0[4];
        f32 row1[4];
    };
    std::vector<TexAnimMatrix> texAnimMatrices;

    /// @brief One `.m3` layer's sampled `mapAlpha`, keyed by the id its UV
    ///        transform uses (`io::M3UvTransformId`).
    ///
    /// Emitted only for a layer a track drives; any other layer keeps the rest
    /// its surface table resolved at load. The geoset fades of a converted
    /// Warcraft III model ride exactly this channel.
    struct LayerMapAlpha {
        i32 layerId;
        f32 alpha;
    };
    std::vector<LayerMapAlpha> layerMapAlphas;

    /// @brief One `.m3` layer's colour constants, keyed like
    ///        @ref layerMapAlphas: the LAYR colour (RGBA, 0..1), rgbMultiply
    ///        and rgbAdd, each sampled where a track drives it and at its rest
    ///        where none does.
    ///
    /// Emitted only for a layer a track drives one of the three on.
    struct LayerColor {
        i32 layerId;
        f32 color[4];
        f32 multiply;
        f32 add;
    };
    std::vector<LayerColor> layerColors;

    /// @brief Per-(material, layer) alpha override sampled from KMTA.
    struct LayerAlphaState {
        i32 materialId;
        i32 layerIndex;
        f32 alpha;
    };
    std::vector<LayerAlphaState> layerAlphas;

    /// @brief Slot a `LayerTextureIdState` overrides (diffuse for SD,
    ///        the four HD slots otherwise).
    enum class LayerTexSlot : u8 {
        Diffuse = 0,
        Normal = 1,
        ORM = 2,
        Emissive = 3,
        TeamColor = 4,
    };
    /// @brief Per-(material, layer, slot) texture-ID swap sampled from KMTF.
    struct LayerTextureIdState {
        i32 materialId;
        i32 layerIndex;
        LayerTexSlot slot = LayerTexSlot::Diffuse;
        i32 textureId;
    };
    std::vector<LayerTextureIdState> layerTextureIds;

    /// @brief Per-(material, layer) fresnel-coefficient overrides sampled
    ///        from KFC3 / KFCA / KFTC / KMTE tracks.
    struct LayerFresnelState {
        i32 materialId;
        i32 layerIndex;
        Vector3f fresnelColor;
        f32 fresnelOpacity;
        f32 fresnelTeamColor;
        f32 emissiveGain;
    };
    std::vector<LayerFresnelState> layerFresnels;

    /// @brief Per-attachment-slot transform + visibility (so the engine
    ///        can place child models / particle effects at the slot's
    ///        animated pose).
    struct AttachmentFrameState {
        i32 attachmentIndex;
        Matrix44f transform;
        f32 visibility;
    };
    std::vector<AttachmentFrameState> attachmentStates;

    /// @brief Per-PE1-emitter sampled state.
    struct PE1FrameState {
        i32 emitterId;
        Matrix44f transform;
        f32 emissionRate, speed, latitude, longitude;
        f32 gravity, visibility;
        /// KPEL, in seconds: what live particles die at. Negative, as a host
        /// that sets none leaves it: the emitter's own.
        f32 lifespan = -1.0f;
    };
    std::vector<PE1FrameState> pe1States;

    /// @brief Per-CornFx-emitter sampled state.
    ///
    /// Sampled by `MdxModelAdapter::Evaluate` from CornEmitter tracks
    /// (KPPL → `lifeSpanMul`, KPPE → `emissionRateMul`, KPPS → `speedMul`,
    /// KPPC → `color.xyz`, KPPA → `color.w`). The renderer's
    /// `ApplyCornFrameStates` pushes these into the matching
    /// `CornEffectsEmitter`.
    struct CornFrameState {
        i32 emitterId = 0;
        Matrix44f transform = Matrix44f::identity();
        f32 scale = 1.0f;              ///< Engine `m_scale` (avg of row magnitudes pre-strip).
        f32 lifeSpanMul = 1.0f;        ///< KPPL track / static lifeSpan.
        f32 emissionRateMul = 1.0f;    ///< KPPE track / static emissionRate.
        f32 speedMul = 1.0f;           ///< KPPS track / static speed.
        Vector4f color = {1, 1, 1, 1}; ///< .xyz = KPPC, .w = KPPA.
        f32 visibility = 1.0f;         ///< `gateByBoneAncestors(node)`: 0/1 bone-chain gate.
        /// Attributes the host's game sends the effect, by the effect's name
        /// for them: Diablo II Resurrected's `MonsterState`, the unit's mode
        /// (an int, its bits in .x).
        std::vector<std::pair<std::string, Vector4f>> attributes;
        /// A triggered emitter's count of the events that fired it; see
        /// CornEmitterInit::triggered.
        u32 trigger = 0;
    };
    std::vector<CornFrameState> cornStates;

    /// @brief Per-surface animated material values.
    ///
    /// The animated twin of whatever the actor's `ISurfaceTable` holds as a
    /// load-time constant, indexed by the same `SurfaceKey::surface`. It exists
    /// because a surface is finer than a geoset: an `.m2` submesh carries N
    /// batches, each with its own colour, alpha and per-texture-unit weight
    /// tracks, so `geosetAlphas` cannot express them.
    ///
    /// Warcraft III fills none of this — its per-layer values already have
    /// `layerAlphas` / `layerFresnels`, which are keyed by material rather than
    /// by surface.
    struct SurfaceState {
        i32 surface = 0;
        Vector3f color = {1.0f, 1.0f, 1.0f};
        f32 alpha = 1.0f;
        /// One weight per texture unit; only the shaders that declare the
        /// per-unit weight input read past `[0]`.
        f32 unitWeights[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    };
    std::vector<SurfaceState> surfaceStates;
};

} // namespace whiteout::flakes::renderer::model

// Public re-exports.
namespace whiteout::flakes {
using ::whiteout::flakes::renderer::ParticleEmitterConfig;
using ::whiteout::flakes::renderer::effects::WowRibbonMaterial;
using ::whiteout::flakes::renderer::effects::RibbonEmitterConfig;
using ::whiteout::flakes::renderer::effects::Sc2ParticleEmitterConfig;
using ::whiteout::flakes::renderer::effects::Sc2RibbonEmitterConfig;
using ::whiteout::flakes::renderer::effects::Sc2SplineRibbonConfig;
using ::whiteout::flakes::renderer::effects::Sc2SquirtKey;
using ::whiteout::flakes::renderer::effects::Sc2SquirtKeys;
using ::whiteout::flakes::renderer::model::AttachmentConfig;
using ::whiteout::flakes::renderer::model::CollisionShapeData;
using ::whiteout::flakes::renderer::model::CollisionShapeType;
using ::whiteout::flakes::renderer::model::CornEmitterInit;
using ::whiteout::flakes::renderer::model::EventObjectConfig;
using ::whiteout::flakes::renderer::model::FrameState;
using ::whiteout::flakes::renderer::model::GroupAverageRecord;
using ::whiteout::flakes::renderer::model::MaterialData;
using ::whiteout::flakes::renderer::model::MaterialLayerData;
using ::whiteout::flakes::renderer::model::MeshBuffer;
using ::whiteout::flakes::renderer::model::MeshData;
using ::whiteout::flakes::renderer::model::PE1EmitterConfig;
using ::whiteout::flakes::renderer::model::SkeletonData;
using ::whiteout::flakes::renderer::model::SkinWeightData;
using ::whiteout::flakes::renderer::model::TextureData;
using ::whiteout::flakes::renderer::model::VertexAttribute;
using ::whiteout::flakes::renderer::model::VertexInfluence;
using ::whiteout::flakes::renderer::model::VertexSemantic;
} // namespace whiteout::flakes

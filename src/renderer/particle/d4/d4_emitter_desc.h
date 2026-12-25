#pragma once

// ============================================================================
// A Diablo IV `ParticleDefinition`, as the runtime reads it: its paths by the
// channel the game evaluates them as, and the capability mask
// `ParticleSystem_Init` (0x1407D7150) derives from their ranges. Built by
// io/d4/d4_particle_adapter. See D4_SUPPORT_PLAN.md §9 (P6).
// ============================================================================

#include "renderer/particle/d4/d4_chain.h"
#include "renderer/particle/d4/d4_path.h"
#include "renderer/particle/output/particle_material.h"

#include <memory>
#include <string>
#include <vector>

namespace whiteout::flakes::renderer::particle::d4 {

/// `EmitterParams` kinds, as `ParticleSystem_BuildEmitterParams` numbers them.
enum class ShapeKind : u8 { Point = 0, SphericalCap = 1, Cylinder = 2, SubObject = 3, Box = 4 };

struct EmitShape {
    ShapeKind kind = ShapeKind::Point;
    i32 facing = 0; ///< 0 +Z, 1 +X, 2 +Y, 3 -Z, 4 -X, 5 -Y
    bool even = false;
    bool edgeWidthEnabled = false;
    bool outerEdge = false;
    Path cone, radius, wedge, edgeWidth, height, extents;
    /// A sub-object emitter's: the name hash of the one it births on (0 any),
    /// and whether its births take the triangles in turn, over the part of
    /// them this path's lanes name.
    u32 subObject = 0;
    bool sequential = false;
    Path sequentialRange;
};

/// The capability bits at sys+20.
enum : u32 {
    kCapCylinder = 0x1,
    kCapSphere = 0x2,
    kCapWorld = 0x4,
    kCapRelative = 0x8,
    kCapOrientation = 0x10,
    kCapNoise = 0x20,
    kCapAxis = 0x40,
    kCapAxis2 = 0x80,
    kCapRoll = 0x100,
    kCapScaleClamp = 0x1000,
    kCapCameraOffset = 0x200000,
    kCapNormalVelocity = 0x400000,
};

/// One `ptFrame` entry: a frame's rectangle in its texture, and the part of
/// it that is not clear, which a decal's box is cut to.
struct TexFrame {
    f32 u0 = 0.0f, v0 = 0.0f, u1 = 1.0f, v1 = 1.0f;
    f32 trimU0 = 0.0f, trimV0 = 0.0f, trimU1 = 1.0f, trimV1 = 1.0f;
};

enum class TexAnimKind : u8 { None, Scale, FrameByFrame, FrameByFrameCurve, Translation, TranslationCurve };

/// The textures a particle animates: the game's UV sets stop at nine.
constexpr usize kMaxTexAnims = 9;

/// A material texture and its first `ptTexAnim` layer, the one the game runs.
struct TexAnim {
    i32 slot = -1; ///< `eShaderTex`
    TexAnimKind kind = TexAnimKind::None;
    /// The entry names a texture; without one its state is never made.
    bool bound = true;
    f32 uScale = 1.0f, vScale = 1.0f;
    // `FrameAnim`, layer+24.
    i32 playbackMode = 0; ///< 0 once, 2 loop
    f32 rateLo = 0.0f, rateSpan = 0.0f;
    u32 startMin = 0, startSpan = 0;
    u32 randomSeed = 0;
    f32 delayLo = 0.0f, delaySpan = 0.0f;
    bool overLife = false;
    bool scaleUVsToFrame = false;
    Path framesOverTime; ///< FrameByFrameCurve
    f32 durationLo = 0.0f, durationSpan = 0.0f;
    // Translation and TranslationCurve: a scroll, and Translation's turn about
    // `pivot`. Flags: 1, 2, 0x10 a random U, V, turn start, 0x20, 0x40, 0x80
    // its seed mixed with the particle's; 4 the absolute clock; 0x100, 0x200
    // the U, V scale rounded.
    u32 animFlags = 0;
    f32 uInitial = 0.0f, vInitial = 0.0f, turnInitial = 0.0f;
    u32 uSeed = 0, vSeed = 0, turnSeed = 0;
    f32 uSpeedLo = 0.0f, uSpeedSpan = 0.0f, vSpeedLo = 0.0f, vSpeedSpan = 0.0f;
    f32 turnSpeedLo = 0.0f, turnSpeedSpan = 0.0f;
    Scalar uSpeedScalar, vSpeedScalar, uScaleScalar, vScaleScalar;
    i32 pin = 0;            ///< `ePinTranslation`: 0 clamp to [0, 1], 1 wrap there, 2 wrap in [-16, 16], 3 a tile
    i32 order = 0; ///< `eOrderOperation`: 0 turns before the scroll, else after
    Vector2f pivot{0.0f, 0.0f};
    Path pathU, pathV; ///< TranslationCurve
    // The texture: its size (u16 in the file) and frames.
    u32 width = 0, height = 0;
    std::vector<TexFrame> frames;
};

/// A `VectorFieldDefinition`'s grid: its samples, x fastest.
struct VectorFieldGrid {
    i32 dimX = 1, dimY = 1, dimZ = 1;
    std::vector<Vector3f> samples;
};

struct MaterialAnimDesc;

struct EmitterDesc {
    i32 snoId = -1;
    std::string name;
    i32 type = 0;
    u32 flags = 0, flagsEx = 0, flagsEx2 = 0;
    f32 duration = 0.0f, outroDuration = 0.0f, prepump = 0.0f;
    i32 uvFlipping = 0;
    i32 facing = 0;
    i32 secondaryFacing = 20;
    f32 blendPercentage = 1.0f;
    i32 alignment = 0;
    Vector3f alignmentOffset{0, 0, 0};
    /// `unk_a79a409`: how far a decal's box (`eType` 6) reaches from its
    /// particle, to either side along the facing's Z.
    f32 decalDepth = 0.0f;
    /// `unk_daaa964` (the draw's cb4[23].x): each corner's normal leans out
    /// along its offset by it.
    f32 normalBend = 0.0f;
    u32 minSize = 0, maxSize = 0;
    f32 explosionFriction = 0.0f;
    f32 boundingRadius = 0.0f;
    /// Under `dwFlags` 0x40000 the system stands this far before the camera.
    f32 distanceFromCamera = 0.0f;
    EmitShape shape;

    /// What a physics particle's point mass goes by (@ref PointMasses): its
    /// `.phy`, without which it stays where it was born (a model piece falls as
    /// debris does); `flMass`; how much of the world's wind it feels; and the
    /// sphere it meets the ground as.
    bool simulated = false;
    ChainPhysics physics;
    f32 mass = 0.0f, windFactor = 0.0f, collisionRadius = 0.0f;

    // System paths, against the system's clock.
    Path systemScale, systemCount, systemBurst, systemAlpha, systemAlphaAux;
    Path spawnRate, speedSpawnRate, speedDurationFactor, speedFraction;
    Path noiseFrequency, noiseSmoothness, noiseAmplitude, noiseRange;
    // Birth.
    Path particleDuration, initialScale, spread, sourceVelocity, worldVelocity, normalVelocity;
    Path initialAngularVelocity; ///< a model piece's, radians a second about the world's axes
    // Per particle, against its life.
    Path color, intensity, alpha, alphaAux, distortion, extra6, scale, axisScale;
    Path angularPosition, angularVelocity;
    Path orientVelocity, orientVelocity2, orientPosition, orientPosition2, orientAxis, orientAxis2;
    Path cylRadialPos, cylRadialVel, cylAngleVel, cylAxis;
    Path sphereRadialPos, sphereRadialVel;
    Path worldPos, worldVel, worldAcc;
    Path relPos, relVel, relAcc;
    Path attractorVel, attractorPos, attractorOri;
    Path surfaceVel, surfacePos; ///< in the birth surface's frame
    Path cameraOffset;

    /// The vector field (`snoVectorField`) and its placement; null for none.
    std::shared_ptr<const VectorFieldGrid> vectorField;
    Vector3f vectorFieldDim{1, 1, 1};
    i32 vectorFieldAddressMode = 0; ///< 0 clamp, 1 wrap, 2 border (zero outside)
    f32 vectorFieldScrollSpeed = 0.0f;
    Path vectorFieldMagScale, vectorFieldAxisScale, vectorFieldRotation;

    /// A mesh system's model: `snoActor` (1, 3), else `snoAppearance` (9).
    i32 meshSno = -1;
    /// What the actor's definition gives each mesh particle: `tScaleRange`,
    /// drawn at birth on the system stream, clamped to `tScaleLimit` (lo,
    /// lo + span) under its dwFlagsEx 0x40; and `aabbBounds`' half extent,
    /// which `alignmentOffset` counts in.
    Vector2f actorScale{1.0f, 0.0f}, actorScaleLimit{0.0f, 0.0f};
    bool actorScaleLimited = false;
    Vector3f actorExtent{0.0f, 0.0f, 0.0f};

    /// The material's textures, as `ParticleSystem_Init` lists them (sys+720).
    std::vector<TexAnim> texAnims;
    /// What a flipbook's life is (ctx+8): the particle's (-1), under material
    /// flag 0x10, else the material's `flDuration`.
    f32 texAnimLife = -1.0f;
    /// That context's loop bit (ctx+0): material flag 0x800.
    bool texAnimLooped = false;
    /// The `eShaderTex` slot whose UVs the quad carries: the colour map's,
    /// until the D4 VFX program samples each texture with its own.
    i32 uvSlot = -1;
    /// The particle program's permutation (`ShaderPerm`): the slots its UV
    /// sets are in order, and those whose flipbook frames its vertex carries.
    /// Empty where the material has no game program.
    std::vector<i32> uvSlots, flipbookSlots;
    ParticleMaterialDesc material;
    /// The material's animated values, its textures' animations being each
    /// particle's (texAnims); null when it has none.
    std::shared_ptr<const MaterialAnimDesc> materialValues;

    /// The capability mask; @ref ComputeCaps fills it once the paths are in.
    u32 caps = 0;

    bool Looped() const {
        return (flags & 1u) != 0;
    }
    /// Billboards: `eType` 0, 2, 5, 6, 7. Houdini (8) is not drawn yet.
    bool Billboards() const {
        return type == 0 || type == 2 || type == 5 || type == 6 || type == 7;
    }
    /// Each particle rides a mass of the system's Verlet chain: `eType` 2, and
    /// the model pieces of 3. In the game a piece whose model has a collision
    /// shape is a rigid body; here each is a ball. [my call]
    bool PointMasses() const {
        return type == 2 || type == 3;
    }
    /// Those masses meet the ground.
    bool Collides() const {
        return type == 3 || (type == 2 && (flagsEx & 0x10u) != 0);
    }
    /// Run whole by the game's particle job (`sub_1407DEF40`); the other types
    /// start and age on its main thread.
    bool RunsInJob() const {
        return type == 0 || type == 6 || type == 7;
    }
    /// Each particle a model: `eType` 1, 3 and 9.
    bool Meshes() const {
        return type == 1 || type == 3 || type == 9;
    }
};

/// `ParticleSystem_Init`'s capability tests over @p d's paths.
u32 ComputeCaps(const EmitterDesc& d);

} // namespace whiteout::flakes::renderer::particle::d4

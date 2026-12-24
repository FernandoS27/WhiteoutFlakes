//===----------------------------------------------------------------------===//
// snowball/cloth.h -- modern Domino cloth (Diablo IV's generation of dmCloth).
//
// A particle system beside the rigid-body engine that shares nothing with it. One Cloth is
// one simulation, created from a cooked ClothAsset and stepped once per frame by its host with
// the frame's world transform, skeleton pose and staged world colliders. Particles live in the
// cloth's own (local, scaled-model) space; bones arrive in that space too.
//
// Step order, which is the contract: dt smoothing (EMA 0.05, clamped to [1/360, 1/15]) ->
// world/bone roll -> collider advection -> world colliders staged -> teleport handling
// (PreSolve) -> wind, on non-teleport frames -> integrate in the moving frame ->
// skin + rest-pose spring -> `iterations` x {four constraint phases} -> tethers ->
// attachments -> height field -> colliders -> velocity rebuild -> output frames.
//
// Constraint stiffnesses are frame-rate normalised: k' = 1 - (1 - k)^(dt / referenceDt).
// The solver keeps the engine's approximate reciprocals (rsqrtps/rcpps without refinement)
// where the engine uses them; they are part of what it computes.
//
// D4 cooks cloth offline, so ClothAsset is the cooked record itself: constraints arrive
// already grouped into quads of vertex-disjoint pairs. CookCloth (cloth_cook.h) is
// Snowball's own cooker for hosts that start from a mesh.
//===----------------------------------------------------------------------===//
#pragma once

#include <array>

#include "snowball/common_types.h"
#include "snowball/vec.h"
#include "snowball/alloc.h"

namespace snowball {

/// {position, rotation, scale} -- bones, bind poses and the world frame. Scale is a vec4 and
/// the engine keeps it per lane, though hosts pass a uniform splat.
struct ClothSqt {
    Vec4 position{};
    Vec4 rotation{0.0f, 0.0f, 0.0f, 1.0f};
    Vec4 scale{1.0f, 1.0f, 1.0f, 1.0f};
};

/// A cooked capsule: axis local +X, centred, radius0 at -X and radius1 at +X (tapered when
/// they differ). Placed in its bone's frame, or the cloth frame when `bone` is -1.
struct ClothCapsuleDef {
    Vec4 position{};
    Vec4 rotation{0.0f, 0.0f, 0.0f, 1.0f};
    Vec4 scale{1.0f, 1.0f, 1.0f, 1.0f};  // clamped to [0.5, 2] per lane
    f32 radius0{0.1f};
    f32 radius1{0.1f};
    f32 length{1.0f};
    f32 friction{0.0f};
    i16 bone{-1};          // skeleton bone, mapped through the asset's bone map
    u8 mode{1};            // 1 point, 2 parent-side normal, else 2 plus a surface refine
    u8 flag{0};
};

/// A cooked half-space: normal = local +Z of `rotation`, through `origin`.
struct ClothPlaneDef {
    Vec4 origin{};
    Vec4 rotation{0.0f, 0.0f, 0.0f, 1.0f};
    f32 push{1.0f};        // fraction of the penetration corrected per step
    f32 friction{0.0f};
    i16 bone{-1};
};

/// A constraint range {start, end}; `start` is a multiple of 4 and the solver always runs
/// whole quads, so the cooked pairs past `end` in the last quad must be inert.
struct ClothBatch {
    u16 start{};
    u16 end{};
};

/// The cooked record. Per-particle arrays are sized `padded` (the count rounded up to 4).
/// Particles [0, firstSimulated) are kinematic: skinned to their bones, never integrated.
struct ClothAsset {
    Vector<Vec4> rest;              // rest position, cloth space
    Vector<f32> weight;             // inverse mass; 0 = immovable
    Vector<f32> pullWeight;         // blends the rest pull's two frequencies
    Vector<f32> skinBlend;          // per-particle output blend (the step's flag path)
    Vector<f32> windDensity;        // in place of `density` in the wind; empty = `density`
    Vector<Vec4> attachNormal;      // attachment half-space normal (anchor = rest)
    Vector<std::array<Vec4, 4>> refFrame;  // output frame = refFrame * {T, B, N}
    Vector<i16> level;              // collider batch level and attachment LUT index
    Vector<f32> tetherLength;
    Vector<i16> parent;             // guide particle of the side-aware capsule modes
    Vector<i16> tetherRoot;         // -1 = none
    Vector<i16> frameNeighbour;     // tangent reference of the output frame
    Vector<Vec4> skinWeights;
    Vector<std::array<i16, 4>> skinBones;  // local bones
    Vector<i16> outputMap;          // host bone per particle, -1 = not read back
    Vector<std::array<i16, 3>> triangles;  // normal / output-frame mesh
    Vector<std::array<i16, 2>> pairs;      // distance constraints, laid out in quads
    Vector<f32> restLength;
    Vector<std::array<i16, 3>> bendTriangles;   // centroid bend (mode 1)
    Vector<std::array<f32, 3>> bendWeights;
    /// Constraint phases in solve order; the default parameters give them stiffness 0.1,
    /// 0.25, 0.9 and 1.0. The last two bound the broadphase margin (max rest length).
    std::array<Vector<ClothBatch>, 4> phases;
    Vector<ClothCapsuleDef> capsules;
    Vector<ClothPlaneDef> planes;
    Vector<ClothSqt> bind;          // local bone bind poses
    Vector<i16> boneMap;            // skeleton bone -> local bone, -1 = unused
    f32 density{1.0f};                   // divides aerodynamic forces and impulses
    i16 count{0};
    i16 padded{0};
    i16 firstSimulated{0};
    i16 lutLevels{0};                    // the attachment LUT has lutLevels + 1 entries
    i16 count268{0};                     // header +268: never read by the solver, but
                                         // CopyState compares it
};

/// The tuning block. Defaults are the D4 host's; field comments give the engine offset
/// (cloth +624 + ...), which is also the C API's byte layout.
struct ClothParams {
    Vec4 gravity{0.0f, -10.0f, 0.0f};           // +0
    Vec4 localWind{};                           // +16, rotated by windRotation
    Vec4 windRotation{0.0f, 0.0f, 0.0f, 1.0f};  // +32
    i16 windBone{-1};                           // +48, skeleton bone that also turns the wind
    i32 iterations{2};                          // +52
    f32 teleportFrame{0.0f};    // +56: 0 = full frame inertia, 1 = follow the frame rigidly
    f32 teleportParent{0.0f};   // +60: the same for the parent-bone carry
    f32 stiffness3{1.0f};       // +64: phase 3 (solved last)
    f32 stiffness2{0.9f};       // +68: phase 2
    f32 stiffness0{0.1f};       // +72: phase 0 (solved first)
    i32 mode{0};                // +76: phase 1 is 0 distance, 1 centroid bend, else skipped
    f32 stiffness1{0.25f};      // +80: phase 1
    f32 impulseScale{1.0f};     // +84
    f32 unused88{1.0f};         // +88
    f32 impulseClamp{0.0f};     // +92: > 0 caps an impulse's velocity change
    f32 windGain{0.0f};         // +96: weight of the global wind
    f32 aeroVelocity{0.0f};     // +100: weight of the particle's own velocity
    f32 lift{1.0f};             // +104
    f32 drag{0.0f};             // +108: v *= exp(-drag * dt)
    f32 lutScale{0.0f};         // +112: attachment offset LUT = scale * (i / levels)^exp
    f32 lutExponent{0.0f};      // +116
    f32 attachStiffness{0.0f};  // +120 (not frame-rate normalised)
    f32 tetherStiffness{0.1f};  // +124
    f32 pullFrequencyA{0.0f};   // +128: rest-pose spring, Hz
    f32 pullFrequencyB{0.0f};   // +132: blended in by the particle's pullWeight
    f32 pullDamping{0.7f};      // +136: damping ratio
    f32 skinBlend{0.0f};        // +140: output blend toward the skinned pose
    f32 frictionScale{1.0f};    // +144
    f32 referenceDt{1.0f / 60.0f};  // +148
    bool collide{true};         // +152
    bool heightField{true};     // +153
    i32 unused156{4};           // +156
    bool frozenFrame{false};    // +160: the world and bones stop rolling; no teleports
    i32 capsuleMode{3};         // +164: 1..3 overrides every capsule's mode, else per capsule
};

/// A world-driven capsule the host stages for one step (world space, both frame ends).
struct ClothWorldCapsule {
    Vec4 prevPosition{};
    Vec4 prevRotation{0.0f, 0.0f, 0.0f, 1.0f};
    Vec4 position{};
    Vec4 rotation{0.0f, 0.0f, 0.0f, 1.0f};
    f32 radius{0.0f};
    f32 length{0.0f};
};

/// A world-driven half-space (normal = local +Z), staged per step.
struct ClothWorldPlane {
    Vec4 prevPosition{};
    Vec4 prevRotation{0.0f, 0.0f, 0.0f, 1.0f};
    Vec4 position{};
    Vec4 rotation{0.0f, 0.0f, 0.0f, 1.0f};
};

/// A ground patch in the particles' space: heights[y * countX + x], Z up, over the XY grid.
struct ClothHeightField {
    Vec4 origin{};
    f32 cellsPerUnit{1.0f};
    i32 countX{0};
    i32 countY{0};
    const f32* heights{nullptr};
    f32 friction{0.0f};
};

/// One frame's input. The arrays must stay alive for the duration of Step.
struct ClothStepInput {
    f32 dt{1.0f / 60.0f};
    f32 blend{1.0f};             // below 0.001 the simulation holds still this frame
    ClothSqt world{};
    const ClothSqt* bones{nullptr};  // indexed by skeleton bone; required once skinned
    i32 boneCount{-1};               // how many `bones` holds, -1 = trust the wind bone
    const ClothWorldCapsule* capsules{nullptr};
    i32 capsuleCount{0};
    const ClothWorldPlane* planes{nullptr};
    i32 planeCount{0};
    bool perParticleBlend{false};    // output blend by each particle's skinBlend
    f32 pullFrequencyB{-1.0f};       // negative = the parameter's
    f32 skinBlend{-1.0f};            // negative = the parameter's
    bool kinematic{false};           // skin every particle and skip the simulation
    const ClothHeightField* heightField{nullptr};
};

/// The settle loop's input: sub-steps at a fixed dt from the rest pose while the bones ramp
/// from their bind pose to `bones` over the first half.
struct ClothRelaxInput {
    f32 dt{1.0f / 60.0f};
    f32 drag{0.0f};
    i32 steps{0};
    ClothSqt world{};
    const ClothSqt* bones{nullptr};
    bool perParticleBlend{false};
};

/// A 4x4 in rows: three basis rows and the origin.
using ClothFrame = std::array<Vec4, 4>;

/// Every per-particle array holds the padded count, and every index -- particles in the
/// triangles, pairs, bends, parents, tether roots and frame neighbours; pairs in the phase
/// batches, whole quads included; bind poses in the bone map and (once skinned) the skin bones;
/// skeleton bones in the colliders; LUT entries in the levels when lutLevels > 0 -- stays
/// inside its array. The solver trusts all of them, so this is where they are checked. With
/// lutLevels <= 0 the levels are only the collider batching key, and the attachments clamp
/// them to the LUT's one entry.
bool ValidClothAsset(const ClothAsset& asset);

class Cloth {
public:
    /// False, leaving the cloth empty, for an asset `ValidClothAsset` refuses or a skinned one
    /// (a non-empty bone map) given no bones.
    bool Create(const ClothAsset& asset, const ClothSqt& world, const ClothSqt* bones,
                const ClothParams& params);
    /// Replaces the tuning block and rebuilds the attachment offset LUT.
    void SetParams(const ClothParams& params);
    /// Refused, leaving the cloth as it was, for a negative capsule or plane count.
    void Step(const ClothStepInput& input);
    /// Settles the cloth from rest; returns the sub-step it came to rest on (0.5 s with every
    /// |v|^2 <= 0.0025), or `steps` when it never did.
    i32 Relax(const ClothRelaxInput& input);
    /// A velocity kick of `strength` (scaled by impulseScale / density, capped by
    /// impulseClamp) on the simulated particles within `radius` of the world `centre`: radial
    /// by default, else along `direction`, which is added in cloth space unturned and
    /// unnormalised (D4 0x141A42500, record +72 != 2). A NaN kick (strength 0 over density 0,
    /// or a NaN density) is skipped.
    void ApplyImpulse(const Vec4& centre, f32 radius, f32 strength,
                      const Vec4* direction = nullptr);
    /// Every cooked capsule's friction (D4 SetCapsuleParamW 0x141A4C5B0, which the host calls
    /// after Create and on a def change); the step's world capsules keep their 0.1.
    void SetCapsuleFriction(f32 friction);
    /// Every cooked plane's friction and push, in the engine's argument order (D4
    /// SetPlaneParams 0x141A4C610).
    void SetPlaneParams(f32 friction, f32 push);
    /// Takes `source`'s simulation state (D4 CopyState 0x141A4C660): particles, bones,
    /// colliders, the world frames, the parameters and LUT. Not the dt filter, a pending
    /// teleport, the skin targets, the output frames or the staged world colliders. Refuses,
    /// returning false, unless the two assets' counts agree.
    bool CopyState(const Cloth& source);

    /// The host's wind, written before every step: `local` is rotated by the parameters'
    /// wind rotation, `global` (world) is weighted by windGain.
    void SetWind(const Vec4& local, const Vec4& global);
    /// The next step treats the frame as a teleport.
    void ForceTeleport() { forceTeleport_ = true; }
    /// Verification only: replace the engine's reciprocal estimates (rsqrtps/rcpps) with
    /// correctly rounded 1/sqrt and 1/x, the arithmetic of the emulator the oracle runs D4
    /// under. With it Snowball reproduces the oracle bit for bit; hardware (and the game)
    /// differ from the oracle by the estimates' vendor tables.
    void SetExactEstimates(bool exact) { exactEstimates_ = exact; }

    i32 ParticleCount() const { return asset_.count; }
    const Vec4& Position(i32 i) const { return pos_[i]; }
    const Vec4& Velocity(i32 i) const { return vel_[i]; }
    /// What a host reads back: rotation rows relative to the cooked reference frame, row 3
    /// the (possibly skin-blended) position.
    const ClothFrame& OutputFrame(i32 i) const { return outFrames_[i]; }
    f32 SmoothedDt() const { return dt_; }
    f32 MaxRestLength() const { return maxRest_; }
    const ClothParams& Params() const { return params_; }
    /// Skeleton bones the bone map covers; Step also reads the wind bone.
    i32 SkeletonBoneCount() const { return static_cast<i32>(asset_.boneMap.size()); }

private:
    struct Capsule {
        Vec4 localPosition, localRotation;
        Vec4 prevPosition, prevRotation, prevScale;
        Vec4 position, rotation, scale;
        ClothFrame prevMatrix, matrix, inverse;
        Vec4 boundsMin, boundsMax;
        Vec4 shapeScale, inverseShapeScale;
        Vec4 shape;        // (radius0, radius1, halfLength, friction)
        Vec4 taper;        // (sin, tan, 0, 0)
        i16 bone;
        i32 type;
        i32 mode;
        bool flag;
    };
    struct Plane {
        Vec4 prevPosition, prevRotation, prevScale;
        Vec4 position, rotation, scale;
        Vec4 origin, localRotation;
        f32 push, friction;
        i16 bone;
    };

    static void InitCapsule(Capsule& c, const ClothCapsuleDef& def, const i16* boneMap);
    void PlaceCapsules(const ClothSqt* bones, bool rollPrevious);
    void PlacePlanes(const ClothSqt* bones, bool rollPrevious);
    void RollBones(const ClothSqt* bones);
    void StageWorldColliders(const ClothStepInput& input);
    bool PreSolve(f32 blend);
    void Wind(const Vec4& windLocal);
    void Skin();
    void RestPull(f32 frequencyA, f32 frequencyB, f32 damping);
    void DistancePhase(const Vector<ClothBatch>& batches, f32 stiffness);
    void Bend(f32 stiffness);
    void Tethers(f32 stiffness);
    void Attachments();
    void CollideHeightField(const ClothHeightField* field, bool hard);
    void Collide(bool hard);
    void CollideCapsule(Capsule& c, i32 mode, f32 margin, const Vec4& friction);
    void CollidePlane(const Plane& p, const Vec4& friction, bool writeAlways);
    void BuildOutputFrames(const Vec4& blend, bool perParticle);
    void FrameBasis(const Vector<Vec4>& positions, Vector<Vec4>& normals,
                    Vector<ClothFrame>& frames, const Vector<Vec4>* framePositions);
    void Kinematic(const ClothStepInput& input);
    Vec4 SkinPoint(i32 i, const Vec4& p, const Vector<ClothFrame>& mats) const;
    std::array<f32, 5> Stiffnesses() const;
    f32 Rsqrt(f32 x) const;
    f32 Rcp(f32 x) const;
    void Iterate(const std::array<f32, 5>& k);

    ClothAsset asset_;
    ClothParams params_;
    Vector<Vec4> pos_, prev_, start_, vel_, vel2_;
    Vector<Vec4> normals_, skin_, outNormals_, attachAnchor_, attachNormal_;
    Vector<ClothFrame> simFrames_, outFrames_;
    Vector<ClothSqt> bonePrev_, boneCur_;
    Vector<ClothFrame> motion_, skinMats_;
    Vector<Capsule> capsules_, worldCapsules_;
    Vector<Plane> planes_, worldPlanes_;
    Vector<f32> lut_;
    ClothSqt worldPrev_{}, worldCur_{}, worldSnap_{};
    Vec4 globalWind_{};
    f32 dt_{1.0f / 60.0f};
    f32 invDt_{60.0f};
    i32 frameCount_{0};
    f32 maxRest_{0.0f};
    f32 collideScale_{1.0f};
    bool forceTeleport_{false};
    bool skipPlanes_{false};
    bool exactEstimates_{false};
};

}  // namespace snowball

#pragma once

// ============================================================================
// A Diablo IV rope (`RopeDefinition`): K knots strung across two to seven
// links, laid along a curve and a sine, or hung on a Verlet chain when the
// rope has a `.phy`; a Catmull-Rom curve of K·P points through them, and one
// of four meshes along it: a ribbon, a cross, a camera-facing ribbon or a
// tube. The game's Rope_* and VerletChain_* functions in their order of
// operations; what is a reading rather than code is listed in
// D4_SUPPORT_PLAN.md §9 (P7.4).
// ============================================================================

#include "renderer/particle/base/particle_emitter.h"
#include "renderer/particle/d4/d4_emitter.h"

#include <array>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes::renderer::particle::d4 {

/// The `.phy` fields a rope's chain reads.
struct RopePhysics {
    u32 flags = 0; ///< 2 never sleeps, 4 gravity, 8 drag against the wind, 0x100/0x200 clamps, 0x4000 random, 0x40000 buoyancy
    i32 maxIterations = 0;
    f32 dragCoeff = 0.0f, airBuoyancy = 0.0f;
    f32 accelerationMax = 0.0f, speedMax = 0.0f;
    f32 gravityMultiplier = 0.0f;
    DrawRange randomAccel;
};

struct RopeDesc {
    std::string name;
    /// 1 end mass, 8 looped, 0x20 knots per metre, 0x40 ground snap, 0x200 links freeze in the outro,
    /// 0x400 traversal, 0x800 the smoothed ends blend along the rope, 0x1000 refused past the cap
    u32 flags = 0;
    i32 width = 0;          ///< knots
    i32 traversalWidth = 0; ///< knots under flag 0x400
    f32 knotsPerMeter = 0.0f, length = 0.0f;
    f32 mass = 0.0f, massTaper = 0.0f, massEnd = 0.0f;
    f32 textureRepeat = 0.0f;
    i32 type = 0; ///< 0 ribbon, 1 cross, 2 camera-facing, 3 tube
    i32 circleSegments = 0;
    f32 normalBend = 0.0f; ///< unk_daaa964: the edges' normals lean out by it
    f32 stiffness = 0.0f;
    i32 uvFlip = 0; ///< unk_ac6c29b
    DrawRange systemDuration;
    Scalar systemDurationScalar;
    f32 outroDuration = 0.0f;
    i32 warmUpSteps = 0; ///< unk_b1810a4
    DrawRange sineWidthAmplitude, sineWidthFrequency, sineWidthSpeed;
    DrawRange sineOffsetAmplitude, sineOffsetFrequency, sineOffsetSpeed;
    i32 noiseFrequency = 0; ///< points per knot when 1-4; above 0 the noise is on
    u32 maxSystems = 0;
    bool simulated = false; ///< it has a `.phy`
    RopePhysics physics;
    Path colorOverTime, colorOverLength, alpha, alphaOverLength, alpha2OverTime, alpha2OverLength;
    Path distortionOverTime, distortionOverLength, intensityOverTime, intensityOverLength;
    /// unk_3a6dc3c and unk_5ddd86f: their product is the colour gradient's V.
    Path gradientOverTime, gradientOverLength;
    Path knotValue; ///< unk_5af7863: drawn for, read by nothing found
    Path widthOverTime, widthOverLength;
    Path sourceUp, sourceAlong, sourcePerpendicular, destUp, destAlong, destPerpendicular;
    Path destStretch;                ///< unk_fd2b7ac
    Path sourceFollow, destFollow;   ///< unk_e590d3c, unk_24547d4
    Path separation;
    Path xAmpOverLength, yAmpOverLength;
    Path xAmpOverTime, yAmpOverTime; ///< unk_14d71e7, unk_3e97148
    Path frequencyOverTime, phaseSpeedOverTime;
    Path sineWidthOverLength, sineWidthOverTime, sineOffsetOverLength, sineOffsetOverTime;
    Path noiseOverLength;
    Path tangentSource, tangentDest, tangentSourceWorld, tangentDestWorld;
    ParticleMaterialDesc material;
};

class Rope final : public ParticleEmitter {
public:
    static constexpr i32 kMaxLinks = 7;

    /// A link's world transform in game metres (the game's 28-byte one).
    struct Pose {
        Quat q;
        Vector3f p{0, 0, 0};
    };
    /// Where a link rides: a node of its actor (-1 the actor's origin) and
    /// its frame there in game metres.
    struct Link {
        i32 node = -1;
        Matrix44f offset = Matrix44f::identity();
        /// False: no hardpoint (the game's type 0), laid out from the link
        /// before it.
        bool placed = true;
    };

    /// `Rope_Create` refuses fewer than two links or more than seven, and a
    /// definition of fewer than two knots: the rope is then finished. @p scalar
    /// is its event's `vecScalar`, scalar inputs 1 and 2.
    Rope(std::shared_ptr<const RopeDesc> desc, u32 seed, std::vector<Link> links, Vector2f scalar = {1.0f, 1.0f});

    void Update(f32 elapsed, f32 emissionScaler) override;
    i32 BuildGeometry(const BuildGeometryInput& in, std::vector<Vertex>& out) const override;
    void ResetParticles() override;
    EmitterDrawHeader DrawHeader() const override;
    i32 TotalAlive() const override {
        return dead_ || !begun_ ? 0 : n_;
    }

    const std::vector<Link>& Links() const {
        return links_;
    }
    /// This frame's link transforms, one per link, before Update reads them.
    void SetPoses(const std::vector<Pose>& poses);
    /// The outro (`sub_140E06760`): an effect's end, its duration or an eviction.
    void StartOutro();
    /// Stop following the links, where they stand.
    void Detach() {
        detached_ = true;
    }
    /// Run the definition's warm-up as the rope begins: the actor's creation
    /// (`sub_1407B6EF0`).
    void WarmUp() {
        warmUp_ = true;
    }
    bool Finished() const {
        return dead_;
    }
    f32 Age() const {
        return age_;
    }
    const RopeDesc& Desc() const {
        return *desc_;
    }

    // What the tests read.
    struct Point {
        Vector3f pos{0, 0, 0};
        f32 offset = 0.0f, width = 0.0f;
        std::array<u8, 4> c0{}, c1{};
        f32 intensity = 0.0f, distortion = 0.0f, gradient = 0.0f, random = 0.0f;
    };
    i32 Knots() const {
        return k_;
    }
    const std::vector<Point>& Points() const {
        return points_;
    }
    Vector3f KnotPos(i32 k) const {
        return pm_[static_cast<usize>(k)].pos;
    }
    f32 TotalLength() const {
        return total_;
    }
    bool Awake() const {
        return awake_;
    }

private:
    struct Mass {
        f32 invMass = 0.0f;
        Vector3f pos{0, 0, 0}, prev{0, 0, 0}, vel{0, 0, 0};
    };
    struct Constraint {
        i32 a = 0, b = 0;
        f32 rest = 0.0f;
    };
    using Poses = std::array<Pose, kMaxLinks>;

    void Begin();
    void InitKnots();
    bool Tick(f32 dt, bool init);
    void Step(f32 dt, bool init);
    Poses ResolveLinks(i32 count, bool init);
    void PlaceKnots(Poses& L, bool init);
    void BuildConstraints();
    void ChainStep(f32 dt);
    void Integrate(f32 dt);
    f32 Solve();
    void BuildRenderPoints();
    EvalCtx LengthCtx(i32 idx, i32 cnt) const;

    std::shared_ptr<const RopeDesc> desc_;
    std::vector<Link> links_;
    i32 l_ = 2; ///< links
    i32 k_ = 0; ///< knots (+672)
    i32 n_ = 0; ///< render points (+676)
    u32 seed_ = 0;
    Vector2f scalar_{1.0f, 1.0f};
    MwcRng rng_;
    MwcRng physicsRng_; ///< the game's global stream for the random acceleration
    bool dead_ = false;
    bool begun_ = false; ///< the knots wait for the first poses
    bool havePoses_ = false;
    bool detached_ = false;
    bool linked_ = false;
    bool warmUp_ = false;
    bool flipU_ = false, flipV_ = false; // +728 bits 4 and 8

    Poses pending_{}, cur_{};
    Poses raw_{}, smooth_{}, resolved_{}; // +632, +624, +616
    std::vector<i32> knotLink_;    ///< knot+16: the link it is pinned to, or -1
    std::vector<Mass> pm_;         ///< the chain's points
    std::vector<Constraint> cons_;
    std::vector<Point> points_;    ///< +688
    bool awake_ = false;           ///< chain flag 1
    Vector3f centre_{0, 0, 0};     // +656
    f32 total_ = 0.0f;             // +1000

    f32 age_ = 0.0f, duration_ = 0.0f, outroDuration_ = 0.0f;    // +724, +740
    bool inOutro_ = false, freeze_ = false;                       // +728 bits 1, 2
    f32 outroTime_ = 0.0f, outroT_ = 0.0f;                        // +732, +736
    f32 random_ = 0.0f;                                           // +996
    f32 sineWidthFreq_ = 0.0f, sineWidthSpeed_ = 0.0f, sineWidthPhase_ = 0.0f;    // +920..+928
    f32 sineOffsetFreq_ = 0.0f, sineOffsetSpeed_ = 0.0f, sineOffsetPhase_ = 0.0f; // +940..+948
    EvalCtx ctx_;                                                 // +1056

    // The path randoms (+748..+956), in Rope_Begin's order.
    f32 rColorT_ = 0, rColorL_ = 0, rAlpha_ = 0, rAlphaL_ = 0, rAlpha2T_ = 0, rAlpha2L_ = 0;
    f32 rDistT_ = 0, rDistL_ = 0, rIntT_ = 0, rIntL_ = 0, rGradT_ = 0, rGradL_ = 0, rKnot_ = 0;
    f32 rWidthT_ = 0, rWidthL_ = 0;
    f32 rSrcUp_ = 0, rSrcAlong_ = 0, rSrcPerp_ = 0, rStretch_ = 0, rDstUp_ = 0, rDstAlong_ = 0, rDstPerp_ = 0;
    f32 rSrcFollow_ = 0, rDstFollow_ = 0, rSeparation_ = 0;
    f32 rXAmpL_ = 0, rYAmpL_ = 0, rXAmpT_ = 0, rYAmpT_ = 0, rFreqT_ = 0, rPhaseT_ = 0;
    f32 rSineWidthL_ = 0, rSineWidthT_ = 0, rSineOffsetL_ = 0, rSineOffsetT_ = 0;
    Vector3f rTanS_{}, rTanD_{}, rTanSW_{}, rTanDW_{};

    // The over-time values (+960..+988).
    f32 alphaT_ = 1.0f, freqT_ = 0.0f, phaseT_ = 0.0f;
};

/// One vertex of a rope's mesh as a Rope_Submit builder writes it, in game
/// metres; the record keeps @p normal and @p tangent as snorm8.
struct RopeMeshVertex {
    Vector3f pos, normal, tangent;
    f32 u = 0.0f, v = 0.0f;
    i32 point = 0;
};

/// What the four builders read of a rope (the game's offsets in
/// tools/d4_oracle/record_ropes.py).
struct RopeMeshInput {
    i32 type = 0; ///< @ref RopeDesc::type
    i32 circleSegments = 0;
    f32 normalBend = 0.0f, textureRepeat = 0.0f;
    f32 total = 0.0f; ///< the length along the points (+1000)
    bool flipU = false, flipV = false;
    Vector3f up{0, 0, 1}; ///< the first link's z, normalised
    std::span<const Rope::Point> points;
    /// Type 2: the camera's world-to-view in game metres, and its inverse,
    /// whose rows 0 and 1 take the screen sides back to the world.
    const Matrix44f* view = nullptr;
    const Matrix44f* viewInverse = nullptr;
};

/// `sub_140E09B00` (ribbon), `sub_140E08C60` (cross), `sub_140E0A410`
/// (camera-facing) and `sub_140E08550` (tube): each point's vertices in the
/// game's order, and the triangles its index buffers draw over them.
void RopeBuildMesh(const RopeMeshInput& in, std::vector<RopeMeshVertex>& mesh, std::vector<u32>& tris);
/// Mesh vertex @p m of point @p p as the game's 48-byte record.
D4GameTrailVertex RopeRecord(const RopeMeshVertex& m, const Rope::Point& p);

} // namespace whiteout::flakes::renderer::particle::d4

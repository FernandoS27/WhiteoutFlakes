#pragma once

// ============================================================================
// A Diablo IV trail (`TrailDefinition`): knots laid behind its links as they
// move, a Catmull-Rom curve of 4N - 12 points through them, and one of four
// meshes along it: a ribbon, a cross, a camera-facing ribbon or a tube. The
// game's Trail_* functions (0x140DE3070-0x141393F60) in their order of
// operations; what is a reading rather than code is listed in
// D4_SUPPORT_PLAN.md §9 (P7.4).
// ============================================================================

#include "renderer/particle/base/particle_emitter.h"
#include "renderer/particle/d4/d4_emitter.h"
#include "renderer/particle/d4/d4_material_anim.h"

#include <array>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes::renderer::particle::d4 {

struct TrailDesc {
    std::string name;
    u32 flags = 0; ///< 1 never expires, 2 links freeze in the outro, 4 outro shrink, 0x10 ground snap
    f32 baseWidth = 0.0f;
    f32 textureRepeat = 0.0f;
    i32 circleSegments = 0;
    i32 segments = 0;
    DrawRange length, duration, systemDuration;
    Scalar systemDurationScalar, durationScalar, lengthScalar;
    f32 outroDuration = 0.0f;
    i32 type = 0;      ///< 0 ribbon, 1 cross, 2 camera-facing, 3 tube
    i32 spawnType = 0; ///< 1 by distance; any other by time (2 draws the duration)
    i32 normalAxis = 2;
    DrawRange sineAmplitude, sineFrequency, sineSpeed;
    u32 maxSystems = 0;
    f32 groundProbeOffset = 0.0f; ///< unk_5a7f188
    Path colorOverTime, colorOverLength, alpha, alphaOverLength, alpha2OverTime, alpha2OverLength;
    Path distortionOverLength, intensityOverTime, intensityOverLength;
    /// unk_3a6dc3c and unk_5ddd86f: their product is the colour gradient's V.
    Path gradientOverTime, gradientOverLength;
    Path scaleOverTime, scaleOverLength;
    Path worldVelocityOverTime, worldVelocityOverLength, localVelocityOverTime, localVelocityOverLength;
    Path headLag; ///< unk_e8edd27
    Path sineOverLength, sineOverTime;
    ParticleMaterialDesc material;
    /// What moves of that material; null when nothing does.
    std::shared_ptr<const MaterialAnimDesc> materialAnim;
};

class Trail final : public ParticleEmitter {
public:
    static constexpr i32 kMaxLinks = 8;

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
    };

    /// @p links is clamped to eight, as `Trail_Create` does; @p scalar is its
    /// event's `vecScalar`, scalar inputs 1 and 2.
    Trail(std::shared_ptr<const TrailDesc> desc, u32 seed, std::vector<Link> links,
          Vector2f scalar = {1.0f, 1.0f});

    void Update(f32 elapsed, f32 emissionScaler) override;
    i32 BuildGeometry(const BuildGeometryInput& in, std::vector<Vertex>& out) const override;
    void ResetParticles() override;
    EmitterDrawHeader DrawHeader() const override;
    i32 TotalAlive() const override {
        return dead_ ? 0 : m_;
    }

    const std::vector<Link>& Links() const {
        return links_;
    }
    /// This frame's link transforms, one per link, before Update reads them.
    void SetPoses(const std::vector<Pose>& poses);
    /// `Trail_StartOutro`: an effect's end, its duration or an eviction.
    void StartOutro();
    /// Stop following the links (cleanup 3), where they stand.
    void Detach() {
        detached_ = true;
    }
    /// Deleted: its system duration or its outro ran out.
    bool Finished() const {
        return dead_;
    }
    /// How long a point lives (+296).
    f32 Duration() const {
        return trailDuration_;
    }
    const TrailDesc& Desc() const {
        return *desc_;
    }

    // What the tests read.
    struct Knot {
        std::array<Vector3f, kMaxLinks> pos{}, normal{}, dir{};
    };
    struct Point {
        std::array<Vector3f, kMaxLinks> pos{}, normal{}, dir{};
        std::array<u8, 4> c0{}, c1{};
        f32 intensity = 0.0f, distortion = 0.0f, gradient = 0.0f, random = 0.0f;
        f32 dist = 0.0f; ///< world units, then 0..1 from the head
        f32 width = 0.0f;
    };
    const std::vector<Point>& Points() const {
        return points_;
    }
    i32 UsedKnots() const {
        return used_;
    }
    f32 Length() const {
        return length_;
    }
    f32 TailTravel() const {
        return travel_;
    }

private:
    void InitSystem();
    bool TickTime(f32 dt);
    void Step(f32 dt);
    void HeadLag(const Vector3f& wvT, const Vector3f& lvT);
    f32 Drift(const Vector3f& wvT, const Vector3f& lvT, f32 dt);
    void SetHeadKnot(const std::array<Pose, kMaxLinks>& pose);
    void PushKnot();
    void ResetKnots(f32 spawnClock);
    void Curve(bool resetThisFrame);
    void EvalPoint(i32 i, i32 seg, f32 t, const Knot& ph, const Knot& pt, const Knot& pb);
    void PointPaths();
    /// The outro's texture shrink, every builder's `f`.
    f32 OutroFactor() const;

    std::shared_ptr<const TrailDesc> desc_;
    std::vector<Link> links_;
    i32 l_ = 1; ///< links
    i32 n_ = 3; ///< knots
    i32 m_ = 0; ///< points, 4N - 12
    u32 seed_ = 0;
    Vector2f scalar_{1.0f, 1.0f}; // +608
    MwcRng rng_;
    bool dead_ = false;
    bool havePoses_ = false;
    bool detached_ = false;
    bool linked_ = false; ///< cur_ has taken the links once

    std::array<Pose, kMaxLinks> cur_{}, prev_{}, pending_{};
    std::array<Vector3f, kMaxLinks> headOffset_{};
    std::vector<Knot> knots_;
    std::vector<Point> points_;
    i32 used_ = 0;
    bool resetPending_ = true; ///< flag 2
    bool headFloating_ = false; ///< flag 4

    f32 clock_ = 0.0f; ///< the game time the spawn clock reads
    f32 length_ = 0.0f, travel_ = 0.0f, outroLength_ = 0.0f; // +240, +244, +248
    f32 age_ = 0.0f, sysDuration_ = 0.0f;                     // +268, +272
    bool inOutro_ = false, freeze_ = false;                   // +276, +465
    f32 outroTime_ = 0.0f, outroDuration_ = 0.0f;             // +280, +284
    f32 lastSpawn_ = 0.0f, carry_ = 0.0f;                     // +288, +292
    f32 trailDuration_ = 0.0f, trailLength_ = 0.0f, frac_ = 0.0f; // +296, +300, +304
    f32 random_ = 0.0f;                                       // +308
    f32 sineFreq_ = 0.0f, sineSpeed_ = 0.0f, sinePhase_ = 0.0f; // +312, +316, +320
    EvalCtx ctx_;                                             // +476
    MaterialAnim anim_;                                       // +88, +96

    // The path randoms (+324..+432), in Trail_InitSystem's order.
    f32 rColorT_ = 0, rColorL_ = 0, rAlpha_ = 0, rAlphaL_ = 0, rAlpha2T_ = 0, rAlpha2L_ = 0, rDistortL_ = 0;
    f32 rIntT_ = 0, rIntL_ = 0, rGradT_ = 0, rGradL_ = 0, rScaleT_ = 0, rScaleL_ = 0, rSineL_ = 0, rSineT_ = 0;
    f32 rHeadLag_ = 0;
    Vector3f rWorldT_{}, rWorldL_{}, rLocalT_{}, rLocalL_{};

    // The system paths' values (+436..+460).
    std::array<u8, 4> colorT_{}, color2T_{};
    f32 alphaT_ = 1.0f, alpha2T_ = 1.0f, intensityT_ = 1.0f, gradientT_ = 1.0f, scaleT_ = 1.0f, sineT_ = 1.0f;

    /// `a1+256`: point 0's tangent sign, kept across frames by the build.
    mutable Vector3f tangentRef_{0, 0, 1};
};

/// @brief `Trail_EvalPointCatmullRom` (0x141392DD0): @p o's position, normal
///        and direction at @p t of span @p seg of the @p used knots, @p links
///        links each. @p ph stands before knot 0, @p pt after the last and
///        @p pb after it; the knots either side of the span are first moved
///        to its ends' spacing (`sub_141392BE0`).
void TrailEvalPoint(std::span<const Trail::Knot> knots, i32 used, i32 links, i32 seg, f32 t, const Trail::Knot& ph,
                    const Trail::Knot& pt, const Trail::Knot& pb, Trail::Point& o);

/// One vertex of a trail's mesh as a `Trail_Build*` function writes it, in
/// game metres; the record keeps @p normal and @p tangent as snorm8.
struct TrailMeshVertex {
    Vector3f pos, normal, tangent;
    f32 across = 0.0f;
    i32 point = 0;
};

/// What the four builders read of a trail (the game's offsets in d4_trail.cpp).
struct TrailMeshInput {
    i32 type = 0; ///< @ref TrailDesc::type
    i32 links = 1;
    i32 circleSegments = 0;
    f32 base = 0.0f;   ///< @ref TrailDesc::baseWidth
    f32 scaleT = 1.0f; ///< the scale over time (+460)
    std::span<const Trail::Point> points;
    /// One a point: @ref TrailScreenSides' for type 2, @ref TrailTubeFrames' for type 3.
    std::span<const Vector3f> sides;
};

/// `Trail_ScreenSideVectors` (0x140DE65E0): each point's side across its
/// screen tangent, back in the world through @p view's right and up.
void TrailScreenSides(std::span<const Trail::Point> points, i32 links, const Matrix44f& view, f32 units,
                      std::vector<Vector3f>& sides);
/// `Trail_TubeFrames` (0x140DE5CE0): each point's ring axis. @p tangentRef is
/// the trail's +256, `Trail_PointTangent`'s sign at point 0.
void TrailTubeFrames(std::span<const Trail::Point> points, i32 links, Vector3f& tangentRef,
                     std::vector<Vector3f>& frames);
/// `Trail_BuildRibbon`, `Trail_BuildCross`, `Trail_BuildCameraRibbon` and
/// `Trail_BuildTube`: each point's vertices in the game's order, and the
/// triangles its index buffers draw over them. The cross moves @p tangentRef.
void TrailBuildMesh(const TrailMeshInput& in, Vector3f& tangentRef, std::vector<TrailMeshVertex>& mesh,
                    std::vector<u32>& tris);
/// The outro's texture shrink, every builder's `f`: 1, or the length over the
/// outro's while @p outro (+496, +240, +248).
f32 TrailOutroFactor(bool outro, f32 length, f32 outroLength);
/// A trail's or rope's 48-byte record, as the builders write one vertex.
D4GameTrailVertex TrailVertexRecord(const Vector3f& pos, const Vector3f& normal, const Vector3f& tangent,
                                    const std::array<u8, 4>& c0, const std::array<u8, 4>& c1, f32 u, f32 v,
                                    const Vector4f& values);
/// @ref TrailVertexRecord of mesh vertex @p m of point @p p: V along the
/// trail, 1 - repeat at the head and 1 at the tail, shrunk by @p f.
D4GameTrailVertex TrailRecord(const TrailMeshVertex& m, const Trail::Point& p, f32 repeat, f32 f);

} // namespace whiteout::flakes::renderer::particle::d4

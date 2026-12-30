#pragma once

// ============================================================================
// RibbonDesc — one emitter's statics, converted once at load and never
// rewritten.
//
// Both public configs (`RibbonEmitterConfig` for the MDX/`.m2` shape,
// `Sc2RibbonEmitterConfig` for `RIB_`) land here through the DescFrom*Config
// pair, which is where the raw file words become named bits: everything
// downstream reads `m3::RibbonFlag` and the enums in ribbon_constants.h, never
// a hex literal (SC2_PARTICLE_DESIGN.md R7).
//
// The WC3<->WoW sub-dialect rides here too, as `behavior`. It used to be a
// second constructor argument beside the desc, which meant an SC2 emitter was
// handed a WC3 behaviour POD that described neither of the runtimes it runs —
// two selectors that had to agree (R1). RIBBON_SERVICE.md 3.1 specified it as
// a desc field from the start.
// ============================================================================

#include "core/ribbon_dialect.h"
#include "renderer/ribbon/ribbon_constants.h"
#include "renderer/ribbon/ribbon_types.h"
#include "types.h"
#include "whiteout/flakes/model_types.h"
#include "whiteout/flakes/types.h"
#include "whiteout/models/m3/structures/base.h"

#include <algorithm>
#include <vector>

namespace whiteout::flakes::renderer::ribbon {

namespace m3 = ::whiteout::m3;

using RibbonBehavior = core::RibbonBehavior;

/// @brief Static description of one emitter, format-neutral.
///
/// `RibbonEmitterConfig` (the public MDX-shaped type) converts into this via
/// DescFromWc3Config; the M2 adapter fills the same fields from its own record.
struct RibbonDesc {
    f32 edgesPerSecond = 10.0f;
    f32 edgeLifespan = 1.0f;
    f32 gravity = 0.0f;
    i32 rows = 1, cols = 1;

    /// What the strip is drawn with; the simulation reads none of it.
    i32 textureId = -1;
    i32 filterMode = 0;
    bool unshaded = false;
    bool twoSided = true;
    /// The colour is a display value the strip takes as linear light, as
    /// `EmitterDesc::decodesColor` says.
    bool decodesColor = false;
    effects::WowRibbonMaterial wow;
    i32 priorityPlane = 0;

    /// Which family of stage variants runs this emitter. Set at registration,
    /// never re-derived — and the ONLY thing that says which machine this is
    /// (R1). Wc3 covers WC3 and WoW; which of those two is `behavior` below.
    enum class Family : u8 { Wc3, Sc2 };
    Family family = Family::Wc3;

    /// The WC3<->WoW sub-dialect, answered by the profile at registration. It
    /// describes the Wc3 family's stage variants only; an Sc2 desc leaves it at
    /// its default, which no SC2 stage reads.
    RibbonBehavior behavior = RibbonBehavior::Wc3();

    /// @brief StarCraft II statics (read only when family == Sc2). Field
    ///        semantics per SC2_RIBBON_RE.md; everything animated arrives per
    ///        frame in RibbonState::sc2.
    ///
    /// The raw bits are kept as WhiteoutLib's enums rather than as `u32`, so a
    /// consumer names the bit it wants and the compiler catches the wrong word
    /// (SC2_PARTICLE_DESIGN.md R7). The predicates below say what each bit
    /// does, once.
    struct Sc2 {
        /// RIB_'s material ref resolved to M3SurfaceTable entries at
        /// registration: `m3SurfaceCount` rows from `m3Surface`, one per
        /// composite section, each drawn as its own pass. -1 = no table
        /// (draws route down the BLS path).
        i32 m3Surface = -1;
        i32 m3SurfaceCount = 1;
        /// Heroes' vertex: UV 2 and UV 3 are coordinates of their own
        /// (ribbon.fx:492-505), where StarCraft II repeats the strip's.
        bool heroesUv = false;
        /// The table has no standard form for the material (a DIS_, VOL_ or
        /// TER_): the ribbon simulates and draws nothing.
        bool unresolved = false;

        // ---- raw bits, read through the enums (R7) ----
        m3::RibbonFlag flags{};
        m3::RibbonAdditionalFlag additionalFlags{};

        m3::RibbonType ribbonType = m3::RibbonType::Billboard;
        CullMethod cullMethod = CullMethod::Time;
        SimTechnique simTechnique = SimTechnique::GpuOnly; ///< Run once at load.
        f32 divisions = 20.0f;   ///< Authored density (RIB_+0x198).
        i32 edges = 5;
        f32 innerRadius = 0.5f;
        /// Indexed by @ref MidChannel; plain floats, ≤ @ref kMidTimeCeil.
        f32 midTime[MidChannel::kCount] = {0.5f, 0.5f, 0.5f, 0.5f};
        f32 midHold[MidChannel::kCount] = {0, 0, 0, 0};
        u8 sizeSmoothing = 0, colorSmoothing = 0;
        f32 drag = 1.0f, mass = 1.0f; ///< Static; drag clamped ≥ kDragFloor.
        Vector3f gravity3 = {0, 0, 0}; ///< Only .z reaches the analytic path.
        f32 friction = 1.0f, bounce = 0.0f;
        f32 noiseAmplitude = 0, noiseFrequency = 0, noiseCoherence = 0,
            noiseEdge = 1.0f;
        /// Indexed by @ref WaveChannel. 0 = off.
        u32 waveTypes[WaveChannel::kCount] = {0, 0, 0, 0, 0};
        u8 lodReduce = 0, lodCut = 0; ///< Table ROW indices, not factors.
        bool hasSpline = false;
        /// SRIB record 0 — the only one the runtime ever reads.
        Sc2SplineRibbonConfig spline;
        /// `CRibbon_Init`'s bound on `maxLength` over every sequence (O16): the
        /// length-mode pre-roll's numerator. 0 for time mode and splines.
        f32 maxLengthBound = 0;
        /// Per sequence, what the pre-roll budgets from: the lifetime track's
        /// peak and the launch speed's trough. A sequence past them takes the
        /// frame's sampled value, which is the init where nothing is keyed.
        std::vector<f32> lifetimePeaks, speedTroughs;
        /// The force fields (OP16b): the channel mask the collection matches
        /// (`RIB_+0x174`, the fallback pair — nonzero is what arms it), the
        /// world search (a world channel in the primary pair at `+0x170`),
        /// and the model's fields the local list holds.
        u32 forceMask = 0;
        bool forceWorldSearch = false;
        std::vector<u16> localForceFields;

        /// A replay's knobs (EDIT_MODE_SC2_EFFECTS_PLAN.md X8, the ribbon
        /// forecast), which a live emitter leaves at their defaults: the spawn
        /// pre-roll at all, and without it the lead the live one's gave its
        /// clock; the death and the cut moved out by `extension` while the
        /// period and the look keep the true values; the segment count scaled.
        struct Replay {
            bool catchUp = true;
            f32 timeOffset = 0.0f;
            f32 extension = 1.0f;
            f32 divisionsScale = 1.0f;
            /// A spline's age, set at its tick rather than run up to (< 0: run).
            f32 splineAge = -1.0f;
        } replay;

        bool Has(m3::RibbonFlag f) const {
            return (static_cast<u32>(flags) & static_cast<u32>(f)) != 0;
        }
        bool Has(m3::RibbonAdditionalFlag f) const {
            return (static_cast<u32>(additionalFlags) & static_cast<u32>(f)) != 0;
        }

        /// `RIB_` `SwapYawPitch` (0x8000), once named `UseLocator`: it
        /// exchanges the yaw and pitch operands of the emission basis
        /// (SC2_RIBBON_RE.md §3.2, oracle O4).
        bool SwapsYawPitch() const {
            return Has(m3::RibbonFlag::SwapYawPitch);
        }
        /// Where a segment is anchored. Nearly every shipped hero ribbon is
        /// world-space: the strip traces the emitter's path through space.
        bool IsWorldSpace() const {
            return Has(m3::RibbonAdditionalFlag::WorldSpace);
        }
        bool InheritsParentVelocity() const {
            return Has(m3::RibbonFlag::InheritParentVelocity);
        }
        bool CollidesTerrain() const {
            return Has(m3::RibbonFlag::CollideTerrain);
        }
        /// The spawn pre-roll (CatchUpEmission) is armed at all.
        bool SimulatesInit() const {
            return Has(m3::RibbonFlag::SimulateInit);
        }
        /// Length mode maxes V with the time fraction rather than replacing it.
        bool UsesLengthAndTime() const {
            return Has(m3::RibbonFlag::UseLengthAndTime);
        }
        /// One predicate for "this ribbon authored noise" — the same test that
        /// demotes the technique to Legacy, so BUILD and the selector can never
        /// disagree about it.
        bool HasNoise() const {
            return noiseAmplitude > kNoiseThreshold;
        }
        /// The twist channel's mid-time, raw: the game reads it with no
        /// fallback, and 0 is a plain linear twist from mid to end.
        f32 RotationMidTime() const {
            return midTime[MidChannel::Rotation];
        }
    } sc2;
};

/// @brief The cross-section one strip is expanded through: which shape, how
///        many ring vertices, and which frame branch.
///
/// Both BUILD paths derived this independently — the trail from its technique,
/// the spline with `smoothPath` pinned true — which is how the ring-count rule
/// (a star holds one inner and one outer point per authored edge) came to be
/// written twice.
struct Sc2Section {
    m3::RibbonType xsec = m3::RibbonType::Billboard;
    i32 ringEdges = 1;     ///< 1 for a flat strip; the ring size for a tube.
    bool tube = false;     ///< Cylinder or star: a closed ring, bridged rung to rung.
    bool smoothPath = false; ///< Ribbon.fx:457's non-flattened frame branch.

    /// `BuildCrossSection`'s point count: the two corners of a flat strip, or
    /// the ring plus its closing copy.
    i32 Verts() const {
        return tube ? ringEdges + 1 : 2;
    }
};

/// @p smoothPath is the caller's (@ref UsesSmoothFrame): a trail takes it per
/// technique, a spline never.
inline Sc2Section Sc2SectionFor(const RibbonDesc::Sc2& s, bool smoothPath) {
    Sc2Section sec;
    sec.xsec = s.ribbonType;
    sec.tube = (s.ribbonType == m3::RibbonType::Cylinder ||
                s.ribbonType == m3::RibbonType::Star);
    const i32 baseEdges =
        sec.tube ? std::clamp(s.edges, kRingEdgeMin, kRingEdgeMax) : 1;
    // BuildCrossSection type 3: a star ring holds 2·edges points, one inner
    // and one outer per authored edge.
    sec.ringEdges = (s.ribbonType == m3::RibbonType::Star) ? baseEdges * 2 : baseEdges;
    sec.smoothPath = smoothPath;
    return sec;
}

/// The section BUILD draws round one node, in render space: a flat strip's
/// two edges for a camera looking along @p cameraDir, or a tube's
/// `sec.ringEdges` ring points (`EmitTubeStrip`'s). For a host that draws a
/// strip the way the runtime will (EDIT_MODE_SC2_EFFECTS_PLAN.md X8).
void Sc2SectionPoints(const Sc2Section& sec, const Vector3f& pos, const Vector3f& tangent, const Vector3f& up,
                      f32 halfWidth, f32 twist, f32 innerRadius, const Vector3f& cameraDir,
                      std::vector<Vector3f>& out);

/// `CRibbon_Init`'s element cap (O16): the CPU vertex budget, 0x200000 bytes of
/// 120-byte vertices per section point, and for a tube the 0x4000-index limit.
inline u32 MaxSegmentsSc2(const Sc2Section& sec) {
    const u32 byVerts = 0x200000u / (120u * static_cast<u32>(sec.Verts()));
    return sec.tube ? (std::min)(byVerts, 0x4000u / (2u * static_cast<u32>(sec.ringEdges)))
                    : byVerts;
}

/// @brief Convert the public MDX-shaped config into the neutral desc.
/// @param linearScene What it draws into is linear light (`decodesColor`).
RibbonDesc DescFromWc3Config(const RibbonEmitterConfig& cfg, bool linearScene = false);

/// @brief `Ribbon_SelectSimTechnique`, verbatim from the truth table oracle
///        O1 pins (`tools/sc2_ribbon_oracle/golden/o1_simtech.json`):
///        0 GPU-only, 1 spline, 2 mixed (length), 3 mixed precomputed
///        tangent, 4 legacy CPU. CPU-side 0/2/3 share one integrator; the id
///        is kept where behaviour differs. Note the forces operand is the
///        FALLBACK pair dword and the noise compare is strictly-greater than
///        float32(0.001) — both settled by the oracle, not by the wiki.
SimTechnique SelectSc2SimTechnique(const Sc2RibbonEmitterConfig& cfg);

/// @brief Convert the public SC2 config into a Family::Sc2 desc — including
///        the load-time technique derivation. `m3Surface`/`priorityPlane` are
///        stamped by the loader, which owns the surface table.
RibbonDesc DescFromSc2Config(const Sc2RibbonEmitterConfig& cfg);

} // namespace whiteout::flakes::renderer::ribbon

#pragma once

// ============================================================================
// Life (EDIT_MODE_SC2_EFFECTS_PLAN.md X6, D§8): one StarCraft II particle's
// life, birth to death, in five lanes, each the runtime's own per-particle
// interpolation (`vs::InterpolateValue`, its float3 overload for the colour)
// on the keys the element stores; and the flipbook, which the material decides.
// ============================================================================

#include "edit/effect_look.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>

#include <optional>
#include <string>
#include <vector>

namespace whiteout::flakes::edit {

/// The flipbook as the runtime decides it: the cells walk only when a filled
/// layer of the system's material maps the particle flipbook and the grid has
/// both its counts.
struct Sc2FlipbookStatus {
    bool grid = false;
    bool mapped = false;
    /// The material bound to the system's slot in the profile, and its first
    /// filled layer (what *Play as a flipbook* maps), with that layer's image.
    u32 material = ~0u;
    i32 layer = -1;
    std::string texture;
    bool Plays() const {
        return grid && mapped;
    }
};
Sc2FlipbookStatus Sc2FlipbookOf(const wem::Document& document, u32 model, wem::ProfileId profile,
                                const wem::Sc2ParticleEmitterPayload& p);
/// *Play as a flipbook*: the material's block with its first filled layer
/// mapped to the particle flipbook. Nothing when it has no such layer.
std::optional<wem::native::M3Material> Sc2FlipbookBlock(const wem::Document& document, u32 model,
                                                        wem::ProfileId profile, const wem::Sc2ParticleEmitterPayload& p);

/// One moment of the life: the colour (0 to 1), its alpha, the size (full
/// width, the record's units), the turn (radians) and the flipbook cell the
/// build picks (-1 with no flipbook playing).
struct Sc2LifePoint {
    f32 age = 0.0f;
    Vector3f colour{1, 1, 1};
    f32 alpha = 1.0f;
    f32 size = 0.0f;
    f32 turn = 0.0f;
    i32 cell = -1;
};
/// @p samples + 1 moments, birth to death, from @p keys (`Sc2ElementKeysOf`).
std::vector<Sc2LifePoint> Sc2LifeLanes(const wem::Sc2ParticleEmitterPayload& p, const Sc2ElementKeys& keys,
                                       u32 samples, bool flipbookPlays);
/// A lane's mid time, hold (the half width) and smoothing, by the runtime's
/// mid order: 0 size, 1 colour, 2 alpha, 3 rotation. Alpha runs the colour's
/// smoothing, as the record and the Art Tools do.
inline f32& Sc2LaneMid(wem::Sc2ParticleEmitterPayload& p, u32 lane) {
    return lane == 0 ? p.sizeMidTime : lane == 1 ? p.colorMidTime : lane == 2 ? p.alphaMidTime : p.rotationMidTime;
}
inline f32& Sc2LaneHold(wem::Sc2ParticleEmitterPayload& p, u32 lane) {
    return lane == 0   ? p.sizeMidHoldTime
           : lane == 1 ? p.colorMidHoldTime
           : lane == 2 ? p.alphaMidHoldTime
                       : p.rotationMidHoldTime;
}
inline wem::Sc2Smoothing& Sc2LaneSmoothing(wem::Sc2ParticleEmitterPayload& p, u32 lane) {
    return lane == 0 ? p.sizeSmoothing : lane == 3 ? p.rotationSmoothing : p.colorSmoothing;
}
inline bool Sc2HoldMode(wem::Sc2Smoothing mode) {
    return mode == wem::Sc2Smoothing::LinearWithHold || mode == wem::Sc2Smoothing::BezierWithHold;
}


/// The walk's three cells, 0-based, as the Art Tools name them: the runtime
/// starts at Start (`flipbookStartInitIndex`), passes Mid at the flipbook's
/// mid time (`flipbookStartStopIndex`) and ends at End (`flipbookEndInitIndex`);
/// `flipbookEndStopIndex` nothing reads.
struct Sc2FlipbookWalk {
    u32 start = 0;
    u32 mid = 0;
    u32 end = 0;
};
Sc2FlipbookWalk Sc2WalkOf(const wem::Sc2ParticleEmitterPayload& p);
/// Writes the four indices, the dead one with End, as the Art Tools' second
/// interval ends.
void SetSc2Walk(wem::Sc2ParticleEmitterPayload& p, const Sc2FlipbookWalk& walk);

} // namespace whiteout::flakes::edit

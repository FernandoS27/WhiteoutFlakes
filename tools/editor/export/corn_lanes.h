#pragma once

// ============================================================================
// A CORN node's lanes, game-neutral (M2_CORN_EMITTER_DESIGN.md §8,
// SC2_CORN_EXPORT_DESIGN.md §4.3).
//
// The game hands an effect five tracks of its node — KPPL, KPPE, KPPS, KPPC and
// KPPA, each on its own timeline — and the effect decides what they mean (the
// user's rule: `Game.*` attributes are lanes). So a CORN node carries seven
// animated floats: KPPL, KPPE, KPPS and KPPA one each, KPPC three on one
// timeline. Which source track rides which lane is each crossing's plan; this
// is the vocabulary they share and the writing of a lane's channel.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/nodes/emitters.h>

#include <string>
#include <vector>

namespace whiteout::flakes {

/// The seven floats: KPPL, KPPE, KPPS, KPPC's three, KPPA.
enum class CornLane : u8 { Lifespan, EmissionRate, Speed, ColorX, ColorY, ColorZ, Alpha, Count };
inline constexpr std::size_t kCornLaneCount = static_cast<std::size_t>(CornLane::Count);

/// The CFX expression that reads @p lane: `Wc3.Attributes.EmissionRateMultiplier`,
/// `Wc3.Attributes.ColorMultiplier.x`, ...
std::string CornLaneRead(CornLane lane);
/// The `Game.*` attribute a lane is carried by.
std::string CornLaneAttribute(CornLane lane);

/// Whether @p lane is one of KPPC's three.
inline bool CornLaneIsColour(CornLane lane) {
    return lane == CornLane::ColorX || lane == CornLane::ColorY || lane == CornLane::ColorZ;
}

/// What a node plays: its file, archive-relative, and which of the file's
/// effects, named by a row on @ref lane's static (`Count`: the file has one).
struct CornEffectUse {
    std::string path;
    CornLane lane = CornLane::Count;
    f32 row = 0.0f;
};

/// Points @p corn at @p use, over the statics it has: a row's lane is one that
/// no track of the node is on.
void PlayCornEffect(::whiteout::models::wem::Wc3CornEmitterPayload& corn, const CornEffectUse& use);

/// The track target a CORN node's @p lane is keyed as.
::whiteout::models::wem::TrackTarget CornLaneTarget(u32 node, CornLane lane);

/// A sub-track of @p channel from @p times and one value vector per time.
::whiteout::models::wem::SubTrack CornSubTrack(u32 channel, ::whiteout::models::wem::Interpolation interp,
                                               const std::vector<f32>& times,
                                               const std::vector<std::vector<f32>>& values);

/// Keys the colour CORN node @p node of @p model holds still, where its lanes or
/// @p row, the lane its row is on, say anything with it. The game writes a unit's tint, white mostly, over the
/// colour of every emitter of its model (`ModelSetVertexColor`, 0x1402D7420), and
/// writes a track back each frame only from two keys on (`SetPopcornValues`,
/// 0x1403A11E0): a static, or a lone key, is lost. Called last, on a node of ours.
void HoldCornColour(::whiteout::models::wem::Document& doc, u32 model, u32 node, CornLane row);

/// Drops channel @p id of @p model, its sub-tracks in every clip with it.
void RemoveCornChannel(::whiteout::models::wem::Document& doc, u32 model, u32 id);

} // namespace whiteout::flakes

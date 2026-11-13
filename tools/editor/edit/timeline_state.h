#pragma once

// ============================================================================
// Where the Animations workspace is looking, per document
// (EDIT_MODE_ANIMATIONS_DESIGN.md §8.3): the timeline's clip, playhead, key
// selection and options (`EditSession::Timeline`).
// ============================================================================

#include "edit/anim_keys.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/profile.h>
#include <string>
#include <vector>

namespace whiteout::flakes::edit {

/// One clip of the mix beside the timeline's (WEM_ANIMATION_RUNTIME_DESIGN.md
/// §7.4, `anim_mix.h`).
struct MixPlay {
    /// A `Document::clips` index, and its name, which finds it again when the
    /// clips renumber.
    u32 clip = ::whiteout::models::wem::kInvalidIndex;
    std::string name;
    f32 weight = 1.0f;
    /// Milliseconds it runs ahead of the timeline's playhead.
    i32 offsetMs = 0;
    bool loop = true;
};

/// The timeline's unit: milliseconds, or frames at one of the rates games play.
/// A frame scale always snaps to its frame.
enum class TimeScale : u8 { Milliseconds, Fps30, Fps50, Fps60 };

/// Frames per second of @p scale, or 0 for milliseconds.
constexpr u32 FramesPerSecond(TimeScale scale) {
    switch (scale) {
    case TimeScale::Fps30:
        return 30;
    case TimeScale::Fps50:
        return 50;
    case TimeScale::Fps60:
        return 60;
    default:
        return 0;
    }
}

/// What the track bar shows keys for (EDIT_MODE_TVANIM_DESIGN.md §6.3): the
/// selected nodes, or the layer the TVAnim Editor is on. It follows what was
/// acted on last.
enum class TimelineSubject : u8 { Nodes, TextureAnimation };

/// Where the Animations workspace is looking (§8.3). Per document, like the rest
/// of the session, and not journalled: it records where the user is, not what
/// the model is.
struct TimelineState {
    /// The timeline's animation or global loop, a `Document::clips` index.
    u32 clip = ::whiteout::models::wem::kInvalidIndex;
    /// The playhead, in whole milliseconds (§1.2): what the file can hold, and
    /// what the pose request is made at.
    u32 ms = 0;
    std::vector<KeyRef> keys;
    /// The track bar's subject, and for a texture animation the layer: its
    /// material slot and the feature's id, which no edit renumbers.
    TimelineSubject subject = TimelineSubject::Nodes;
    u32 subjectSlot = ::whiteout::models::wem::kInvalidIndex;
    u32 subjectFeature = ::whiteout::models::wem::kInvalidIndex;
    u8 filter = kTrsAll;
    bool snap = true;
    f32 snapStep = 1.0f / 30.0f; ///< Seconds: a 30 fps frame by default.
    TimeScale scale = TimeScale::Milliseconds;
    /// Play the animation on repeat whatever its Looping flag says (§4.5).
    bool loop = true;
    /// Game preview (WEM_ANIMATION_RUNTIME_DESIGN.md §7.3): the actor built
    /// from the copy an export would write, played by the game's own runtime,
    /// and the pose feed off.
    bool gamePreview = false;
    /// The clips played beside this one (§7.4): a preview of motion, oldest
    /// first.
    std::vector<MixPlay> extra;
    /// The active sequence the timeline last left the actor on. Another one on
    /// entering the workspace means a sequence was picked in Preview since, and
    /// the timeline follows it.
    i32 sequence = -1;
    /// The clip's container a channel it does not key yet is keyed into
    /// (EDIT_MODE_SC2_PROFILE_PLAN.md S6.3): a layer of a clip kept as
    /// authored. 0, the default, for every other.
    u32 container = 0;
};

/// The step every time the timeline writes is rounded to, in milliseconds: one
/// frame in a frame scale, the snap step otherwise.
inline f32 SnapStepMs(const TimelineState& timeline) {
    const u32 fps = FramesPerSecond(timeline.scale);
    return fps ? 1000.0f / static_cast<f32>(fps) : timeline.snapStep * 1000.0f;
}
/// Whether the timeline snaps, before Ctrl inverts it for a drag.
inline bool SnapOn(const TimelineState& timeline) {
    return timeline.snap || FramesPerSecond(timeline.scale) != 0;
}

} // namespace whiteout::flakes::edit

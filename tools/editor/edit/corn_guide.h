#pragma once

// ============================================================================
// A PopcornFX emitter's animation-visibility guide (CORN `animVisibilityGuide`)
// as a default and a list of exceptions, which is how the 3ds Max exporter's
// "Animation Visibility Guide" rollout edits it.
//
// The game reads the string as comma tokens: `Always=On|Off` is the default,
// and each other `name=On|Off` names an animation that flips it
// (`ParseAnimationStates`, CornEffectsEmitter::ParseAnimVisibilityGuide). Only
// the names set OPPOSITE the default are ever searched, and a name matches any
// animation whose name contains it, case-insensitively — "Stand" covers
// "Stand Ready" and "Stand - 2". Device-free.
// ============================================================================

#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::edit {

struct CornGuide {
    /// Visible in every animation no exception names.
    bool alwaysOn = true;
    /// The names that flip it, in the order the string gave them.
    std::vector<std::string> exceptions;
};

/// @p guide as the game reads it. A name set the same way as the default is
/// dropped — the game never searches for it — and so is a repeat.
CornGuide DecodeCornGuide(std::string_view guide);

/// The string the Max exporter writes: `Always=On`, then each exception with
/// the opposite state, `, `-separated.
std::string EncodeCornGuide(const CornGuide& guide);

/// Whether @p exception names @p animation: the game's substring match.
bool CornGuideMatches(std::string_view exception, std::string_view animation);

/// Whether the effect plays during @p animation.
bool CornGuideShows(const CornGuide& guide, std::string_view animation);

} // namespace whiteout::flakes::edit

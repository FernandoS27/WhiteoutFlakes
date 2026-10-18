#pragma once

// ============================================================================
// The clips an export dialog's Animations tab lists, and the names an export
// writes them under: asked of the passes the export itself runs, so the tab
// and the file agree.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>

#include <string>
#include <vector>

namespace whiteout::flakes {

/// How an export names the clips it writes.
enum class ClipNaming : u8 {
    Mdx, ///< Warcraft III's (`cross::CrossM2Sequences`).
    M3,  ///< StarCraft II's (`RestateClipNamesForM3`).
    Own, ///< As the model names them: glTF and FBX.
};

/// What a World of Warcraft animation is, by the name Warcraft III's table
/// gives it.
enum class ClipKind : u8 {
    Basic,     ///< One the games play on their own: Stand, Walk, Attack, Spell, Death...
    Cinematic, ///< Named `Cinematic ...`: for cinematics and triggers.
    Other,     ///< One the table does not name, which keeps its own.
};

ClipKind KindOfClip(const ::whiteout::models::wem::Clip& clip);

/// Whether the tab lists @p clip: an animation, never a global loop, which
/// plays under every one.
bool ListsClip(const ::whiteout::models::wem::Clip& clip);

/// @p document's clips with none of their tracks: what naming them reads.
::whiteout::models::wem::Document ClipsOf(const ::whiteout::models::wem::Document& document);

/// The name @p naming writes each clip of @p clips (a `ClipsOf`) under, once
/// those @p keep says no to are left out, as the export leaves them out before
/// it names any; empty for those.
std::vector<std::string> ExportedClipNames(const ::whiteout::models::wem::Document& clips,
                                           const std::vector<bool>& keep, ClipNaming naming);

} // namespace whiteout::flakes

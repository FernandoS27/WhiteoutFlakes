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
    Mdx, ///< Warcraft III's (`cross::CrossM2Sequences`, `io::CrossDiabloSequenceNames`).
    M3,  ///< StarCraft II's (`RestateClipNamesForM3`).
    Own, ///< As the model names them: glTF and FBX.
};

/// What an animation is to Warcraft III: World of Warcraft's by the name its
/// table gives it, Diablo's by its intent (`io::DiabloClipIntents`).
enum class ClipKind : u8 {
    Basic,     ///< One the games play on their own: Stand, Walk, Attack, Spell, Death...
    Cinematic, ///< Named `Cinematic ...`: for cinematics and triggers.
    Other,     ///< One nothing names, which keeps its own.
};

/// Each of @p document's clips'.
std::vector<ClipKind> ClipKindsOf(const ::whiteout::models::wem::Document& document);

/// Which of @p clips an export to Warcraft III or StarCraft II starts with:
/// Diablo IV's movement keys (`AnimKey_*`) in the stance shown, the other
/// stances', the mounts' and its hundreds of powers being for the user to add;
/// every clip of any other model.
std::vector<bool> StartingClips(const ::whiteout::models::wem::Document& clips);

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

/// The name an export to Warcraft III writes each clip of @p staged under: the
/// one its dialog gave (`io::kExportClipName`), else the crossing's. For what
/// is made before the crossing names them.
std::vector<std::string> WrittenClipNames(const ::whiteout::models::wem::Document& staged);

} // namespace whiteout::flakes

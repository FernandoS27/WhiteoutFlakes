#pragma once

// ============================================================================
// File > New: a model made from nothing (EDIT_MODE_DESIGN.md §1.3).
//
// Every other document in this viewer arrives as a file. This one is authored
// in the editor, and the one question it cannot answer for itself is WHICH
// PROFILE it is authored in -- a document's materials, its `.mdx` generation
// and the game its textures resolve against are all that one answer, and
// nothing about an empty model implies it. So New asks, and the profiles it
// offers are `edit::EditableProfile`'s: a model made to be edited is made in
// a profile the editor edits, or it opens read-only in its own tab.
//
// What it makes is a SCAFFOLD, not a blank: a root bone, because the first
// mesh created binds to the model's first one and a geoset bound to nothing
// has no palette for the file to write, and one animation, because a Warcraft
// III model without a sequence is not one the game can use. Neither is a
// special case of anything -- the bone is `edit::BeginDraft`'s bone and the
// clip is `edit::AddClip`'s clip, so what New makes and what the Create tab
// and Sequences make are the same thing.
//
// Device-free, like the rest of `edit/`: a document goes out, and the tab, the
// spawn and the entry into Edit Mode are the host's (ui/new_model_dialog.h).
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/profile.h>

#include <span>
#include <string>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

/// The profiles New offers, in the order the prompt lists them. Every one of
/// them satisfies @ref EditableProfile, and every profile that satisfies it is
/// here: New exists to reach the editor, so the two lists are one list. Less
/// StarCraft II and Heroes in a build with `.m3` compiled out, which has
/// nothing to draw them with.
std::span<const wem::ProfileId> NewModelProfiles();

/// What New asks for.
struct NewModelSpec {
    /// Warcraft III's classic generation, of those offered: it is the profile the
    /// largest body of Warcraft III content is authored in, and an `.mdx`
    /// written at its version is one every build of the game reads.
    wem::ProfileId profile = wem::ProfileId::Wc3Classic;
    /// The document's, the model's, and the tab's. Blank takes @ref kDefaultName.
    std::string name;
};

/// What an unnamed new model is called, in the file and on its tab.
inline constexpr const char* kDefaultName = "Untitled";

/// A document holding one model authored in @p spec.profile: the profile
/// declared and default, its material set present and empty, a root bone and
/// one animation. No mesh, no material slot and no texture -- those are what
/// the workspaces are for.
wem::Document NewModelDocument(const NewModelSpec& spec);

} // namespace whiteout::flakes::edit

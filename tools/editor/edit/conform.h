#pragma once

// What a document is given before it is edited: one bind frame per node, no
// rest turn left in `local.rotation`, the frames its FaceFX actor fits at, a
// rig record and how each bone is drawn. All of it is found once: a document
// that has it is left as it is, so the task that makes one conforms it, and
// the session asks again for the ones nobody did.

namespace whiteout::models::wem {
struct Document;
}

namespace whiteout::flakes::edit {

/// The bind frame rows (EDIT_MODE_BIND_ORIENTATION_PLAN.md BO2, BO7).
void ConformBinds(::whiteout::models::wem::Document& document);

/// Each model's rig record (EDIT_MODE_AUTO_IK_PLAN.md P3) and bone display
/// (EDIT_MODE_RIGGING_DESIGN.md §3-§4). A rig is told by how it moves, so this
/// samples clips: the slow half.
void ConformRigs(::whiteout::models::wem::Document& document);

/// Both, in the order each reads the other.
void ConformForEditing(::whiteout::models::wem::Document& document);

} // namespace whiteout::flakes::edit

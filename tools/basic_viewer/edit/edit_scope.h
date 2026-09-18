#pragma once

// ============================================================================
// §1.1's predicate: which documents Edit Mode is available for, and why not.
//
//   Editable(document, profile) :=
//         profile is Wc3Classic or Wc3Reforged      // §1.2 — the scope
//      && document.carries(profile)                 // no DeriveProfile in the view path
//      && document.models[0].nodes.rig == PivotRelative   // no RetargetSkeleton either
//
// The last two are not bureaucracy. `BuildWemSource` derives a missing material
// set and retargets a mismatched rig INTO A SCRATCH COPY before it converts, so
// a document that needs either is drawn from something the session does not
// hold — and the overlay would then draw markers from one skeleton over a model
// posed by another. Editing requires that the picture and the buffer be the
// same object, and these are the two ways they stop being it.
//
// One function, so the Edit button's enabled state, the tooltip that says why
// not, and the entry itself cannot disagree. Widening the scope is editing this
// predicate plus whatever §14.1 lists for the profile being added — never a
// second code path.
//
// Split out of edit_document.h so it stays free of the renderer's service layer
// and a device-free test can compile it on its own.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/profile.h>

namespace whiteout::models::wem {
struct Document;
}
namespace whiteout::flakes::renderer::model {
struct Actor;
}

namespace whiteout::flakes {
struct DocumentState;
}

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

/// Which of the three conditions failed, or that none did.
enum class EditRefusal : u8 {
    None,
    /// The profile is out of scope (§1.2).
    Profile,
    /// Shown as a profile the document does not carry — a derive.
    Derived,
    /// Shown through a skeleton retarget.
    Retargeted,
    /// There is nothing here to edit: an effect, or an empty document.
    NoModel,
};

/// The i18n key that says why, one per condition. Empty for @ref
/// EditRefusal::None — a greyed-out button with no reason is the support
/// question this design is trying not to generate.
const char* EditRefusalKey(EditRefusal refusal);

/// §1.2's scope, on its own: `Wc3Classic` or `Wc3Reforged`.
bool EditableProfile(wem::ProfileId profile);

/// The predicate over a parsed document.
EditRefusal EditRefusalFor(const wem::Document& document, wem::ProfileId profile);

/// The same three conditions, answered for the document on screen.
///
/// A tab opened from an interchange file keeps the document it was opened from
/// and the profile it was picked at, so the predicate above answers directly.
/// A native `.mdx` has no document yet — `fromMdx` builds one on entry — and it
/// satisfies the last two conditions by construction: the converter declares
/// the profiles it drew and always produces a `PivotRelative` tree. What is
/// left is which Warcraft III generation, and that is the render mode's answer
/// (§2): entering Edit Mode changes what the model *is*, not what it looks like.
///
/// @p hd is the scene's current render mode. @p profile, when given, receives
/// the profile the entry would use — meaningful only on @ref EditRefusal::None.
EditRefusal EditRefusalForLoaded(const DocumentState& state, const renderer::model::Actor* actor,
                                 bool hd, wem::ProfileId* profile = nullptr);

} // namespace whiteout::flakes::edit

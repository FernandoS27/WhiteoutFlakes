#pragma once

// ============================================================================
// §1.1's predicate: which documents Edit Mode is available for, and why not.
//
//   Editable(document, profile) :=
//         profile is a Warcraft III one, Generic, StarCraft II or Heroes   // §1.2 — the scope
//      && document.carries(profile)                 // no DeriveProfile in the view path
//      && document.models[0].nodes.rig == EditedRig(profile)   // no RetargetSkeleton either
//
// The last two are not bureaucracy. `BuildWemSource` derives a missing material
// set and retargets a mismatched rig INTO A SCRATCH COPY before it converts, so
// a document that needs either is drawn from something the session does not
// hold — and the overlay would then draw markers from one skeleton over a model
// posed by another. Editing requires that the picture and the buffer be the
// same object, and these are the two ways they stop being it.
//
// `Generic` is the one exception to the second, and a bounded one: no converter
// serves it, so it is drawn as its own set derived to Reforged (@ref
// DrawnProfile). A derive restates materials and nothing else — the nodes and
// the meshes on screen are still the buffer's.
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
struct CameraPayload;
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
    /// A format the viewer draws and exports but has no Edit Mode for
    /// (Diablo II Resurrected).
    ViewOnly,
    /// A format the viewer draws and does nothing else with yet: no export,
    /// no Edit Mode (Diablo IV).
    ShowOnly,
};

/// The i18n key that says why, one per condition. Empty for @ref
/// EditRefusal::None — a greyed-out button with no reason is the support
/// question this design is trying not to generate.
const char* EditRefusalKey(EditRefusal refusal);

/// §1.2's scope, on its own: a Warcraft III profile (`wem::IsWc3`), `Generic`,
/// or StarCraft II's and Heroes' (EDIT_MODE_SC2_PROFILE_PLAN.md S3.1).
bool EditableProfile(wem::ProfileId profile);

/// The rig a session of @p profile edits: Warcraft III's pivots, or the
/// explicit binds StarCraft II and Heroes write. Any other is a retarget.
wem::RigConvention EditedRig(wem::ProfileId profile);

/// The Warcraft III file a session editing @p profile is drawn as: the profile
/// itself, or Reforged for `Generic` — the derive `DefaultWemProfile` opens a
/// Generic document as, since Reforged's PBR set is the near-identity of it.
/// Everything that asks about the FILE (its numbering, version, skin, camera
/// convention) asks this; what asks about the edited material set asks the
/// session's own profile.
wem::ProfileId DrawnProfile(wem::ProfileId profile);

/// The profile Edit Mode enters @p document as. @p shown is what the tab was
/// opened as, and wins when it is editable and carried; otherwise the carried
/// Warcraft III profile the render mode names (@p hd), then the others, then
/// `Generic`. `ProfileId::Count` when the document carries none of them.
wem::ProfileId EntryProfile(const wem::Document& document, wem::ProfileId shown, bool hd);

/// Whether @p document carries a Warcraft III HD profile under either of its
/// names: Reforged, or Definitive, which is written as the Reforged file it is.
bool CarriesWc3Hd(const wem::Document& document);

/// The predicate over a parsed document.
EditRefusal EditRefusalFor(const wem::Document& document, wem::ProfileId profile);

/// The same three conditions, answered for the document on screen.
///
/// A tab opened from an interchange file keeps the document it was opened from
/// and the profile it was picked at, and the predicate is asked at
/// @ref EntryProfile's answer: a `.wem` that carries a Warcraft III or Generic
/// set is editable whichever profile the tab happens to show.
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

/// Which way a camera node looks and how its field of view is measured, which
/// the formats disagree on. MDX and M2 aim at the payload's `target` and give a
/// diagonal angle; an M3 camera bone looks down its own -Z with the file's +Y
/// up, which the import's quarter turn about Z makes WEM's -X, and a glTF
/// camera down -Z of glTF space, which the import's permutation makes WEM's
/// -X with +Z up. glTF's angle is vertical; M3's is vertical where its
/// `CAM_` says so and horizontal across the frame where it does not, or where
/// the camera has no record (SC2 4.8 `CModelCamera`).
struct CameraConvention {
    bool aimsAtTarget = true;
    bool diagonalFov = true;
    bool fovByRecord = false; ///< `CAM_.useVerticalFOV` says which way the angle runs.
    Vector3f forward{0, 0, -1}; ///< The node axis it looks down, with no target.
    Vector3f up{0, 1, 0};
};

CameraConvention CameraConventionOf(wem::ProfileId profile);

/// The vertical angle a frame @p aspect wide for its height shows through
/// @p camera at @p fov, as @p convention measures the angle.
f32 VerticalFovOf(const CameraConvention& convention, const wem::CameraPayload& camera, f32 fov, f32 aspect);

} // namespace whiteout::flakes::edit

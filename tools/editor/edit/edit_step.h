#pragma once

// ============================================================================
// What the journal stores: one undoable step of any kind, and the four
// questions the journal asks of one — is it empty, undo it, redo it, and does
// it renumber anything.
//
// Every question is a `std::visit` over the kind's own function, with no
// fallback: a kind added to `EditStep` without an answer to one of them is a
// compile error here, not an edit `Commit` silently drops
// (EDIT_MODE_MATERIALS_PLAN.md, C12).
// ============================================================================

#include "edit/anim_entries.h"
#include "edit/anim_transfer.h"
#include "edit/bone_display.h"
#include "edit/effect_value_edit.h"
#include "edit/extent_edits.h"
#include "edit/geometry_edits.h"
#include "edit/material_edits.h"
#include "edit/mesh_edits.h"
#include "edit/node_edits.h"
#include "edit/node_group_edits.h"
#include "edit/physics_edits.h"
#include "edit/portrait.h"
#include "edit/profile_edits.h"
#include "edit/profile_mask.h"
#include "edit/rig_edits.h"
#include "edit/scene_edits.h"
#include "edit/skin_edits.h"
#include "edit/pose_library.h"
#include "edit/pose_stage_edits.h"
#include "edit/reference_edit.h"
#include "edit/repose_edits.h"
#include "edit/track_set_edits.h"
#include "edit/uv_edit.h"
#include "edit/uv_sets.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/nodes/tree.h>

#include <concepts>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace whiteout::flakes::edit {

/// One undoable step. A variant rather than a class hierarchy because every
/// alternative is a plain value the journal copies, and because adding the next
/// kind of edit should cost a `case` rather than a base class.
///
/// A struct around the variant rather than the variant itself, so that a header
/// which only hands a step on can declare `struct EditStep;` and include none
/// of the kinds. A kind added here needs its `Commit` line in edit_session.cpp.
struct EditStep {
    using Kinds =
        std::variant<NodeRestEdit, NodePropsEdit, NodeAddEdit, NodeCopyEdit, NodeRemoveEdit, NodeLinkEdit,
                     MaterialAddEdit, MaterialBindEdit, MaterialRenameEdit, MaterialValueEdit,
                     MaterialRemoveEdit, SectionMaterialEdit, TextureAddEdit, TextureValueEdit,
                     TextureRemoveEdit, AnimEdit, ClipAddEdit, ClipRemoveEdit, ClipOrderEdit, ExtentEdit,
                     MeshPropsEdit, MeshMergeEdit, MeshRemoveEdit, SkinEdit, SkinSetupEdit, NewPartEdit, ProfileEdit,
                     RigEdit, LodExportEdit, MeshGeometryEdit, RebindEdit, UvSetEdit, UvEdit,
                     AnimTransferEdit, TrackSetEdit, StageEdit, PhysicsEdit, SceneImageEdit, ScenePlaceEdit,
                     PortraitCameraEdit, ProfileMaskEdit, EffectValueEdit, DisplayEdit, PoseLibraryEdit,
                     NodeGroupEdit, ReferenceEdit>;

    EditStep() = default;
    template <class Kind>
        requires(!std::same_as<std::remove_cvref_t<Kind>, EditStep> && std::constructible_from<Kinds, Kind>)
    EditStep(Kind&& one) : kind(std::forward<Kind>(one)) {}

    Kinds kind;
};
/// Every step of the undo list, a click's too, takes the room of the largest
/// kind: one that holds more keeps it through a pointer, as a mesh is.
static_assert(sizeof(EditStep) <= 4096);

/// True for an edit that changed nothing — a drag that ended where it started,
/// a field re-typed to the value it held. Never journalled.
bool Empty(const EditStep& edit);

/// Step @p edit on the model it was made on. What the journal calls.
void UndoEdit(wem::Document& document, const EditStep& edit, u32 model);
void RedoEdit(wem::Document& document, const EditStep& edit, u32 model);

/// The same for the edits that live in the tree alone. Every other kind is
/// left alone here rather than half-restored; step it through the document
/// overloads.
void UndoEdit(wem::NodeTree& tree, const EditStep& edit);
void RedoEdit(wem::NodeTree& tree, const EditStep& edit);

/// Whether stepping @p edit, either way, renumbers the nodes.
bool RenumbersNodes(const EditStep& edit);

/// Whether stepping @p edit, either way, changes what a material slot or texture
/// index means: a removal, or an add whose undo takes the index away again.
bool RenumbersMaterials(const EditStep& edit);

/// Whether stepping @p edit, either way, changes what a clip index means: an
/// animation added, removed or moved (EDIT_MODE_ANIMATIONS_DESIGN.md §8.2).
bool RenumbersClips(const EditStep& edit);

/// Whether @p edit wrote nothing the actor draws: a camera's own values, or a
/// bone's or helper's bind frame, which no renderer reads (the user's rule, no
/// rebuild for what draws nothing). The host hands the actor its cameras for
/// such a step, where any other waits for a rebuild (`DrawnRevision`).
bool DrawsNothing(const EditStep& edit);

/// Whether nothing outside the editor reads what @p edit wrote: not the actor,
/// its cameras or an export -- a saved pose, a node group, a reference plane. Such a step draws
/// nothing either, and keeps an actor built before it built.
bool ReadsNothing(const EditStep& edit);

/// Whether @p edit changed only how switches blend into and out of clips,
/// which the host hands the actor on screen (`HandTransitions`): it draws
/// nothing, and keeps an actor built before it built, as a step that reads
/// nothing does.
bool BlendsOnly(const EditStep& edit);

/// Whether @p edit is a physics step that changed bodies, joints, rigs and
/// their switches alone: drawn by nothing but the actor's own rigid stage, so
/// while that waits (the Physics workspace on an `.m3`) no rebuild is owed
/// for it until the workspace is left (`BodiesRevision`).
bool PhysicsDrawsNothing(const EditStep& edit);

/// What one step touched (MCP_NEXT_PLAN.md 7.2): what `history diff` reports
/// for it. Indices are as the step left them.
struct StepTouch {
    const char* kind = "";
    std::vector<u32> clips;
    std::vector<u32> nodes;
    std::vector<u32> meshes;
    /// Animation channel ids whose keys it wrote.
    std::vector<u32> channels;
    u32 keysBefore = 0;
    u32 keysAfter = 0;
    /// A whole-document image: anything may have changed.
    bool whole = false;
};

/// @p step summarized against @p document. Every kind answers: a kind added to
/// `EditStep` without one is a compile error here.
StepTouch Summarize(const EditStep& step, const wem::Document& document, u32 model);

/// Whether stepping @p edit, either way, changes what a mesh index means: a
/// merge or a delete (EDIT_MODE_MESH_DESIGN.md §3.1, §7.5).
bool RenumbersMeshes(const EditStep& edit);

/// Which meshes' WEIGHTS stepping @p edit rewrites, ascending; empty for an
/// entry that writes none.
///
/// The journal steps the buffer, and for every other kind of edit that is the
/// whole story: the picture is rebuilt from the buffer. Weights are the one
/// thing the viewer also holds in the renderer between rebuilds -- the live
/// skin (EDIT_MODE_SKIN_DESIGN.md §11.6) -- and the journal has no way to
/// send it. So a step says which meshes it moved, and whoever owns the picture
/// sends those.
std::vector<u32> SkinMeshesOf(const EditStep& edit);

/// Which meshes stepping @p edit reshapes -- their positions, faces or corner
/// split -- ascending; empty for every other kind. What the host rebuilds at
/// once after an undo or redo (EDIT_MODE_MODELLING_DESIGN.md §6.4), where
/// every other step waits for the rebuild timer.
std::vector<u32> ReshapesMeshes(const EditStep& edit);

} // namespace whiteout::flakes::edit

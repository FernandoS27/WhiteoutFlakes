#pragma once

// ============================================================================
// The options a new tab's session opens with: whatever the user last left
// them at, kept in the settings ini's `[Edit]` section. A session still owns
// its own copy, so two tabs can differ; the last one touched is what the next
// tab and the next run start from.
//
// Only the options that are a way of working are here: snaps, spaces, what
// the rig shows, the brush, the UV amounts. What names a thing in one document
// -- a selection, a clip, a UV set, hidden nodes -- stays with that document.
// ============================================================================

#include "edit/bone_reduce_tool.h"
#include "edit/curve_fit_tool.h"
#include "edit/edit_session.h"
#include "edit/effect_view.h"
#include "edit/key_reduce_tool.h"
#include "edit/node_view.h"
#include "edit/normals_state.h"
#include "edit/physics_edits.h"
#include "edit/skin_state.h"
#include "edit/soft_selection.h"
#include "edit/timeline_state.h"
#include "edit/transform_options.h"
#include "edit/transform_pivot.h"
#include "edit/uv_state.h"

namespace whiteout::flakes::edit {

struct EditDefaults {
    TransformOptions gizmo;
    /// The Move snap's step for a StarCraft II or Heroes document, in its own
    /// units: `gizmo.translateStep` is Warcraft III's, and a step is a setting,
    /// never divided behind the user's back (EDIT_MODE_SC2_PROFILE_PLAN.md S3.7).
    f32 starCraftMoveStep = 0.01f;
    NodeViewOptions nodes;
    TimelineState timeline;
    SkinViewOptions skinView;
    BrushState brush;
    SkinAmounts skinAmounts;
    UvViewOptions uv;
    NormalsViewOptions normals;
    KeyReduceSettings keyReduce;
    CurveFitSettings curveFit;
    BoneReduceSettings boneReduce;
    PhysicsViewOptions physics;
    EffectViewOptions effects;
    /// How it falls off and what it reaches; whether it is on, and how far, is
    /// the document's.
    SoftSelection soft;
    /// What a move snaps to and whether it welds, the same way.
    ElementSnap snap;
    /// The Workshop's tool, by its number (`WorkshopState::Tool`): the host's to
    /// give and take, the tool being the tab's and not its session's.
    u32 workshopTool = 0;
};

/// The ini's, over the built-in ones where a key is missing or unreadable.
EditDefaults LoadEditDefaults();
void SaveEditDefaults(const EditDefaults& defaults);

/// @p session's options set from @p defaults, the rest of it untouched; the
/// move step its game's.
void SeedSession(EditSession& session, const EditDefaults& defaults);
/// @p defaults taken from @p session. True when anything changed.
bool TakeFromSession(EditDefaults& defaults, const EditSession& session);

} // namespace whiteout::flakes::edit

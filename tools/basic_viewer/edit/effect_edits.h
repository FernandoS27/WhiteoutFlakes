#pragma once

// ============================================================================
// The Effects workspace's writes (EDIT_MODE_EFFECTS_DESIGN.md §4, §5.2, §8):
// New ▾'s effect, made through Create's own draft and given the sizes a
// drag would have; and the effect the workspace opens on. Device-free.
// ============================================================================

#include "edit/anim_edits.h"
#include "edit/anim_sample.h"
#include "edit/effect_value_edit.h"
#include "edit/node_create.h"
#include "edit/node_edits.h"
#include "edit/scene_edits.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>

#include <span>
#include <string>
#include <string_view>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

/// The Create tool that makes effects of @p kind; `CreateTool::Count` for a
/// kind that is not one of the four.
CreateTool EffectTool(wem::NodeKind kind);

/// What Create sets by dragging and New ▾ has no drag for (§4): a `PRE2`'s
/// area, 5 × 5, and a ribbon's heights, 20 each — the corpus's medians.
void SeedEffectMedians(NodeDraft& draft);

/// What a spline ribbon's second click gives it and New ▾ has none for: its
/// end, the Art Tools' maximum length (one unit) along X from @p at.
void SeedSplineEnd(NodeDraft& draft, const Vector3f& at);

/// New ▾'s draft: an effect of @p tool under @p parent (the root when
/// invalid), at the parent's pivot, named @p name (the tool's default when
/// empty). `CommitCreated` makes it, with what it needs beside it.
NodeDraft EffectDraft(const wem::NodeTree& tree, CreateTool tool, u32 parent, const std::string& name = {});

/// *Add emission point* (EDIT_MODE_SC2_PROFILE_PLAN.md S5.5): a `PARC` of the
/// `PAR_` @p source under @p bone, at the bone, at the source's rate and
/// squirt. The engine numbers copies in node order, so it is the last slot.
/// Empty when @p source is no `PAR_` or the tree refused it.
NodeAddEdit AddEmissionPoint(wem::NodeTree& tree, u32 source, u32 bone);

/// New ▾ for a tool that makes one node: `EffectDraft` added as one entry.
/// Empty when the tree refused it.
NodeAddEdit NewEffect(wem::NodeTree& tree, CreateTool tool, u32 parent, const std::string& name = {});

/// The effect the workspace opens on (§2.2): @p primary when it is one, else
/// the first effect under it, else the model's first; invalid for none.
u32 ResolveEffect(const wem::Document& document, u32 model, wem::ProfileId profile, u32 primary);

// ---- A keyed value dragged as a whole track (§5.2; PLAN §1.1 item 9) -------------

/// What a whole-track drag started from: every clip keying the channel, as
/// it stood at the grab, and the channel's `initValue`. Each frame of the drag
/// maps from this, never from the last frame's result.
struct TrackCapture {
    u32 channel = 0;
    AnimCapture clips;
    std::vector<u8> initBefore;
};
TrackCapture CaptureTrack(const wem::Document& document, u32 model, u32 channel);

/// Every key of @p capture's channel in every clip, in every container, times
/// @p k — values and tangents, a Hermite key's and a Bezier key's handles
/// alike — and its `initValue` with it. No clip is detached: windows and edge
/// keys stay where they are, unlike `ScaleKeyValues`.
void ScaleChannelTrack(wem::Document& document, u32 model, f32 k, const TrackCapture& capture);
/// The same, plus @p offset: values and a Bezier key's handles move, a Hermite
/// key's tangents (derivatives) do not.
void OffsetChannelTrack(wem::Document& document, u32 model, f32 offset, const TrackCapture& capture);

/// The entry a whole-track drag journals: @p props (the rest value, written by
/// the caller) and what the keys and the `initValue` became.
EffectValueEdit FinishTrackEdit(const wem::Document& document, u32 model, const TrackCapture& capture,
                                NodePropsEdit props);

/// The channel a payload field of @p node is keyed on, or none: an effect
/// property's (`EmitterProperty`, @p property).
u32 PropertyChannel(const wem::Model& model, u32 node, u32 property);

// ---- Scale and Aim (§5.5 ①, §5.3 ④) --------------------------------------------

/// @p node turned by @p turn and scaled by @p scale from @p capture (a
/// `BeginPlacementCapture` of it), through `TurnFrame`: each key of its rotation
/// and scale tracks, or a one-key track on the frames loop where it has none,
/// since a Warcraft III node has no rest turn or scale. A drag maps from the
/// capture every frame; `EndPlacementCapture` then makes it one entry.
void PlaceEffectFrom(wem::Document& document, const ScenePlaceEdit& capture, u32 node, const Quaternion& turn,
                     f32 scale);

/// The turn a world delta @p delta makes on @p node posed at @p when: the
/// gizmo's row-vector rotation brought into the node's rotate basis
/// (`TurnInBasis` at its solve frame), as the quaternion `TurnFrame` lays on
/// its keys (its `turn · q` is `ComposeTurn(q, T)`).
Quaternion AimTurn(const wem::Document& document, u32 model, u32 node, const PoseTime& when, const Matrix44f& delta);
/// The same at a solve frame taken once, as a drag holds the grab's.
Quaternion AimTurn(const NodeSolveFrame& at, const Matrix44f& delta);

// ---- The numbers the gizmos and the commands edit ----------------------------

inline constexpr u32 kNoProperty = ~0u;

/// A number of an effect's payload, named as the form's row is
/// (`edit.field.<name>`), so a gizmo, a chip and a command name it alike.
struct EffectField {
    const char* name = "";
    wem::NodeKind kind = wem::NodeKind::Wc3ParticleEmitter2;
    f32* (*ref)(wem::Node&) = nullptr;
    /// The `EmitterProperty` its track is keyed on, or `kNoProperty`.
    u32 property = kNoProperty;
    /// A keyed angle moves by an offset, never a factor (§5.2).
    bool angle = false;
    /// What the form accepts.
    f32 min = -1e30f;
    f32 max = 1e30f;
};
std::span<const EffectField> EffectFields();
/// @p name bare (`speed`) or as the form's key (`edit.field.speed`); null when
/// @p kind has no such field.
const EffectField* FindEffectField(wem::NodeKind kind, std::string_view name);

} // namespace whiteout::flakes::edit

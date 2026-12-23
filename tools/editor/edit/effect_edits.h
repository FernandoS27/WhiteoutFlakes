#pragma once

// ============================================================================
// The Effects workspace's writes (EDIT_MODE_EFFECTS_DESIGN.md §4, §5.2, §8):
// New ▾'s effect, made through Create's own draft and given the sizes a
// drag would have; and the effect the workspace opens on. Device-free.
// ============================================================================

#include "edit/anim_entries.h"
#include "edit/anim_sample.h"
#include "edit/effect_value_edit.h"
#include "edit/node_create.h"
#include "edit/node_edits.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

struct ScenePlaceEdit; // scene_edits.h

/// The Create tool that makes effects of @p kind; `CreateTool::Count` for a
/// kind that is not one of the four.
CreateTool EffectTool(wem::NodeKind kind);

/// What Create sets by dragging and New ▾ has no drag for (§4): a `PRE2`'s
/// area, 5 × 5, and a ribbon's heights, 20 each — the corpus's medians.
void SeedEffectMedians(NodeDraft& draft);

/// What a spline ribbon's second click gives it and New ▾ has none for: its
/// end, the Art Tools' maximum length (one unit) from @p at, along +Y: across
/// the Effects stage's first view.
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

/// Every component of a channel's value (L5, EDIT_MODE_SC2_EFFECTS_PLAN.md X2).
inline constexpr u32 kEveryComponent = ~0u;

/// Every key of @p capture's channel in every clip, in every container, times
/// @p k — values and tangents, a Hermite key's and a Bezier key's handles
/// alike — and its `initValue` with it. No clip is detached: windows and edge
/// keys stay where they are, unlike `ScaleKeyValues`. @p components masks the
/// value's components it touches: a box's Height is the third of three.
void ScaleChannelTrack(wem::Document& document, u32 model, f32 k, const TrackCapture& capture,
                       u32 components = kEveryComponent);
/// The same, plus @p offset: values and a Bezier key's handles move, a Hermite
/// key's tangents (derivatives) do not.
void OffsetChannelTrack(wem::Document& document, u32 model, f32 offset, const TrackCapture& capture,
                        u32 components = kEveryComponent);

/// Several vector channels as the grab found them, moved as one: a spline
/// shape's points, whose tracks share their clips (X2). One capture, since a
/// drag maps every frame from it and a second would put the first back.
struct TracksCapture {
    std::vector<u32> channels;
    AnimCapture clips;
    std::vector<std::vector<u8>> initsBefore;
};
TracksCapture CaptureTracks(const wem::Document& document, u32 model, std::vector<u32> channels);
/// Channel i of @p capture plus @p offsets[i], each component its own, as
/// `OffsetChannelTrack` moves one.
void OffsetChannelTracks(wem::Document& document, u32 model, std::span<const Vector3f> offsets,
                         const TracksCapture& capture);
EffectValueEdit FinishTracksEdit(const wem::Document& document, u32 model, const TracksCapture& capture,
                                 NodePropsEdit props);

/// The entry a whole-track drag journals: @p props (the rest value, written by
/// the caller) and what the keys and the `initValue` became.
EffectValueEdit FinishTrackEdit(const wem::Document& document, u32 model, const TrackCapture& capture,
                                NodePropsEdit props);

/// The channel a payload field of @p node is keyed on, or none: an effect
/// property's (`EmitterProperty`, @p property), of its @p element'th record
/// where it has several (a spline's points).
u32 PropertyChannel(const wem::Model& model, u32 node, u32 property, u32 element = 0);
/// Whether that channel holds keys in any clip.
bool PropertyKeyed(const wem::Document& document, u32 model, u32 node, u32 property, u32 element = 0);
/// The properties a StarCraft II particle's Life lane keys (the runtime's mid
/// order: 0 size, 1 colour, 2 alpha, 3 rotation): Colour's and Alpha's are the
/// three colour stops.
std::span<const wem::Sc2ParticleProperty> Sc2LifeLaneProperties(u32 lane);
/// Whether any of them is keyed: the lane's rest values are then numbers the
/// picture never shows.
bool Sc2LifeKeysKeyed(const wem::Document& document, u32 model, u32 node, u32 lane);

// ---- A spline shape's points (EDIT_MODE_SC2_EFFECTS_PLAN.md X2, D§3.4) ----------

/// How close two points stand to be one joint: 0.1 % of the curve's size.
f32 SplineJoinTolerance(std::span<const Vector3f> points);
/// The points a move of @p point carries when Joined: itself and, where it is
/// a segment's end the next one starts at (or a start the last one ends at)
/// within @p tolerance, that one.
std::vector<u32> SplineJoinedPoints(std::span<const Vector3f> points, u32 point, f32 tolerance);
/// The inner point across a joint from inner point @p point, and the joint:
/// what Smooth mirrors. None where its segment's end is no joint.
struct SplineNeighbour {
    u32 point = 0;
    u32 joint = 0;
};
std::optional<SplineNeighbour> SplineNeighbourOf(std::span<const Vector3f> points, u32 point, f32 tolerance);
/// Whether the curve is smooth (C1) there: the two inner points stand on
/// opposite sides of their joint, in line within 1°. Smooth's default.
bool SplineSmoothAt(std::span<const Vector3f> points, u32 point, f32 tolerance);
/// The neighbour's new place when @p point moves to @p moved: mirrored
/// through the joint, at its own distance from it.
Vector3f SplineMirrored(std::span<const Vector3f> points, const SplineNeighbour& n, const Vector3f& moved);

/// The panel's four, on the payload: a segment continuing the last one straight
/// on; segment @p segment taken out; segment @p segment's end and the next's
/// start met at their middle; the curve run backwards. False where nothing
/// changed. A caller refuses all but Add on a keyed point (`SplinePointsKeyed`).
bool AddSplineSegment(wem::Sc2ParticleEmitterPayload& p);
bool DeleteSplineSegment(wem::Sc2ParticleEmitterPayload& p, u32 segment);
bool JoinSplineSegments(wem::Sc2ParticleEmitterPayload& p, u32 segment);
bool ReverseSpline(wem::Sc2ParticleEmitterPayload& p);
/// Whether any of @p node's spline points is keyed: reordering them would
/// leave a track on another point.
bool SplinePointsKeyed(const wem::Document& document, u32 model, u32 node);

// ---- A StarCraft II system's model particles (X5, D§7.1) ------------------------

/// What a Models edit asks: the list of model paths, Use Model, Swap Y & Z,
/// the random spin axis; each left alone when unset.
struct Sc2ModelsRequest {
    std::optional<std::vector<std::string>> paths;
    std::optional<bool> useModel;
    std::optional<bool> swapYZ;
    std::optional<bool> randomAxis;
};
/// What the game's rule did to it: Use Model with no model divides by zero, so
/// the last row's going turns it off, and it is not turned on without one.
enum class Sc2ModelsNote : u8 { None, TurnedOff, Refused };
Sc2ModelsNote ApplySc2Models(wem::Sc2ParticleEmitterPayload& p, const Sc2ModelsRequest& request);

// ---- A StarCraft II system's family (X7, D§10) -----------------------------------

/// `flags`' Spawn Trailing Particles: a trail link fires only with it.
inline constexpr u32 kSc2SpawnTrailing = 0x80000u;
/// The two children a system names: the one its particles leave trails with,
/// and the one a collision spawns.
enum class Sc2Link : u8 { Trail, Collision };
/// What keeps a link from firing, as the runtime reads it, as bits: a trail
/// link without its flag, the flag without a link; a collision child that
/// simulates in local space (the runtime spawns only into a world-space one);
/// a parent that collides with nothing the viewer has.
enum Sc2LinkProblem : u8 {
    kSc2LinkNoFlag = 1u << 0,
    kSc2LinkFlagOnly = 1u << 1,
    kSc2LinkChildLocal = 1u << 2,
    kSc2LinkNoCollision = 1u << 3,
};
u8 Sc2LinkProblems(const wem::NodeTree& tree, u32 node, Sc2Link link);
/// Whether @p child is a system @p node may name: a StarCraft II particle
/// system, not a copy, not @p node itself.
bool Sc2LinkTarget(const wem::NodeTree& tree, u32 node, u32 child);
/// @p p (node @p node's) with @p link set to @p child, or removed with
/// `kInvalidNode`; a trail's flag follows when @p withFlag. False, and
/// nothing written, when @p child is no system a link may name.
bool ApplySc2Link(const wem::NodeTree& tree, u32 node, wem::Sc2ParticleEmitterPayload& p, Sc2Link link, u32 child,
                  bool withFlag);

// ---- Scale and Aim (§5.5 ①, §5.3 ④) --------------------------------------------

/// @p node turned by @p turn and scaled by @p scale from @p capture (a
/// `BeginPlacementCapture` of it), through `TurnFrame`: each key of its rotation
/// and scale tracks, or where none keys one, a one-key track on the frames
/// loop, since a Warcraft III node has no rest turn or scale, and a StarCraft
/// II node's rest (its local and `initValue`). A drag maps from the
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
/// A field that is its channel's whole value.
inline constexpr u8 kWholeValue = 0xFF;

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
    /// Which component of its channel's vector it is, or the whole value: a
    /// shape's Height is the third of its extents (L5).
    u8 component = kWholeValue;
};
std::span<const EffectField> EffectFields();
/// @p name bare (`speed`) or as the form's key (`edit.field.speed`); null when
/// @p kind has no such field.
const EffectField* FindEffectField(wem::NodeKind kind, std::string_view name);

} // namespace whiteout::flakes::edit

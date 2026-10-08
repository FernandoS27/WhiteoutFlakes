#pragma once

// ============================================================================
// The edit buffer: one `wem::Document` per document, the journal that undoes
// edits to it, the selection, and the revision the rest of the viewer reads to
// know the picture is behind the buffer.
//
// The rule everything here follows (EDIT_MODE_DESIGN.md §1):
//
//   In Edit Mode the `wem::Document` is the truth and the actor is a cached
//   view of it. Nothing edits the actor.
//
// So this owns the document by value, and the actor on screen is rebuilt from
// it through the existing spawn path when the picture has to catch up (§10).
// There is no index map between a document node and a renderer bone — the one
// thing that would otherwise have to be invented and maintained per format.
//
// Device-free: nothing in this header knows about the renderer, ImGui or the
// scene, which is what lets the gates drive it directly.
// ============================================================================

#include "edit/anim_edits.h"
#include "edit/edit_scope.h"
#include "edit/edit_step.h"
#include "edit/effect_view.h"
#include "edit/element_selection.h"
#include "edit/handle_table.h"
#include "edit/index_selection.h"
#include "edit/list_click.h"
#include "edit/skin_pose.h"
#include "edit/material_preview.h"
#include "edit/node_edits.h"
#include "edit/physics_select.h"
#include "edit/texture_sets.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/profile.h>
#include <whiteout/models/wem/skinning/points.h>

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

using NodeSelection = IndexSelection;
/// The Mesh workspace's selection (EDIT_MODE_MESH_DESIGN.md §3.1): mesh indices
/// and a primary, which a merge keeps and By Material reads.
using MeshSelection = IndexSelection;

/// The Skin workspace's selection (EDIT_MODE_SKIN_DESIGN.md §3.1): per mesh,
/// the WEM VERTICES of every selected point, plus a primary point.
///
/// It is held in vertices rather than point ids so that it survives a rebuild
/// of the point table, and every command writes the same influences to every
/// member of a point (§3.2). Journalled as the node selection is.
struct SkinSelection {
    /// Per mesh, the selected vertices of that mesh. A mesh with none has an
    /// empty entry, so the vector is as long as the model's mesh list.
    std::vector<IndexSelection> meshes;
    /// The mesh the primary point is in, and the point itself — a point id of
    /// the table that was current when it was set, re-read through the vertex
    /// below whenever the table is rebuilt.
    u32 primaryMesh = ::whiteout::models::wem::kInvalidIndex;
    /// One vertex OF the primary point: what the point is recovered from, since
    /// a vertex is stable and a point id is not.
    u32 primaryVertex = ::whiteout::models::wem::kInvalidIndex;

    bool Empty() const;
    /// How many vertices are selected, over every mesh.
    usize VertexCount() const;
    /// How many meshes have anything selected.
    u32 MeshCount() const;
    void Clear();
    /// Make room for @p meshes meshes, keeping what is there.
    void Resize(u32 meshes);
    const IndexSelection& Of(u32 mesh) const;
    IndexSelection& Of(u32 mesh);
    bool Contains(u32 mesh, u32 vertex) const;
    /// Renumber through a merge's mesh remap (old -> new, `kInvalidIndex` for
    /// one absorbed). A merge appends the absorbed mesh's vertices to the
    /// survivor's, so the vertices themselves move; the selection of a mesh
    /// that went away is dropped rather than guessed at.
    void RemapMeshes(const std::vector<u32>& remap, u32 count);
};

/// What the Skin workspace shows, per document (EDIT_MODE_SKIN_DESIGN.md §2.5,
/// §3.3, §4). Host view state, kept here as the other workspaces' is.
struct SkinViewOptions {
    /// Which weight picture the overlay draws (§4.2). The renderer's own enum,
    /// named here rather than included: the session is device-free.
    u32 view = 1; ///< `core::WeightViewMode::Bone`.
    bool contours = false;
    f32 opacity = 0.8f;
    /// Which points get a dot (§2.5, §4.3): 0 Selected, 1 All, 2 None. The
    /// renderer's `core::WeightPoints`, named here rather than included: the
    /// session is device-free. Selected by default, because on a dense mesh a
    /// dot per vertex covers the very surface the heat is drawn on.
    u8 points = 0;
    /// What a click and a marquee select (§3.3).
    u8 mode = 0; ///< `SkinPickMode::Point`.
    /// Skip a point the surface hides (§3.3). On by default; off selects both
    /// legs at once from the side.
    bool visibleOnly = true;
    /// Show ▸ Hidden Meshes, as the Mesh workspace has it (§3.5).
    bool hiddenMeshes = true;
    /// By Bone's threshold: a point counts when the primary bone's weight is
    /// above it (§3.3).
    f32 byBoneThreshold = 0.0f;
    /// Weights ▸ Written as ▸ Classic (§12.6): the viewport, the weight views,
    /// the table's arrow and the live skin all show the CLASSIC file, while
    /// everything else stays the session's profile. Offered in a Reforged
    /// session only — a Classic session already shows it.
    ///
    /// Switching it is one rebuild and is not journalled: it changes which file
    /// is being looked at, not what the model is.
    bool writtenAsClassic = false;
};

/// Which tool the Skin workspace's left button is (§2.3, §2.6). Select is where
/// the workspace opens.
enum class SkinTool : u8 { Select = 0, Paint, Envelopes, Pose };

/// What the Select tool's left drag draws (EDIT_MODE_SKIN_UX_DESIGN.md §5.2): a
/// rectangle, a free loop, or the brush ring painting the selection. L held at
/// the press still makes that one drag a lasso, whatever this says.
enum class SkinRegion : u8 { Box = 0, Lasso, Brush };

/// The tool, and the one thing the Pose tool has to remember (§11.2). Session
/// state, per document, and not a view option: it decides what a DRAG does,
/// not what is drawn.
struct SkinToolState {
    SkinTool tool = SkinTool::Select;
    /// The Pose gizmo: Rotate by default, Move on W, as in Nodes. There is no
    /// Scale, because a hand pose that scales a bone is not a pose the game can
    /// play back through a joint (§9.3).
    bool move = false;
    /// The brush (§7.1). Session state rather than document: it is how the user
    /// is working, not what the model is.
    BrushState brush;
    /// Mirror's arguments (§7.5). They are not saved on anything -- only a bone
    /// OVERRIDE is document -- but they are remembered for the session, so the
    /// button does the same thing twice running.
    u8 mirrorAxis = 1; ///< `skinning::MirrorAxis::Y`, the Warcraft III mirror.
    /// Write the negative side from the positive one, or the reverse.
    bool mirrorPositive = true;
    /// Walk the welded ring for the points the position map missed (§7.5).
    bool mirrorTopology = true;
    /// Which preset the Envelopes section applies (`skinning::EnvelopePreset`).
    u8 envelopePreset = 1; ///< Organic.
    /// Transfer's reach, in the model's units; 0 is no limit (§7.6).
    f32 transferDistance = 0.0f;
    /// The Select tool's drag shape (EDIT_MODE_SKIN_UX_DESIGN.md §5.2).
    SkinRegion region = SkinRegion::Box;
};

/// What the Mesh workspace shows, per document, beside the selection.
struct MeshViewOptions {
    /// Show ▸ Hidden Meshes (§2.5): the meshes the model hides at rest are drawn
    /// as ghosts and can be picked. On by default, because a mesh editor that
    /// cannot show a sheathed sword cannot edit one.
    bool hiddenMeshes = true;
};

/// What the UV window draws behind the layout (EDIT_MODE_UV_DESIGN.md §10.1).
enum class UvBackdrop : u8 {
    Texture, ///< The texture the active set's layers sample, tiled by its wrap.
    Checker, ///< The checker view's own grid, for reading stretch and density.
    None,
};

/// The UV workspace's two tools (§5.1): the editor's Select, and the Cut brush
/// (`K`, EDIT_MODE_UV_REDESIGN.md §7), which takes the left button with its own
/// modifiers, as Skin's Paint does.
enum class UvTool : u8 { Select, CutBrush };

/// What Move, Rotate and Scale work about (EDIT_MODE_UV_AUDIT.md W3).
enum class UvPivot : u8 {
    Selection, ///< The centre of what moves.
    Islands,   ///< Each island about its own centre, by the one amount.
    Cursor,    ///< The 2D cursor, which Shift+right-click places in the window.
};

/// What Pack moves (EDIT_MODE_UV_REDESIGN.md §10).
enum class UvPackScope : u8 {
    /// At the Face or Island level the islands the selection covers; else the
    /// touched ones. An edge selection is what a cut leaves behind, and must not
    /// make Pack move the untouched island across the seam.
    Auto,
    Selection,  ///< The selected islands only.
    Everything, ///< Every island not pinned: the full repack.
};

/// The Workshop's Reduce Keys options (EDIT_MODE_KEY_OPTIMIZE_DESIGN.md §5.1):
/// a way of working, so the next tab opens where the last one left them.
struct KeyReduceSettings {
    f32 percent = 0.1f; ///< ε as a share of the model's height, in percent.
    u32 search = 0;     ///< `wem::KeyReduceOptions::Search`.
    u32 measure = 0;    ///< `wem::KeyReduceOptions::Measure`.
    bool align = false;
    bool refit = true;
};

/// What the UV workspace shows and how it behaves, per document.
struct UvViewOptions {
    /// The set being worked on. 0 is the file's own; anything above it rides
    /// the geoset's second slot while the workspace is open (§9.1).
    u32 set = 0;
    /// The kind a selection is in. With `autoLevel`, a plain click sets it --
    /// an edge within reach, else a face (EDIT_MODE_UV_REDESIGN.md §14.4) --
    /// and every command reads it as it always has.
    UvLevel level = UvLevel::Face;
    /// Auto, the level the workspace opens in: cleared by a level key, set
    /// again by the active one's number or `5`.
    bool autoLevel = true;
    /// The Mesh level, over the two above: a click picks whole meshes, as the
    /// Mesh workspace's does, and the UV selection waits unread until a UV
    /// level comes back. Never with the Cut brush, which marks edges.
    bool meshLevel = false;
    UvBackdrop backdrop = UvBackdrop::Texture;
    /// Faces stretched more than this against their island's own scale are
    /// flagged (§10.3). 1 is isometric.
    f32 stretchThreshold = 1.5f;
    /// Re-solve the free islands a mark, a pin or a sew touched, as the gesture
    /// happens (§6.5, D§14 Q2). On by default, and a toggle because a mesh
    /// heavy enough to stall is a mesh someone wants to work on anyway.
    bool live = true;
    /// How long Live may take over one gesture before it stands down for the
    /// rest of it, leaving the islands to `U` (the plan's P8, G-U1's number).
    u32 liveBudgetMs = 100;
    bool snap = false;
    bool stretch = false;
    /// The window tints the texels two islands cover (EDIT_MODE_UV_REDESIGN.md
    /// §6.3), from the checks' own raster.
    bool overlaps = false;
    /// The shape Project last ran, which its button and ring offer first: a
    /// `geom::uv::ProjectShape`, or `kProjectView`.
    u32 lastProject = 0;
    /// The axis every Project button reads (EDIT_MODE_UV_AUDIT.md P4): an
    /// `edit::UvProjectAxis`, so the panel, the ribbon and the wheel agree.
    u8 projectAxis = 0;
    /// The projector's size (§4.1, Q3): 0 the model's density, 1 World, one
    /// tile to @ref projectWorld units; and the cylinder's Cap.
    u8 projectSize = 0;
    f32 projectWorld = 256.0f;
    bool projectCap = false;
    /// How Unwrap, Re-solve, Live and the presets flatten (§4.3 U6): 0
    /// Conformal (LSCM), 1 Minimum stretch (LSCM refined by SLIM), the
    /// default the corpus gate chose (§6.4).
    u8 unwrapMethod = 1;
    /// A cut made on one side of a figure is made on the other.
    bool mirror = true;
    UvTool tool = UvTool::Select;
    /// What the window's gizmo and a typed transform work about (W3), and the
    /// 2D cursor, in UV.
    UvPivot pivot = UvPivot::Selection;
    Vector2f cursor{0.5f, 0.5f};
    /// The amounts the caddy and the panel edit (§10.4).
    u32 relaxPasses = 10;
    u32 padding = 4;
    bool rotate = true;
    /// Pack's map: 0 is the backdrop texture's size, else this.
    u32 packResolution = 0;
    UvPackScope packScope = UvPackScope::Auto;
    /// Leave pinned islands where they are (Blender's word): Lock's promise.
    bool leavePinned = true;
    /// By angle's threshold, in degrees (Blender's Smart UV Project's 66, Max's
    /// and Maya's hard edges start near it).
    f32 seamAngle = 60.0f;
    /// From shape's Detail, xatlas's `maxCost` (§5.4).
    f32 detail = 2.0f;
    u32 occlusionPadding = 4;
};

/// The Cut brush on, or back to Select when it already is: every way in is
/// the way out too, as a level's key is.
inline void ToggleCutBrush(UvViewOptions& options) {
    if (options.tool == UvTool::CutBrush) {
        options.tool = UvTool::Select;
        return;
    }
    options.tool = UvTool::CutBrush;
    options.meshLevel = false;
}

/// The Materials workspace's selection (EDIT_MODE_MATERIALS_DESIGN.md §10.2):
/// the row of each list the form, the preview and the Library commands act on.
/// Not journalled: it is which row the form shows, not a selection to act on,
/// and it is clamped whenever a list changes. One row is always selected
/// while its list is non-empty.
struct MaterialSelection {
    u32 slot = ::whiteout::models::wem::kInvalidIndex;
    u32 texture = ::whiteout::models::wem::kInvalidIndex;
};

/// `ListClick` (list_click.h) over the node list's rows.
u32 ListClick(NodeSelection& picks, u32 anchor, u32 node, bool ctrl, bool shift,
              const std::vector<u32>& rows);

/// How much of the rig the mesh is allowed to hide
/// (EDIT_MODE_READABILITY_DESIGN.md §2). Three modes over two draws: `Occlude`
/// is the depth buffer's plain answer, `Always` is the old x-ray, and `Ghost`
/// is both — solid in front, faint behind.
enum class SkeletonDepth : u8 { Occlude, Ghost, Always };

/// How much of a node the rig draws when it is not what the user is working on
/// (EDIT_MODE_READABILITY_DESIGN.md §3). `Focused` reduces a REST node and
/// nothing else — a collider to its pivot, a camera to its body, a light to its
/// symbol — so eight lights stop being eight circles across the viewport
/// permanently. `All` is the debugging view, where everything is drawn whole.
enum class NodeDetail : u8 { Focused, All };

/// What the Nodes workspace shows, per document. Host view state rather than
/// document content, kept here because it is per tab exactly as the buffer is.
struct NodeViewOptions {
    bool showBones = true;
    bool showHelpers = true;
    bool showAttachments = true;
    bool showLights = true;
    bool showCameras = true;
    bool showEmitters = true;
    bool showEvents = true;
    bool showCollision = true;
    bool showLabels = false;
    /// What the scene's depth buffer is allowed to do to the rig
    /// (EDIT_MODE_READABILITY_DESIGN.md §2).
    ///
    /// The bodies are drawn IN the scene, so a rig inside the mesh it drives is
    /// hidden by it — which is the point, and occasionally the problem. This
    /// used to be one boolean with only the two ends of it: everything
    /// occluded, or everything over the model. `Ghost` is the middle and the
    /// default, because "where is that bone really" and "where is that bone at
    /// all" are both questions, and drawing the hidden half faintly answers
    /// both at once.
    SkeletonDepth depth = SkeletonDepth::Ghost;
    f32 markerScale = 1.0f;
    /// How many hops from the selection still count as beside it
    /// (EDIT_MODE_READABILITY_DESIGN.md §4). Clamped to `kMaxHierarchyRadius`
    /// by its setter and again by `ComputeEmphasis`, so a value set by hand
    /// cannot walk a whole rig. One by default: a parent and the children.
    u8 hierarchyRadius = 1;
    /// How much of a Rest node is drawn (§3). `Focused` by default: the normal
    /// editing view prefers clarity to completeness, and `All` is one menu row
    /// away for the times it does not.
    NodeDetail detail = NodeDetail::Focused;
    /// Whether the rest of the rig recedes from the selection at all (§4). Off
    /// reports every Rest node as Near, which is the picture that existed
    /// before emphasis did — one weight, everything legible, nothing implied
    /// about what the user is working on.
    bool dimUnrelated = true;
    /// Focus mode: a Rest node is not drawn and not pickable (§4, R§9). Held
    /// rather than latched, because the cost of this one is getting back out.
    ///
    /// It keys off the SELECTION only, never the pointer, and an empty
    /// selection isolates nothing — otherwise holding the key with nothing
    /// chosen would hide the rig, and there would be nothing left to hover to
    /// bring it back.
    bool isolateFocus = false;
    /// The Animations workspace's posing aids (EDIT_MODE_READABILITY_DESIGN.md
    /// §10.2, §10.4, §10.5), which `Animate ▸` sets. The trail, the pips and
    /// the ring are on: they are drawn only for what the user is working on,
    /// so on is quiet. Ghost poses are a count of keys each way, 0 to 2, and 0:
    /// two more copies of a limb are an aid to reach for, not a default.
    bool motionTrail = true;
    u8 ghostPoses = 0;
    bool channelPips = true;
    bool keyedRing = true;
    /// The nodes the view hides and the ones it freezes
    /// (EDIT_MODE_WHEEL_PLAN.md §3.1, §3.2). Hidden is not drawn and not
    /// pickable; frozen is drawn grey and not pickable. View state, like every
    /// other field here: not journalled, not saved, not exported — and per tab,
    /// because a model that saved "hidden" would export a rig the game cannot
    /// see.
    ///
    /// `IndexSelection` for its sorted `Contains`, `Remap` and `Prune`, which
    /// is all either needs; `Primary()` is meaningless for both and is never
    /// read. They follow a renumbering where the selection does
    /// (`EditSession::FollowNodeIndices`).
    IndexSelection hidden;
    IndexSelection frozen;
};

/// `View` is the screen's right and up and the way to the eye, as Blender's.
/// Last, because the value is what the settings ini holds.
enum class TransformSpace : u8 { Local, Parent, World, View };
/// Scale exists in the Animations workspace only: Nodes has no rest scale to
/// write (EDIT_MODE_ANIMATIONS_DESIGN.md §2.3).
/// `Chain` is the Animations workspace's alone (EDIT_MODE_READABILITY_DESIGN.md
/// §10.6): no gizmo, and dragging a bone's marker turns the two bones above it
/// so it reaches the pointer.
enum class TransformTool : u8 { Move, Rotate, Scale };

/// The transform controls in the ribbon's Transform group.
struct TransformOptions {
    TransformTool tool = TransformTool::Move;
    TransformSpace space = TransformSpace::World;
    bool snapTranslate = false;
    f32 translateStep = 1.0f;
    bool snapRotate = false;
    f32 rotateStepDeg = 15.0f;
    /// Scale's snap, a percentage: the factor steps by it (§5.2).
    bool snapScale = false;
    f32 scaleStepPct = 10.0f;
    /// Auto IK (EDIT_MODE_AUTO_IK_DESIGN.md §4): a switch on Move and Rotate,
    /// in Animations, where it writes keys; `T` toggles it there.
    bool autoIk = false;
    /// Reposing's own (EDIT_MODE_REPOSING_DESIGN.md Q5), on: a pose is set
    /// by its chains, and the keys Animations writes are not. `T` toggles it
    /// while Reposing is armed.
    bool reposeAutoIk = true;
    /// How many joints a node that is not a limb reaches with (§4): 1 to 8,
    /// PageUp and PageDown wherever Auto IK is.
    u32 chainLength = 2;
};

/// One key of the Animations workspace's key selection
/// (EDIT_MODE_ANIMATIONS_DESIGN.md §6.4): named by channel and time rather than
/// by index, because inserting a key renumbers a sub-track without moving any.
/// One clip of the mix beside the timeline's (WEM_ANIMATION_RUNTIME_DESIGN.md
/// §7.4, `anim_mix.h`).
struct MixPlay {
    /// A `Document::clips` index, and its name, which finds it again when the
    /// clips renumber.
    u32 clip = ::whiteout::models::wem::kInvalidIndex;
    std::string name;
    f32 weight = 1.0f;
    /// Milliseconds it runs ahead of the timeline's playhead.
    i32 offsetMs = 0;
    bool loop = true;
};

/// The timeline's unit: milliseconds, or frames at one of the rates games play.
/// A frame scale always snaps to its frame.
enum class TimeScale : u8 { Milliseconds, Fps30, Fps50, Fps60 };

/// Frames per second of @p scale, or 0 for milliseconds.
constexpr u32 FramesPerSecond(TimeScale scale) {
    switch (scale) {
    case TimeScale::Fps30:
        return 30;
    case TimeScale::Fps50:
        return 50;
    case TimeScale::Fps60:
        return 60;
    default:
        return 0;
    }
}

/// Where the Animations workspace is looking (§8.3). Per document, like the rest
/// of the session, and not journalled: it records where the user is, not what
/// the model is.
struct TimelineState {
    /// The timeline's animation or global loop, a `Document::clips` index.
    u32 clip = ::whiteout::models::wem::kInvalidIndex;
    /// The playhead, in whole milliseconds (§1.2): what the file can hold, and
    /// what the pose request is made at.
    u32 ms = 0;
    std::vector<KeyRef> keys;
    u8 filter = kTrsAll;
    bool snap = true;
    f32 snapStep = 1.0f / 30.0f; ///< Seconds: a 30 fps frame by default.
    TimeScale scale = TimeScale::Milliseconds;
    /// Play the animation on repeat whatever its Looping flag says (§4.5).
    bool loop = true;
    /// Game preview (WEM_ANIMATION_RUNTIME_DESIGN.md §7.3): the actor built
    /// from the copy an export would write, played by the game's own runtime,
    /// and the pose feed off.
    bool gamePreview = false;
    /// The clips played beside this one (§7.4): a preview of motion, oldest
    /// first.
    std::vector<MixPlay> extra;
    /// The active sequence the timeline last left the actor on. Another one on
    /// entering the workspace means a sequence was picked in Preview since, and
    /// the timeline follows it.
    i32 sequence = -1;
};

/// The step every time the timeline writes is rounded to, in milliseconds: one
/// frame in a frame scale, the snap step otherwise.
inline f32 SnapStepMs(const TimelineState& timeline) {
    const u32 fps = FramesPerSecond(timeline.scale);
    return fps ? 1000.0f / static_cast<f32>(fps) : timeline.snapStep * 1000.0f;
}
/// Whether the timeline snaps, before Ctrl inverts it for a drag.
inline bool SnapOn(const TimelineState& timeline) {
    return timeline.snap || FramesPerSecond(timeline.scale) != 0;
}

/// Every selection the session holds, as one value: what a selection entry of
/// the journal puts back.
struct SelectionState {
    NodeSelection nodes;
    MeshSelection meshes;
    ElementSelections elements;
    UvSelections uv;
    /// The UV set `uv`'s corners and edges are numbered in.
    u32 uvSet = 0;
    SkinSelection skin;
    u32 primaryBone = ::whiteout::models::wem::kInvalidNode;
    std::vector<KeyRef> keys;
    PhysicsSelection physics;
};

/// A click, a marquee, Select All: the selection before and after, journalled
/// so Undo steps back through it as through an edit. Never counted as one: the
/// document does not change, so it neither goes stale nor unsaved.
struct SelectionStep {
    SelectionState before;
    SelectionState after;
};

using JournalEntry = std::variant<EditStep, SelectionStep>;

/// Inverse-pair commands, not snapshots. Snapshotting the whole document per
/// drag would be simpler, and would stop being viable at the first format
/// heavier than a `.mdx`.
///
/// An entry is an `EditStep`, so every writer — the gizmo, the inspector's
/// forms, the Create button, Delete and Link — lands in one ordered list and
/// one pair of keys. The selection's changes land in the same list, beside
/// them, so Undo walks back through both in the order they were made.
class EditJournal {
public:
    bool CanUndo() const {
        return cursor_ != 0;
    }
    bool CanRedo() const {
        return cursor_ < entries_.size();
    }
    usize Size() const {
        return entries_.size();
    }
    /// How many entries are applied: the position a new entry is pushed at.
    usize Cursor() const {
        return cursor_;
    }
    void Clear();
    /// Push one entry. Anything that had been undone is dropped, as in every
    /// editor: the redo branch the user walked away from is gone.
    void Push(JournalEntry entry);
    /// The entry stepped over, or null when there was nothing to step over. A
    /// selection entry leaves the document alone; the session steps it.
    const JournalEntry* Undo(wem::Document& document, u32 model);
    const JournalEntry* Redo(wem::Document& document, u32 model);

    /// Whether the document is where it was at the last save point: undoing
    /// back to it counts, since the document is then what the file holds, and
    /// so does a selection made since, which the file does not hold.
    bool AtSavePoint() const;
    void MarkSavePoint() {
        savePoint_ = cursor_;
    }

    // ---- Groups (MCP_SERVER_PLAN.md M1.1) ----
    /// Entries pushed while a group is open carry its id; Undo and Redo then
    /// step the whole run. 0 closes it. A group never spans a frame.
    void OpenGroup(u32 group, std::string label);
    void CloseGroup() {
        openGroup_ = 0;
    }
    u32 OpenGroupId() const {
        return openGroup_;
    }
    /// The group the entry Undo or Redo would step next belongs to; 0 for none.
    u32 UndoGroup() const {
        return cursor_ != 0 && cursor_ <= groups_.size() ? groups_[cursor_ - 1] : 0u;
    }
    u32 RedoGroup() const {
        return cursor_ < groups_.size() ? groups_[cursor_] : 0u;
    }
    /// The label a group was opened with; empty for 0 or one that left no entry.
    const std::string& LabelOf(u32 group) const;
    /// Entry @p index's group (0 for none), and whether it is a selection.
    u32 GroupAt(usize index) const {
        return index < groups_.size() ? groups_[index] : 0u;
    }
    bool SelectionAt(usize index) const {
        return index < entries_.size() && std::holds_alternative<SelectionStep>(entries_[index]);
    }
    /// Entry @p index, or null past the end (MCP_NEXT_PLAN.md 7.1).
    const JournalEntry* At(usize index) const {
        return index < entries_.size() ? &entries_[index] : nullptr;
    }
    /// Entries pushed with no group open -- the user's -- and of those the
    /// selections, ever: what tells an agent the user worked since it looked.
    u64 UserPushes() const {
        return userPushes_;
    }
    u64 UserSelections() const {
        return userSelections_;
    }
    /// Drop every entry from @p size on: what an aborted group leaves behind,
    /// with no redo branch.
    void Truncate(usize size);

private:
    /// No cursor reaches it: the save point was on a redo branch a push dropped.
    static constexpr usize kLostSavePoint = ~usize{0};

    /// Whether entries [@p from, @p to) are selection entries alone.
    bool OnlySelections(usize from, usize to) const;

    std::vector<JournalEntry> entries_;
    /// Parallel to `entries_`: each one's group, 0 for none.
    std::vector<u32> groups_;
    std::vector<std::pair<u32, std::string>> labels_;
    u32 openGroup_ = 0;
    usize cursor_ = 0;
    usize savePoint_ = 0;
    u64 userPushes_ = 0;
    u64 userSelections_ = 0;
};

class EditSession {
public:
    EditSession(wem::Document document, wem::ProfileId profile);

    wem::Document& Document() {
        return document_;
    }
    const wem::Document& Document() const {
        return document_;
    }
    /// What it is edited and drawn as: the profile it was entered as, until the
    /// Profiles workspace's Make Active — a journalled step — moves it.
    wem::ProfileId Profile() const {
        return profile_;
    }
    /// The Warcraft III file the actor is built as (@ref edit::DrawnProfile):
    /// the profile itself, or Reforged while `Generic` is the one edited.
    wem::ProfileId DrawnProfile() const {
        return edit::DrawnProfile(profile_);
    }
    /// Which `Document::models[]` is being edited. Always 0 in this scope —
    /// `fromMdx` produces exactly one `Model` — and the field exists so the
    /// multi-model case has somewhere to land (§3, §14.1).
    u32 ModelIndex() const {
        return model_;
    }
    /// The tree being edited, or null for a document with no model.
    wem::NodeTree* Nodes();
    const wem::NodeTree* Nodes() const;

    /// What each node of the edited model is in the drawn profile, which is
    /// what its file holds (`wem::NodePresenceIn`): itself, a helper standing
    /// in for nodes under it, or not there -- then neither drawn, picked nor
    /// listed. Cached per revision; a node past the end (Create's draft) is
    /// present.
    wem::NodePresence PresenceOf(u32 node) const;
    std::span<const wem::NodePresence> Presence() const;
    /// Whether the drawn profile draws @p mesh (`MeshDrawnIn`).
    bool MeshInProfile(u32 mesh) const;
    /// Per node, 1 for one the drawn profile does not hold: what a list of
    /// nodes leaves out.
    std::vector<u8> AbsentNodes() const;

    NodeSelection& Selection() {
        return selection_;
    }
    const NodeSelection& Selection() const {
        return selection_;
    }
    NodeViewOptions& View() {
        return view_;
    }
    const NodeViewOptions& View() const {
        return view_;
    }
    /// The Mesh workspace's selection and what it shows.
    MeshSelection& MeshPicks() {
        return meshPicks_;
    }
    const MeshSelection& MeshPicks() const {
        return meshPicks_;
    }
    MeshViewOptions& MeshView() {
        return meshView_;
    }
    /// The UV workspace's view state (EDIT_MODE_UV_DESIGN.md §10). Per
    /// document, like every other workspace's, and kept when it is left so the
    /// next visit opens where the last one stopped -- except the set, which the
    /// host returns to 0 on the way out, because an authoring set drawn in
    /// another workspace would be drawing the wrong thing (§9.1).
    UvViewOptions& UvView() {
        return uvView_;
    }
    const UvViewOptions& UvView() const {
        return uvView_;
    }
    /// The Workshop's Reduce Keys options.
    KeyReduceSettings& KeyReduce() {
        return keyReduce_;
    }
    const KeyReduceSettings& KeyReduce() const {
        return keyReduce_;
    }
    /// The Mesh workspace's level (EDIT_MODE_MODELLING_DESIGN.md §4.1): this
    /// document's, and kept when the workspace is left, for the next visit.
    MeshLevel Level() const {
        return level_;
    }
    /// A level switch settles an open gesture first (§5.4).
    void SetLevel(MeshLevel level) {
        if (level != level_)
            Settle();
        level_ = level;
    }
    /// The element levels' selections (§4.3). Read here; changed through
    /// `ElementPicksToChange`, which moves `SelectionSerial`.
    const ElementSelections& ElementPicks() const {
        return elementPicks_;
    }
    ElementSelections& ElementPicksToChange() {
        ++selectionSerial_;
        return elementPicks_;
    }
    /// The UV workspace's selection (EDIT_MODE_UV_DESIGN.md §11.1), in the
    /// prepared views' numbering, beside the levels' and on the same serial.
    const UvSelections& UvPicks() const {
        return uvPicks_;
    }
    UvSelections& UvPicksToChange() {
        ++selectionSerial_;
        return uvPicks_;
    }
    /// Moved by every change of the element selections, and by every undo
    /// and redo: monotonic, so a publisher that saw one number never skips
    /// the next change (§4.3).
    u32 SelectionSerial() const {
        return selectionSerial_;
    }
    /// Per mesh (§7.2): moved by every committed geometry change to it, and
    /// every undo and redo of a `MeshGeometryEdit`, whether or not its
    /// elements renumbered (which only decides what selections survive). What
    /// the actor's build, its maps, the prepared views and the point tables
    /// are keyed on besides the mesh numbering.
    u32 TopologyNumbering(u32 mesh) const {
        return mesh < meshTopology_.size() ? meshTopology_[mesh] : 0u;
    }
    /// Moved by every live write (an amount, a gizmo frame) and every topology
    /// move: what the casts refit on, and Skin's caches follow.
    u32 PositionNumbering(u32 mesh) const {
        return mesh < meshPositions_.size() ? meshPositions_[mesh] : 0u;
    }
    /// Every mesh's counters at once, as long as the model's mesh list: what
    /// Skin's caches key on (§7.2).
    std::vector<u32> TopologyNumberings() const;
    std::vector<u32> PositionNumberings() const;
    /// The counters a geometry step last set @p mesh's element selection at
    /// (topology, positions): a view made again at exactly these keeps the
    /// selection, since the step chose it (§4.3).
    std::pair<u32, u32> SelectionStamp(u32 mesh) const {
        return mesh < selectionStamps_.size() ? selectionStamps_[mesh] : std::pair<u32, u32>{~0u, ~0u};
    }
    /// The UV workspace's islands (§11.3), per mesh and set, made by the UV
    /// code the session never calls -- the element views' arrangement.
    OpaqueCache& UvCache() {
        return uvCache_;
    }
    /// The element levels' views (§4.2), held for this document and made by
    /// code the session never calls (plan C56).
    OpaqueCache& ElementCache() {
        return elementCache_;
    }
    ElementTools& ElementToolState() {
        return elementTools_;
    }
    const ElementTools& ElementToolState() const {
        return elementTools_;
    }
    const MeshViewOptions& MeshView() const {
        return meshView_;
    }
    /// Named for the gizmo rather than for the ribbon group it is drawn in, so
    /// nothing in this namespace has to shadow `wem::Transform` to reach it.
    TransformOptions& Gizmo() {
        return transform_;
    }
    const TransformOptions& Gizmo() const {
        return transform_;
    }
    /// Where the Skin workspace's pose comes from (§11.1). Session state, not
    /// the document's: moving to another pose is never journalled.
    PoseStripState& PoseStrip() {
        return poseStrip_;
    }
    const PoseStripState& PoseStrip() const {
        return poseStrip_;
    }
    /// The Skin workspace's selection, what it shows, and the bone its heat
    /// follows (EDIT_MODE_SKIN_DESIGN.md §3.1). The primary bone is a node
    /// index and follows `Numbering()` as the node selection does.
    SkinSelection& SkinPicks() {
        return skinPicks_;
    }
    const SkinSelection& SkinPicks() const {
        return skinPicks_;
    }
    SkinViewOptions& SkinView() {
        return skinView_;
    }
    const SkinViewOptions& SkinView() const {
        return skinView_;
    }
    /// The Physics workspace's selection (EDIT_MODE_PHYSICS_REDESIGN.md §5):
    /// bone picks follow `Numbering()` as the node selection does.
    PhysicsSelection& PhysicsPicks() {
        return physicsPicks_;
    }
    const PhysicsSelection& PhysicsPicks() const {
        return physicsPicks_;
    }
    /// What the Physics workspace shows and how its brush paints (§9).
    PhysicsViewOptions& PhysicsView() {
        return physicsView_;
    }
    const PhysicsViewOptions& PhysicsView() const {
        return physicsView_;
    }
    /// What the Effects workspace's stage shows and how (EDIT_MODE_EFFECTS_DESIGN.md §8).
    EffectViewOptions& EffectView() {
        return effectView_;
    }
    const EffectViewOptions& EffectView() const {
        return effectView_;
    }
    /// Select @p node as a workspace's own doing rather than the user's: no
    /// undo step records it (the Effects workspace opening on an effect, §2.2).
    void FollowSelection(u32 node) {
        selection_.Set(node);
        ++selectionFollowed_;
    }
    /// Which tool the left button is, and the Pose gizmo's mode (§2.6, §11.2).
    SkinToolState& SkinTools() {
        return skinTool_;
    }
    const SkinToolState& SkinTools() const {
        return skinTool_;
    }
    u32 PrimaryBone() const {
        return primaryBone_;
    }
    /// The bone the heat follows. The one it replaces goes to the front of
    /// @ref RecentBones, which is what X swaps back to and what the bone
    /// picker and the wheel's Recent Bones list (EDIT_MODE_SKIN_UX_DESIGN.md
    /// §6.2, §4.3).
    void SetPrimaryBone(u32 node);
    /// The primary bones before this one, most recent first, at most
    /// @ref kRecentBones, never holding the primary itself. Node indices, so
    /// they follow a renumbering where the selection does.
    const std::vector<u32>& RecentBones() const {
        return recentBones_;
    }
    static constexpr usize kRecentBones = 8;

    /// @p mesh's point table (§3.2), built on the first ask after the geometry
    /// moved: cached per mesh against the mesh numbering and that mesh's two
    /// counters (EDIT_MODE_MODELLING_DESIGN.md §7.2), since membership comes
    /// from positions. An empty table for a mesh past the end.
    const ::whiteout::models::wem::skinning::PointTable& Points(u32 mesh) const;
    /// Every mesh's, built at once: what a marquee and the Problems view walk.
    std::span<const ::whiteout::models::wem::skinning::PointTable> AllPoints() const;

    /// The Materials workspace's selected slot and texture, clamped to what the
    /// document holds.
    MaterialSelection& MaterialPicks() {
        return materialPicks_;
    }
    const MaterialSelection& MaterialPicks() const {
        return materialPicks_;
    }
    /// The Materials workspace's Preview group.
    MaterialPreviewOptions& PreviewOptions() {
        return preview_;
    }
    const MaterialPreviewOptions& PreviewOptions() const {
        return preview_;
    }
    /// The textures offered to keyed texture sets that no key names yet
    /// (EDIT_MODE_MATERIALS_DESIGN.md §7.6): the session's, not the file's.
    TextureSetStaging& TextureSets() {
        return textureSets_;
    }
    const TextureSetStaging& TextureSets() const {
        return textureSets_;
    }
    /// The Animations workspace's timeline: its clip, playhead and options.
    TimelineState& Timeline() {
        return timeline_;
    }
    const TimelineState& Timeline() const {
        return timeline_;
    }

    // ---- Staleness (§3) ----
    u32 Revision() const {
        return revision_;
    }
    /// True when the actor on screen was built from an older revision — the
    /// whole staleness story, read by the Apply button, by §10's rebuild policy
    /// and by Save.
    bool Stale() const {
        return revision_ != builtRevision_;
    }
    /// How far ahead the buffer is, for the Apply button's tooltip.
    u32 PendingEdits() const {
        return revision_ - builtRevision_;
    }
    void MarkBuilt() {
        builtRevision_ = revision_;
        builtProfile_ = profile_;
        meshRemapSinceBuild_.clear();
    }
    /// The profile the actor on screen was built as. A rebuild that draws
    /// another one — after Make Active, or its undo — draws another file, and
    /// the host settles the render mode for it first.
    wem::ProfileId BuiltProfile() const {
        return builtProfile_;
    }
    /// Bumped by every step that renumbers the nodes — a removal, a link that
    /// reorders the tree, and the undo or redo of either. The selection is
    /// renumbered here; a node index anything else holds across frames is stale
    /// once this moves.
    u32 Numbering() const {
        return numbering_;
    }
    /// This session's own number, never reused while the program runs. A
    /// pointer can be: the next document opened may get the address of the
    /// one just closed, and a host holding per-document state (a live preview,
    /// a run in flight) must not take one for the other.
    u64 Serial() const {
        return serial_;
    }
    /// The same for material slots and textures: bumped by every step that
    /// changes what one of their indices means — a removal, and an add or its
    /// undo. A panel holding a slot or texture index across frames re-reads it
    /// once this moves (§10.2).
    u32 MaterialNumbering() const {
        return materialNumbering_;
    }
    /// The same for clips (EDIT_MODE_ANIMATIONS_DESIGN.md §8.2): bumped by an
    /// animation added or removed, and by the undo and redo of either. The
    /// timeline's clip is renumbered here; a clip index anything else holds
    /// across frames is re-read once this moves.
    u32 ClipNumbering() const {
        return clipNumbering_;
    }
    /// The same for meshes (EDIT_MODE_MESH_DESIGN.md §3.1): bumped by a merge
    /// and by its undo and redo. The mesh selection is renumbered here.
    u32 MeshNumbering() const {
        return meshNumbering_;
    }
    /// Mesh index at the last `MarkBuilt` -> mesh index now, `kInvalidIndex`
    /// for one a merge absorbed; empty while no step since has renumbered a
    /// mesh. What the host renumbers its geoset-id state through at the
    /// rebuild, when the old and new actors' numberings are both known.
    const std::vector<u32>& MeshRemapSinceBuild() const {
        return meshRemapSinceBuild_;
    }
    /// Clamp the material selection to what the document holds: an index past
    /// the end falls to the last row, and a list that is non-empty always has
    /// one selected.
    void PruneMaterialPicks();

    /// Bumped by every write to the document, live or committed
    /// (EDIT_MODE_ANIMATIONS_DESIGN.md §4.3). The revision moves on commit
    /// only, so a cache keyed on it would show the state from before a gesture
    /// until the gesture ended; one keyed on this follows the drag.
    u32 Generation() const {
        return generation_;
    }
    /// What a live writer — a drag, a form field — calls after writing the
    /// document without committing. It may have written a mesh, so no snapshot
    /// is shared past it (§7.1).
    void MarkWritten() {
        ++generation_;
        shared_.clear();
    }
    /// Bumped by every `Undo` or `Redo` that stepped an entry. Whoever holds a
    /// picture the journal cannot repaint by itself compares this per frame.
    u32 StepSerial() const {
        return stepSerial_;
    }
    /// The meshes whose weights the last stepped entry rewrote (`SkinMeshesOf`),
    /// for the live skin to re-send (EDIT_MODE_SKIN_DESIGN.md §11.6). Empty
    /// after a step that wrote no weights.
    const std::vector<u32>& SteppedSkinMeshes() const {
        return steppedSkinMeshes_;
    }
    /// The meshes the last stepped entry reshaped (`ReshapesMeshes`).
    const std::vector<u32>& SteppedReshapes() const {
        return steppedReshapes_;
    }
    /// Moved by every command that must rebuild the actor at once
    /// (EDIT_MODE_MODELLING_DESIGN.md §6.4, §7.2's table): a geometry commit,
    /// its undo and redo, a tool's start, re-plan and cancel, an empty first
    /// edit's restore. The host rebuilds when it differs from the one it last
    /// built at, whatever auto-rebuild says; a live write never moves it.
    u32 RebuildSerial() const {
        return rebuildSerial_;
    }
    void RequestRebuild() {
        ++rebuildSerial_;
    }

    // ---- Edits ----
    /// Commit @p edit: journal it and bump the revision. An empty edit — a drag
    /// that ended where it started, a field re-typed to what it held — is
    /// dropped rather than journalled. An open gesture is applied first, before
    /// the empty check (plan C45); a geometry edit's unchanged meshes are
    /// dropped from it, a first edit's compared with the file's mesh prepared
    /// (§7.1).
    bool Commit(EditStep edit);
    /// What every physics entry passes through first: Symmetric's restating
    /// on the mirror side (EDIT_MODE_PHYSICS_REDESIGN.md §13.9). The host sets
    /// it; a session without one journals the entry as it came.
    using PhysicsCommit = void (*)(wem::Document& document, u32 model, const PhysicsViewOptions& view,
                                   PhysicsEdit& edit);
    void SetPhysicsCommit(PhysicsCommit hook) {
        physicsCommit_ = hook;
    }

    // ---- The open gesture (EDIT_MODE_MODELLING_DESIGN.md §5.4) ----
    /// @p mesh as it stands, for a geometry edit's `before`: the snapshot the
    /// last geometry step left for it while nothing since could have written
    /// it (§7.1), else a copy.
    std::shared_ptr<const wem::Mesh> CaptureMesh(u32 mesh) const;
    /// A tool's start or a move's `began`, after it wrote the document: holds
    /// @p gesture open until Apply, Cancel or anything that settles it. The
    /// touched meshes' counters move (a first edit's prepare renumbers), and a
    /// rebuild is asked for when @p reshaped.
    void BeginLive(LiveGesture gesture, bool reshaped);
    bool HasLive() const {
        return live_.has_value();
    }
    const LiveGesture* Live() const {
        return live_ ? &*live_ : nullptr;
    }
    /// The open gesture, for its amount and its re-plans.
    LiveGesture* LiveToChange() {
        return live_ ? &*live_ : nullptr;
    }
    /// A live write to @p mesh (an amount, a gizmo frame): its positions
    /// counter and the generation move, nothing else.
    void NoteLiveWrite(u32 mesh);
    /// A re-plan of the open gesture wrote other topology into @p mesh: its
    /// counters move and a rebuild is asked for.
    void NoteLiveReshape(u32 mesh);
    /// `FinishTool` per mesh and ONE `MeshGeometryEdit` for the gesture.
    bool ApplyLive();
    /// The captured meshes written back, the selection restored, a rebuild
    /// asked for; nothing journalled, and a first edit's weld gone with it.
    bool CancelLive();
    /// What every path that would act under a gesture calls first: Apply.
    void Settle() {
        if (HasLive())
            ApplyLive();
        ApplyHost();
    }

    // ---- A host's gesture (EDIT_MODE_UV_AUDIT.md §4.1) ----
    /// A gesture a host holds open across frames with no journal entry yet:
    /// the UV projector. `Settle` applies it, and `Undo` and `Redo` cancel it
    /// and do nothing else, as they treat the open geometry gesture. Each
    /// callback is handed this session; @ref token lets its owner tell whether
    /// the slot still holds its gesture.
    struct HostGesture {
        std::function<void(EditSession&)> apply;
        std::function<void(EditSession&)> cancel;
        const void* token = nullptr;
    };
    /// Opens @p gesture, settling whatever else was open first.
    void BeginHostGesture(HostGesture gesture);
    /// The open host gesture's token, or null.
    const void* HostToken() const {
        return host_ ? host_->token : nullptr;
    }
    /// Its owner finished @p token's gesture itself: the slot is emptied and
    /// neither callback runs.
    void EndHostGesture(const void* token);
    /// Taken out of the slot, then applied or cancelled: its own commit
    /// settles, and must find the slot empty. False with none open.
    bool ApplyHost();
    bool CancelHost();
    /// Remove the selected nodes as one entry (`RemoveNodes`). The selection is
    /// renumbered past them; undo selects them again, where they were.
    bool RemoveSelected();
    /// Copy the selected nodes as one entry (`CopyNodes`), optionally mirrored
    /// across the model-space plane whose normal is @p mirror
    /// (EDIT_MODE_WHEEL_PLAN.md §4). The NEW nodes are selected afterwards and
    /// the primary is the copy of the old primary, so the gizmo lands on what
    /// was just made; undo drops them through the prune that is already there.
    bool CopySelected(std::optional<MirrorAxis> mirror);
    /// Link the selected nodes to @p parent as one entry (`LinkNodes`). The
    /// selection stays on the same nodes, renumbered with them when the link
    /// reorders the tree.
    bool LinkSelected(u32 parent);
    /// The same to the root: every selected node loses its parent.
    bool UnlinkSelected();
    /// The three above on named @p nodes rather than the selection, which
    /// follows them all the same: what a command runs (MCP_SERVER_PLAN.md M1.5).
    /// @p made receives the copies' indices.
    bool RemoveNodeSet(const std::vector<u32>& nodes);
    bool LinkNodeSet(const std::vector<u32>& nodes, u32 parent);
    bool CopyNodeSet(const std::vector<u32>& nodes, std::optional<MirrorAxis> mirror, std::vector<u32>* made);
    /// Merge the selected meshes into the primary as one entry
    /// (EDIT_MODE_MESH_DESIGN.md §7). The selection becomes the merged mesh;
    /// undo selects the meshes that went into it again.
    bool MergeSelectedMeshes();
    /// Delete the selected meshes as one entry (EDIT_MODE_MESH_DESIGN.md §7.5).
    /// The selection is what survives nearest where they were; undo selects
    /// them again. The question is the panel's -- this one asks nothing.
    bool DeleteSelectedMeshes();
    /// True while a gesture is open too: Undo then cancels it (plan C49).
    bool CanUndo() const {
        return journal_.CanUndo() || HasLive() || host_.has_value();
    }
    bool CanRedo() const {
        return journal_.CanRedo();
    }
    /// Under an open gesture both cancel it and do nothing else: the journal
    /// does not step (§5.4). Otherwise one entry, or one whole group.
    bool Undo();
    bool Redo();

    // ---- Groups (MCP_SERVER_PLAN.md M1.1) ----
    /// Everything committed until @ref EndGroup undoes and redoes as one step,
    /// named @p label in the Undo tooltip. Settles first, and journals a
    /// selection the user is still holding, so that entry stays the user's.
    /// Groups open and close inside one frame; they never nest.
    void BeginGroup(std::string label);
    /// Closes the group, applying an open gesture into it. An empty group
    /// leaves nothing behind.
    void EndGroup();
    /// Undoes what the open group committed and drops it, leaving no redo
    /// branch; an open gesture is cancelled rather than applied.
    void AbortGroup();
    bool GroupOpen() const {
        return journal_.OpenGroupId() != 0;
    }
    /// Entries the open group has committed so far.
    usize GroupSize() const {
        return GroupOpen() ? journal_.Cursor() - groupStart_ : 0;
    }
    /// Journal entry @p index as a history reads it: its group's label (empty
    /// for an entry no group holds), its group, and whether it is a selection.
    const std::string& JournalLabelAt(usize index) const {
        return journal_.LabelOf(journal_.GroupAt(index));
    }
    u32 JournalGroupAt(usize index) const {
        return journal_.GroupAt(index);
    }
    bool JournalSelectionAt(usize index) const {
        return journal_.SelectionAt(index);
    }
    const JournalEntry* JournalEntryAt(usize index) const {
        return journal_.At(index);
    }
    u64 UserPushes() const {
        return journal_.UserPushes();
    }
    u64 UserSelections() const {
        return journal_.UserSelections();
    }
    /// The group the next Undo or Redo steps, or empty for a plain entry.
    const std::string& UndoLabel() const {
        return journal_.LabelOf(journal_.UndoGroup());
    }
    const std::string& RedoLabel() const {
        return journal_.LabelOf(journal_.RedoGroup());
    }
    /// A selection set from code as one journal entry (F4): @p change runs
    /// between two records, so the frame's own `RecordSelection` neither
    /// absorbs it unjournalled nor journals the user's half-made one into it.
    void SetSelectionAsStep(const std::function<void()>& change);
    /// The user holds a selection gesture open (a marquee, a painted stroke).
    bool HoldsSelection() const {
        return heldSelection_.has_value();
    }

    /// The handles an agent names this document's objects by
    /// (MCP_SERVER_PLAN.md M1.3, C11), caught up with the document. Kept here
    /// because every renumbering already passes through this session.
    const HandleTable& Handles() const;
    /// What the host calls once a frame, after everything that selects has
    /// run. A change since the last call is one journal entry when @p acted --
    /// the frame had a click or a key -- and waits while @p held, so a marquee
    /// or a painted selection is one entry for the stroke. A change with
    /// neither -- a view re-validating, Skin choosing a bone on entry -- is
    /// taken as it stands, and so is whatever a step, an undo or a gesture
    /// selected: those are the step's, and undo with it.
    void RecordSelection(bool acted, bool held);
    /// Whether anything has been committed at all.
    usize JournalSize() const {
        return journal_.Size();
    }
    usize JournalCursor() const {
        return journal_.Cursor();
    }

    // ---- Saving ----
    /// Whether the document holds edits no file has: what the tab's dot and
    /// the prompt on closing read. Undoing back to the last save clears it.
    bool Unsaved() const {
        // A preview is an edit the file lacks (C47), a host's open projector too.
        return !journal_.AtSavePoint() || HasLive() || host_.has_value();
    }
    /// The `.wem` Save writes to without asking — the one the tab was opened
    /// from, or the last one saved to — or empty, and Save asks where.
    const std::filesystem::path& SavePath() const {
        return savePath_;
    }
    /// The document as it stands is what @p path now holds.
    void MarkSaved(std::filesystem::path path) {
        savePath_ = std::move(path);
        journal_.MarkSavePoint();
    }

private:
    /// Every set of node indices the session holds, through a node remap (old
    /// -> new, `kInvalidNode` for gone): the selection, the Skin workspace's
    /// primary bone (EDIT_MODE_SKIN_DESIGN.md §3.1), the view's hidden and
    /// frozen sets (EDIT_MODE_WHEEL_PLAN.md §3.6) and the Physics workspace's
    /// bone picks.
    ///
    /// One call rather than one line per set, so a fifth set cannot be added
    /// and forgotten at one of the three sites that renumber.
    void FollowNodeIndices(const std::vector<u32>& remap);
    /// The same three sites' other half: drop every index the tree no longer
    /// has, which is what undoing a creation leaves behind.
    void PruneNodeIndices(u32 count);
    /// §10.2's rules for the material selection, after @p step went forward
    /// (a commit or a redo) or back (an undo).
    void FollowMaterials(const EditStep& step, bool forward);
    /// The timeline's clip after @p step went forward or back: renumbered past a
    /// removal, and moved to the next animation when it was the one removed.
    void FollowClips(const EditStep& step, bool forward);
    /// The mesh selection after @p step went forward or back: renumbered
    /// through a merge, and the merged meshes selected again on its undo. Also
    /// composes the step into @ref MeshRemapSinceBuild.
    void FollowMeshes(const EditStep& step, bool forward);
    /// The session's profile after a Profiles step went forward or back. Held
    /// by the step rather than set beside it, so no undo can leave the session
    /// on a profile the document no longer carries.
    void FollowProfile(const EditStep& step, bool forward);
    /// A geometry step went forward or back (§7.1): the element selection it
    /// carries, the per-mesh counters, the shared snapshots, Skin's selection
    /// of a mesh whose elements it renumbered, and the rebuild request. Any
    /// other step drops the shared snapshots, which it may have written.
    void FollowGeometry(const EditStep& step, bool forward);
    /// After a step that moves what the drawn profile holds -- a mask, or the
    /// profile itself (`MovesPresence`): what it no longer holds leaves the
    /// selections, and the actor is rebuilt at once, since the file's
    /// numbering moved with it.
    void FollowPresence();
    /// @p mesh's counters: the positions one always, the topology one when
    /// @p renumbered; and the selection stamped at them.
    void MoveCounters(u32 mesh, bool renumbered);
    /// A geometry edit's meshes that did not change, dropped (§7.1); a first
    /// edit that changed nothing but the weld puts the file's mesh back.
    void DropUnchanged(MeshGeometryEdit& edit);
    SelectionState CaptureSelection() const;
    bool SelectionIs(const SelectionState& state) const;
    /// A selection entry stepped: each part it changed is put back to
    /// @p undo ? before : after, and the parts it did not change are left.
    void StepSelection(const SelectionStep& step, bool undo);
    /// A held selection change the frame has not journalled yet, as its own
    /// entry: what `Commit` does before the step that ends the press.
    void JournalHeldSelection();
    /// One journal entry stepped back or forward, with everything that follows
    /// it; the public pair loops these over a group.
    bool UndoOne();
    bool RedoOne();

    wem::Document document_;
    wem::ProfileId profile_;
    u32 model_ = 0;
    EditJournal journal_;
    NodeSelection selection_;
    NodeViewOptions view_;
    MeshSelection meshPicks_;
    MeshViewOptions meshView_;
    UvViewOptions uvView_;
    PhysicsViewOptions physicsView_;
    EffectViewOptions effectView_;
    PhysicsCommit physicsCommit_ = nullptr;
    PhysicsSelection physicsPicks_;
    KeyReduceSettings keyReduce_;
    MeshLevel level_ = MeshLevel::Mesh;
    ElementSelections elementPicks_;
    UvSelections uvPicks_;
    u32 selectionSerial_ = 0;
    std::vector<u32> meshTopology_;
    std::vector<u32> meshPositions_;
    std::vector<std::pair<u32, u32>> selectionStamps_;
    std::optional<LiveGesture> live_;
    std::optional<HostGesture> host_;
    /// Per mesh, the snapshot equal to the document's mesh while only
    /// geometry steps have run since it was made; empty otherwise (§7.1).
    std::vector<std::shared_ptr<const wem::Mesh>> shared_;
    std::vector<u32> steppedReshapes_;
    u32 rebuildSerial_ = 0;
    OpaqueCache elementCache_;
    OpaqueCache uvCache_;
    ElementTools elementTools_;
    SkinSelection skinPicks_;
    SkinViewOptions skinView_;
    SkinToolState skinTool_;
    PoseStripState poseStrip_;
    u32 primaryBone_ = ::whiteout::models::wem::kInvalidNode;
    std::vector<u32> recentBones_;
    /// The point tables and the mesh numbering they were built at. Mutable
    /// because they are a cache of what the document already says, and `Points`
    /// is const for every reader that only looks.
    mutable std::vector<::whiteout::models::wem::skinning::PointTable> points_;
    mutable u32 pointsNumbering_ = ~0u;
    /// Per mesh, the (topology, positions) counters its table was built at.
    mutable std::vector<std::pair<u32, u32>> pointsKeys_;
    /// `Presence()`, and the revision and profile it was read at.
    mutable std::vector<wem::NodePresence> presence_;
    mutable u32 presenceRevision_ = ~0u;
    mutable wem::ProfileId presenceProfile_ = wem::ProfileId::Count;
    std::vector<u32> meshRemapSinceBuild_;
    std::vector<u32> steppedSkinMeshes_;
    TransformOptions transform_;
    /// The selection as the journal last saw it, and the change a held button
    /// is still making (`RecordSelection`).
    SelectionState recordedSelection_;
    std::optional<SelectionState> heldSelection_;
    /// Moved by everything here that sets the selection itself -- a step, an
    /// undo, a gesture -- so the frame's check takes the result as it stands.
    u32 selectionFollowed_ = 0;
    u32 recordedFollowed_ = 0;
    /// The journal's cursor when the open group began, and the next group id.
    usize groupStart_ = 0;
    u32 nextGroup_ = 1;
    /// Mutable as the point tables are: a cache of what the document says,
    /// minted on the first read.
    mutable HandleTable handles_;
    /// What a removal is said to be removed by: the open group's label, or the
    /// editor.
    std::string Remover() const;
    MaterialPreviewOptions preview_;
    TextureSetStaging textureSets_;
    MaterialSelection materialPicks_;
    TimelineState timeline_;
    std::filesystem::path savePath_;
    u32 revision_ = 0;
    u32 builtRevision_ = 0;
    u32 numbering_ = 0;
    u32 materialNumbering_ = 0;
    u32 clipNumbering_ = 0;
    u32 meshNumbering_ = 0;
    u32 generation_ = 0;
    u32 stepSerial_ = 0;
    u64 serial_ = 0;
    wem::ProfileId builtProfile_;
};

} // namespace whiteout::flakes::edit

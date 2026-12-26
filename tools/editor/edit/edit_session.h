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
//
// And narrow: it names each workspace's state and the journal without defining
// them (COMPILE_TIME_PLAN.md). A workspace's options live in that workspace's
// header -- skin_state.h, uv_state.h, node_view.h, timeline_state.h and the
// rest -- so changing one rebuilds that workspace, not everything that holds a
// session. New state does not need a member here at all: see `State<T>`.
// ============================================================================

#include "edit/edit_scope.h"
#include "edit/index_selection.h"
#include "edit/opaque_cache.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/nodes/presence.h>
#include <whiteout/models/wem/profile.h>

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace whiteout::interfaces {
class WorkerPool;
}

namespace whiteout::models::wem::skinning {
enum class MirrorAxis : std::uint8_t;
struct PointTable;
} // namespace whiteout::models::wem::skinning

namespace whiteout::flakes::edit {

// The journal and what it holds (edit_journal.h, edit_step.h): named here,
// defined there, so that including the session does not include every kind of
// edit there is.
class EditJournal;
struct EditStep;
struct MeshGeometryEdit;
struct PhysicsEdit;
struct SelectionState;
struct SelectionStep;
using MirrorAxis = wem::skinning::MirrorAxis;

// Each workspace's state, likewise: the session holds one of each and hands it
// out by reference, and the file that reads one includes the header named.
struct EffectViewOptions;      // effect_view.h
struct ElementSelections;      // element_selection.h
struct ElementTools;           //
enum class MeshLevel : u8;     //
class HandleTable;             // handle_table.h
struct JournalClock;           // journal_clock.h
struct KeyReduceSettings;      // key_reduce_tool.h
struct LiveGesture;            // geometry_edits.h
struct MaterialPreviewOptions; // material_preview.h
struct MaterialSelection;      //
struct MeshViewOptions;        // mesh_view.h
struct NodeViewOptions;        // node_view.h
struct PhysicsSelection;       // physics_select.h
struct PhysicsViewOptions;     // physics_edits.h
struct PoseStripState;         // skin_pose.h
struct SkinSelection;          // skin_state.h
struct SkinToolState;          //
struct SkinViewOptions;        //
class TextureSetStaging;       // texture_set_staging.h
struct TimelineState;          // timeline_state.h
struct TransformOptions;       // transform_options.h
struct UvSelections;           // uv_edit.h
struct UvViewOptions;          // uv_state.h

using NodeSelection = IndexSelection;
/// The Mesh workspace's selection (EDIT_MODE_MESH_DESIGN.md §3.1): mesh indices
/// and a primary, which a merge keeps and By Material reads.
using MeshSelection = IndexSelection;

/// `ListClick` (list_click.h) over the node list's rows.
u32 ListClick(NodeSelection& picks, u32 anchor, u32 node, bool ctrl, bool shift,
              const std::vector<u32>& rows);

class EditSession {
public:
    EditSession(wem::Document document, wem::ProfileId profile);
    EditSession(EditSession&&) noexcept;
    EditSession& operator=(EditSession&&) noexcept;
    ~EditSession();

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
    NodeViewOptions& View();
    const NodeViewOptions& View() const;
    /// The Mesh workspace's selection and what it shows.
    MeshSelection& MeshPicks() {
        return meshPicks_;
    }
    const MeshSelection& MeshPicks() const {
        return meshPicks_;
    }
    MeshViewOptions& MeshView();
    /// The UV workspace's view state (EDIT_MODE_UV_DESIGN.md §10). Per
    /// document, like every other workspace's, and kept when it is left so the
    /// next visit opens where the last one stopped -- except the set, which the
    /// host returns to 0 on the way out, because an authoring set drawn in
    /// another workspace would be drawing the wrong thing (§9.1).
    UvViewOptions& UvView();
    const UvViewOptions& UvView() const;
    /// The Workshop's Reduce Keys options.
    KeyReduceSettings& KeyReduce();
    const KeyReduceSettings& KeyReduce() const;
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
    const ElementSelections& ElementPicks() const;
    ElementSelections& ElementPicksToChange();
    /// The UV workspace's selection (EDIT_MODE_UV_DESIGN.md §11.1), in the
    /// prepared views' numbering, beside the levels' and on the same serial.
    const UvSelections& UvPicks() const;
    UvSelections& UvPicksToChange();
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
    OpaqueCache& UvCache();
    /// The element levels' views (§4.2), held for this document and made by
    /// code the session never calls (plan C56).
    OpaqueCache& ElementCache();
    /// Per-document state the session stores and never reads, one object per
    /// type, made on first use. Where a workspace's NEW view or tool state
    /// goes, so that adding it does not edit this header; what the journal
    /// records or a renumbering follows is a named member instead, since the
    /// session has to read it.
    template <class T>
    T& State() {
        OpaqueCache& slot = Slot(&kSlotKey<T>);
        if (T* held = slot.Get<T>())
            return *held;
        return slot.Set(new T());
    }
    /// Where the session's derived answers are worked out (derived_value.h):
    /// the host's pool, or null for on the spot, which is every gate and shot.
    interfaces::WorkerPool* Workers() const {
        return workers_;
    }
    void SetWorkers(interfaces::WorkerPool* workers) {
        workers_ = workers;
    }
    ElementTools& ElementToolState();
    const ElementTools& ElementToolState() const;
    const MeshViewOptions& MeshView() const;
    /// Named for the gizmo rather than for the ribbon group it is drawn in, so
    /// nothing in this namespace has to shadow `wem::Transform` to reach it.
    TransformOptions& Gizmo();
    const TransformOptions& Gizmo() const;
    /// Where the Skin workspace's pose comes from (§11.1). Session state, not
    /// the document's: moving to another pose is never journalled.
    PoseStripState& PoseStrip();
    const PoseStripState& PoseStrip() const;
    /// The Skin workspace's selection, what it shows, and the bone its heat
    /// follows (EDIT_MODE_SKIN_DESIGN.md §3.1). The primary bone is a node
    /// index and follows `Numbering()` as the node selection does.
    SkinSelection& SkinPicks();
    const SkinSelection& SkinPicks() const;
    SkinViewOptions& SkinView();
    const SkinViewOptions& SkinView() const;
    /// The Physics workspace's selection (EDIT_MODE_PHYSICS_REDESIGN.md §5):
    /// bone picks follow `Numbering()` as the node selection does.
    PhysicsSelection& PhysicsPicks();
    const PhysicsSelection& PhysicsPicks() const;
    /// What the Physics workspace shows and how its brush paints (§9).
    PhysicsViewOptions& PhysicsView();
    const PhysicsViewOptions& PhysicsView() const;
    /// What the Effects workspace's stage shows and how (EDIT_MODE_EFFECTS_DESIGN.md §8).
    EffectViewOptions& EffectView();
    const EffectViewOptions& EffectView() const;
    /// Select @p node as a workspace's own doing rather than the user's: no
    /// undo step records it (the Effects workspace opening on an effect, §2.2).
    void FollowSelection(u32 node) {
        selection_.Set(node);
        ++selectionFollowed_;
    }
    /// Which tool the left button is, and the Pose gizmo's mode (§2.6, §11.2).
    SkinToolState& SkinTools();
    const SkinToolState& SkinTools() const;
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
    MaterialSelection& MaterialPicks();
    const MaterialSelection& MaterialPicks() const;
    /// The Materials workspace's Preview group.
    MaterialPreviewOptions& PreviewOptions();
    const MaterialPreviewOptions& PreviewOptions() const;
    /// The textures offered to keyed texture sets that no key names yet
    /// (EDIT_MODE_MATERIALS_DESIGN.md §7.6): the session's, not the file's.
    TextureSetStaging& TextureSets();
    const TextureSetStaging& TextureSets() const;
    /// The Animations workspace's timeline: its clip, playhead and options.
    TimelineState& Timeline();
    const TimelineState& Timeline() const;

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
    void MarkBuilt();
    /// The meshes whose drawn topology moved since the last `MarkBuilt`, when
    /// nothing else the actor draws did: what a rebuild may redraw of it alone
    /// (EDIT_MODE_LIVE_GEOMETRY_DESIGN.md §4.3, T1). None once a step of
    /// another kind, a mesh added or taken away, a section changed, or a
    /// `RequestRebuild` asked for the whole actor.
    std::optional<std::vector<u32>> ReshapedSinceBuild() const;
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
    /// The whole actor, at once, whatever the steps since its build were.
    void RequestRebuild();

    // ---- Edits ----
    /// Commit @p edit: journal it and bump the revision. An empty edit — a drag
    /// that ended where it started, a field re-typed to what it held — is
    /// dropped rather than journalled. An open gesture is applied first, before
    /// the empty check (plan C45); a geometry edit's unchanged meshes are
    /// dropped from it, a first edit's compared with the file's mesh prepared
    /// (§7.1).
    bool Commit(EditStep edit);
    /// The same for one kind of edit, which is what nearly every caller holds.
    /// Declared for any type and defined for each kind `EditStep` lists
    /// (edit_session.cpp), so a caller includes its own kind's header and none
    /// of the others; a kind without its line there fails to link.
    template <class Kind>
    bool Commit(Kind edit);
    /// What every physics entry passes through first: Symmetric's restating
    /// on the mirror side (EDIT_MODE_PHYSICS_REDESIGN.md §13.9). The host sets
    /// it; a session without one journals the entry as it came.
    using PhysicsCommit = void (*)(wem::Document& document, u32 model, const PhysicsViewOptions& view,
                                   PhysicsEdit& edit);
    void SetPhysicsCommit(PhysicsCommit hook) {
        physicsCommit_ = hook;
    }

    /// Whether the actor on screen draws mesh @p mesh as @p to the way it drew
    /// it as @p from, once a live write has carried @p to's values: a geometry
    /// step whose every mesh says yes keeps the actor, and moves positions
    /// counters alone, but for a first edit or its undo, which swaps the file's
    /// mesh and its prepared copy (EDIT_MODE_LIVE_GEOMETRY_DESIGN.md §4.3, T0).
    /// Asked only
    /// while the actor is built at the revision the step starts from. The host
    /// sets it; without one every geometry step rebuilds.
    using DrawnStands = std::function<bool(u32 mesh, const wem::Mesh& from, const wem::Mesh& to)>;
    void SetDrawnStands(DrawnStands stands);
    /// The meshes a step kept the actor for, whose geometry the host writes
    /// onto it once, as it now stands. Taken, so each is written once; a host
    /// that cannot write one asks for the rebuild.
    std::vector<u32> TakeKeptWrites();

    // ---- The open gesture (EDIT_MODE_MODELLING_DESIGN.md §5.4) ----
    /// @p mesh as it stands, for a geometry edit's `before`: the snapshot the
    /// last geometry step left for it while nothing since could have written
    /// it (§7.1), else a copy.
    std::shared_ptr<const wem::Mesh> CaptureMesh(u32 mesh) const;
    /// The same, left for the next capture too: a step of now begins at it.
    std::shared_ptr<const wem::Mesh> ShareMesh(u32 mesh);
    /// A tool's start or a move's `began`, after it wrote the document: holds
    /// @p gesture open until Apply, Cancel or anything that settles it. The
    /// touched meshes' counters move (a first edit's prepare renumbers), and a
    /// rebuild is asked for when @p reshaped.
    void BeginLive(LiveGesture gesture, bool reshaped);
    bool HasLive() const;
    const LiveGesture* Live() const;
    /// The open gesture, for its amount and its re-plans.
    LiveGesture* LiveToChange();
    /// A live write to @p mesh (an amount, a gizmo frame): its positions
    /// counter and the generation move, nothing else.
    void NoteLiveWrite(u32 mesh);
    /// A re-plan of the open gesture wrote other topology into @p mesh: its
    /// counters move and a rebuild is asked for.
    void NoteLiveReshape(u32 mesh);
    /// Mesh @p mesh, which was @p was, written over outside a step: a gesture's
    /// first edit put the prepared copy there, or a mesh went back as it was.
    /// The actor stays and is owed a write where it draws the mesh so too
    /// (`DrawnStands`); else the mesh is drawn again.
    void NoteWritten(u32 mesh, const wem::Mesh& was);
    /// @p meshes drawn again as they stand; none asks for nothing.
    void Redraw(std::span<const u32> meshes);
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
    bool CanUndo() const;
    bool CanRedo() const;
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
    bool GroupOpen() const;
    /// Entries the open group has committed so far.
    usize GroupSize() const;
    /// Journal entry @p index as a history reads it: its group's label (empty
    /// for an entry no group holds), its group, and whether it is a selection.
    const std::string& JournalLabelAt(usize index) const;
    u32 JournalGroupAt(usize index) const;
    bool JournalSelectionAt(usize index) const;
    /// The journal itself, for whoever reads entries back (edit_journal.h).
    const EditJournal& Journal() const;
    u64 UserPushes() const;
    u64 UserSelections() const;
    /// The group the next Undo or Redo steps, or empty for a plain entry.
    const std::string& UndoLabel() const;
    const std::string& RedoLabel() const;
    /// A selection set from code as one journal entry (F4): @p change runs
    /// between two records, so the frame's own `RecordSelection` neither
    /// absorbs it unjournalled nor journals the user's half-made one into it.
    void SetSelectionAsStep(const std::function<void()>& change);
    /// The user holds a selection gesture open (a marquee, a painted stroke).
    bool HoldsSelection() const;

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
    /// The geosets the view hides, freezes and shows see-through, which the
    /// tab holds (`DocumentState::hiddenGeosets` and the two beside it): kept
    /// here too so that Undo steps a Hide as it steps a selection. The host
    /// hands them over before each `RecordSelection` and takes back whatever
    /// an Undo or Redo put in their place since.
    void KeepGeosetView(std::vector<i32>& hidden, std::vector<i32>& frozen, std::vector<i32>& seeThrough);
    /// A rebuild renumbered them: the sets as they now stand, taken as no
    /// change of the user's.
    void FollowGeosetView(const std::vector<i32>& hidden, const std::vector<i32>& frozen,
                          const std::vector<i32>& seeThrough);
    /// Where the journal stands for a tool with an undo of its own
    /// (tool_history.h), an open gesture included.
    JournalClock Clock() const;
    /// Whether anything has been committed at all.
    usize JournalSize() const;
    usize JournalCursor() const;
    /// The first place Undo still reaches; the steps before it were dropped to
    /// save memory (`JournalLimit`).
    usize JournalOldest() const;

    // ---- Saving ----
    /// Whether the document holds edits no file has: what the tab's dot and
    /// the prompt on closing read. Undoing back to the last save clears it.
    bool Unsaved() const;
    /// The `.wem` Save writes to without asking — the one the tab was opened
    /// from, or the last one saved to — or empty, and Save asks where.
    const std::filesystem::path& SavePath() const {
        return savePath_;
    }
    /// The document as it stands is what @p path now holds.
    void MarkSaved(std::filesystem::path path);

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
    /// The mesh list renumbered from @p was through @p through (old index ->
    /// new, `kInvalidIndex` for one that went) into @p count meshes: the
    /// element and UV selections, the per-mesh counters and the prepared views
    /// follow their meshes instead of being dropped. @p changed (a new index)
    /// is a mesh the step also rewrote, which starts over.
    void FollowMeshList(const std::vector<u32>& through, u32 count, u32 was, u32 changed);
    /// The session's profile after a Profiles step went forward or back. Held
    /// by the step rather than set beside it, so no undo can leave the session
    /// on a profile the document no longer carries.
    void FollowProfile(const EditStep& step, bool forward);
    /// A geometry step went forward or back (§7.1): the element selection it
    /// carries, the per-mesh counters, the shared snapshots, Skin's selection
    /// of a mesh whose elements it renumbered, and the rebuild request. Any
    /// other step drops the shared snapshots, which it may have written.
    void FollowGeometry(const EditStep& step, bool forward);
    /// After every step: Live Symmetry's records follow its rows
    /// (`RecordSymmetry`), and no snapshot of a mesh it wrote is shared.
    void FollowSymmetryRecords();
    /// After a step's revision moved: the actor it kept is built at it.
    void SettleKept();
    /// What reads @p step outside the editor, the actor and its rigid stage, at
    /// @p revision, the one it is about to take; one nothing there reads
    /// (`ReadsNothing`) keeps a built actor built (`SettleKept`).
    void StampRevisions(const EditStep& step, u32 revision);
    /// A rebuild for the meshes `ReshapedSinceBuild` names.
    void RequestReshape() {
        ++rebuildSerial_;
    }
    /// What a step moved besides mesh topology: the whole actor is owed.
    void NoteWhole(const EditStep& step);
    /// @p mesh is owed a redraw of its own.
    void NoteReshaped(u32 mesh);
    /// After a step that moves what the drawn profile holds -- a mask, or the
    /// profile itself (`MovesPresence`): what it no longer holds leaves the
    /// selections, and the actor is rebuilt at once, since the file's
    /// numbering moved with it.
    void FollowPresence();
    /// @p mesh's counters: the positions one always, the topology one when
    /// @p renumbered; and the selection stamped at them.
    void MoveCounters(u32 mesh, bool renumbered);
    /// The same of a mesh of other elements, owed a redraw of its own.
    void MoveReshaped(u32 mesh);
    /// A write of @p mesh onto the kept actor (`TakeKeptWrites`).
    void OweWrite(u32 mesh);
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
    NodeSelection selection_;
    MeshSelection meshPicks_;
    PhysicsCommit physicsCommit_ = nullptr;
    interfaces::WorkerPool* workers_ = nullptr;
    MeshLevel level_{}; ///< `MeshLevel::Mesh`, its first.
    u32 selectionSerial_ = 0;
    std::vector<u32> meshTopology_;
    std::vector<u32> meshPositions_;
    std::vector<std::pair<u32, u32>> selectionStamps_;
    std::optional<HostGesture> host_;
    /// Per mesh, the snapshot equal to the document's mesh while only
    /// geometry steps have run since it was made; empty otherwise (§7.1).
    std::vector<std::shared_ptr<const wem::Mesh>> shared_;
    std::vector<u32> steppedReshapes_;
    u32 rebuildSerial_ = 0;
    u32 primaryBone_ = ::whiteout::models::wem::kInvalidNode;
    std::vector<u32> recentBones_;
    /// `Presence()`, and the revision and profile it was read at.
    mutable std::vector<wem::NodePresence> presence_;
    mutable u32 presenceRevision_ = ~0u;
    mutable wem::ProfileId presenceProfile_ = wem::ProfileId::Count;
    std::vector<u32> meshRemapSinceBuild_;
    std::vector<u32> steppedSkinMeshes_;
    /// Moved by everything here that sets the selection itself -- a step, an
    /// undo, a gesture -- so the frame's check takes the result as it stands.
    u32 selectionFollowed_ = 0;
    u32 recordedFollowed_ = 0;
    /// What a removal is said to be removed by: the open group's label, or the
    /// editor.
    std::string Remover() const;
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
    /// Everything above that this header names without defining: each
    /// workspace's state, the journal, and the caches (edit_session.cpp).
    struct Impl;
    std::unique_ptr<Impl> impl_;
    /// One address per type: what tells `State<T>`'s slots apart.
    template <class T>
    static inline const char kSlotKey = 0;
    OpaqueCache& Slot(const void* key);
};

} // namespace whiteout::flakes::edit

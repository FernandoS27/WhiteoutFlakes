#pragma once

// ============================================================================
// The Workshop workspace's per-document state: its tool, the donor model, and
// each tool's settings and last run.
//
// `DocumentState::workshop` points at one; a file includes this to read it.
// ============================================================================

#include "edit/anim_layers.h"
#include "edit/anim_transfer.h"
#include "edit/bone_reduce_tool.h"
#include "edit/curve_fit_tool.h"
#include "edit/drawn_file.h"
#include "edit/extents_tool.h"
#include "edit/fracture_settings.h"
#include "edit/fracture_steps.h"
#include "edit/index_follower.h"
#include "edit/key_reduce_tool.h"
#include "edit/list_picks.h"
#include "edit/merge_plan.h"
#include "edit/tool_history.h"
#include "edit/tool_message.h"
#include "edit/workshop_steps.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/physics/bake.h>
#include <whiteout/models/wem/profile.h>
#include <array>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes {

namespace edit {
class FractureWorker;
struct FractureDraft;
enum class TransformTool : u8; // transform_options.h
} // namespace edit

/// The Workshop workspace (merging from other models): its tool, the donor
/// model, the Anim Transfer's settings and equivalence, the Track Sets tool's
/// pick, the Anim Layers' layering, Reduce Keys' last run and Extents' last
/// measure. The document's,
/// so switching tabs switches them with everything else.
struct WorkshopState {
    enum class Tool : u8 {
        AnimTransfer,
        TrackSets,
        PoseStages,
        AnimLayers,
        ReduceKeys,
        SceneRescale,
        SceneMerge,
        Portrait,
        Fracture,
        Extents,
        SoftBody,
        ReduceBones,
        FitCurves,
        // Kept in the settings by its number (`[Edit] WorkshopTool=`): append.
        Count
    };
    Tool tool = Tool::AnimTransfer;
    /// Whether @p tool has something of its own for Frame to take in.
    static constexpr bool FramesItsOwn(Tool tool) {
        return tool == Tool::SceneMerge || tool == Tool::Portrait || tool == Tool::Fracture || tool == Tool::SoftBody;
    }
    /// Whether the view plays the model's own animation under @p tool: the rest
    /// show a clip that their strip or their draft names.
    static constexpr bool PlaysTheModel(Tool tool) {
        return tool != Tool::AnimLayers && tool != Tool::SoftBody && tool != Tool::Fracture;
    }
    /// Whether @p tool acts on nodes, and so has the rig drawn to pick them on.
    static constexpr bool ShowsRig(Tool tool) {
        return tool == Tool::TrackSets || tool == Tool::PoseStages || tool == Tool::ReduceKeys ||
               tool == Tool::ReduceBones || tool == Tool::FitCurves;
    }
    /// The Track Sets tool's set being edited: an index into the model's.
    u32 trackSet = 0;
    /// The donor, read once when picked; never drawn and never edited.
    std::shared_ptr<const ::whiteout::models::wem::Document> donor;
    u32 donorModel = 0;
    std::string donorName;
    std::string donorPath;
    /// Every node of ours against the donor's: the automatic match with the
    /// hand's changes on top. Made again when our numbering moves.
    edit::NodeEquivalence map;
    u32 mapNumbering = ~0u;
    u64 mapSession = 0;
    /// The hand's changes, by our node's NAME so they survive a renumbering:
    /// the donor node, or `kInvalidNode` for one cleared.
    std::vector<std::pair<std::string, u32>> manual;
    /// All anims, or the ones picked (donor clip indices).
    bool allClips = true;
    std::vector<u32> picked;
    edit::AnimTransferOptions options;
    /// The donor animation the viewport plays, transferred onto a copy of the
    /// model; the model itself is not touched until Transfer.
    bool preview = true;
    u32 previewClip = ~0u;
    /// Moves whenever something the preview shows changes; the actor was built
    /// for `builtPreview` (0: no preview).
    u32 serial = 1;
    u32 builtPreview = 0;
    /// The renderer sequence the previewed clip plays as, or -1.
    i32 previewSequence = -1;
    /// What the last Transfer or pick said.
    edit::ToolMessage status;
    /// Its settings' own steps, in one order with the model's, and Anim Layers'.
    edit::WatchedHistory<edit::TransferStep> transferSteps;
    edit::WatchedHistory<edit::LayersStep> layersSteps;

    /// Anim Layers (edit/anim_layers.h): the main animation and the layers
    /// over it, and the output's playhead, which the viewport previews. It
    /// plays while the scene does.
    edit::AnimLayering layering;
    /// What finds its animations again after a rename or a renumbering.
    edit::IndexFollower layersFollow;
    /// The row the strip and the panel show: -1 the main, else a layer.
    i32 layersSelected = -1;
    u32 layersMs = 0;
    f32 layersCarryMs = 0.0f;
    /// The actor, the main's sequence and its time the actor was last pinned
    /// to, so the tracks the pose feed does not write (visibility, colour)
    /// follow the main; `layersPinnedMs` at ~0 pins again (a scrub).
    bool layersPinned = false;
    u32 layersActor = 0;
    i32 layersSequence = -1;
    u32 layersPinnedMs = ~0u;
    /// The bake's name, and what the last bake said.
    std::string layersName;
    edit::ToolMessage layersStatus;
    /// The animation the last bake made, while the model has it: what Replace
    /// Last Bake writes over.
    u32 layersBaked = ~0u;
    edit::IndexFollower layersBakedFollow;

    /// Reduce Keys (EDIT_MODE_KEY_OPTIMIZE_DESIGN.md §5.1).
    edit::KeyReduceState reduce;

    /// Fit Curves (SC2_CURVE_LIFT_DESIGN.md §8.1).
    edit::CurveFitState fit;

    /// Reduce Bones (BONE_REDUCTION_RESEARCH.md §7.3).
    edit::BoneReduceState bones;

    /// Extents (edit/extents_tool.h): what the viewport draws, and the last
    /// measure.
    edit::ExtentsToolState extents;

    /// Scene Rescaler (edit/scene_edits.h): the factor the next press applies,
    /// and whether the viewport shows it first, on a copy.
    f32 rescaleFactor = 1.0f;
    bool rescalePreview = true;
    edit::ToolMessage rescaleStatus;

    /// Scene Merger: the groups merged in this tab, by their helper's name so
    /// a renumbering never loses one, and the one the gizmo is on.
    std::vector<std::string> groups;
    std::string group;
    bool mergeMatchUnits = true;
    edit::TransformTool mergeTool{}; ///< Move at first.
    edit::ToolMessage mergeStatus;
    /// A gizmo drag on the group, in document space (row vectors): its helper
    /// is drawn by it while the drag runs and until the rebuild after the
    /// commit lands, so the group never jumps back between the two.
    std::optional<Matrix44f> mergeDrag;
    bool mergeDragging = false;
    /// The Merge Options window (EDIT_MODE_SCENE_MERGER_DESIGN.md §9): the
    /// donor it is open on and the plan it edits. And the last merge's, kept
    /// while that merge is the newest step, so Reopen can take it back into
    /// the window.
    struct MergeOptions {
        bool open = false;
        edit::DonorModel donor;
        std::string from;
        edit::MergePlan plan;
        /// Moves with every change of the plan: what the review and the
        /// Result preview are cached on.
        u32 revision = 1;
        /// The Animations tab's preset last marked: the next merge's default.
        edit::ClipPreset clipPreset = edit::ClipPreset::StretchAndAdd;
        edit::DonorModel lastDonor;
        std::string lastFrom;
        edit::MergePlan lastPlan;
        /// The session, journal cursor and generation right after it.
        u64 lastSession = 0;
        usize lastCursor = 0;
        u32 lastGeneration = 0;
        /// The options as the window was closed on without merging, for Reopen;
        /// the visibility cells are by index, so how many nodes, meshes and
        /// animations of ours they were set over.
        edit::DonorModel keptDonor;
        std::string keptFrom;
        edit::MergePlan keptPlan;
        u64 keptSession = 0;
        std::array<usize, 3> keptOver{};
        /// The hand changed the plan since the window opened on it, so another
        /// donor asks before it takes its place: the one waiting for the answer.
        bool touched = false;
        edit::DonorModel nextDonor;
        std::string nextFrom;
    } mergeOptions;

    /// Portrait Maker (edit/portrait.h): the camera the viewfinder looks
    /// through, by name (empty: the first camera, the game's) -- an index goes
    /// stale when the nodes renumber, as Make Portrait Camera and its undo
    /// renumber them; how dark the view is outside the portrait; the thirds;
    /// and whether the portrait's own lighting is up while the tool is.
    std::string portraitCameraName;
    f32 portraitMask = 0.7f;
    bool portraitThirds = false;
    bool portraitLighting = true;
    edit::ToolMessage portraitStatus;
    /// The camera as a panel field being dragged has it, shown by the
    /// viewfinder until the field lets go and journals it.
    std::optional<::whiteout::models::wem::Node> portraitLive;
    /// The viewfinder's move not yet journalled -- a drag held, the wheel not
    /// yet still -- on node `portraitPendingNode`, made on the session's
    /// `portraitPendingRevision`. The panel shows it and makes its own edits
    /// on top of it, so a field changed meanwhile is not undone by the move
    /// landing later; a document changed under it (an undo) drops it.
    std::optional<::whiteout::models::wem::Node> portraitPending;
    u32 portraitPendingNode = ~0u;
    u32 portraitPendingRevision = 0;

    /// Fracture (EDIT_MODE_FRACTURE_DESIGN.md §3): the settings the panel
    /// edits, the draft the worker made of them, and what the view picks.
    struct Fracture {
        edit::FractureSettings settings;
        /// Moves with every change of the settings: what the worker is asked
        /// for, and what the draft held was made for.
        u64 generation = 1;
        u64 asked = 0;
        /// The session the settings were made in: another one starts afresh.
        u64 session = 0;
        /// The session's revision the settings were last broken on: an edit
        /// to the document breaks it again.
        u32 revision = 0;
        std::shared_ptr<edit::FractureWorker> worker;
        std::shared_ptr<const edit::FractureDraft> draft;
        /// What a click in the view picks: the meshes to break, or, off, the
        /// draft's pieces. The user's switch: nothing else moves it
        /// (EDIT_MODE_FRACTURE_NEXT_DESIGN.md §1.2).
        bool picking = true;
        /// *Slices*: the plane picked, or none, and what the gizmo does to
        /// it: moves it, turns it or sizes it.
        u32 plane = ~0u;
        u8 planeTool = 0;
        /// The planes picked beside it, for Delete.
        edit::ListPicks planes;
        std::vector<u32> pieces;
        u32 hovered = ~0u;
        f32 exploded = 0.0f;
        /// *Below a height…* (§7.2): armed, its height in model space, and
        /// the statics it was armed over, which it adds to.
        bool heightArmed = false;
        f32 height = 0.0f;
        std::vector<u8> heightBase;
        /// The start in the view (§3.3): its sphere, arrows, gizmo and radius
        /// handle. The Start section opens and closes with it.
        bool blastShown = false;
        /// Simulate (§10): open, playing, and the playhead in the blast clip,
        /// seconds. The section opens and closes with it.
        bool simulate = false;
        bool playing = false;
        f32 playhead = 0.0f;
        /// The recording of the draft's blast clip, while it is of the draft
        /// shown, and what it says; the draft it was asked for.
        std::shared_ptr<const ::whiteout::models::wem::BakeRun> recording;
        edit::FractureReadout readout;
        u64 recordedFor = 0;
        /// Each node's skinning while the recording poses the pieces, else
        /// empty: what the cracks ride.
        std::vector<Matrix44f> posed;
        /// The fracture these settings were opened from (§11.2), by its rig's
        /// id: Update and Remove act on it, and the draft is broken from the
        /// model with it taken out. `~0u` drafts a new one.
        u32 madeRig = ~0u;
        /// *Bake on Create* (D5): on for a game with no physics, as the
        /// session starts.
        bool bake = false;
        /// The draft a bake is running for, before it is committed (§11.4).
        std::shared_ptr<const edit::FractureDraft> baking;
        /// What the last Create, Update or Remove did.
        edit::ToolMessage outcome;
        /// *Show*: 0 the pieces' colours, 1 the model's look.
        u8 show = 0;
        /// The settings' own steps (§7.2), in one order with the model's.
        edit::ToolHistory<edit::FractureStep> history;
        /// What finds the settings' meshes again after a renumbering, and what
        /// it last let go of, said until the settings change.
        edit::IndexFollower follow;
        std::string notice;
        std::string status;
    } fracture;

    /// Soft Body (EDIT_MODE_SOFTBODY_DESIGN.md §4): the body the panel is on,
    /// what the view is armed for and what it shows. The brush, the form and
    /// the readouts are the session's (`edit/soft_state.h`).
    struct Soft {
        /// *Show*'s bits.
        enum : u8 { Lumps = 1, Softness = 2, Lanes = 4, Inside = 8, Goal = 16 };
        /// A soft body's id, or 0: the panel is on the points being chosen.
        u32 body = 0;
        /// The panel has come up on this document: the first time, it goes to
        /// the first body a file came with and not to one yet to make.
        bool looked = false;
        /// *Choose points*: the Mesh workspace's selection, picked in this view.
        bool choosing = false;
        /// What a click takes while choosing: a whole mesh, or a face.
        bool pickMeshes = true;
        bool painting = false;
        u8 show = Lumps | Softness;
        /// The lump picked in the view: its index in the body, or none.
        u32 lump = ~0u;
        /// *Fold small weights…*, open.
        bool folding = false;
        /// The effect the panel is on: its id in the body, or 0.
        u32 effect = 0;
        /// A click on the body places the picked effect there.
        bool placing = false;
        /// The kick of the body's Jiggle the panel is on: its id, or 0. A click
        /// on the body puts it there while @ref kicking.
        u32 kick = 0;
        bool kicking = false;
        /// The site of the body's Drip picked in the view: its place among
        /// the Drip's sites, or none. A click on the body adds one while
        /// @ref siting.
        u32 site = ~0u;
        bool siting = false;
        /// A click on the body adds a point to the picked Bulge's line.
        bool lining = false;
        /// The ribbon's *Add effect* was pressed: the panel opens its menu.
        bool adding = false;
        /// *Make the lumps real bones* was confirmed: the panel bakes what
        /// needs it, then does it.
        bool toBones = false;
        /// The tool has the actor's clock pinned: left, the scene's has it back.
        bool pinned = false;
        /// The strip's clip (a document clip, or none: the model at rest), its
        /// playhead, and whether it plays.
        u32 clip = ~0u;
        u32 ms = 0;
        f32 carryMs = 0.0f;
        bool playing = false;
        /// The clip's name and the session's clip numbering when it was last
        /// read: a clip deleted or moved numbers them again, and the strip
        /// finds its own by name.
        std::string clipName;
        u32 clipNumbering = 0;
        /// What the last Make, Remake, fold or Remove said.
        edit::ToolMessage status;

        /// Another body picked, or none (0): what named the last one's lump,
        /// effect, kick and site is put down, with the tools that place them.
        void PickBody(u32 id) {
            body = id;
            lump = site = ~0u;
            effect = kick = 0;
            painting = placing = kicking = siting = lining = false;
        }
        /// @p tool of the view, one of the flags above, taken up, and every
        /// other put down: a click means one thing.
        void TakeUp(bool Soft::*tool) {
            choosing = painting = placing = kicking = siting = lining = false;
            this->*tool = true;
        }
        /// Its button or key pressed: taken up, or put down when it was up.
        void Toggle(bool Soft::*tool) {
            const bool up = this->*tool;
            TakeUp(tool);
            this->*tool = !up;
        }
        void TogglePaint() {
            Toggle(&Soft::painting);
        }
        /// Play pressed, on a clip @p length milliseconds long. Played from
        /// its end, a clip played once starts over.
        void TogglePlay(u32 length) {
            if (length == 0)
                return;
            playing = !playing;
            if (playing && ms >= length)
                ms = 0;
        }
    } soft;

    /// The staged copy's own drawn file, when a preview draws other nodes and
    /// meshes than the session's (the Fracture's draft): its parts and node
    /// handles, as `DocumentState::drawn` holds the session's.
    edit::DrawnFile previewDrawn;
};

/// Whether a session editing @p profile is offered @p tool
/// (EDIT_MODE_SC2_PROFILE_PLAN.md P13), as `WorkspaceOffered` is for the
/// workspaces. Under StarCraft II and Heroes: the animation tools, Reduce
/// Bones, the Scene Rescaler and Merger (EDIT_MODE_SC2_SCENE_TOOLS_DESIGN.md),
/// Fracture and Soft Body (S8.5), the Portrait Maker, which frames each
/// game's own portrait, and Extents, whose measure every export takes (the
/// `.m3`'s model, sequence and division bounds). Fit Curves lifts what a
/// StarCraft II or Warcraft III clip plays (SC2_CURVE_LIFT_DESIGN.md §5.10),
/// and is offered there alone.
inline bool WorkshopToolOffered(::whiteout::models::wem::ProfileId profile, WorkshopState::Tool tool) {
    if (!::whiteout::models::wem::IsStarCraft(profile))
        return tool != WorkshopState::Tool::FitCurves || ::whiteout::models::wem::IsWc3(profile);
    switch (tool) {
    case WorkshopState::Tool::AnimTransfer:
    case WorkshopState::Tool::TrackSets:
    case WorkshopState::Tool::PoseStages:
    case WorkshopState::Tool::AnimLayers:
    case WorkshopState::Tool::ReduceKeys:
    case WorkshopState::Tool::ReduceBones:
    case WorkshopState::Tool::SceneRescale:
    case WorkshopState::Tool::SceneMerge:
    case WorkshopState::Tool::Fracture:
    case WorkshopState::Tool::SoftBody:
    case WorkshopState::Tool::Portrait:
    case WorkshopState::Tool::FitCurves:
    case WorkshopState::Tool::Extents:
        return true;
    default:
        return false;
    }
}

} // namespace whiteout::flakes

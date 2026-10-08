#pragma once

// ============================================================================
// One open file (a tab) and everything the host keeps about it.
//
// The scene — actors, camera, clock, render mode — lives in the RenderService
// under `scene`. DocumentState is the host's half: which actor the toolbar
// drives, the sequence table it shows, the layered plays, the camera preset and
// the walk drift. A new per-tab field is one member here; switching tabs moves
// nothing, because each document keeps its own.
// ============================================================================

#include "edit/anim_layers.h"
#include "edit/anim_transfer.h"
#include "edit/edit_session.h"
#include "edit/fracture_settings.h"
#include "edit/key_reduce_tool.h"
#include "edit/merge_plan.h"
#include "render_target.h"
#include "whiteout/flakes/display.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/profile.h>
#include <whiteout/models/wem/rigging/rebind.h>
#include <whiteout/models/wem/rigging/tpose.h>

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::models::wem {
struct BakeRun;
}

namespace whiteout::flakes::renderer {
using SceneId = u32;
}
namespace whiteout::flakes::io {
class IContentProvider;
struct WemDocument;
}

namespace whiteout::flakes {

/// Whether this document has a live `wem::Document` behind it
/// (EDIT_MODE_DESIGN.md §1). Independent of @ref Workspace: a document in Edit
/// mode showing the Preview workspace is still editable, it is just not showing
/// the editor chrome.
enum class ViewerMode : u8 { Preview, Edit };

/// Which rail tab is selected. Only meaningful in `Edit`; later workspaces
/// (modelling, UV mapping, Looks) append here. The rail's order is
/// `kWorkspaces`' (ribbon.cpp), not this one: Mesh sits between Nodes and
/// Materials there.
enum class Workspace : u8 { Preview, Nodes, Materials, Animations, Mesh, Skin, Profiles, Uv, Workshop, Physics, Effects };
inline constexpr u32 kWorkspaceCount = static_cast<u32>(Workspace::Effects) + 1;

/// A workspace's name where one is written down -- the settings file, the MCP
/// server -- and back; nullopt for a name no workspace has.
inline const char* WorkspaceKey(Workspace w) {
    constexpr const char* kKeys[kWorkspaceCount] = {"preview", "nodes",    "materials", "animations",
                                                    "mesh",    "skin",     "profiles",  "uv",
                                                    "workshop", "physics", "effects"};
    return static_cast<u32>(w) < kWorkspaceCount ? kKeys[static_cast<u32>(w)] : "?";
}
inline std::optional<Workspace> WorkspaceFromKey(std::string_view key) {
    for (u32 i = 0; i < kWorkspaceCount; ++i)
        if (key == WorkspaceKey(static_cast<Workspace>(i)))
            return static_cast<Workspace>(i);
    return std::nullopt;
}

/// The Skin workspace's first entry has set the node view to bones in x-ray
/// (EDIT_MODE_SKIN_DESIGN.md §2.2). Per tab, like every other view option, and
/// never set again: the toggles are the user's after that.
/// (Declared beside the other per-document view state in `DocumentState`.)

/// What the Animations workspace last posed the actor at
/// (EDIT_MODE_ANIMATIONS_DESIGN.md §4.1): it poses again only when one of the
/// three moved. A rebuild hands back a new actor, which is what re-poses it.
struct TimelinePose {
    u32 actor = 0;
    u32 clip = ~0u;
    u32 ms = ~0u;
};

/// The moment the Animations workspace's actor has its effects simulated to:
/// the playhead while it plays, and what the paused one was last replayed to,
/// as the Effects stage replays to its held time
/// (EDIT_MODE_EFFECTS_DESIGN.md §3.9), so a scrub shows the particles and the
/// trails that moment has.
struct TimelineEffects {
    u32 actor = 0;
    u32 clip = ~0u;
    u32 ms = ~0u;
    /// The session's generation they were simulated under: a key written
    /// since moves what they ride.
    u32 generation = ~0u;
    /// The playhead and the generation a frame ago: past the budget (§3.11),
    /// a replay waits for both to rest.
    u32 seenMs = ~0u;
    u32 seenGeneration = ~0u;
    /// What the last whole replay cost.
    f32 replayMs = 0.0f;
    /// Waiting, with the effects of the moment it left taken away.
    bool dropped = false;
};

/// One extra play the Animation window layers under the sequence dropdown.
struct AnimTrackInfo {
    i32 sequence = 0;
    /// Every sub-track of the sequence when empty, which is what a plain play does.
    std::optional<i32> subtrack;
    /// The key bone whose subtree the play drives, as World of Warcraft's
    /// per-bone sequences do; the whole model when empty.
    std::optional<i32> rootNode;
    f32 weight = 1.0f;
    f32 speed = 1.0f;
    bool loop = true;
};

struct AnimTrack {
    AnimTrackInfo info;
    /// The playlist handle it was started with. One the playlist already retired
    /// reads back as "not found", and the track restarts — which is what makes a
    /// non-looping track re-armable.
    u32 handle = 0;
};

struct CameraPresetState {
    std::vector<CameraPreset> presets;
    /// The free orbital camera when empty.
    std::optional<i32> active;
    /// The view is a model camera's, so the user cannot orbit it.
    bool locked = false;
    /// A camera to look through once the model lists it: one just made in the
    /// editor, which the drawn model has only after the next rebuild.
    std::string pending;
};

/// The offset the walk cycle has pushed the model and its camera along X.
struct WalkDrift {
    i32 prevSequence = -1;
    f32 accumulated = 0.0f;
};

/// The T-Pose tool inside Reposing (EDIT_MODE_REPOSING_DESIGN.md §6.1): the
/// solver's rules, its twin, its last solve and what it scored. The pose the
/// solve writes is the pending repose, on the document.
struct TPoseTool {
    /// Q1 ships here: arms and legs on, the spine left alone. The canon is
    /// HD's relaxed A (R§2); a strict T is one button away.
    ::whiteout::models::wem::TPoseRules rules;
    /// The pose measured against the twin, or the canon where there is none
    /// (`MeasureTPose`): what the panel lists as still off. Taken by a solve,
    /// and once taken measured again whenever what it read moved (`scoredAt`).
    std::optional<::whiteout::models::wem::TPoseScore> score;
    /// The last solve, for the panel's rows. The turns themselves are in the
    /// document.
    ::whiteout::models::wem::TPoseResult solved;
    /// What @ref solved was solved on. The rows name nodes and describe one
    /// solve, so a journal step or a renumbering drops them
    /// (`EditService::RefreshTPoseTool`).
    struct SolvedAt {
        u64 session = ~0ull;
        u32 steps = ~0u;
        u32 numbering = ~0u;
        bool operator==(const SolvedAt&) const = default;
    };
    SolvedAt solvedAt;
    /// What @ref score was measured on: the pose, the rules and the twin.
    struct ScoredAt {
        u64 session = ~0ull;
        u32 revision = ~0u;
        u32 steps = ~0u;
        ::whiteout::models::wem::TPoseRules rules;
        u32 twin = ~0u;
        bool operator==(const ScoredAt&) const = default;
    };
    ScoredAt scoredAt;
    /// Moved whenever @ref twin does.
    u32 twinSerial = 0;
    /// R§3.0: the HD twin of a DE unit, read at its bind — the bone directions
    /// the solve takes as targets for every role the twin has. Found by key
    /// from the install once per document (`EditService::FindTPoseTwin`), or
    /// picked from disk; the state is the document's, so it goes with it.
    std::optional<::whiteout::models::wem::RigDirections> twin;
    /// What the panel calls it: "hd footman", or the file picked.
    std::string twinName;
    enum class TwinFrom : u8 { None, Install, Picked, Itself };
    TwinFrom twinFrom = TwinFrom::None;
    /// The key the install lookup last ran for, so it runs once.
    std::string twinLookedUpFor;
};

/// What the Nodes workspace's Reposing mode is showing about this document's
/// pending repose (EDIT_MODE_REPOSING_DESIGN.md §3-§6). Viewer state, never
/// saved: the pose ITSELF is the document's (`Model::tPose`).
///
/// Per document, for the reason `DocumentState::edit` is: the rules, the rows
/// and the report all describe ONE model, and a footman's report shown over a
/// paladin is a different model's answer. Held here rather than on the service
/// so that switching tabs switches them together with everything else.
struct ReposeState {
    /// Armed: every gesture writes the pose, and the mesh wears it.
    bool open = false;
    /// Space held while armed: the rest shown for comparison and no gesture
    /// taken. Set every frame by the key, never stored.
    bool comparing = false;
    /// A limb, or a node moved or turned freely, takes its mirror partner along
    /// (§4); a chain and the Body have none. Off until asked for, so a drag
    /// here moves what the same drag moves in Animations.
    bool mirrorDrag = false;
    /// The T-pose design's Q3: whether "Make this the rest pose" also puts the
    /// figure on the grid. A switch beside the report, off.
    bool snapToGrid = false;
    /// D§5.5: fit each vertex to the frames instead of skinning it once.
    /// Off, because it moves the rest mesh itself by up to 4% of the model.
    bool favourAnimations = false;
    /// Q3, §5.3: the clips play as before (off), or take the change and play
    /// the pose too. One choice per press.
    bool takeTheChange = false;
    /// What "Make this the rest pose" would do, shown before it runs: a dry
    /// run, empty while the pose moves nothing (`EditService::RefreshReposeReport`).
    std::optional<::whiteout::models::wem::RebindResult> report;
    /// What the report was run against: the session, its revision and step
    /// serial, and the options that change a re-bind. A mismatch runs it
    /// again; nothing else does.
    struct ReportKey {
        u64 session = ~0ull;
        u32 revision = ~0u;
        u32 steps = ~0u;
        bool grid = false;
        bool favour = false;
        bool carry = false;
        bool operator==(const ReportKey&) const = default;
    };
    ReportKey reportKey;
    /// A dry run is on the task thread: the panel says so in the report's place.
    bool measuring = false;
    /// A gesture is live: it writes the pose every frame and commits at its
    /// end, so no dry run copies it half-way. Set by the Nodes overlay.
    bool gesturing = false;
    /// From a clip (§6.2): the clip and the millisecond the panel points at,
    /// and the nodes the last take left at their rest scale. The pick is of the
    /// buffer's clip numbering at @ref clipNumbering, and dropped when it moves.
    u32 clip = ::whiteout::models::wem::kInvalidIndex;
    u32 clipMs = 0;
    u32 clipNumbering = 0;
    std::vector<u32> clipScaled;
    /// The T-Pose tool's own state.
    TPoseTool tpose;
};

/// The Workshop workspace (merging from other models): its tool, the donor
/// model, the Anim Transfer's settings and equivalence, the Track Sets tool's
/// pick, the Anim Layers' layering and Reduce Keys' last run. The document's,
/// so switching tabs switches them with everything else.
namespace edit {
class FractureWorker;
struct FractureDraft;
} // namespace edit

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
        Fracture
    };
    Tool tool = Tool::AnimTransfer;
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
    std::string status;

    /// Anim Layers (edit/anim_layers.h): the main animation and the layers
    /// over it, and the output's playhead, which the viewport previews. It
    /// plays while the scene does.
    edit::AnimLayering layering;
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
    std::string layersStatus;

    /// Reduce Keys (EDIT_MODE_KEY_OPTIMIZE_DESIGN.md §5.1).
    edit::KeyReduceState reduce;

    /// Scene Rescaler (edit/scene_edits.h): the factor the next press applies,
    /// and whether the viewport shows it first, on a copy.
    f32 rescaleFactor = 1.0f;
    bool rescalePreview = false;
    std::string rescaleStatus;

    /// Scene Merger: the groups merged in this tab, by their helper's name so
    /// a renumbering never loses one, and the one the gizmo is on.
    std::vector<std::string> groups;
    std::string group;
    bool mergeMatchUnits = true;
    edit::TransformTool mergeTool = edit::TransformTool::Move;
    std::string mergeStatus;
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
    std::string portraitStatus;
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
        std::string outcome;
        /// *Show*: 0 the pieces' colours, 1 the model's look.
        u8 show = 0;
        /// The draft's history of settings, 64 deep (§7.2): Ctrl+Z steps it back.
        std::vector<edit::FractureSettings> history;
        std::string status;
    } fracture;

    /// The staged copy's own numbering, when a preview draws other nodes and
    /// meshes than the session's (the Fracture's draft): each node's objectId
    /// and each mesh's geosets, as `nodeObjectId` and `geosetsOfMesh` are the
    /// session's.
    std::vector<u32> previewNodeObjectId;
    std::vector<std::vector<u32>> previewGeosetsOfMesh;
};

struct DocumentState {
    /// The Skin workspace has set the node view to bones in x-ray once
    /// (EDIT_MODE_SKIN_DESIGN.md §2.2); the toggles are the user's after that.
    bool skinViewSet = false;
    std::filesystem::path modelPath;
    /// The actor the sequence dropdown, the team colour and the exports act on.
    u32 focusActor = 0;
    std::vector<SequenceInfo> sequences;
    /// `sequences[i].name`, kept beside them because ImGui combos and the export
    /// recipe take a list of names. Written only with `sequences`.
    std::vector<std::string> sequenceNames;
    std::vector<AnimTrack> tracks;
    /// Global loops the user switched off, by sequence index. Cleared whenever
    /// the sequence table is rebuilt, since the indices then mean nothing.
    std::vector<i32> silencedGlobals;
    CameraPresetState camera;
    WalkDrift walkDrift;
    /// A standalone `.pkb` has no bounds to frame until its sim has run: the
    /// ticks since the load while the reframe is pending.
    std::optional<i32> effectReframeTicks;
    /// The last animation-time sample, so the ticker's parent delta needs no
    /// second clock.
    i32 lastParentTimeMs = 0;
    /// The geosets the viewport menu hid, by geoset id and sorted. A view
    /// option, not an edit: kept here rather than on the actor, which an edit
    /// rebuild replaces, and pushed to whichever actor is the focus.
    std::vector<i32> hiddenGeosets;

    // ---- Edit Mode (EDIT_MODE_DESIGN.md) ----
    ViewerMode mode = ViewerMode::Preview;
    Workspace workspace = Workspace::Preview;
    /// The edit buffer, once this document has been converted. Owning it here
    /// is what makes Edit Mode per tab: one tab can be editing a footman while
    /// the next previews an `.m3`. Held by pointer so a Preview document costs
    /// nothing, and by value-complete type so the implicit destructor works.
    std::unique_ptr<edit::EditSession> edit;
    /// The Nodes and Animations workspaces save this before they stop the
    /// clock, and put it back on the way out (§5).
    bool restorePlaying = false;
    TimelinePose timelinePose;
    TimelineEffects timelineEffects;
    /// The session's generation the actor was last built at: while it stands,
    /// and nothing is pending, the actor's own tracks are the document's.
    u32 builtGeneration = ~0u;
    /// How long the last rebuild from the buffer took, and how long since the
    /// last committed edit. §10's budget is measured, not assumed.
    f32 lastRebuildMs = 0.0f;
    f32 sinceLastEdit = 0.0f;
    /// Cleared once a rebuild ran over budget: the viewer stops rebuilding this
    /// document on its own and the Apply button lights instead.
    bool autoRebuild = true;
    /// The actor on screen's numbering (EDIT_MODE_MESH_DESIGN.md §4.4): per
    /// document mesh, the geoset ids `toMdx` gave it when the actor was built.
    /// What the Mesh workspace's marks, eye and pick filter speak through, so
    /// between an edit and its rebuild they still land on what is drawn.
    std::vector<std::vector<u32>> geosetsOfMesh;
    /// The geoset ids of that numbering that wear no material, which the
    /// editor's no-material colour is laid on (`edit::GeosetsWithoutMaterial`).
    std::vector<u32> geosetsWithoutMaterial;
    /// And the ones the model's first Stand starts with alpha 0 — a decay
    /// gore lying round the feet — which Reposing hides while armed
    /// (EDIT_MODE_REPOSING_DESIGN.md Q7; `edit::GeosetsUnseenAtStand`). Read
    /// at a rebuild and on arming, never per frame; `hiddenGeosets` is not
    /// written.
    std::vector<i32> unseenAtStand;
    /// The same map's other half (EDIT_MODE_SKIN_DESIGN.md §12.4): per geoset
    /// id, the WEM vertex of each of its vertices, in the geoset's own order.
    /// It is what turns a document vertex into an overlay element (§4.3), and
    /// it costs a render view per mesh — so it is filled only while the Skin
    /// workspace is up, at Enter and at each rebuild, and dropped on the way
    /// out.
    std::vector<std::vector<u32>> geosetVertices;
    /// The element levels' map (EDIT_MODE_MODELLING_DESIGN.md §4.2): per
    /// geoset id, `wem::DrawnElements` -- each drawn vertex's WEM vertex and
    /// each drawn triangle's face. Filled while the Mesh workspace is at an
    /// element level, at entry and at each rebuild; `geosetElementsSerial`
    /// moves every time it is.
    std::vector<::whiteout::models::wem::DrawnElements> geosetElements;
    u32 geosetElementsSerial = 0;
    /// What the map above was made from (§6.1): the session's mesh numbering
    /// and each mesh's topology counter then. A view keyed otherwise is not
    /// the actor's, and nothing is published or live-written through it until
    /// the rebuild lands.
    u32 geosetElementsMeshNumbering = ~0u;
    std::vector<u32> geosetElementsTopology;
    /// Moved by every rebuild of the actor: what a cache of the actor's own
    /// numbering (Skin's element map, EDIT_MODE_MODELLING_DESIGN.md §7.2) is
    /// keyed on.
    u32 rebuildSerial = 0;
    /// The session's `RebuildSerial()` the actor was last built at: a request
    /// past it rebuilds at once when this document is active, whatever
    /// auto-rebuild says (§6.4).
    u32 builtRequest = 0;
    /// The LODs section's Preview level (EDIT_MODE_MODELLING_DESIGN.md §8.3):
    /// 1-3 rebuilds the actor from a copy with the ladder made and pins it to
    /// that level; 0 draws the document. View state, never journalled.
    u32 lodPreview = 0;
    /// And the map's node half (`MdxExportMap::nodeObjectId`): per document
    /// node, the `objectId` the export gave it. A renderer hierarchy index is a
    /// node's place in the bones-then-helpers order, NOT its objectId, so a
    /// document node reaches the renderer through this and the adapter's
    /// `ObjectIdToNodeIndex`. Filled and dropped with `geosetVertices`.
    std::vector<u32> nodeObjectId;
    /// The session's node `Numbering()` when the map above was made: after an
    /// undone removal the document's indices are not the map's (§11.6).
    u32 nodeObjectIdNumbering = 0;
    /// What the actor was last built with for Written as ▸ Classic (§12.6): a
    /// toggle, or leaving the workspace with it on, rebuilds when it differs.
    std::optional<::whiteout::models::wem::ProfileId> builtSkinAs;
    /// Whether the actor was last built with its pose stages baked
    /// (`WemMdxOptions::bakeStages`): a workspace that wants the other rebuilds.
    bool builtStagesBaked = false;
    /// Reposing's own state, reached through `EditService::Repose()`.
    ReposeState repose;
    WorkshopState workshop;

    /// The interchange document this tab was opened from and the profile it was
    /// picked at, kept because §1.1's predicate asks the document rather than
    /// the adapter — a `.wem` of an `.m3` opened as Warcraft III is drawn
    /// through an `MdxModelAdapter` too. Null for a native model. The profile
    /// may be `Generic`, which is drawn as `edit::DrawnProfile` says.
    std::shared_ptr<io::WemDocument> interchangeDocument;
    ::whiteout::models::wem::ProfileId interchangeProfile =
        ::whiteout::models::wem::ProfileId::Count;
};

struct Document {
    renderer::SceneId scene = 0;
    /// The tab label: the file's stem.
    std::string title;
    DocumentState state;
    /// What `scene` reads through, kept so whatever resolves a path the way the
    /// model does — the Materials workspace's texture pane, its preview cells —
    /// can hold the same provider rather than the scene's raw pointer to it.
    std::shared_ptr<io::IContentProvider> provider;
};

} // namespace whiteout::flakes

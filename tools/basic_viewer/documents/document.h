#pragma once

// ============================================================================
// One open file (a tab) and everything the host keeps about it.
//
// The scene — actors, camera, clock, render mode — lives in the RenderService
// under `scene`. DocumentState is the host's half: which actor the toolbar
// drives, the sequence table it shows, the layered plays, the camera preset and
// the walk drift. A new per-tab field is one member here; switching tabs moves
// nothing, because each document keeps its own. A FEATURE's state -- more than
// a field or two -- is a struct in a header of its own that this one points
// at, as `repose` and `workshop` are (COMPILE_TIME_PLAN.md).
// ============================================================================

#include "whiteout/flakes/display.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/profile.h>

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::models::wem {
struct BakeRun;
struct DrawnElements; // converters.h
} // namespace whiteout::models::wem

namespace whiteout::flakes::renderer {
using SceneId = u32;
}
namespace whiteout::flakes::io {
class IContentProvider;
struct WemDocument;
}

namespace whiteout::flakes {

namespace edit {
class EditSession; // edit/edit_session.h
}
struct ReposeState;   // documents/repose_state.h
struct WorkshopState; // documents/workshop_state.h

/// Whether this document has a live `wem::Document` behind it
/// (EDIT_MODE_DESIGN.md §1). Independent of @ref Workspace: a document in Edit
/// mode showing the Preview workspace is still editable, it is just not showing
/// the editor chrome.
enum class ViewerMode : u8 { Preview, Edit };

/// Which rail tab is selected. Only meaningful in `Edit`; later workspaces
/// (modelling, UV mapping, Looks) append here. The rail's order is
/// `kWorkspaces`' (ribbon.cpp), not this one: Mesh sits between Nodes and
/// Materials there.
enum class Workspace : u8 {
    Preview,
    Nodes,
    Materials,
    Animations,
    Mesh,
    Skin,
    Profiles,
    Uv,
    Workshop,
    Physics,
    Effects,
    Normals,
};
inline constexpr u32 kWorkspaceCount = static_cast<u32>(Workspace::Normals) + 1;

/// A workspace's name where one is written down -- the settings file, the MCP
/// server -- and back; nullopt for a name no workspace has.
inline const char* WorkspaceKey(Workspace w) {
    constexpr const char* kKeys[kWorkspaceCount] = {"preview", "nodes",    "materials", "animations",
                                                    "mesh",    "skin",     "profiles",  "uv",
                                                    "workshop", "physics", "effects",   "normals"};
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

struct DocumentState {
    // Out of line (document.cpp): the session and the two feature states below
    // are named here and defined in their own headers, so that holding a
    // document does not include the Workshop and Reposing with it.
    DocumentState();
    DocumentState(DocumentState&&) noexcept;
    DocumentState& operator=(DocumentState&&) noexcept;
    ~DocumentState();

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
    /// The Normals workspace's Clay view (EDIT_MODE_NORMALS_DESIGN.md §6.3): the
    /// actor is built with its normal and ORM maps left out while it is on, and
    /// rebuilt when what it was built with differs.
    bool clay = true;
    bool builtClay = false;
    /// Whether the actor was last built with its pose stages baked
    /// (`WemMdxOptions::bakeStages`): a workspace that wants the other rebuilds.
    bool builtStagesBaked = false;
    /// Reposing's own state, reached through `EditService::Repose()`.
    std::unique_ptr<ReposeState> repose;
    std::unique_ptr<WorkshopState> workshop;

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

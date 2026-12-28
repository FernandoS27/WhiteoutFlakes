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

#include "documents/workspace.h"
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
struct ReferenceSetup;
} // namespace whiteout::models::wem

namespace whiteout::flakes::renderer {
class RenderService;
using SceneId = u32;
}
namespace whiteout::flakes::io {
class IContentProvider;
struct ReplaceableScene;
struct WemDocument;
}

namespace whiteout::flakes {

namespace edit {
class EditSession; // edit/edit_session.h
class DrawnFile;   // edit/drawn_file.h
}
struct D2rWardrobeState; // documents/d2r_wardrobe_state.h
struct D3WardrobeState; // documents/d3_wardrobe_state.h
struct D4WardrobeState; // documents/d4_wardrobe_state.h
struct WowWardrobeState; // documents/wow_wardrobe_state.h
struct ReposeState;   // documents/repose_state.h
struct WorkshopState; // documents/workshop_state.h
struct WardrobeView;  // documents/wardrobe_state.h

/// Whether this document has a live `wem::Document` behind it
/// (EDIT_MODE_DESIGN.md §1). Independent of @ref Workspace
/// (documents/workspace.h): a document in Edit mode showing the Preview
/// workspace is still editable, it is just not showing the editor chrome.
enum class ViewerMode : u8 { Preview, Edit };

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
    /// The geosets the Mesh wheel froze -- drawn dim, never picked in the view
    /// -- and the ones it shows see-through, drawn as ghosts. The same kind of
    /// option as `hiddenGeosets`, kept and followed beside it.
    std::vector<i32> frozenGeosets;
    std::vector<i32> seeThroughGeosets;
    /// Preview's wardrobe as the user left it in this tab.
    std::unique_ptr<WardrobeView> wardrobe;
    /// What a Diablo II Resurrected character in this tab wears.
    std::unique_ptr<D2rWardrobeState> d2rWardrobe;
    /// What a Diablo III character in this tab wears.
    std::unique_ptr<D3WardrobeState> d3Wardrobe;
    /// What a Diablo IV player, mount or NPC in this tab wears.
    std::unique_ptr<D4WardrobeState> d4Wardrobe;
    /// What a World of Warcraft character in this tab looks like and wears.
    std::unique_ptr<WowWardrobeState> wowWardrobe;
    /// The reference planes of a tab with no edit session, whose document holds
    /// them otherwise (`ReferenceImages::Setup`): the opened `.wem`'s, or those
    /// laid round a game's file, which a session and a saved `.wem` take over.
    std::unique_ptr<::whiteout::models::wem::ReferenceSetup> references;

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
    /// The file the actor on screen was built from (EDIT_MODE_SC2_PROFILE_PLAN.md
    /// S2): its numbering of the document's meshes, nodes, vertices and
    /// elements, which the marks, the pose feed and the live writes speak
    /// through, so between an edit and its rebuild they still land on what is
    /// drawn. Never null.
    std::unique_ptr<edit::DrawnFile> drawn;
    /// The geoset ids of that numbering that wear no material, which the
    /// editor's no-material colour is laid on (`edit::GeosetsWithoutMaterial`).
    std::vector<u32> geosetsWithoutMaterial;
    /// And the ones the model's first Stand starts with alpha 0 — a decay
    /// gore lying round the feet — which Reposing hides while armed
    /// (EDIT_MODE_REPOSING_DESIGN.md Q7; `edit::GeosetsUnseenAtStand`). Read
    /// at a rebuild and on arming, never per frame; `hiddenGeosets` is not
    /// written.
    std::vector<i32> unseenAtStand;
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
    /// What the actor was last built with for Written as ▸ Classic (§12.6): a
    /// toggle, or leaving the workspace with it on, rebuilds when it differs.
    std::optional<::whiteout::models::wem::ProfileId> builtSkinAs;
    /// The Normals workspace's Clay view (EDIT_MODE_NORMALS_DESIGN.md §6.3): the
    /// actor is built with its normal and ORM maps left out while it is on
    /// without Normal Maps, and rebuilt when what it was built with differs.
    bool clay = true;
    bool builtClay = false;
    /// Whether the actor was last built with its pose stages baked
    /// (`WemMdxOptions::bakeStages`): a workspace that wants the other rebuilds.
    bool builtStagesBaked = false;
    /// The second UV set the actor was last built with
    /// (`WemMdxOptions::secondUvSet`): what its second stream carries.
    std::optional<u32> builtSecondUvSet;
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
    /// The game a `.m3` out of a storage belongs to: `Sc2` or `Heroes`, by the
    /// install it was read from (EDIT_MODE_SC2_PROFILE_PLAN.md P8). `Count` for
    /// a loose file, which goes by its version.
    ::whiteout::models::wem::ProfileId sourceGame = ::whiteout::models::wem::ProfileId::Count;

    /// The profile the tab is shown as: its session's while it has one, else
    /// the one an interchange file was opened at. `Count` for a native file
    /// outside Edit Mode, which is shown as its own format.
    ::whiteout::models::wem::ProfileId ShownProfile() const;
};

/// Whether @p state's model is drawn as Warcraft III draws one: by the profile
/// it is shown as, or by its format for a native file.
bool ShownAsWc3(const DocumentState& state);

/// How @p service shows the replaceable textures of @p state's model, the one on
/// screen: what an export or a texture list asks about them with.
io::ReplaceableScene ReplaceablesShown(renderer::RenderService& service, const DocumentState& state);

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

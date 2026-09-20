#pragma once

// ============================================================================
// Entering and leaving Edit Mode, and the policy that decides when the actor on
// screen catches up with the buffer (EDIT_MODE_DESIGN.md §2, §5, §10).
//
// This is the only part of the editor that touches the renderer, and it touches
// it through the paths that already existed: `io::ExportModelToWem` on the way
// in, `ModelLoader::SpawnWemDocument` on the way back. No new renderer IR, no
// per-node write-back into `mdx::Model`, and no index map between a document
// node and a renderer bone.
//
// §1.1's predicate lives next door in edit_scope.h, so the Edit button, its
// tooltip and the entry all read one function and a device-free test can reach
// it without linking this one.
// ============================================================================

#include "documents/document.h"
#include "edit/edit_scope.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/profile.h>

#include <string>

namespace whiteout::flakes::renderer {
class RenderService;
namespace model {
struct Actor;
}
} // namespace whiteout::flakes::renderer

namespace whiteout::flakes {

class DocumentLoader;
class DocumentManager;
class PlaybackController;

class EditService {
public:
    EditService(renderer::RenderService& service, DocumentManager& documents,
                PlaybackController& playback, DocumentLoader& loader);

    // ---- The gate (§1.1) ----
    /// Why the active document cannot be edited, or @ref EditRefusal::None.
    /// @p profile, when given, receives what the entry would use.
    edit::EditRefusal Refusal(::whiteout::models::wem::ProfileId* profile = nullptr) const;
    bool CanEdit() const {
        return Refusal() == edit::EditRefusal::None;
    }

    /// The active document's buffer, or null while it is in Preview mode.
    edit::EditSession* Session();
    const edit::EditSession* Session() const;
    /// What the entry, or the last command since, reported, for the ribbon's
    /// status line.
    const std::string& Status() const {
        return status_;
    }

    // ---- Entering and leaving (§2, §2.1) ----
    /// Convert the active document to a `wem::Document`, open the buffer and
    /// respawn the actor from it. False leaves the document in Preview and says
    /// why in @ref Status.
    bool Enter();
    /// File ▸ Close Editor: discard the buffer and reload the file from disk.
    /// Destructive, so the caller confirms first when the journal is non-empty.
    void CloseEditor();

    // ---- The workspaces (§5) ----
    void SetWorkspace(Workspace workspace);
    Workspace ActiveWorkspace() const;

    // ---- The Animations workspace's timeline (EDIT_MODE_ANIMATIONS_DESIGN.md §4) ----
    /// Put @p clip on the timeline with the playhead at 0. An animation also
    /// becomes the document's active sequence, so Preview plays what was being
    /// edited (§2.2).
    void SetTimelineClip(u32 clip);
    /// Move the playhead to @p ms, clamped to the clip. A seek stops playback
    /// first: it is a pose, not a jump inside a running play (§4.5).
    void SeekTimeline(u32 ms);
    /// Whether the timeline's animation is playing (§4.5).
    bool TimelinePlaying() const;
    /// Play from the playhead: the buffer is synced first, the global loops are
    /// released to the scene clock, and the playhead follows the play. Stop
    /// leaves the playhead where the play had reached.
    void PlayTimeline();
    void StopTimeline();
    /// Which profile's FILE the Skin workspace is showing (§12.6): the session's
    /// own, unless Weights ▸ Written as says Classic in a Reforged session.
    /// Absent everywhere else, which means "the profile's own".
    std::optional<::whiteout::models::wem::ProfileId> SkinAs(const DocumentState& state) const;

    /// The moment the markers, the gizmo and Set Key read the document at
    /// (§4.1): the timeline's animation at the playhead, or — on a global
    /// loop's timeline — the animation the actor was left on; and the global
    /// clock the ticker reads, pinned or the scene's.
    edit::PoseTime PlayheadTime() const;

    // ---- Keeping the picture honest (§10) ----
    /// Rebuild the actor from the buffer now. What the Apply button calls.
    bool Apply();
    /// A rebuild before something that must not see a stale picture: pressing
    /// Play, saving, exporting.
    void SyncIfStale();

    // ---- Extents (extent_edits.h) ----
    /// Tools ▸ Recompute Extents: measure every bound the model states again,
    /// journalled as one edit, and say what came of it in @ref Status. False
    /// when nothing moved, or there is no buffer.
    bool RecomputeExtents();
    /// What every write of the buffer calls first — Save As and each export:
    /// the extents recomputed, then the actor rebuilt if that or an earlier edit
    /// left it behind, since the exports that convert read the actor.
    void PrepareExport();
    /// One frame of the auto-rebuild timer, and the rest-pose flag the Nodes
    /// workspace holds the actor at. Called outside the ImGui frame — it can
    /// destroy and respawn the actor the frame would otherwise be reading.
    void Tick(f32 dt);

private:
    /// SetWorkspace's two halves, in this order: leaving Nodes may restart the
    /// transport that entering Animations then records and pauses again.
    void LeaveWorkspace(DocumentState& state, Workspace workspace);
    void EnterWorkspace(Document& doc, Workspace workspace);
    /// Entering Skin: the selection sized to the meshes, a primary bone if
    /// there is none, and the on-screen map's vertex half
    /// (EDIT_MODE_SKIN_DESIGN.md §3.1, §12.4).
    void EnterSkin(DocumentState& state);
    /// Which clip the timeline shows on entering (§2.2): the one it showed,
    /// unless the active sequence moved since; then the active sequence's clip,
    /// the first animation, or the first global loop.
    void ResolveTimelineClip(DocumentState& state);
    /// The Animations workspace's share of `Tick`: the Loop setting, the global
    /// clock, and the pose at the playhead or the playhead following the play.
    void TickTimeline(DocumentState& state, renderer::model::Actor& actor);
    /// Pose @p actor at the playhead the way the Frames export scrubs (§4.1).
    void PoseAtPlayhead(DocumentState& state, renderer::model::Actor& actor);
    /// The Skin workspace's pose strip, asserted per frame as the timeline is
    /// (EDIT_MODE_SKIN_DESIGN.md §11.1).
    void TickSkinPose(DocumentState& state, renderer::model::Actor& actor);
    /// The renderer sequence the timeline's clip plays as, through the export's
    /// own map; -1 for a global loop or no clip.
    i32 TimelineSequence(const DocumentState& state) const;
    bool RebuildActor(Document& doc);
    /// The render mode the active document's scene is in — §2's tie-break
    /// between the two Warcraft III profiles.
    bool IsHd() const;

    renderer::RenderService& service_;
    DocumentManager& documents_;
    PlaybackController& playback_;
    DocumentLoader& loader_;
    std::string status_;
};

} // namespace whiteout::flakes

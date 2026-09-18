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
}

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
    /// What the entry (or the last one) reported, for the ribbon's status line.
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

    // ---- Keeping the picture honest (§10) ----
    /// Rebuild the actor from the buffer now. What the Apply button calls.
    bool Apply();
    /// A rebuild before something that must not see a stale picture: pressing
    /// Play, saving, exporting.
    void SyncIfStale();
    /// One frame of the auto-rebuild timer, and the rest-pose flag the Nodes
    /// workspace holds the actor at. Called outside the ImGui frame — it can
    /// destroy and respawn the actor the frame would otherwise be reading.
    void Tick(f32 dt);

private:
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

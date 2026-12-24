#pragma once

// ============================================================================
// Playback of the active document: the transport, the sequence the dropdown
// picks, the plays layered under it, the model's global loops, camera presets,
// walk drift and the deferred framing of a standalone effect.
//
// Everything sits on the focus actor's ClipPlaylist — the renderer's own
// layering surface, the one `ActorView::Play` exposes to an embedder — and on
// the document's scene clock, which every profile's animation, particles,
// ribbons and corn-fx advance on. Nothing here is per-format.
// ============================================================================

#include "documents/document.h"
#include "whiteout/flakes/types.h"

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::renderer {
class RenderService;
namespace model {
struct Actor;
}
} // namespace whiteout::flakes::renderer

namespace whiteout::flakes {

class DocumentManager;

class PlaybackController {
public:
    PlaybackController(renderer::RenderService& service, DocumentManager& documents);

    renderer::model::Actor* FocusActor() const;

    // ---- Transport ----
    bool IsPaused() const;
    void SetPaused(bool paused);
    /// Back to frame zero and playing, whatever the transport was.
    void RestartPlayback();

    // ---- Sequences ----
    const std::vector<SequenceInfo>& Sequences() const;
    const std::vector<std::string>& SequenceNames() const;
    /// The focus actor's active sequence, 0 when there is none.
    i32 ActiveSequence() const;
    /// Play sequence @p index on the focus actor. Switching clears the splats a
    /// death left, unless the new sequence is one that finishes a death.
    void SelectSequence(i32 index);
    /// Re-read @p hero's sequence table into @p state. @p resetSelection when the
    /// indices changed meaning (a fresh model, a detach that renumbered) — the
    /// tracks and silenced loops go with the selection. An attach only appends,
    /// so those survive it; the playlist does not (a Bind rebuilt it).
    void RefreshSequences(DocumentState& state, renderer::model::Actor* hero, bool resetSelection);

    // ---- Layered plays ----
    const std::vector<AnimTrack>& Tracks() const;
    /// A track on the sequence the dropdown shows. False without an animated
    /// focus actor.
    bool AddTrack();
    /// Weight, speed and loop retune the live play; a new sequence or sub-track
    /// restarts it.
    void SetTrack(usize index, const AnimTrackInfo& info);
    void RemoveTrack(usize index);
    /// Re-play every track after something rebuilt the playlist, which leaves
    /// each handle naming nothing.
    void ReassertTracks();
    /// A key bone a track can play on: a `.m2` bone with a key-bone id.
    struct KeyBone {
        i32 bone = 0;
        i32 keyId = 0;
    };
    /// The focus model's key bones; empty for every format without them.
    std::vector<KeyBone> KeyBones() const;

    // ---- Global loops ----
    struct GlobalLoop {
        i32 sequence = 0;
        std::string name;
        bool enabled = true;
    };
    std::vector<GlobalLoop> GlobalLoops() const;
    void SetGlobalLoopEnabled(i32 sequence, bool on);

    // ---- Camera presets ----
    const std::vector<CameraPreset>& CameraPresets() const;
    std::optional<i32> ActiveCameraPreset() const;
    bool CameraLocked() const;
    /// A model camera, or the free orbital camera when empty or out of range.
    void ActivateCameraPreset(std::optional<i32> index);
    /// Look through the model camera named @p name: now if the model lists it,
    /// otherwise once a rebuild does.
    void StickToCamera(std::string name);
    /// Re-read the active document's presets from @p hero, which the editor just
    /// rebuilt (EDIT_MODE_DESIGN.md §10). The camera the view looks through is
    /// found again by name and re-applied, so an edit to it shows; one the edit
    /// removed hands the view back to the free camera.
    void RefreshCameraPresets(renderer::model::Actor* hero);
    /// Keep an animated preset tracking the sequence.
    void UpdateCameraPresetAnimator();
    /// A host poses the camera the view looks through this frame (Animations'
    /// Auto Animate Camera, from the document): the animator's next step keeps
    /// to its lens, and takes the hold away.
    void SetCameraPoseHeld(bool held) {
        cameraPoseHeld_ = held;
    }
    /// The model camera named @p name, in render space: where it rests, and
    /// where its animation has it now. Empty when the drawn model lists none
    /// by that name (a camera made since the last rebuild).
    struct CameraSample {
        Vector3f restEye{0, 0, 0};
        Vector3f restTarget{0, 0, 0};
        Vector3f eye{0, 0, 0};
        Vector3f target{0, 0, 0};
        f32 roll = 0.0f;
    };
    std::optional<CameraSample> SampleCamera(std::string_view name) const;
    /// Frame the free camera on the focus model, from where it looks now:
    /// Preview's Frame, which has no selection to frame, and Frame All. With
    /// @p keepView false, from the three-quarter view a model opens with:
    /// Reset View.
    void FrameFocusActor(bool keepView = true);

    // ---- Host policy ----
    bool LoopNonLooping() const {
        return loopNonLooping_;
    }
    /// Freshly loaded actors play non-looping sequences on repeat when on.
    void SetLoopNonLooping(bool on);

    // ---- Load ----
    /// Sequences, framing, presets, walk drift and hidden geosets for a model
    /// just spawned into @p state's scene.
    void OnModelLoaded(DocumentState& state, renderer::model::Actor* hero,
                       const std::filesystem::path& path);
    /// @p hero took the active document's focus actor's place under its handle:
    /// the same model in another shape (a Diablo IV outfit), its playback carried
    /// over by the loader. The camera and the walk drift stay. A sequence, a
    /// track and a silenced loop are found again by name, and the hidden, frozen
    /// and see-through geosets go by @p geosets: each old geoset's number in the
    /// new model, or -1.
    void OnModelRestyled(renderer::model::Actor* hero, std::span<const i32> geosets);
    /// The same for a standalone effect: a placeholder sequence, a provisional
    /// camera and a deferred reframe once its particle cloud has developed.
    void OnEffectLoaded(DocumentState& state, renderer::model::Actor* hero);

    // ---- Frame stages ----
    /// Push the model along the camera's X on a walk sequence (orbital camera
    /// only), and take the push back off when the sequence changes.
    void AdvanceWalkDrift(f32 dt);
    /// The parent-clock step for the ticker, from the scene's animation time.
    f32 ParentClockStep();
    /// Reframe a freshly loaded `.pkb` once its particles exist.
    void AdvanceEffectReframe();
    /// The document's hidden and see-through geosets onto its focus actor,
    /// which an edit rebuild may have replaced since the last frame.
    void PublishHiddenGeosets();

private:
    DocumentState& State();
    const DocumentState& State() const;
    void PublishGlobalLoops();
    /// Looking through a `CAM_` camera, switch to the one paired with
    /// @p sequence, as a Warcraft III 3.0 cinematic plays its shots.
    void FollowShotCamera(i32 sequence);

    renderer::RenderService& service_;
    DocumentManager& documents_;
    bool loopNonLooping_ = true;
    bool cameraPoseHeld_ = false;
};

} // namespace whiteout::flakes

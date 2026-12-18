#pragma once

// ============================================================================
// Facial animation on the focus actor (FACE_PLAYER_DESIGN.md §8): the face rig
// its model names, the lines made for that rig, and one of them playing with
// its voice.
//
// Abstract so a build without FrostFace has nothing to link: MakeFacePreview
// returns null there.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace whiteout::flakes::face {
struct FaceRigFile;
}
namespace whiteout::flakes::io {
class LoadTaskRunner;
}
namespace whiteout::flakes::renderer {
class RenderService;
}

namespace whiteout::flakes {

class DocumentManager;
class PlaybackController;
class Sc2AnimationFiles;

class FacePreview {
public:
    virtual ~FacePreview() = default;

    enum class Stage : u8 {
        /// No focus actor, or its model names no face rig.
        None,
        /// The rig waits for the storage's lines to be found.
        Indexing,
        /// A rig is bound; LineLabels() lists what it plays.
        Ready,
        /// The model names a rig that did not open, or lacks bones it needs.
        Failed,
    };
    struct Status {
        Stage stage = Stage::None;
        /// The rig file, as read.
        std::string rig;
        /// Why, for Failed; for Ready, the bones the model lacks.
        std::string detail;
        /// The storage's lines are still being found; the rig's own are listed.
        bool indexing = false;
        f32 fraction = 0.0f;
        bool fractionKnown = false;
    };
    virtual Status Current() const = 0;

    virtual const std::vector<std::string>& LineLabels() const = 0;
    virtual i32 Selected() const = 0;
    virtual void Select(i32 line) = 0;
    /// Play the selected line, replacing what plays. False, with the reason in
    /// LastError(), when its set or line does not open.
    virtual bool Play() = 0;
    virtual void Stop() = 0;
    virtual bool Playing() const = 0;
    virtual const std::string& LastError() const = 0;

    virtual bool Muted() const = 0;
    virtual void SetMuted(bool muted) = 0;
    /// Warcraft III's rigs start the voice with the line, and its lines were
    /// authored with the voice at 0 (decision 1). False where the two agree.
    virtual bool HasAuthoredSync() const = 0;
    virtual bool AuthoredSync() const = 0;
    /// Taken by the next line played.
    virtual void SetAuthoredSync(bool on) = 0;

    /// A WFD document from disk, in place of the model's own rig, until the
    /// focus actor changes. False, with LastError(), when it has no rig.
    virtual bool OpenWfd(const std::filesystem::path& path) = 0;
    /// The focus actor has named bones a WFD can bind to, face rig or not.
    virtual bool CanOpenWfd() const = 0;
    /// The rig bound to the focus actor; null for none.
    virtual std::shared_ptr<const face::FaceRigFile> BoundRig() const = 0;

    /// Once a frame, before the engine's tick, with the real step.
    virtual void Tick(f32 dt) = 0;
};

/// Null without FrostFace. @p sc2 may be null (no `.m3` support).
std::unique_ptr<FacePreview> MakeFacePreview(renderer::RenderService& service, io::LoadTaskRunner& tasks,
                                             DocumentManager& documents, PlaybackController& playback,
                                             Sc2AnimationFiles* sc2);

} // namespace whiteout::flakes

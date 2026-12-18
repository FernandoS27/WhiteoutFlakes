#pragma once

// ============================================================================
// One actor's face (FACE_PLAYER_DESIGN.md §5, §7): FrostFace's player, the
// clock that times it by its voice, and what it writes into the model.
//
// The model is reached through IFaceTarget, so a host that holds the public
// ActorView (ActorViewTarget) and one that holds the renderer's own actor both
// drive it.
// ============================================================================

#include "face/face_library.h"

#include "whiteout/flakes/actor_view.h"
#include "whiteout/flakes/face_pose.h"
#include "whiteout/flakes/types.h"

#include <memory>
#include <string_view>
#include <vector>

namespace frostface::wfd {
class FacePlayer;
struct BoneFrame;
struct LayerFrame;
} // namespace frostface::wfd

namespace whiteout::flakes::renderer {
class IVoice;
}

namespace whiteout::flakes::face {

/// Whether a model's animation @p sequence is the one a face names: case
/// ignored, and the terminator a `.m3` keeps in its names with it.
bool SameSequenceName(std::string_view sequence, std::string_view name);

/// The model a face plays on.
class IFaceTarget {
public:
    virtual ~IFaceTarget() = default;
    /// The first node of that name, exactly, or -1.
    virtual i32 FindNode(std::string_view name) const = 0;
    /// The model's animation of that name, case ignored, or -1.
    virtual i32 FindSequence(std::string_view name) const = 0;
    /// A layer: @p sequence looping at @p weight from now on. 0 when it cannot.
    virtual u32 Play(i32 sequence, f32 weight) = 0;
    virtual void Retune(u32 play, f32 weight) = 0;
    /// @p fade: with the sequence's own blend out, else at once.
    virtual void Stop(u32 play, bool fade) = 0;
    virtual void SetPose(const FacePose& pose) = 0;
    virtual void ClearPose() = 0;
};

/// An IFaceTarget over the public API.
class ActorViewTarget final : public IFaceTarget {
public:
    explicit ActorViewTarget(ActorView view) : view_(view) {}
    i32 FindNode(std::string_view name) const override;
    i32 FindSequence(std::string_view name) const override;
    u32 Play(i32 sequence, f32 weight) override;
    void Retune(u32 play, f32 weight) override;
    void Stop(u32 play, bool fade) override;
    void SetPose(const FacePose& pose) override;
    void ClearPose() override;

private:
    ActorView view_;
};

/// A face on one actor: kept for as long as the actor shows that rig, so
/// Warcraft III's held values carry from line to line (WFD §3.7).
class FaceActor {
public:
    FaceActor();
    ~FaceActor();
    FaceActor(const FaceActor&) = delete;
    FaceActor& operator=(const FaceActor&) = delete;

    /// Bind @p rig to @p target's nodes. False when the rig needs every bone
    /// (Warcraft III's `allBones`) and the model lacks one: no face plays.
    bool Bind(std::shared_ptr<const FaceRigFile> rig, const IFaceTarget& target);
    const FaceRigFile* Rig() const {
        return rig_.get();
    }
    /// The rig's bones the model does not have, by name.
    const std::vector<std::string>& MissingBones() const {
        return missing_;
    }

    /// Play @p line, replacing what plays (decision 9). @p set is the document
    /// it is in, null for the rig's own; @p voice may be null, and the clock
    /// then runs on real time. @p authoredSync plays the rig's authored sync.
    /// False when no such line is found.
    bool Play(const FaceLine& line, std::shared_ptr<const frostface::wfd::Document> set,
              std::unique_ptr<renderer::IVoice> voice, bool authoredSync, IFaceTarget& target);
    /// Stop at once in Warcraft III, with the fade out in StarCraft II.
    void Stop();
    bool Playing() const {
        return playing_;
    }
    /// The line playing, or the last one played.
    const FaceLine& Line() const {
        return line_;
    }

    /// One frame: @p dt in real seconds. While @p paused the face and the voice
    /// hold. At a @p speed other than 1 the face runs on the scaled time and the
    /// voice is muted (decision 5).
    void Tick(f32 dt, bool paused, f32 speed, IFaceTarget& target);
    /// Silence the voice. It still times the face; kept from line to line.
    void SetMuted(bool muted);
    bool Muted() const {
        return muted_;
    }

    /// The line's clock, in seconds of line time, and where it ends.
    f32 Time() const {
        return time_;
    }
    f32 Start() const;
    f32 End() const;

    /// Take the face off the model: the pose, the layers, the voice.
    void Clear(IFaceTarget& target);
    /// The model is gone, and its pose and layers with it: drop the line and
    /// its voice without touching it.
    void Release();

private:
    void WritePose(IFaceTarget& target);
    void DriveLayers(IFaceTarget& target, bool ended);
    void ApplyMute();

    std::shared_ptr<const FaceRigFile> rig_;
    std::unique_ptr<frostface::wfd::FacePlayer> player_;
    std::unique_ptr<frostface::wfd::FacePlayer> authoredPlayer_;
    frostface::wfd::FacePlayer* active_ = nullptr;
    std::shared_ptr<const frostface::wfd::Document> set_;
    std::unique_ptr<renderer::IVoice> voice_;
    FaceLine line_;

    std::vector<i32> nodeOf_;
    std::vector<i32> sequenceOf_;
    std::vector<u32> plays_;
    std::vector<std::string> missing_;
    std::vector<frostface::wfd::BoneFrame> bones_;
    std::vector<frostface::wfd::LayerFrame> layers_;
    FacePose pose_;

    f32 time_ = 0.0f;
    bool playing_ = false;
    bool voiceStarted_ = false;
    bool followVoice_ = true;
    bool voicePaused_ = false;
    bool muted_ = false;
};

} // namespace whiteout::flakes::face

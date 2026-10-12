#pragma once

// ============================================================================
// The soft bodies of a model as the tool shows them at one time of a clip
// (EDIT_MODE_SOFTBODY_DESIGN.md §10, *At the playhead*): every body stepped,
// its lumps' departures laid end to end as `wem::SoftDeformer::palette` takes
// them. A stack with no memory is a function of the pose and the time, so this
// answers within the frame, and a scrub shows what a play shows.
//
// What swings has memory. A body with a Jiggle is solved over the whole of the
// clip shown, by the steps a bake of it takes, and read at the playhead: the
// view is then what the bake writes. The tool has that found on a worker
// (`SwingAside`), on a copy of the document, so a clip picked or a slider let
// go does not hold a frame up: a run is shown while it is the document's but
// for a Jiggle's own sliders, and the body is shown without its swing until
// one is.
//
// Device-free: the edit service feeds it the pose and draws what it gives.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/physics/soft_run.h>
#include <whiteout/models/wem/physics/soft_step.h>

#include <atomic>
#include <memory>
#include <span>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

class SoftPreview {
public:
    SoftPreview();
    ~SoftPreview();

    /// The key of a session at an edit generation.
    static u64 KeyOf(u64 serial, u32 generation) {
        return (serial << 32) ^ generation;
    }
    /// The steppers made again when @p key moved: the session and its edit
    /// generation. They are cursors over @p document, which must stay put
    /// until the next call.
    void Ensure(const wem::Document& document, u32 model, u64 key);
    /// Whether the steppers are @p key's: an edit leaves them stale until the
    /// next `Ensure`, and a stale one must not be read.
    bool Current(u64 key) const {
        return key == key_;
    }
    /// Drops the steppers: the document is about to change under them.
    void Reset();

    /// Every body stepped at @p clock under @p skin. Nothing is stepped again
    /// while @p stamp and the clock stand: a paused view costs nothing.
    void Step(std::span<const Matrix44f> skin, const wem::SoftClock& clock, const wem::SoftPoseAt& poseAt, u64 stamp);

    /// One transform a lump, body after body in the set's order.
    std::span<const wem::Transform> Departures() const {
        return departures_;
    }
    /// Whether any body's effects ask for anything at the time stepped.
    bool Moved() const {
        return moved_;
    }
    /// Body @p body's last step, or null.
    const wem::SoftStepResult* ResultOf(u32 body) const;
    const wem::SoftStepper* StepperOf(u32 body) const;

    /// The bodies with a Jiggle, over the whole of @p clip (§10). @p poseAt
    /// gives the clip's pose at a time, to the second and not the millisecond:
    /// the swing is thrown by how the points quicken. Nothing is run while
    /// @p stamp and the clip stand. When they move, the pass with no memory is
    /// run again only where something other than a Jiggle's own sliders
    /// changed; those run the swing alone.
    /// @p held is a slider in the hand: one that changes the body's ways of
    /// swinging leaves the swing as it stands until it is let go, since
    /// finding them again takes a moment.
    void Swing(const wem::Document& document, u32 model, u32 clip, const wem::SoftPoseAt& poseAt, u64 stamp,
               bool held = false);
    /// `Swing` without the wait, for a caller that asks every frame: what is
    /// not the document's any more is found on a worker, on a copy of
    /// @p document posed by `SoftSourcePose`, and taken when it is done. One
    /// job at a time: a job the document has left is stopped where it can be,
    /// and the next starts when it ends. An edit is asked for on the call
    /// after the one that first saw it: a stroke writes the document every
    /// frame, and a job begins with a copy of it.
    void SwingAside(const wem::Document& document, u32 model, u32 clip, u64 stamp, bool held = false);
    /// Whether a job is out.
    bool Solving() const;
    /// `SwingAside` until nothing is out: the shots' and the tests'.
    void WaitSwing(const wem::Document& document, u32 model, u32 clip, u64 stamp, bool held = false);
    /// What a body's run may keep of what throws its swing, in bytes: a step
    /// holds every point and every lump's carrier, so a long clip of a large
    /// body holds a great deal. Over this it is let go once the swing is
    /// found, and found again when a slider of the Jiggle asks.
    void SetKeep(u64 bytes) {
        keep_ = bytes;
    }
    /// What the runs keep of it now, in bytes: the host's, not the worker's.
    u64 Kept() const;
    /// Whether a body swings in the clip `Swing` last had.
    bool Swings() const {
        return swings_;
    }
    /// `Departures`, with each body that swings read from its run at
    /// @p seconds of the clip, between two steps.
    std::span<const wem::Transform> At(f32 seconds);
    /// Body @p body's run over the clip, or null when it does not swing there.
    const wem::SoftRun* RunOf(u32 body) const;
    /// How long the last `Swing` that ran anything took, in milliseconds.
    f32 SwingMs() const {
        return swingMs_;
    }

    /// *Follows within* (§6.6) is sampled at 15 Hz over a clip: how many
    /// samples one of @p duration seconds takes, and when each is.
    static u32 FollowsSamples(f32 duration);
    static f32 FollowsTime(u32 sample, f32 duration);
    /// Body @p body's fit at @p seconds of clip @p clip, apart from the view's
    /// own step. @p poseAt gives the pose at a time of the clip. @p moved
    /// receives whether any effect asked for anything there: one said along
    /// the bones moves the lumps and puts nothing through the fit.
    wem::SoftFitReport FitAt(const wem::Document& document, u32 body, u32 clip, f32 seconds,
                             const wem::SoftPoseAt& poseAt, bool* moved = nullptr) const;
    /// The whole measure: the mean miss as a share of the largest move, and in
    /// @p worst the same of the point that misses by the most.
    f32 FollowsOver(const wem::Document& document, u32 body, u32 clip, const wem::SoftPoseAt& poseAt,
                    f32* worst = nullptr) const;

private:
    u64 key_ = ~0ull;
    u64 stamp_ = ~0ull;
    wem::SoftClock clock_;
    bool stepped_ = false;
    bool moved_ = false;
    std::vector<u32> ids_;
    std::vector<u32> lumps_; ///< Per body, how many lumps it has.
    std::vector<std::unique_ptr<wem::SoftStepper>> steppers_;
    std::vector<wem::SoftStepResult> results_;
    std::vector<wem::Transform> departures_;

    /// A body over the clip: the pass with no memory, and the swing on it.
    struct Swung {
        u64 key = ~0ull;
        u32 clip = ~0u;
        std::vector<u8> rest;   ///< The body as reflected, its Jiggles' sliders apart.
        std::vector<u8> jiggle; ///< Those sliders.
        f32 holdShape = -1.0f;  ///< The mix the run's modes were found for.
        f32 keepVolume = -1.0f;
        bool keepInPlace = false;
        bool kept = true; ///< `goal` is held: under the cap.
        wem::SoftGoalRun goal;
        wem::SoftRun run;
    };
    /// Body @p id of @p document over @p clip into @p entry, as `Swing` says.
    /// Returns whether anything ran. @p cancel, set, leaves the entry empty.
    static bool RunBody(const wem::Document& document, u32 model, u32 id, u32 clip, u32 steps, f32 dt, u64 key,
                        const wem::SoftPoseAt& poseAt, bool held, u64 keep, Swung& entry, wem::SoftModesCache& modes,
                        const std::atomic<bool>* cancel);
    /// The worker, its job and what it keeps from one to the next.
    struct Aside;
    std::unique_ptr<Aside> aside_;
    u64 asideKey_ = ~0ull; ///< The key the last `SwingAside` saw.
    bool asideNow_ = false; ///< `WaitSwing` is asking: nothing is waited out.
    u64 keep_ = 128ull << 20;
    std::vector<Swung> swung_; ///< By body, as `ids_`.
    /// Outlives a `Reset`: an entry is read only for the rig it was made of.
    wem::SoftModesCache modes_;
    std::vector<wem::Transform> mixed_;
    u64 swingStamp_ = ~0ull;
    u32 swingClip_ = ~0u;
    bool swings_ = false;
    f32 swingMs_ = 0.0f;
};

} // namespace whiteout::flakes::edit

#pragma once

// ============================================================================
// The Effects workspace's stage (EDIT_MODE_EFFECTS_DESIGN.md §3): a scene of
// its own holding the stage document (edit/effect_stage_doc.h), which the main
// viewport draws in place of the document's (ViewerApp::ViewScene), on a
// fixed-step clock (edit/effect_clock.h).
//
// One per document in Edit Mode, keyed by the document's scene: made on the
// first entry, kept while the document stays in Edit Mode, destroyed when it
// leaves or its tab closes. A closed tab never passes through SetWorkspace, so
// the stage asks the documents every frame, as the material preview pool does.
//
// Everything that spawns or ticks runs in RenderOffscreen, outside the ImGui
// frame, and the document's scene is published again after it.
// ============================================================================

#include "edit/effect_clock.h"
#include "edit/effect_stage_doc.h"
#include "renderer/effect_inspect.h"
#include "whiteout/flakes/display.h"
#include "whiteout/flakes/enums.h"
#include "whiteout/flakes/types.h"

#include <memory>
#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes::renderer {
class Camera;
using SceneId = u32;
} // namespace whiteout::flakes::renderer

namespace whiteout::flakes {

class ViewerApp;
struct Document;

class EffectStage {
public:
    explicit EffectStage(ViewerApp& app);
    ~EffectStage();
    EffectStage(const EffectStage&) = delete;
    EffectStage& operator=(const EffectStage&) = delete;

    /// After ImGui::Render, before the main pass: drop the stages of documents
    /// gone from Edit Mode, bring the active document's up to date, and advance
    /// its clock. True when it changed the active scene.
    bool RenderOffscreen(f32 dt);
    /// Free every stage while the device is alive.
    void Shutdown();

    /// The stage's scene while the active document is in Effects, else 0.
    renderer::SceneId ViewScene() const;
    /// The view's camera while the stage is up, else null.
    renderer::Camera* ViewCamera();

    /// Around the main view's render only: the stage's backdrop, and the
    /// user's background back after (§3.7). Its view and its grid are the
    /// Effects workspace's viewport profile's.
    void BeginMainView();
    void EndMainView();

    // ---- What the panel, the ribbon, the strip and the keys act on ----
    /// The effect the stage shows: the session's primary node when it is one.
    u32 Effect() const;
    bool Playing() const;
    /// The effect travels on the stage (any Motion but Still): its handles are
    /// offered only while it is held (§5.1).
    bool Travelling() const;
    /// What is shown hangs from different bones, so nothing but *As in the
    /// model* places it (§3.6).
    bool AsInTheModel() const;
    void PlayPause();
    void Step();
    void StepBack();
    void Restart();
    /// Z: fit the effect's reach, keeping the camera's angle.
    void Frame();
    /// Animation ▾: a sequence of the model, which the stage plays from its
    /// start.
    void SetSequence(i32 sequence);
    i32 Sequence() const;
    /// Per clip of the model, whether the effect emits in it (§3.5).
    const std::vector<u8>& Emits() const;
    f32 TimeSeconds() const;
    /// The steps the clock has taken since the restart, and its rate: where
    /// the ribbon forecast's window ends, on the clock's own pattern.
    u64 Steps() const;
    u32 Rate() const;
    f32 DurationSeconds() const;
    bool Loading() const;
    bool Warming() const;
    /// No animation emits, so the stage plays Always (§3.5).
    bool ForcedAlways() const;
    /// The motion the stage plays: the user's, or the kind's default.
    edit::EffectMotion Motion() const;
    /// A path's radius and period as built; 0 off a path.
    f32 PathRadius() const;
    f32 PathPeriod() const;
    /// The last catching-up rebuild's time, and whether it was past the budget
    /// (§3.11), so the stage follows edits on release only.
    f32 RebuildMs() const;
    bool OverBudget() const;
    /// The stage's actor and scene, for the overlay and the lenses.
    u32 Actor() const;
    /// The id the runtime gives @p effect (its index among the stage's effects
    /// of its kind), or -1 when the stage does not hold it.
    i32 RuntimeId(u32 effect) const;
    /// The id of @p child, an effect @p effect links (a trail or a collision
    /// child, X7), which the stage copies with it under its own index; -1 when
    /// the stage holds neither.
    i32 LinkedRuntimeId(u32 effect, u32 child) const;
    /// The runtime list an effect of @p kind is read from (E3).
    static renderer::EffectKind InspectKind(::whiteout::models::wem::NodeKind kind);
    /// What the stage document is, for the overlay's frames.
    const edit::StageDocument* Stage() const;

    // ---- Hand (§3.4): the pointer carries the emitter ----
    /// A drag begins: the stage restarts, the emitter at @p offset from its
    /// rest (render space), and plays while the drag lasts.
    void HandBegin(const Vector3f& offset);
    /// Where the pointer is now; the steps between place the emitter along
    /// the way.
    void HandMove(const Vector3f& offset);
    /// The stroke becomes the loop, the effect kept running.
    void HandEnd();
    bool Handling() const;

    /// `--ui-shot` only: shots tick at no time, so the stage is held and
    /// replayed @p seconds on, past its warm start.
    void AdvanceForShot(f32 seconds);

private:
    i32 RuntimeIdOfStage(u32 stageNode) const;
    struct State;
    /// Advance the stage @p steps, its actor's global loops pinned to the
    /// stage's own clock, so a path's loop starts where the stage does.
    void Advance(State& state, std::span<const i32> steps, bool silent = false);
    State* Active();
    const State* Active() const;
    void KeepOnly();
    void Destroy(State& state);
    std::pair<Vector3f, Vector3f> FrameBox(const State& state, const Vector3f& centre, f32 reach) const;
    void Setup(State& state, const Document& doc);
    /// Build the document and spawn it: @p restart starts the clock over (a
    /// warm start), else the edit reaches the running effect (§3.10).
    void Rebuild(State& state, bool restart);
    bool Spawn(State& state, bool keep);
    void PlayFrom(State& state, i32 ms);
    void Replay(State& state, u64 steps);
    void FrameReach(State& state);
    /// @p centre ± @p reach, a box in the document, as the render space the
    /// stage actor draws it in: StarCraft II's numbers are a hundredth of it.
    std::pair<Vector3f, Vector3f> RenderBox(const State& state, const Vector3f& centre, f32 reach) const;

    ViewerApp& app_;
    std::vector<std::unique_ptr<State>> states_;
    // The user's settings while the main view draws the stage.
    bool guarding_ = false;
    u32 savedBackground_ = 0;
};

} // namespace whiteout::flakes

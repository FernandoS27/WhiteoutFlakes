#pragma once

// ============================================================================
// The Effects stage's playback strip under the view (EDIT_MODE_EFFECTS_DESIGN.md
// §3.9): the animation, the time on the stage's clock against its duration,
// and what the stage is doing that the picture does not say — loading, a warm
// start, Always forced, edits followed on release.
// ============================================================================

namespace whiteout::flakes {

struct UiContext;
class EffectStage;

class EffectStrip {
public:
    EffectStrip(UiContext& ctx, EffectStage& stage);
    void Build();

private:
    UiContext& ctx_;
    EffectStage& stage_;
};

} // namespace whiteout::flakes

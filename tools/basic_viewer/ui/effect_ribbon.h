#pragma once

// ============================================================================
// The Effects workspace's ribbon groups (EDIT_MODE_EFFECTS_DESIGN.md §2.4):
// Effect, Stage and Playback, between the ribbon's own Document, Edit and
// Tools. Each button runs what its key runs, and its tooltip names the key.
// ============================================================================

namespace whiteout::flakes {

struct UiContext;
class EffectStage;
class EffectPanel;

class EffectRibbon {
public:
    EffectRibbon(UiContext& ctx, EffectStage& stage, EffectPanel& panel);

    /// Every group, in the design's order.
    void Build();

private:
    void BuildEffect();
    void BuildGizmo();
    void BuildStage();
    void BuildPlayback();

    UiContext& ctx_;
    EffectStage& stage_;
    EffectPanel& panel_;
};

} // namespace whiteout::flakes

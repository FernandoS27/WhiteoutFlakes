#pragma once

// ============================================================================
// The Effects workspace's right-edge panel (EDIT_MODE_EFFECTS_DESIGN.md §4,
// §7): the model's effects in tree order — the selected one is the one the
// stage shows — and under them the payload form the Nodes inspector draws,
// the same code (NodeInspector::BuildEmbeddedForm), not a copy.
// ============================================================================

#include "ui/effect_aids.h"
#include "whiteout/flakes/types.h"

#include <string>
#include <vector>

namespace whiteout::flakes {

struct UiContext;
class EffectStage;
class NodeInspector;

namespace edit {
struct TrailReport; // ribbon_forecast_view.h
}

class EffectPanel {
public:
    /// @p report is what the overlay found on the trail it drew last, for the
    /// trail's Warnings.
    EffectPanel(UiContext& ctx, EffectStage& stage, NodeInspector& inspector, const edit::TrailReport& report);

    /// One frame. Draws nothing outside the Effects workspace.
    void Build();

    /// F2 and the ribbon's Rename: the selected effect's name, in place.
    void BeginRename();
    /// Page Up / Page Down: the previous or next effect in the list.
    void SelectAdjacent(i32 step);

    /// After the frame: the images the aids asked for decode.
    bool RenderOffscreen(f32 dt) {
        return aids_.RenderOffscreen(dt);
    }
    /// Free them while the device is alive.
    void Shutdown() {
        aids_.Shutdown();
    }
    /// `--ui-shot` only: the panel scrolled to the aids' Numbers.
    void ScrollToNumbersForShot() {
        aids_.ScrollToNumbersForShot();
    }
    /// `--ui-shot` only: to a StarCraft II system's Flipbook (1), Life (2) or
    /// Pushed by (3).
    void ScrollToSc2PaneForShot(u8 pane) {
        aids_.ScrollToSc2PaneForShot(pane);
    }

private:
    void BuildList(const std::vector<u32>& effects);
    /// A StarCraft II system's family beneath its row (X7, D§10.1): the trail
    /// and collision children it links, and its emission points.
    void BuildFamily(u32 node, const std::vector<u32>& effects);
    /// How many rows that is, so the list is sized before it is drawn.
    usize FamilyRows(u32 node, const std::vector<u32>& effects) const;
    /// The wave plots' clock for a StarCraft II emitter's form (§9.2).
    void WaveClock(u32 effect, ::whiteout::models::wem::NodeKind kind);

    UiContext& ctx_;
    EffectStage& stage_;
    NodeInspector& inspector_;
    const edit::TrailReport& report_;
    EffectAids aids_;
    std::string filter_;
    u32 renaming_ = ~0u;
    std::string renameBuffer_;
    bool focusRename_ = false;
    // Which effects emit in the stage's animation, by the session's generation.
    u64 emitsSession_ = 0;
    u32 emitsGeneration_ = ~0u;
    i32 emitsSequence_ = -2;
    std::vector<u32> emitsOf_;
    std::vector<u8> emitting_;
};

} // namespace whiteout::flakes

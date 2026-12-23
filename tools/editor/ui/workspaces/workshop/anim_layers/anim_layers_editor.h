#pragma once

// ============================================================================
// The Workshop's Anim Layers tool (edit/anim_layers.h), drawn in the Workshop
// panel: the main animation and the output's length, the layers over it
// bottom first, the selected row's settings — its animation, the tracks it
// lays and its bar in numbers — and, for a layer, the weight graph: every
// layer's weight over the output with the selected one's keys to drag, add and
// delete. Then the bake into a new animation. The bars themselves, and the
// transport, are the strip under the view's (ui/workspaces/workshop/anim_layers/layer_strip.h); the two share
// the selection.
// ============================================================================

#include "edit/anim_layers.h"
#include "imgui_curves.h"
#include "whiteout/flakes/types.h"

#include <imgui.h>

#include <string>
#include <vector>

namespace whiteout::flakes {

struct ToolFoot;
struct UiContext;

namespace edit {
class EditSession;
}

class AnimLayersEditor {
public:
    explicit AnimLayersEditor(UiContext& ctx);

    void Build(edit::EditSession& session, ToolFoot& foot);

    /// Delete: the selected layer's selected weight keys, else the layer. False
    /// with neither, so the key goes on to whatever else takes it.
    bool Erase();
    /// Esc: the graph's Add put down.
    void StepBack();

private:
    void BuildMain(edit::EditSession& session);
    void BuildLayers(edit::EditSession& session);
    void BuildSelected(edit::EditSession& session, edit::AnimLayer& layer, bool main);
    void BuildWeights(edit::EditSession& session);
    void BuildBake(edit::EditSession& session);
    void HandleGraph(const tools::CurveGraphResult& result, u32 length);
    bool EraseSelectedKeys();
    /// The selected LAYER, or null: the main has no weight.
    edit::AnimLayer* Selected();

    UiContext& ctx_;
    /// The selected layer's selected weight keys, by time, and the layer they
    /// were picked on.
    std::vector<u32> keys_;
    i32 keysFor_ = -1;
    tools::CurveGraphState graph_;
    u32 fittedFor_ = 0;
    bool addMode_ = false;
    /// A drag of keys in flight: the keys it moves from and the times of the
    /// ones it moves, and what Esc puts back — the keys and selection before
    /// the press, before an Add click's key too.
    bool dragging_ = false;
    std::vector<edit::WeightKey> before_;
    std::vector<u32> moving_;
    std::vector<edit::WeightKey> restore_;
    std::vector<u32> restored_;
    // Made each frame for the graph, which only borrows them.
    std::vector<std::vector<ImVec2>> points_;
    std::vector<tools::CurveLine> lines_;
    std::vector<tools::CurveDot> dots_;
    std::vector<tools::CurveBand> bands_;
    i32 selectedLine_ = -1;
};

} // namespace whiteout::flakes

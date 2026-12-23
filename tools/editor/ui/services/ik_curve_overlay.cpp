#include "ui/services/node_overlay.h"

#include "edit/edit_session.h"
#include "edit/ik_curve.h"
#include "edit/ik_goals.h"

#include <whiteout/models/wem/anim/ik_kinds.h>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

// A Spline's curve (EDIT_MODE_IK_SOLVERS_DESIGN.md §14.5): from its chain's top
// through every control to the goal, the line the solve lays the chain along.
// Drawn only, never picked: its points are the controls, which are.
void NodeOverlay::DrawIkCurves(ImDrawList* dl, const wem::NodeTree& tree, const edit::EditSession& session) {
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    if (bonesOnly_ || model >= document.models.size())
        return;
    const std::vector<wem::PoseStage>& stages = document.models[model].poseStages;
    // Whether each is on at the playhead, read once a pose: a weight costs an
    // evaluation of the clip.
    if (animating_ && !(curveKey_ == poseKey_)) {
        curveOn_.assign(stages.size(), false);
        for (u32 s = 0; s < stages.size(); ++s)
            curveOn_[s] = stages[s].enabled && edit::LiesOnCurve(stages[s]) &&
                          edit::IkWeightAt(document, model, s, poseKey_.clip, poseKey_.ms) > 0.0f;
        curveKey_ = poseKey_;
    }
    const edit::NodeSelection& selection = session.Selection();
    std::vector<Vector3f> knots;
    for (u32 s = 0; s < stages.size(); ++s) {
        const wem::PoseStage& stage = stages[s];
        if (!stage.enabled || !edit::LiesOnCurve(stage) || !wem::IkReady(tree, stage))
            continue;
        // Off in this animation, the controls shape nothing.
        if (animating_ && (s >= curveOn_.size() || !curveOn_[s]))
            continue;
        const u32 goal = wem::IkGoalOf(tree, stage);
        std::vector<u32> through{stage.driven.front()};
        for (const u32 inner : wem::IkInnerOf(tree, stage))
            through.push_back(inner);
        through.push_back(goal);
        knots.clear();
        bool selected = false;
        bool hovered = false;
        for (usize k = 0; k < through.size(); ++k) {
            const u32 node = through[k];
            if (node >= byNode_.size() || byNode_[node] == wem::kInvalidNode)
                break;
            knots.push_back(points_[byNode_[node]].world);
            // Lit with its controls; the chain's top is no control.
            selected |= k > 0 && selection.Contains(node);
            hovered |= k > 0 && hovered_ == node;
        }
        // What Display hides of the goal takes its curve along.
        if (knots.size() != through.size() || !points_[byNode_[goal]].visible)
            continue;
        const ImU32 ink =
            edit::NodeStateColorRgba(tree.nodes[goal], points_[byNode_[goal]].emphasis, selected, hovered);
        ImVec2 from{0.0f, 0.0f};
        bool had = false;
        for (const Vector3f& point : wem::SplineCurve(knots)) {
            ImVec2 to;
            const bool on = tools::WorldToScreen(camera_, point, &to);
            if (on && had)
                dl->AddLine(from, to, ink, 1.6f);
            from = to;
            had = on;
        }
    }
}

} // namespace whiteout::flakes

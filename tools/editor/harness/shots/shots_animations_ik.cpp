// The Animations workspace's shots of the IK section.

#include "app/viewer_app.h"
#include "edit/anim_clip_read.h"
#include "edit/auto_ik.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/ik_goals.h"
#include "edit/pose_stage_edits.h"
#include "harness/shots/shots_animations.h"
#include "localization.h"

#include <span>
#include <vector>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

bool shots::AnimationsShots::Ik(ViewerApp& app, std::string_view panel, u32 stand) {
    edit::EditSession* session = app.Edit().Session();
    const wem::Document& document = session->Document();
    const u32 model = session->ModelIndex();
    // The IK section (EDIT_MODE_LIMB_IK_DESIGN.md §3.2) on the first leg's
    // End the rig names, IK put on there and fitted in Stand, 40 % in.
    if (panel == "edit-anim-ik-panel") {
        app.Edit().SeekTimeline(edit::ClipMs(document.clips[stand]) * 2 / 5);
        wem::Document& owner = session->Document();
        const wem::NodeTree& tree = owner.models[model].nodes;
        for (u32 n = 0; n < tree.size(); ++n) {
            const wem::NodeRig& rig = tree.nodes[n].rig;
            if (rig.limb != wem::RigLimb::Leg || rig.role != wem::RigRole::End || !edit::LimbOf(tree, n))
                continue;
            if (!session->Commit(
                    edit::AddIkForLimb(owner, model, n, i18n::tr("stages.goal"), i18n::tr("ik.pole_name"))))
                return false;
            const std::vector<u32> made = edit::IkStagesOf(owner, model, n);
            if (made.empty())
                return false;
            session->Commit(edit::FitIkGoals(owner, model, std::span<const u32>(&made.back(), 1),
                                             std::span<const u32>(&stand, 1), {}));
            session->Selection().Set(n);
            return true;
        }
        return false;
    }
    // The same section on a chain held along its length
    // (EDIT_MODE_IK_SOLVERS_DESIGN.md §4.5): the first tip *Add IK* makes
    // a Spline stage for, a tail's or a cape's; and on the head, made to
    // look at a target (§6.3). Each fitted in Stand, 40 % in.
    if (panel == "edit-anim-ik-spline" || panel == "edit-anim-ik-aim") {
        app.Edit().SeekTimeline(edit::ClipMs(document.clips[stand]) * 2 / 5);
        wem::Document& owner = session->Document();
        const bool aim = panel == "edit-anim-ik-aim";
        const u32 count = owner.models[model].nodes.size();
        for (u32 n = 0; n < count; ++n) {
            if (aim) {
                if (owner.models[model].nodes.nodes[n].rig.role != wem::RigRole::Head ||
                    !session->Commit(edit::AddAim(owner, model, n, i18n::tr("ik.aim.target_name"))))
                    continue;
            } else {
                // On a copy first: only a run long enough gets a Spline.
                if (!edit::CanAddIk(owner, model, n))
                    continue;
                wem::Document scratch = owner;
                if (edit::AddIkForLimb(scratch, model, n, "goal", "pole").empty())
                    continue;
                const std::vector<u32> tried = edit::IkStagesOf(scratch, model, n);
                if (tried.empty() || scratch.models[model].poseStages[tried.back()].kind != wem::StageKind::SplineIk)
                    continue;
                if (!session->Commit(
                        edit::AddIkForLimb(owner, model, n, i18n::tr("stages.goal"), i18n::tr("ik.pole_name"))))
                    return false;
            }
            const std::vector<u32> made = edit::IkStagesOf(owner, model, n);
            if (made.empty())
                return false;
            session->Commit(edit::FitIkGoals(owner, model, std::span<const u32>(&made.back(), 1),
                                             std::span<const u32>(&stand, 1), {}));
            session->Selection().Set(n);
            return true;
        }
        return false;
    }
    return false;
}

} // namespace whiteout::flakes

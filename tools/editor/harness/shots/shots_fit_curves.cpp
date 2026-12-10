// The Workshop's Fit Curves (SC2_CURVE_LIFT_DESIGN.md §8.1), on the zergling.
// `edit-workshop-fit-curves` is the tool as it opens: the panel starts the fit
// itself, and the shot's settle waits for the task. `-applied` is that fit
// applied, the panel's next run fitting what is left.

#include "harness/shots/shot_host.h"
#include "harness/shots/shot_table.h"

#include "app/viewer_app.h"
#include "documents/workshop_state.h"
#include "edit/edit_document.h"

namespace whiteout::flakes::shots {

namespace {

bool Open(const ShotHost& host, std::string_view panel) {
    ViewerApp& app = host.app;
    if (!app.Edit().Enter())
        return false;
    app.Edit().SetWorkspace(Workspace::Workshop);
    app.Edit().Workshop().tool = WorkshopState::Tool::FitCurves;
    app.Edit().TouchWorkshop();
    (void)panel;
    return true;
}

bool AfterSettle(const ShotHost& host, std::string_view panel) {
    return panel == "edit-workshop-fit-curves-applied" && host.app.Edit().ApplyCurveFit();
}

constexpr ShotInstance kRows[] = {
    {.name = "edit-workshop-fit-curves", .model = "$SAMPLES/zergling_rigged.wem"},
    {.name = "edit-workshop-fit-curves-applied", .model = "$SAMPLES/zergling_rigged.wem"},
};

} // namespace

const ShotScenario kFitCurvesShots{"fit-curves", kRows, &Open, &AfterSettle};

} // namespace whiteout::flakes::shots

#include "corn_fit.h"

#include "corn_fit/effect_draft.h"

namespace whiteout::flakes::corn_fit {

// The fit of an effect, stage by stage (CORN_FIT_REDESIGN.md §4.2). The plan
// is made first and only read from then on, so layers fit on threads; what
// links one layer to another comes after, on every layer's fit.
EffectFit FitEffect(const corn_read::EffectModel& source, const FitOptions& options) {
    EffectDraft fx(source, options);
    PlanRelays(fx);
    PlanBakes(fx);
    PlanFlight(fx);
    FitLayers(fx);
    RefitUnridden(fx);
    BakeLives(fx);
    RideLives(fx);
    BakeRates(fx);
    FollowHeads(fx);
    LiveHeads(fx);
    LayTrails(fx);
    MeetEulerStep(fx);
    return Gather(fx);
}

} // namespace whiteout::flakes::corn_fit

// One layer of an effect as StarCraft II records (CORN_FIT_REDESIGN.md §4.3).

#include "layer_draft.h"

namespace whiteout::flakes::corn_fit {

namespace {

struct LayerStage {
    const char* name;
    bool (*run)(LayerDraft&);
};

constexpr LayerStage kLayerStages[] = {
    {"TakeRenderers", TakeRenderers}, {"NoteWeather", NoteWeather}, {"TakeBake", TakeBake},
    {"FindParents", FindParents},     {"ReadLayer", ReadLayer},     {"PlanBirths", PlanBirths},
    {"PlanLife", PlanLife},           {"PlanFrame", PlanFrame},     {"PlanEmitter", PlanEmitter},
    {"FitLooks", FitLooks},           {"RideParents", RideParents}, {"Commit", Commit},
};

} // namespace

void FitLayer(const EffectDraft& fx, const corn_read::Layer& layer, EffectFit& own, Role role,
              bool ride) {
    LayerDraft d(fx, layer, own, role, ride);
    for (const LayerStage& stage : kLayerStages)
        if (!stage.run(d))
            return;
}

} // namespace whiteout::flakes::corn_fit

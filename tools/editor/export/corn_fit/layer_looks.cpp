// Each renderer of a layer as its own records over the layer's base record
// (P1.15), and the layer's fit into the effect's.

#include "look_draft.h"

#include <set>

namespace whiteout::flakes::corn_fit {

namespace {

struct LookStage {
    const char* name;
    void (*run)(LookDraft&);
};

// In this order: a size is weighed by the colour's alpha, a trail is thinned
// to the narrowest size, a colour is fitted to the area it shows with, and
// the size keys are rounded once nothing reads them any more; a bake, the
// last rung, takes what summing and the residual leave.
constexpr LookStage kLookStages[] = {
    {"SampleColour", SampleColour},   {"FitSize", FitSize},         {"ThinTrail", ThinTrail},
    {"FitColour", FitColour},         {"SumColour", SumColour},     {"FitRotation", FitRotation},
    {"FitAtlas", FitAtlas},           {"FitFacing", FitFacing},     {"FitMaterial", FitMaterial},
    {"RoundSizeKeys", RoundSizeKeys}, {"FadeOnStop", FadeOnStop},   {"ClipResidual", ClipResidual},
    {"BakeFlipbook", BakeFlipbook},   {"EmitRecords", EmitRecords}, {"LayStrips", LayStrips},
};

} // namespace

bool FitLooks(LayerDraft& d) {
    d.fit = LayerFit{d.layer.name, {}};
    d.fit.noise = d.emitter.noise.fit;
    for (const corn_read::Renderer* renderer : d.billboards) {
        LookDraft look{d, renderer, d.fit.particles.size(), d.base};
        for (const LookStage& stage : kLookStages)
            stage.run(look);
    }
    return true;
}

bool Commit(LayerDraft& d) {
    EffectFit& own = d.own;
    const std::vector<const corn_read::Renderer*>& billboards = d.billboards;
    const std::set<const corn_read::Renderer*>& strips = d.strips;
    LayerFit& fit = d.fit;
    // A ribbon layer none of whose strips cross does not.
    if (!strips.empty() && billboards.size() == strips.size() && fit.strips.empty())
        return false;
    own.layers.push_back(std::move(fit));
    return true;
}

} // namespace whiteout::flakes::corn_fit

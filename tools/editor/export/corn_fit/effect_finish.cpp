// The last stages: every record set for StarCraft II's Euler step, and the
// effect's fit gathered in its order.

#include "effect_draft.h"

#include "bake.h"
#include "euler_step.h"

#include <cstdio>
#include <set>

namespace whiteout::flakes::corn_fit {

void MeetEulerStep(EffectDraft& fx) {
    const std::vector<std::size_t>& drawn = fx.drawn;
    std::vector<EffectFit>& each = fx.each;
    fx.OnEach(drawn, [&](std::size_t layerIndex) {
        for (LayerFit& fit : each[layerIndex].layers) {
            fit.euler.assign(fit.particles.size(), {});
            std::size_t on = 0, first = 0;
            for (std::size_t r = 0; r < fit.particles.size(); ++r) {
                fit.euler[r] = MeetEuler(fit.particles[r]);
                if (fit.euler[r].on && on++ == 0)
                    first = r;
            }
            if (on == 0) {
                fit.euler.clear();
                continue;
            }
            const LayerFit::Euler& euler = fit.euler[first];
            char line[320];
            const int written = std::snprintf(
                line, sizeof line,
                "motion: stepped by Euler on the CPU, as %s: off %.1f%% / %.1f%% / %.1f%% of its "
                "travel at 60 / 30 / 15 Hz, %.1f%% / %.1f%% / %.1f%% as fitted",
                EulerCause(fit.particles[first].record).c_str(), 100.0 * euler.after[0],
                100.0 * euler.after[1], 100.0 * euler.after[2], 100.0 * euler.before[0],
                100.0 * euler.before[1], 100.0 * euler.before[2]);
            std::string what(line, static_cast<std::size_t>(std::max(written, 0)));
            if (euler.step > 0.0)
                what += "; its drag and gravity set for a 1/" +
                        std::to_string(static_cast<int>(std::lround(1.0 / euler.step))) +
                        " s step, between them (D§9.1, H6)";
            if (on > 1)
                what += " (the first of " + std::to_string(on) + " records)";
            each[layerIndex].ledger.push_back({fit.layer, std::move(what)});
        }
    });
}

EffectFit Gather(EffectDraft& fx) {
    const corn_read::EffectModel& model = fx.model;
    const std::vector<std::optional<BakePlan>>& bakes = fx.bakes;
    std::vector<EffectFit>& each = fx.each;
    std::vector<std::optional<LayerFit>>& lived = fx.lived;
    std::vector<std::vector<LedgerLine>>& livedLedger = fx.livedLedger;
    EffectFit out;
    out.drawn = static_cast<u32>(fx.drawn.size());
    std::set<std::string> ridden;
    for (EffectFit& fitted : each) {
        for (LayerFit& layerFit : fitted.layers) {
            for (const LayerFit::Ride& ride : layerFit.riding)
                ridden.insert(ride.layer);
            out.layers.push_back(std::move(layerFit));
        }
        for (LedgerLine& line : fitted.ledger)
            out.ledger.push_back(std::move(line));
        out.framed = out.framed || fitted.framed;
        out.bySpeed = out.bySpeed || fitted.bySpeed;
    }
    // The heads ridden, as bones that draw nothing (D§12.3): on loops, or
    // keyed per clip where they live and die.
    for (std::size_t headIndex = 0; headIndex < model.layers.size(); ++headIndex) {
        if (ridden.count(model.layers[headIndex].name) == 0)
            continue;
        if (lived[headIndex]) {
            out.heads.push_back(std::move(*lived[headIndex]));
            for (LedgerLine& line : livedLedger[headIndex])
                out.ledger.push_back(std::move(line));
        } else if (bakes[headIndex] && bakes[headIndex]->carrier) {
            const std::string& name = model.layers[headIndex].name;
            out.heads.push_back(
                HeadSprites(model.layers[headIndex], *bakes[headIndex], [&](std::string what) {
                    out.ledger.push_back({name, std::move(what)});
                }));
        }
    }
    // A layer no stage made a record, strip, quad, rider or keyed life of
    // draws nothing: it does not cross, and the ledger says so (G5).
    std::erase_if(out.layers, [&](const LayerFit& l) {
        const bool draws = !l.particles.empty() || !l.strips.empty() || !l.sprites.empty() ||
                           !l.riding.empty() || !l.lives.empty();
        if (!draws)
            out.ledger.push_back(
                {l.layer,
                 "draws nothing: no stage made a record, quad or bone of it: not carried"});
        return !draws;
    });
    return out;
}

} // namespace whiteout::flakes::corn_fit

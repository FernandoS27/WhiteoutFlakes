// What a layer draws with, and the layers the bake takes whole (D§12.4).

#include "layer_draft.h"

#include "bake.h"

#include <cstdio>
#include <set>

namespace whiteout::flakes::corn_fit {

bool TakeRenderers(LayerDraft& d) {
    const corn_read::Renderer& carrierLook = d.fx.carrierLook;
    const corn_read::Layer& layer = d.layer;
    const LayerRole& as = d.as;
    const Ledger& ledger = d.ledger;
    std::vector<const corn_read::Renderer*>& billboards = d.billboards;
    std::set<const corn_read::Renderer*>& strips = d.strips;
    for (const corn_read::Renderer& renderer : layer.renderers) {
        if (!renderer.enabled || !as.DrawsItsOwn())
            continue;
        if (renderer.cls == corn_read::RendererClass::Billboard) {
            billboards.push_back(&renderer);
        } else if (renderer.cls == corn_read::RendererClass::Ribbon && as.LaysStrips()) {
            billboards.push_back(&renderer);
            strips.insert(&renderer);
        } else {
            ledger("not a billboard: not carried");
        }
    }
    if (!as.DrawsItsOwn())
        billboards.push_back(&carrierLook);
    if (billboards.empty())
        return false;
    return true;
}

bool NoteWeather(LayerDraft& d) {
    const FitOptions& options = d.fx.options;
    const corn_read::Layer& layer = d.layer;
    const Ledger& ledger = d.ledger;
    // The game plays a weather effect only under its weather system; here
    // under the patch its attributes were given (P2.8).
    bool weathered = false;
    for (const std::optional<corn_read::Program>* program : {&layer.init, &layer.evolve})
        if (*program)
            for (const corn_read::External& external : (*program)->externals)
                weathered = weathered || external.name.rfind("__a_Weather.", 0) == 0;
    if (weathered) {
        // One of the game's weather areas, on a side.
        constexpr f64 kWeatherAreaSide = 5.12;
        const WeatherPatch& weather = options.weather;
        char centre[160] = "centred on the node: no weather in the game's data plays the model";
        if (!weather.named.empty())
            std::snprintf(centre, sizeof centre,
                          "centred %.2f above the node, the game's weather '%s'", weather.height,
                          weather.named.c_str());
        char line[320];
        std::snprintf(line, sizeof line,
                      "weather: played under %u × %u of the game's weather areas, %.2f on a side "
                      "at rate %u, %s",
                      weather.areas, weather.areas, kWeatherAreaSide * weather.areas,
                      weather.areas * weather.areas, centre);
        ledger(line);
    }
    return true;
}

bool TakeBake(LayerDraft& d) {
    const EffectDraft& fx = d.fx;
    const corn_read::EffectModel& model = d.fx.model;
    const std::optional<corn_read::EffectModel>& unrated = d.fx.unrated;
    const std::vector<std::optional<BakePlan>>& bakes = d.fx.bakes;
    const corn_read::Layer& layer = d.layer;
    EffectFit& own = d.own;
    const LayerRole& as = d.as;
    const Ledger& ledger = d.ledger;
    std::vector<const corn_read::Renderer*>& billboards = d.billboards;
    const std::set<const corn_read::Renderer*>& strips = d.strips;
    if (const std::optional<BakePlan>& bake =
            bakes[static_cast<std::size_t>(&layer - model.layers.data())];
        bake && as.Bakes() && !bake->timed) {
        if (!strips.empty()) {
            ledger("ribbon: its points never die: not carried");
            std::erase_if(billboards, [&](const corn_read::Renderer* renderer) {
                return strips.count(renderer) > 0;
            });
            if (billboards.empty())
                return false;
        }
        LayerFit baked = BakeSprites(layer, billboards, *bake, ledger);
        // Read again with the node's multiplier at 0: a bake born fewer
        // times is born by it.
        if (unrated) {
            const SpawnReading on = ReadSpawn(model, layer);
            const SpawnReading off = ReadSpawn(*unrated, fx.UnratedLayer(layer));
            baked.bornByMultiplier = !off.steady || off.burst < on.burst ||
                                     off.started < on.started || off.rate < on.rate;
        }
        own.layers.push_back(std::move(baked));
        return false;
    }
    if (billboards.size() - strips.size() > 1)
        ledger("draws with " + std::to_string(billboards.size() - strips.size()) +
               " billboards: a record set each, their draws apart");
    return true;
}

} // namespace whiteout::flakes::corn_fit

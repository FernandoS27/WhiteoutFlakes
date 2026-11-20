// A layer as read for the fit: persisting, the emitter at rest, in a calm scene.

#include "layer_draft.h"

#include "stream_use.h"

#include <cctype>
#include <cstdio>
#include <string_view>
#include <unordered_map>

namespace whiteout::flakes::corn_fit {

bool ReadLayer(LayerDraft& d) {
    const corn_read::EffectModel& model = d.fx.model;
    const FitOptions& options = d.fx.options;
    const corn_read::Layer& layer = d.layer;
    const LayerRole& as = d.as;
    const Ledger& ledger = d.ledger;
    const std::vector<const corn_read::Renderer*>& billboards = d.billboards;
    const std::vector<LayerDraft::Rider>& riders = d.parents.riders;
    const std::unordered_map<std::string, corn_dag::Value>& handed = d.parents.handed;
    corn_dag::ClassifyOptions& classify = d.classify;
    corn_dag::LayerReading& reading = d.reading;
    classify = options.classify;
    classify.persist = true;
    classify.emitterAtRest = true;
    classify.calm = true;
    classify.riding = !riders.empty();
    classify.payload = handed;
    as.ReadAs(d);
    reading = corn_dag::Classify(model, layer, classify);
    for (const corn_dag::StreamReading& stream : reading.streams)
        if (stream.settles > 0.0) {
            char line[200];
            std::snprintf(line, sizeof line,
                          "%s: reads the effect's age until %.2f s at most, as it starts: "
                          "read past it",
                          stream.field.c_str(), stream.settles);
            ledger(line);
        }
    if (reading.handedMeans)
        ledger(std::string("payload: what its spawners hand it, read as its mean over their "
                           "kicks") +
               (reading.handedFlying ? ", flying at 900 units a second (at rest they hand nothing)"
                                     : "") +
               ": each particle's own is lost");
    // A stream read with the emitter at rest stands only as a quad's
    // axis, whose plane turns with the node (Orient's ledger); any other
    // input reads it as one that depends on the emitter.
    {
        std::vector<std::string> axes;
        for (const corn_read::Renderer* renderer : billboards)
            for (const u32 which : {0u, 1u})
                if (const corn_dag::StreamReading* stream = AxisStream(*renderer, reading, which))
                    axes.push_back(stream->field);
        for (corn_dag::StreamReading& stream : reading.streams)
            if (stream.atRest && std::find(axes.begin(), axes.end(), stream.field) == axes.end()) {
                stream.form = Form::Unclassified;
                stream.why = "depends on the emitter";
            }
    }
    return true;
}

} // namespace whiteout::flakes::corn_fit

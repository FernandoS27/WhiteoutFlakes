// A renderer's material, and what the effect's stop does to it (D§14.4, F5).

#include "look_draft.h"

#include "fade_read.h"

#include <cstdio>

namespace whiteout::flakes::corn_fit {

void FitMaterial(LookDraft& d) {
    const corn_read::Renderer* const renderer = d.renderer;
    cross::Sc2ParticleSpec& spec = d.spec;
    m3::ParticleEmitter& record = d.spec.record;
    const corn_dag::StreamReading* const played = d.colour.played;
    const Ledger& ledger = d.l.ledger;
    // The `Transparent.SortMode` that names a key of the layer's own.
    constexpr u32 kSortByOwnKey = 1;
    // Material.
    spec.look.texture = renderer->diffuse;
    switch (renderer->blend) {
    case corn_read::Blend::Add:
        spec.look.blend = m3::BlendMode::AlphaAdd;
        break;
    case corn_read::Blend::NoAlphaAdd:
        spec.look.blend = m3::BlendMode::Add;
        break;
    case corn_read::Blend::Blend:
    case corn_read::Blend::BlendAdd:
        spec.look.blend = m3::BlendMode::AlphaBlend;
        // Warcraft III sorts these two back to front (`pkBillboard
        // BatchKey`'s first flag; Q13), by the camera's distance unless
        // `Transparent.SortMode` names a key of the layer's own.
        record.flags |= m3::ParticleFlag::Sort;
        for (const corn_read::RendererProperty& prop : renderer->properties)
            if (prop.name == "Transparent.SortMode" && prop.hasBits &&
                prop.bits[0] == kSortByOwnKey)
                ledger("sort: by a key of its own: by the camera's distance");
        break;
    default:
        spec.look.blend = m3::BlendMode::Opaque;
        break;
    }
    spec.look.priority = renderer->drawOrder;
    // Soft particles: the same linear fade over the same distance.
    spec.look.softness = renderer->softParticles ? std::max(renderer->softDistance, 0.0f) : 0.0f;
    // A distortion renderer bends the scene by its map, at a strength
    // its colour scales (F5): a DIS_, its colour over life held at its
    // mean.
    if (renderer->distortion) {
        const corn_read::RendererProperty* map = renderer->Property("Distortion.DistortionMap");
        spec.look.texture = map != nullptr ? map->text : std::string();
        f64 colour = 1.0, sum = 0.0;
        if (played != nullptr && !played->table.empty()) {
            for (const corn_dag::Lanes& c : played->table)
                sum += 0.5 * (c[0] + c[1]) * c[3] * c[3];
            colour = sum / static_cast<f64>(played->table.size());
        } else if (played != nullptr && played->form == Form::Constant) {
            const corn_dag::Lanes& c = played->lo;
            colour = 0.5 * (c[0] + c[1]) * c[3] * c[3];
        }
        spec.look.displace = static_cast<f32>(DistortionStrength(colour));
        char line[200];
        std::snprintf(line, sizeof line,
                      "distortion: a DIS_ of strength %.3f, its pull Warcraft III's at the "
                      "game camera; it falls with depth as 1/z, the source's as 1/sqrt(z), "
                      "and its colour over life is held at its mean",
                      spec.look.displace);
        ledger(line);
    }
}

void FadeOnStop(LookDraft& d) {
    const corn_read::Renderer* const renderer = d.renderer;
    const std::string& colorField = d.colour.field;
    Fade& fade = d.fade;
    const corn_read::EffectModel& model = d.l.fx.model;
    const corn_read::Layer& layer = d.l.layer;
    const Ledger& ledger = d.l.ledger;
    const Births::Stopped& stopped = d.l.births.stopped;
    // A squirt later than this past the stop, seconds, is born after it.
    constexpr f64 kPastStop = 0.05;
    // What the stop does to its look (D§14.4).
    fade = FadeOf(model, layer, *renderer, colorField, ledger);
    if ((!fade.colour.empty() || !fade.coverage.empty()) &&
        (stopped.rate > 0.0f ||
         std::any_of(stopped.squirts.begin(), stopped.squirts.end(),
                     [](const auto& squirt) { return squirt.first > kPastStop; })))
        ledger("colour: what it births after the effect stops fades from the stop with "
               "the material, not from its own birth");
}

} // namespace whiteout::flakes::corn_fit

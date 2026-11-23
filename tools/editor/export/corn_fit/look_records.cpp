// A renderer's records: one per shell, mass piece and spin, each with its
// births keyed per clip; a ribbon renderer's restated as strips (D§13).

#include "look_draft.h"

#include "shape_fit.h"
#include "stream_use.h"

#include <cstdlib>
#include <set>

namespace whiteout::flakes::corn_fit {

void EmitRecords(LookDraft& d) {
    cross::Sc2ParticleSpec& spec = d.spec;
    const f64 trailRate = d.trail.rate;
    const Fade& fade = d.fade;
    const FitOptions& options = d.l.fx.options;
    const SpawnReading& spawn = d.l.births.spawn;
    const Births::Stopped& stopped = d.l.births.stopped;
    const bool rateReads = d.l.births.rateReads;
    const bool squirtsRead = d.l.births.squirtsRead;
    const bool persist = d.l.lives.persist;
    const u32 kept = d.l.lives.kept;
    const f64 lifeHi = d.l.lives.lifeHi;
    const std::vector<Spin>& spins = d.l.emitter.spins;
    const ShapePlan& shape = d.l.emitter.shape;
    const std::vector<std::array<f64, 3>>& masses = d.l.emitter.masses;
    LayerFit& fit = d.l.fit;
    std::vector<f64>& weights = d.l.weights;
    // A record per shell, the births split by weight; the first takes
    // the squirt. The centre goes to the lib in the effect's frame (the
    // document's basis, which the export turns with the model).

    // An added colour summed (`SumColour`): the whole set again for each
    // share, at the full rate, its colour that share's.
    const std::size_t shares = std::max<std::size_t>(1, d.shares.size());
    const bool summing = shares > 1 || !fit.summed.empty();
    if (summing)
        fit.summed.resize(fit.particles.size(), 1);
    // A burst's residual on its material (`ClipResidual`), beside each record.
    const bool residing = !d.residual.at.empty() || !fit.residuals.empty();
    if (residing)
        fit.residuals.resize(fit.particles.size());
    // Its flipbook (`BakeFlipbook`), beside each record.
    const bool baking = d.flipbook.Cells() > 0 || !fit.flipbooks.empty();
    if (baking)
        fit.flipbooks.resize(fit.particles.size());
    f64 before = 0.0;
    const std::size_t each = shape.shells.size() * masses.size();
    const std::size_t set = each * spins.size();
    for (std::size_t index = 0; index < set * shares; ++index) {
        const std::size_t recordIndex = index % set;
        if (recordIndex == 0)
            before = 0.0;
        const std::size_t i = (recordIndex % each) / masses.size();
        const Shell& shell = shape.shells[i];
        const auto& [massLo, massHi, massWeight] = masses[recordIndex % masses.size()];
        const Spin& spin = spins[recordIndex / each];
        cross::Sc2ParticleSpec record = spec;
        if (!d.shares.empty())
            WriteColour(record.record, d.keys, d.shares[index / set],
                        1.0 / static_cast<f64>(shares));
        record.spin = static_cast<f32>(spin.speed);
        const std::array<f64, 3> centre{shape.centre[0] + shell.at[0],
                                        shape.centre[1] + shell.at[1],
                                        shape.centre[2] + shell.at[2]};
        record.offset = {static_cast<f32>(-centre[1]), static_cast<f32>(centre[0]),
                         static_cast<f32>(centre[2])};
        m3::ParticleEmitter& emitter = record.record;
        emitter.emitterShape = shell.shape;
        if (shell.cutout)
            emitter.flags |= m3::ParticleFlag::EmitShapeCutout;
        emitter.innerRadius.initValue = shell.inner;
        emitter.outerRadius.initValue = shell.outer;
        emitter.shapeOuter.initValue = {shell.dims[0], shell.dims[1], shell.dims[2]};
        emitter.shapeInner.initValue = {shell.innerDims[0], shell.innerDims[1], shell.innerDims[2]};
        emitter.mass = static_cast<f32>(massLo);
        emitter.massRandom = static_cast<f32>(massHi);
        const f64 weight = shell.weight * massWeight * spin.weight;
        weights.push_back(weight);
        const f64 rate = trailRate * weight;
        // A burst splits by weight as the rate does, rounded on the
        // running sum so the shares add up to it.
        const u32 share = static_cast<u32>(std::lround(spawn.burst * (before + weight)) -
                                           std::lround(spawn.burst * before));
        // What the stop births, split the same way.
        Births::Stopped stop;
        u32 stopBurst = 0;
        for (const auto& [at, n] : stopped.squirts) {
            const u32 mine =
                static_cast<u32>(std::lround(n * (before + weight)) - std::lround(n * before));
            stop.squirts.emplace_back(at, mine);
            stopBurst += mine;
        }
        stop.rate = static_cast<f32>(stopped.rate * weight);
        stop.delay = stopped.delay;
        stop.lasts = stopped.lasts;
        const f64 ahead = before;
        before += weight;
        emitter.emissionRate.initValue = static_cast<f32>(rate);
        emitter.maxParticles = static_cast<u32>(std::ceil(rate * (lifeHi + kPoolSlack))) +
                               kPoolSpare + share + stopBurst +
                               static_cast<u32>(std::ceil(stop.rate * (lifeHi + kPoolSlack)));
        // The spawner's birth and death start and stop the rate (a
        // kept pool's refill); a burst is squirted, and a rate alone
        // squirts its first birth where the source's carry starts
        // full and StarCraft II's empty (M1).
        Births births;
        // StarCraft II counts a rate from the frame its key is
        // reached; the source's carry, spent on the first birth,
        // from the frame after.
        births.delay = spawn.delay + (spawn.lead > 0.0 ? kFrame : 0.0);
        births.lead = births.delay - (spawn.delay - spawn.lead);
        births.lasts = persist ? 0.0 : spawn.stops;
        births.rateReads = rateReads;
        births.squirtsRead = squirtsRead;
        if (persist) {
            // The kept count split by weight, each record its own pool.
            emitter.maxParticles = std::max<u32>(1, static_cast<u32>(std::lround(kept * weight)));
            emitter.emissionRate.initValue = static_cast<f32>(kRefill * emitter.maxParticles);
            births.rateReads = rateReads || squirtsRead;
        } else if (spawn.burst > 0 && (share > 0 || spawn.period > 0.0)) {
            if (spawn.squirts.empty()) {
                births.squirts = {{spawn.delay, share}};
            } else {
                births.squirts = spawn.squirts;
                births.weight = weight;
                births.before = ahead;
                births.period = spawn.period;
            }
        } else if (recordIndex == 0 && spawn.burst == 0 && spawn.rate > 0.0) {
            births.squirts = {{spawn.delay, 1u}};
            births.first = true;
        }
        births.rate = emitter.emissionRate.initValue;
        births.stopped = std::move(stop);
        KeyBirths(record, births, options.clips);
        // Its residual where its births are the one burst it was read for.
        bool burst = !d.residual.at.empty() && births.rate == 0.0f && births.period == 0.0 &&
                     !births.squirts.empty();
        for (const auto& [at, count] : births.squirts)
            burst = burst && at == births.squirts.front().first;
        if (burst)
            KeyResidual(record, d.residual, births, options.clips);
        if (residing)
            fit.residuals.push_back(burst ? d.residual : Residual{});
        if (baking)
            fit.flipbooks.push_back(d.flipbook);
        fit.particles.push_back(std::move(record));
        fit.births.push_back(std::move(births));
        fit.fades.push_back(fade);
        if (summing)
            fit.summed.push_back(static_cast<u32>(shares));
    }
}

void LayStrips(LookDraft& d) {
    const corn_read::Renderer* const renderer = d.renderer;
    const std::size_t firstRecord = d.firstRecord;
    const Fade& fade = d.fade;
    const Ledger& ledger = d.l.ledger;
    const std::set<const corn_read::Renderer*>& strips = d.l.strips;
    const corn_dag::LayerReading& reading = d.l.reading;
    LayerFit& fit = d.l.fit;
    std::vector<f64>& weights = d.l.weights;
    if (strips.count(renderer) > 0) {
        // PopcornFX lays a strip's texture U along it from its head, or
        // rotated, its V from its tail; mirrored along it, from the other
        // end (cornflakes' `makeUVBasis`). StarCraft II runs V from the head.
        const auto on = [&](const char* name) {
            const corn_read::RendererProperty* p = renderer->Property(name);
            return p != nullptr && p->On();
        };
        const bool uvs = on("TextureUVs");
        const bool flipU = on("FlipUVs") || (uvs && on("TextureUVs.FlipU"));
        const i32 turns = !(uvs && on("TextureUVs.RotateTexture")) ? -1 : flipU ? 0 : 2;
        // Its records as the strips they lay, restated once their
        // births are keyed; laid where baked heads are, on their
        // bones (D§12.3).
        for (std::size_t recordIndex = firstRecord; recordIndex < fit.particles.size();
             ++recordIndex) {
            std::string why;
            if (RibbonOf(fit.particles[recordIndex], why, ledger))
                fit.strips.push_back(
                    {fit.particles[recordIndex], fit.births[recordIndex], turns});
            else
                ledger(why + ": not carried");
        }
        if (fit.particles.size() - firstRecord > 1)
            ledger("ribbon: a strip per record");
        if (!fade.colour.empty() || !fade.coverage.empty())
            ledger("ribbon: its fade as the effect stops: its points live out as they are");
        // A U within this of its point's age is laid along it.
        constexpr f64 kAgeTolerance = 0.02;
        // StarCraft II lays the texture along the points' age; the
        // source along its own U, or once a segment without one.
        bool alongAge = false;
        const corn_read::RendererProperty* custom = renderer->Property("CustomTextureU");
        const std::string uField = InputField(*renderer, 0, "TextureU");
        if (custom != nullptr && custom->On() && !uField.empty())
            if (const corn_dag::StreamReading* uStream = StreamOf(reading, uField);
                uStream != nullptr && uStream->form == Form::LifeCurve && !uStream->at.empty()) {
                alongAge = true;
                for (std::size_t i = 0; i < uStream->at.size() && i < uStream->table.size(); ++i)
                    alongAge =
                        alongAge && std::abs(uStream->table[i][0] - uStream->at[i]) < kAgeTolerance;
            }
        if (!alongAge)
            ledger("ribbon: its texture's U is not its points' age: laid along their age");
        if (renderer->billboardMode != 0)
            ledger("ribbon: its side along an axis of its own: across the view");
        fit.particles.resize(firstRecord);
        fit.births.resize(firstRecord);
        fit.fades.resize(firstRecord);
        if (!fit.summed.empty())
            fit.summed.resize(firstRecord);
        if (!fit.residuals.empty())
            fit.residuals.resize(firstRecord);
        if (!fit.flipbooks.empty())
            fit.flipbooks.resize(firstRecord);
        weights.resize(firstRecord);
    }
}

} // namespace whiteout::flakes::corn_fit

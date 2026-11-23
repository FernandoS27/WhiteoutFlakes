// How a renderer's quad is turned and textured: its rotation, its atlas, its
// facing (D§9.3, D§10.4).

#include "look_draft.h"

#include "beam.h"
#include "fit_stats.h"
#include "orient.h"
#include "stream_use.h"

#include <cstdlib>

namespace whiteout::flakes::corn_fit {

void FitRotation(LookDraft& d) {
    const corn_read::Renderer* const renderer = d.renderer;
    m3::ParticleEmitter& record = d.spec.record;
    const Ledger& ledger = d.l.ledger;
    const corn_dag::LayerReading& reading = d.l.reading;
    // Rotation: a fixed angle, or one draw; the rest record is relative,
    // so zero mid and end keys hold it for life (D§9.3). Radians on both
    // sides: the billboarder takes the stream's cosine as it is (G4's
    // turn sweep, where degrees miss by the 30 rad probe's 111°).
    const std::string rotationField = InputField(*renderer, corn_read::kInputRotation);
    if (const corn_dag::StreamReading* stream =
            rotationField.empty() ? nullptr : StreamOf(reading, rotationField)) {
        if (stream->form == Form::Constant || stream->form == Form::AffineRandom) {
            record.rotationAnimation.initValue = {static_cast<f32>(stream->lo[0]), 0.0f, 0.0f};
            if (stream->form == Form::AffineRandom) {
                record.rotationRandomEnable = 1;
                record.rotationRandomAnimation.initValue = {static_cast<f32>(stream->hi[0]), 0.0f,
                                                            0.0f};
            }
        } else if (stream->form == Form::LinePerParticle) {
            // A mid time that takes the end's place, and the KS distance a
            // spin's draws are said to be off by.
            constexpr f32 kMidTakesEnd = 0.996f;
            constexpr f64 kSpinKsSaid = 1e-3;
            // A spin (D§9.3): the relative keys add the change to the start,
            // each drawn apart, and the mid past 0.9959 takes the end's
            // place, so the path is one straight line over life.
            const auto& range = stream->lineRange;
            record.rotationAnimation.initValue = {static_cast<f32>(range[0]), 0.0f,
                                                  static_cast<f32>(range[2])};
            record.rotationRandomAnimation.initValue = {static_cast<f32>(range[1]), 0.0f,
                                                        static_cast<f32>(range[3])};
            record.rotationRandomEnable = 1;
            record.rotationMidTime = kMidTakesEnd;
            std::vector<f64> starts, changes;
            for (const auto& [start, change] : stream->lines) {
                starts.push_back(start);
                changes.push_back(change);
            }
            const f64 ks = std::max(KsUniform(starts, range[0], range[1]),
                                    KsUniform(changes, range[2], range[3]));
            if (ks > kSpinKsSaid)
                ledger("rotation: a spin: KS " + std::to_string(ks));
        } else {
            ledger(std::string("rotation: ") +
                   (stream->form == Form::Unclassified ? stream->why
                                                       : corn_dag::FormName(stream->form)) +
                   ": none");
        }
    }
}

void FitAtlas(LookDraft& d) {
    const corn_read::Renderer* const renderer = d.renderer;
    m3::ParticleEmitter& record = d.spec.record;
    const Ledger& ledger = d.l.ledger;
    const corn_dag::LayerReading& reading = d.l.reading;
    // Atlas: a walk over life through the cells, start to end.
    if (renderer->atlas && renderer->atlasX > 0 && renderer->atlasY > 0) {
        const u32 cells = renderer->atlasX * renderer->atlasY;
        record.flipbookColumns = static_cast<u16>(renderer->atlasX);
        record.flipbookRows = static_cast<u16>(renderer->atlasY);
        record.flipbookColumnFraction = 1.0f / static_cast<f32>(renderer->atlasX);
        record.flipbookRowFraction = 1.0f / static_cast<f32>(renderer->atlasY);
        const auto cell = [cells](f64 v) {
            // The last cell a record's index, a byte, names.
            constexpr int kLastIndex = 255;
            return static_cast<u8>(
                std::clamp<f64>(std::floor(v), 0.0, std::min<f64>(cells - 1, kLastIndex)));
        };
        const std::string idField = InputField(*renderer, 0, "TextureID");
        const corn_dag::StreamReading* stream =
            idField.empty() ? nullptr : StreamOf(reading, idField);
        if (stream && stream->form == Form::LifeCurve) {
            const Keys3 keys = FitKeys3(stream->at, stream->table, 1);
            record.flipbookStartInitIndex = cell(keys.start[0]);
            record.flipbookStartStopIndex = cell(keys.mid[0]);
            record.flipbookEndInitIndex = cell(keys.end[0]);
            record.flipbookEndStopIndex = cell(keys.end[0]);
            record.flipbookMidTime = static_cast<f32>(keys.midTime);
        } else if (stream && stream->form == Form::Constant) {
            record.flipbookStartInitIndex = record.flipbookStartStopIndex =
                record.flipbookEndInitIndex = record.flipbookEndStopIndex = cell(stream->lo[0]);
        } else if (stream &&
                   (stream->form == Form::AffineRandom || stream->form == Form::LinePerParticle)) {
            // A start cell drawn: over the whole atlas it is StarCraft II's
            // random start (a whole number of cells, `FlipbookCell`), and a
            // walk from it a fixed run of cells; cornflakes clamps at the
            // last cell where the random start wraps.
            const bool line = stream->form == Form::LinePerParticle;
            const f64 lo = line ? stream->lineRange[0] : std::min(stream->lo[0], stream->hi[0]);
            const f64 hi = line ? stream->lineRange[1] : std::max(stream->lo[0], stream->hi[0]);
            const f64 walk = line ? 0.5 * (stream->lineRange[2] + stream->lineRange[3]) : 0.0;
            const bool whole = lo <= 0.5 && hi >= static_cast<f64>(cells) - 1.0;
            const bool steady =
                !line || std::abs(stream->lineRange[3] - stream->lineRange[2]) < 0.5;
            if (whole && steady) {
                record.flags |= m3::ParticleFlag::RandomFlipbookStart;
                record.flipbookStartInitIndex = 0;
                record.flipbookStartStopIndex = cell(0.5 * walk);
                record.flipbookEndInitIndex = record.flipbookEndStopIndex = cell(walk);
                record.flipbookMidTime = 0.5f;
                if (walk > 0.0)
                    ledger("atlas: a walk from a random cell wraps where the source stops");
            } else {
                const f64 start = 0.5 * (lo + hi);
                record.flipbookStartInitIndex = cell(start);
                record.flipbookStartStopIndex = cell(start + 0.5 * walk);
                record.flipbookEndInitIndex = record.flipbookEndStopIndex = cell(start + walk);
                record.flipbookMidTime = 0.5f;
                ledger("atlas: a cell drawn over part of the atlas, or a walk at a rate of "
                       "its own: the middle one");
            }
        } else {
            ledger("atlas: the cell is not a walk over life; the first cell");
        }
    }
}

void FitFacing(LookDraft& d) {
    const corn_read::Renderer* const renderer = d.renderer;
    cross::Sc2ParticleSpec& spec = d.spec;
    const FitOptions& options = d.l.fx.options;
    EffectFit& own = d.l.own;
    const Ledger& ledger = d.l.ledger;
    const corn_dag::LayerReading& reading = d.l.reading;
    // A quad off the camera's axes (P1.13, D§10.4): a beam's pinned, any
    // other as its instance type.
    if (renderer->billboardMode >= corn_read::kBillboardAxisQuad &&
        !PinBeam(*renderer, reading, spec, ledger))
        Orient(*renderer, reading, spec, ledger, options.frame, own.framed);
    // The game's billboarder flips V alone where both flip bits are
    // set; a capsule's caps and an atlas no tiling reaches.
    if (renderer->flipV) {
        if (renderer->billboardMode == corn_read::kBillboardAxisCapsule ||
            spec.record.flipbookColumns > 1 || spec.record.flipbookRows > 1)
            ledger("billboard: it flips its texture's V, which its capsule or atlas does not");
        else
            spec.look.uvTiling.y = -spec.look.uvTiling.y;
    }
}

} // namespace whiteout::flakes::corn_fit

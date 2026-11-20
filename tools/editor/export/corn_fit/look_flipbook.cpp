// A colour its keys still miss by far, baked into a flipbook's cells (P4.6,
// D§10.2): the fewest of 8, 16, 32 and 64 cells that pass Rule A, or an
// atlas's own walk; the keys draw an upper envelope of it and each cell the
// share of them that shows. The last rung: what summing (P4.4) and the
// clip-time residual (P4.5) leave.

#include "look_draft.h"

#include <cstdio>

namespace whiteout::flakes::corn_fit {

namespace {

/// The cells a bake tries, the fewest first (D§20.2 H3), and the grid each is
/// laid in.
struct CellGrid {
    u32 cells, columns, rows;
};
constexpr CellGrid kCellGrids[] = {{8, 4, 2}, {16, 4, 4}, {32, 8, 4}, {64, 8, 8}};
/// A colour three keys miss by more than this of its peak is baked (D§10.2's
/// line, Q16); under it the keys stand: the user took three keys as the
/// ceiling (2026-11-16), and a texture is no price for a near miss.
constexpr f64 kFlipbookMiss = 0.2;
/// A flipbook is kept only where it leaves at most this share of the keys'
/// error.
constexpr f64 kFlipbookGain = 0.5;

/// What the colour stage fitted the keys to, as a bake fits it: an added
/// layer's light as it shows, a blended one's colour where its alpha shows it
/// and its alpha.
FlipbookTarget TargetOf(const ColourKeys& keys, const std::vector<f64>& at) {
    FlipbookTarget target;
    target.at = at;
    if (keys.added) {
        target.drawn = keys.drawn;
        target.under = keys.under;
        target.weights.assign(at.size(), Lanes{1.0, 1.0, 1.0, 0.0});
        for (std::size_t k = 0; k < 3; ++k)
            target.cost[k] = 1.0 / keys.peak;
        return target;
    }
    const f64 rgbLevel = std::max({keys.level[0], keys.level[1], keys.level[2]});
    const f64 alphaLevel = keys.level[3];
    target.drawn = keys.mean;
    target.under.assign(at.size(), 1.0);
    for (std::size_t i = 0; i < at.size(); ++i)
        target.weights.push_back({keys.byAlpha[i], keys.byAlpha[i], keys.byAlpha[i], 1.0});
    for (std::size_t k = 0; k < 3; ++k)
        target.cost[k] = rgbLevel > 0.0 ? 1.0 / rgbLevel : 0.0;
    target.cost[3] = alphaLevel > 0.0 ? 1.0 / alphaLevel : 0.0;
    target.alpha = alphaLevel > 0.0;
    return target;
}

} // namespace

void BakeFlipbook(LookDraft& d) {
    ColourKeys& keys = d.keys;
    m3::ParticleEmitter& record = d.spec.record;
    const cross::Sc2Look& look = d.spec.look;
    const std::vector<f64>& at = d.colour.at;
    // Not a strip's (its texture runs along it), a team glow's (its alpha
    // lights the player's colour), a distortion's, a mirrored quad's (off the
    // flipbook's mapping), or one whose walk starts at a random cell.
    if (!d.l.fx.options.flipbook || !d.shares.empty() || !d.residual.at.empty() ||
        d.l.strips.count(d.renderer) > 0 || look.texture.empty() || look.teamGlow ||
        look.displace > 0.0f || look.uvTiling.x != 1.0f || look.uvTiling.y != 1.0f ||
        m3::hasFlag(record.flags, m3::ParticleFlag::RandomFlipbookStart) || at.size() < 2 ||
        keys.mean.size() != at.size())
        return;
    const bool added = keys.added;
    if (added ? !(keys.peak > 0.0) || keys.under.size() != at.size()
              : keys.byAlpha.size() != at.size())
        return;
    const f64 alphaLevel = keys.level[3];
    const f64 before =
        added ? keys.error
              : std::max(keys.colour.error, alphaLevel > 0.0 ? keys.alpha.error / alphaLevel : 0.0);
    if (!(before > kFlipbookMiss))
        return;
    const FlipbookTarget target = TargetOf(keys, at);
    // An atlas walked over life keeps its walk, each cell its own; one cell
    // held is that cell, walked as a fresh bake.
    const bool atlas = record.flipbookColumns > 0 && record.flipbookRows > 0;
    const FlipbookWalk own{record.flipbookStartInitIndex, record.flipbookStartStopIndex,
                           record.flipbookEndInitIndex, record.flipbookMidTime};
    const bool walks = atlas && !(own.start == own.mid && own.mid == own.end);
    CellGrid grid{};
    FlipbookFit best;
    if (walks) {
        grid = {static_cast<u32>(record.flipbookColumns) * record.flipbookRows,
                record.flipbookColumns, record.flipbookRows};
        best = FitFlipbook(target, grid.cells, &own);
    } else {
        bool any = false;
        for (const CellGrid& g : kCellGrids) {
            FlipbookFit b = FitFlipbook(target, g.cells);
            if (!any || b.error < best.error || b.error <= kTau) {
                best = std::move(b);
                grid = g;
                any = true;
            }
            if (best.error <= kTau)
                break;
        }
    }
    if (!(best.error <= kFlipbookGain * before))
        return;
    LifeFlipbook bake;
    bake.keysAlone = record;
    bake.texture = look.texture;
    bake.atlasColumns = atlas ? record.flipbookColumns : 1;
    bake.atlasRows = atlas ? record.flipbookRows : 1;
    bake.columns = grid.columns;
    bake.rows = grid.rows;
    for (u32 c = 0; c < grid.cells; ++c)
        bake.from.push_back(walks ? c : atlas ? own.start : 0);
    bake.multiply = best.multiply;
    bake.error = best.error;
    bake.before = before;
    keys.colour = best.colour;
    if (target.alpha)
        keys.alpha = best.alpha;
    WriteColour(record, keys, keys.colour);
    if (!walks) {
        record.flipbookColumns = static_cast<u16>(grid.columns);
        record.flipbookRows = static_cast<u16>(grid.rows);
        record.flipbookColumnFraction = 1.0f / static_cast<f32>(grid.columns);
        record.flipbookRowFraction = 1.0f / static_cast<f32>(grid.rows);
        record.flipbookStartInitIndex = 0;
        record.flipbookStartStopIndex = static_cast<u8>(best.walk.mid);
        record.flipbookEndInitIndex = record.flipbookEndStopIndex = static_cast<u8>(grid.cells - 1);
        record.flipbookMidTime = static_cast<f32>(best.walk.midTime);
    }
    char line[240];
    std::snprintf(line, sizeof(line),
                  "colour: baked into %u cells walked over life%s (its keys over it, each cell "
                  "the share of them it shows), off by %.2f (keys alone: %.2f)",
                  grid.cells, walks ? " on its atlas's own walk" : "", best.error, before);
    bake.said = d.l.ledger.Restate(Note::ColourMissed, line, Note::ColourBaked);
    d.flipbook = std::move(bake);
}

} // namespace whiteout::flakes::corn_fit

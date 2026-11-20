// The life flipbooks a model keeps (P4.6, Q3, D§20.2 H3): within its budget,
// the one that wins back the least error a byte given up first; each kept
// named for the texture the export writes beside the model, the rest drawn by
// their keys alone.

#include "host_plan.h"

#include <whiteout/models/wem/materials/texture.h>

#include <algorithm>

namespace whiteout::flakes::corn_fit {

namespace {

/// A side of a cell, and of each of its mips, is whole blocks of this.
constexpr u32 kBlock = 4;

/// Whether two records' flipbooks are one texture: a renderer's, laid beside
/// each of its records.
bool OneTexture(const LifeFlipbook& a, const LifeFlipbook& b) {
    return a.texture == b.texture && a.columns == b.columns && a.rows == b.rows &&
           a.atlasColumns == b.atlasColumns && a.atlasRows == b.atlasRows && a.from == b.from &&
           a.multiply == b.multiply;
}

/// @p record's colour and walk as its keys alone drew them, @p was.
void DrawByKeys(m3::ParticleEmitter& record, const m3::ParticleEmitter& was) {
    record.colorStart = was.colorStart;
    record.colorMid = was.colorMid;
    record.colorEnd = was.colorEnd;
    record.colorRandomEnable = was.colorRandomEnable;
    record.colorStartRandom = was.colorStartRandom;
    record.colorMidRandom = was.colorMidRandom;
    record.colorEndRandom = was.colorEndRandom;
    record.colorMidTime = was.colorMidTime;
    record.alphaMidTime = was.alphaMidTime;
    record.colorMidHoldTime = was.colorMidHoldTime;
    record.alphaMidHoldTime = was.alphaMidHoldTime;
    record.colorSmoothing = was.colorSmoothing;
    record.flipbookStartInitIndex = was.flipbookStartInitIndex;
    record.flipbookStartStopIndex = was.flipbookStartStopIndex;
    record.flipbookEndInitIndex = was.flipbookEndInitIndex;
    record.flipbookEndStopIndex = was.flipbookEndStopIndex;
    record.flipbookMidTime = was.flipbookMidTime;
    record.flipbookColumns = was.flipbookColumns;
    record.flipbookRows = was.flipbookRows;
    record.flipbookColumnFraction = was.flipbookColumnFraction;
    record.flipbookRowFraction = was.flipbookRowFraction;
}

/// One texture a model's flipbooks would write: the records of one layer of
/// one fit it lies beside, what it takes, and the error it wins back.
struct Written {
    EffectFit* fit = nullptr;
    std::size_t layer = 0;
    std::vector<std::size_t> records;
    /// Of its layer's flipbook textures, which (the ledger says each in turn).
    std::size_t ordinal = 0;
    u64 bytes = 0;
    f64 gain = 0.0;
    bool kept = false, over = false;
};

/// What the @p n-th flipbook a model writes is called: beside the texture it
/// tints as the model names that, `<stem>_life<n>.dds`.
std::string NameOf(const std::string& tinted, std::size_t n) {
    const std::size_t slash = tinted.find_last_of("/\\");
    const std::size_t dot = tinted.rfind('.');
    const std::string stem = dot != std::string::npos && (slash == std::string::npos || dot > slash)
                                 ? tinted.substr(0, dot)
                                 : tinted;
    return stem + "_life" + std::to_string(n) + ".dds";
}

} // namespace

std::array<u32, 2> FlipbookCellSize(const LifeFlipbook& flipbook, std::array<u32, 2> size) {
    const std::array<u32, 2> across{std::max(flipbook.atlasColumns, 1u),
                                    std::max(flipbook.atlasRows, 1u)};
    std::array<u32, 2> cell{};
    for (std::size_t i = 0; i < 2; ++i)
        cell[i] =
            std::max(kBlock, std::min(size[i] / across[i], kFlipbookCellMost) / kBlock * kBlock);
    return cell;
}

u64 FlipbookBytes(const LifeFlipbook& flipbook, std::array<u32, 2> size) {
    std::array<u32, 2> cell = FlipbookCellSize(flipbook, size);
    u64 bytes = 0;
    for (;;) {
        bytes += u64{flipbook.columns} * cell[0] * flipbook.rows * cell[1];
        if (cell[0] <= kBlock || cell[1] <= kBlock)
            return bytes;
        cell = {cell[0] / 2, cell[1] / 2};
    }
}

void KeepFlipbooks(HostPlan& host) {
    // The fits the nodes draw, each once.
    std::set<const EffectFit*> drawn;
    for (const NodePlan& plan : host.plans)
        if (plan.fit != nullptr)
            drawn.insert(plan.fit);
    std::vector<EffectFit*> fits;
    for (auto& [key, fit] : host.fitted)
        if (drawn.count(&fit) != 0)
            fits.push_back(&fit);
    for (auto& [key, fit] : host.framedFits)
        if (drawn.count(&fit) != 0)
            fits.push_back(&fit);
    CornFlipbooks* out = host.flipbooks;
    std::vector<Written> textures;
    for (EffectFit* fit : fits)
        for (std::size_t l = 0; l < fit->layers.size(); ++l) {
            const LayerFit& layer = fit->layers[l];
            std::size_t ordinal = 0;
            for (std::size_t k = 0; k < layer.flipbooks.size(); ++k) {
                const LifeFlipbook& flipbook = layer.flipbooks[k];
                if (flipbook.Cells() == 0)
                    continue;
                const auto same =
                    std::find_if(textures.begin(), textures.end(), [&](const Written& w) {
                        return w.fit == fit && w.layer == l &&
                               OneTexture(layer.flipbooks[w.records.front()], flipbook);
                    });
                if (same != textures.end()) {
                    same->records.push_back(k);
                    continue;
                }
                Written w{fit, l, {k}, ordinal++};
                const std::optional<std::array<u32, 2>> size =
                    out != nullptr && out->size ? out->size(flipbook.texture) : std::nullopt;
                w.kept = size.has_value();
                w.bytes = size ? FlipbookBytes(flipbook, *size) : 0;
                w.gain = flipbook.before - flipbook.error;
                textures.push_back(std::move(w));
            }
        }
    // Over the budget, the one that wins back the least a byte goes first.
    u64 total = 0;
    std::vector<std::size_t> order;
    for (std::size_t i = 0; i < textures.size(); ++i)
        if (textures[i].kept) {
            total += textures[i].bytes;
            order.push_back(i);
        }
    std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        return textures[a].gain * static_cast<f64>(textures[b].bytes) <
               textures[b].gain * static_cast<f64>(textures[a].bytes);
    });
    for (const std::size_t i : order) {
        if (out == nullptr || total <= out->budget)
            break;
        textures[i].kept = false;
        textures[i].over = true;
        total -= textures[i].bytes;
    }
    // The kept named; the rest drawn by their keys, their ledger as it was.
    // Each layer's lines say its flipbooks in turn, so they are found before
    // any is restated.
    std::vector<std::pair<LedgerLine*, const Written*>> restated;
    for (const Written& w : textures) {
        if (w.kept)
            continue;
        const std::string& name = w.fit->layers[w.layer].layer;
        std::size_t seen = 0;
        for (LedgerLine& line : w.fit->ledger)
            if (line.layer == name && line.note == Note::ColourBaked && seen++ == w.ordinal)
                restated.emplace_back(&line, &w);
    }
    for (const auto& [line, w] : restated) {
        const LifeFlipbook& flipbook = w->fit->layers[w->layer].flipbooks[w->records.front()];
        line->what = flipbook.said;
        line->note = flipbook.said.empty() ? Note::Other : Note::ColourMissed;
    }
    for (Written& w : textures) {
        LayerFit& layer = w.fit->layers[w.layer];
        if (w.kept) {
            const LifeFlipbook& first = layer.flipbooks[w.records.front()];
            const std::string name = NameOf(
                host.texture ? host.texture(first.texture) : first.texture, out->made.size());
            for (const std::size_t k : w.records)
                layer.flipbooks[k].name = name;
            out->made.push_back(layer.flipbooks[w.records.front()]);
            out->bytes += w.bytes;
            // Listed in the staged document, as every texture a record draws
            // is, so its material reads it.
            wem::TextureRef listed;
            listed.path = name;
            listed.key = wem::TexturePath{name};
            host.staged.textures.push_back(std::move(listed));
            continue;
        }
        for (const std::size_t k : w.records) {
            DrawByKeys(layer.particles[k].record, layer.flipbooks[k].keysAlone);
            layer.flipbooks[k] = LifeFlipbook{};
        }
        if (w.over)
            w.fit->ledger.push_back(
                {layer.layer, "colour: its life flipbook would pass the model's budget for them (" +
                                  std::to_string(out->budget >> 10) + " KB): its keys alone"});
    }
    // A line restated to nothing said is gone.
    for (EffectFit* fit : fits)
        std::erase_if(fit->ledger, [](const LedgerLine& l) { return l.what.empty(); });
}

} // namespace whiteout::flakes::corn_fit

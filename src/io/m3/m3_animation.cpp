#include "io/m3/m3_animation.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace whiteout::flakes::io {

namespace {

using ::whiteout::i32;
using ::whiteout::u16;
using ::whiteout::u32;

// The animRefs word: high half names the typed array, low half the block in
// it. Corpus-asserted rather than assumed — see m3_animation_test.
constexpr M3SdSlot SlotOfWord(u32 w) {
    const u32 hi = w >> 16;
    return hi <= 12u ? static_cast<M3SdSlot>(hi) : M3SdSlot::None;
}
constexpr u32 IndexOfWord(u32 w) {
    return w & 0xFFFFu;
}

// Bounds-check a resolved handle against the container that owns it, so a
// malformed chunk degrades to "no track" instead of an out-of-range read.
template <typename T>
bool InRange(const std::vector<::whiteout::m3::AnimBlock<T>>& arr, u32 i) {
    return i < arr.size();
}

bool HandleValidFor(const ::whiteout::m3::SubTrackContainer& stc, M3TrackHandle h) {
    switch (h.slot) {
    case M3SdSlot::Event:
        return InRange(stc.sdev, h.block);
    case M3SdSlot::Vec2:
        return InRange(stc.sd2v, h.block);
    case M3SdSlot::Vec3:
        return InRange(stc.sd3v, h.block);
    case M3SdSlot::Quat:
        return InRange(stc.sd4q, h.block);
    case M3SdSlot::Color:
        return InRange(stc.sdcc, h.block);
    case M3SdSlot::Float:
        return InRange(stc.sdr3, h.block);
    case M3SdSlot::U8:
        return InRange(stc.sdu8, h.block);
    case M3SdSlot::S16:
        return InRange(stc.sds6, h.block);
    case M3SdSlot::U16:
        return InRange(stc.sdu6, h.block);
    case M3SdSlot::S32:
        return InRange(stc.sds3, h.block);
    case M3SdSlot::U32:
        return InRange(stc.sdu3, h.block);
    case M3SdSlot::Flag:
        return InRange(stc.sdfg, h.block);
    case M3SdSlot::Bounds:
        return InRange(stc.sdmb, h.block);
    default:
        return false;
    }
}

std::span<const i32> TimesOf(const ::whiteout::m3::SubTrackContainer& stc, M3TrackHandle h) {
    switch (h.slot) {
    case M3SdSlot::Vec2:
        return stc.sd2v[h.block].timestamps;
    case M3SdSlot::Vec3:
        return stc.sd3v[h.block].timestamps;
    case M3SdSlot::Quat:
        return stc.sd4q[h.block].timestamps;
    case M3SdSlot::Color:
        return stc.sdcc[h.block].timestamps;
    case M3SdSlot::Float:
        return stc.sdr3[h.block].timestamps;
    case M3SdSlot::U8:
        return stc.sdu8[h.block].timestamps;
    case M3SdSlot::S16:
        return stc.sds6[h.block].timestamps;
    case M3SdSlot::U16:
        return stc.sdu6[h.block].timestamps;
    case M3SdSlot::S32:
        return stc.sds3[h.block].timestamps;
    case M3SdSlot::U32:
        return stc.sdu3[h.block].timestamps;
    case M3SdSlot::Flag:
        return stc.sdfg[h.block].timestamps;
    case M3SdSlot::Bounds:
        return stc.sdmb[h.block].timestamps;
    case M3SdSlot::Event:
        return stc.sdev[h.block].timestamps;
    default:
        return {};
    }
}

} // namespace

void M3AnimTables::Build(const ::whiteout::m3::Model& model,
                         std::span<const ::whiteout::m3::Model* const> attached) {
    rowOf_.clear();
    table_.clear();
    seqLayers_.clear();
    assets_.clear();
    stcs_.clear();
    seqs_.clear();

    // Pass 0: lay the assets out end to end. The model first, then each
    // attached file in attach order — StarCraft II's own layout, where a new
    // record's bases are the running maxima of every record already loaded
    // (`sub_1028819E0`). Order is what makes a global index decodable without a
    // search, so it is fixed here and nowhere else.
    assets_.reserve(attached.size() + 1);
    const auto addAsset = [&](const ::whiteout::m3::Model* m) {
        if (!m)
            return;
        Asset a;
        a.model = m;
        a.stcBase = static_cast<u32>(stcs_.size());
        a.seqBase = static_cast<u32>(seqs_.size());
        for (const auto& stc : m->subTrackCollections)
            stcs_.push_back(&stc);
        for (const auto& s : m->sequences)
            seqs_.push_back(&s);
        a.seqEnd = static_cast<u32>(seqs_.size());
        assets_.push_back(a);
    };
    addAsset(&model);
    for (const ::whiteout::m3::Model* m : attached)
        addAsset(m);

    stcCount_ = static_cast<u16>((std::min<std::size_t>)(stcs_.size(), 0xFFFFu));

    // Pass 1: every animId any container drives gets a dense row. An attached
    // file contributes rows for ids the model never animates itself; those rows
    // simply go unread, which is the same outcome as StarCraft II allocating a
    // slot only for ids present in the model's sorted AnimRef list.
    for (const auto* stc : stcs_)
        for (u32 id : stc->animIds)
            if (id != 0)
                rowOf_.emplace(id, static_cast<i32>(rowOf_.size()));

    if (rowOf_.empty() || stcCount_ == 0)
        return;

    // Pass 2: fill the (row × container) grid.
    table_.assign(rowOf_.size() * stcCount_, M3TrackHandle{});
    for (u16 s = 0; s < stcCount_; ++s) {
        const auto& stc = *stcs_[s];
        const std::size_t n = (std::min)(stc.animIds.size(), stc.animRefs.size());
        for (std::size_t k = 0; k < n; ++k) {
            const u32 id = stc.animIds[k];
            if (id == 0)
                continue;
            const auto it = rowOf_.find(id);
            if (it == rowOf_.end())
                continue;
            M3TrackHandle h;
            h.slot = SlotOfWord(stc.animRefs[k]);
            h.block = IndexOfWord(stc.animRefs[k]);
            if (!h.Valid() || !HandleValidFor(stc, h))
                continue;
            table_[static_cast<std::size_t>(it->second) * stcCount_ + s] = h;
        }
    }

    // Pass 3: per sequence, the containers that drive it, priority-desc.
    //
    // The group array is parallel to the sequence array — group i names the
    // containers for sequence i. Groups are read from the file that owns the
    // sequence and rebased into the global space: a `.m3a`'s sequence drives
    // its *own* containers, never the model's.
    seqLayers_.resize(seqs_.size());
    for (const Asset& a : assets_) {
        const auto& groups = a.model->animationGroups;
        for (u32 q = a.seqBase; q < a.seqEnd; ++q) {
            const std::size_t local = q - a.seqBase;
            if (local >= groups.size())
                break;
            auto& out = seqLayers_[q];
            for (u32 idx : groups[local].subtrackIndices) {
                const std::size_t global = static_cast<std::size_t>(a.stcBase) + idx;
                if (idx >= a.model->subTrackCollections.size() || global >= stcCount_)
                    continue;
                const auto& stc = a.model->subTrackCollections[idx];
                LayerDef d;
                d.stc = static_cast<u16>(global);
                d.priority = stc.animPriority;
                d.transparent = stc.runsConcurrent != 0;
                out.push_back(d);
            }
            // Stable, so containers of equal priority keep their authored order.
            std::stable_sort(out.begin(), out.end(), [](const LayerDef& x, const LayerDef& y) {
                return x.priority > y.priority;
            });
        }
    }
}

i32 M3AnimTables::AssetOfSequence(i32 sequence) const {
    if (sequence < 0 || static_cast<std::size_t>(sequence) >= seqs_.size())
        return -1;
    const u32 q = static_cast<u32>(sequence);
    for (std::size_t i = assets_.size(); i-- > 0;)
        if (q >= assets_[i].seqBase)
            return static_cast<i32>(i);
    return -1;
}

i32 M3AnimTables::DurationOf(u16 stc, M3TrackHandle h) const {
    const ::whiteout::m3::SubTrackContainer* coll = StcAt(stc);
    if (!h.Valid() || !coll)
        return 0;
    const std::span<const i32> times = TimesOf(*coll, h);
    return times.empty() ? 0 : times.back();
}

std::vector<::whiteout::u8> CoveredLayers(std::span<const M3Layer> layers) {
    // The order BuildLayers walks them in.
    std::vector<std::size_t> order(layers.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::stable_sort(order.begin(), order.end(),
                     [&](std::size_t a, std::size_t b) { return layers[a].priority > layers[b].priority; });
    std::vector<::whiteout::u8> covered(layers.size(), 0);
    std::vector<u16> claimed;
    ::whiteout::f32 budget = kM3StartBudget;
    for (const std::size_t i : order) {
        const M3Layer& l = layers[i];
        if (budget <= kM3BudgetEpsilon || std::find(claimed.begin(), claimed.end(), l.play) != claimed.end()) {
            covered[i] = 1;
            continue;
        }
        if (l.transparent)
            continue;
        budget -= l.weight;
        claimed.push_back(l.play);
    }
    return covered;
}

} // namespace whiteout::flakes::io

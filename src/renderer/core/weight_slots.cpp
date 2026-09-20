#include "core/weight_slots.h"

#include "core/weight_colour.h"

#include <algorithm>

namespace whiteout::flakes::renderer::core {

namespace {

// The mean of the members' colours, which is what a pseudo slot draws as: a
// group of bones has no one colour, and its mean at least sits between them.
u32 MeanColour(std::span<const i32> nodes) {
    if (nodes.empty())
        return WeightColour(-1);
    u32 r = 0;
    u32 g = 0;
    u32 b = 0;
    for (const i32 node : nodes) {
        const u32 colour = WeightColour(node);
        r += colour & 0xFFu;
        g += (colour >> 8) & 0xFFu;
        b += (colour >> 16) & 0xFFu;
    }
    const u32 n = static_cast<u32>(nodes.size());
    return (r / n) | ((g / n) << 8) | ((b / n) << 16);
}

bool Holds(std::span<const i32> nodes, i32 node) {
    return std::find(nodes.begin(), nodes.end(), node) != nodes.end();
}

} // namespace

WeightSlotTable BuildWeightSlotTable(const WeightPalette& palette, i32 viewNode) {
    WeightSlotTable table;
    const u32 slots = static_cast<u32>(
        std::min<usize>(palette.slotNode.size(), static_cast<usize>(kWeightSlotCount)));
    for (u32 slot = 0; slot < slots; ++slot) {
        const i32 node = palette.slotNode[slot];
        // One bone per direct slot, whether or not anything binds it.
        table.slots[slot] = (WeightColour(node) & kWeightSlotColourMask) | (1u << kWeightSlotCountShift);
    }
    for (const WeightPalette::Pseudo& pseudo : palette.pseudoSlots) {
        if (pseudo.slot < 0 || static_cast<u32>(pseudo.slot) >= kWeightSlotCount)
            continue;
        const u32 count = static_cast<u32>(std::min<usize>(pseudo.nodes.size(), 15));
        table.slots[static_cast<u32>(pseudo.slot)] =
            (MeanColour(pseudo.nodes) & kWeightSlotColourMask) | (count << kWeightSlotCountShift);
    }
    MarkWeightBone(table, palette, viewNode);
    return table;
}

void MarkWeightBone(WeightSlotTable& table, const WeightPalette& palette, i32 viewNode) {
    for (u32 slot = 0; slot < kWeightSlotCount; ++slot)
        table.slots[slot] &= ~kWeightSlotIsViewBone;
    if (viewNode < 0)
        return;
    const u32 slots = static_cast<u32>(
        std::min<usize>(palette.slotNode.size(), static_cast<usize>(kWeightSlotCount)));
    for (u32 slot = 0; slot < slots; ++slot) {
        if (palette.slotNode[slot] == viewNode)
            table.slots[slot] |= kWeightSlotIsViewBone;
    }
    // A pseudo slot holds the bone when the group does; the shader divides the
    // lane's weight by the slot's bone count, which is the share the game
    // gives each member of the group.
    for (const WeightPalette::Pseudo& pseudo : palette.pseudoSlots) {
        if (pseudo.slot < 0 || static_cast<u32>(pseudo.slot) >= kWeightSlotCount)
            continue;
        if (Holds(pseudo.nodes, viewNode))
            table.slots[static_cast<u32>(pseudo.slot)] |= kWeightSlotIsViewBone;
    }
}

} // namespace whiteout::flakes::renderer::core

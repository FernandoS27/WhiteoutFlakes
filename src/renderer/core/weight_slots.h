#pragma once

// What each palette slot stands for, for the weight views
// (EDIT_MODE_SKIN_DESIGN.md §4.1). Device-free.
//
// The overlay's vertex record already holds the four weights and the four
// palette SLOTS the surface is skinned with, so every weight view is a function
// of data the overlay has — except for one thing the slots alone do not say:
// which bone a slot stands for. Three cases exist
// (`animation::DecidePaletteLayoutAndRewrite`):
//
//   * Path A — one palette for the whole actor. A slot below the node count IS
//     the renderer's hierarchy node index.
//   * Path B — a palette per geoset. A slot is an index into that geoset's
//     `subsetNodeIndices`, which only the CPU holds.
//   * A pseudo slot — a classic group of more than four bones, drawn through
//     one slot holding the group's mean matrix. 14 shipped SD files use them,
//     up to 83 in one file, and one bone sits in as many as 41: a short
//     per-draw list could not name them, so this table does.
//
// The table is built once, at spawn or when a geoset's palette changes, and the
// view's bone is rewritten in one pass over 256 entries.

#include "whiteout/flakes/types.h"

#include <span>
#include <vector>

namespace whiteout::flakes::renderer::core {

// Which vertices the weight view puts a dot on (EDIT_MODE_SKIN_DESIGN.md §2.5,
// §4.3). A dense mesh's every-vertex dots cover the surface they are drawn over,
// so the default is the ones that are something.
enum class WeightPoints : u32 {
    Selected = 0, ///< Selected, hovered, locked or flagged — a vertex with a state.
    All = 1,
    None = 2,
};

// What the overlay draws where a weight view is on.
enum class WeightViewMode : u32 {
    Off = 0,
    Bone,       ///< The view's bone's weight, on a ramp.
    Influences, ///< Every lane's slot colour, blended by weight.
    Count,      ///< How many bones the vertex binds.
    Problems,   ///< The host's Flagged state bit.
    Stretch,    ///< How far each face's edges are stretched against rest.
    Count_,
};

// Which weight picture an actor's overlay draws, in every geometry mode.
// State, not policy: the renderer resolves `node` into each palette's table and
// is never told why (EDIT_MODE_SKIN_DESIGN.md §4.1).
struct WeightView {
    WeightViewMode mode = WeightViewMode::Off;
    i32 node = -1;      ///< The renderer hierarchy node the Bone view shows.
    f32 opacity = 0.8f; ///< How strongly the tint covers the surface.
    bool contours = false;
    u8 limit = 4; ///< The profile's influence limit, for the Count view.
    WeightPoints points = WeightPoints::Selected;

    bool operator==(const WeightView&) const = default;
    bool On() const {
        return mode != WeightViewMode::Off;
    }
};

// MeshOverlayCbData::weightView (ctl.w in the shader):
//   bits  0-2   the mode
//   bit   3     contours
//   bits  4-11  the opacity, 0..255
//   bits 12-15  the Count view's limit, 1..8
//   bits 16-17  which vertices get a dot (`WeightPoints`)
inline constexpr u32 kWeightViewModeMask = 7u;
inline constexpr u32 kWeightViewContours = 8u;
inline constexpr u32 kWeightViewOpacityShift = 4u;
inline constexpr u32 kWeightViewLimitShift = 12u;
inline constexpr u32 kWeightViewPointsShift = 16u;
inline constexpr u32 kWeightViewPointsMask = 3u;

inline constexpr u32 PackWeightView(const WeightView& view) {
    const f32 clamped = view.opacity < 0.0f ? 0.0f : (view.opacity > 1.0f ? 1.0f : view.opacity);
    const u32 opacity = static_cast<u32>(clamped * 255.0f + 0.5f);
    const u32 limit = view.limit == 0 ? 1u : (view.limit > 15u ? 15u : view.limit);
    return (static_cast<u32>(view.mode) & kWeightViewModeMask) |
           (view.contours ? kWeightViewContours : 0u) | (opacity << kWeightViewOpacityShift) |
           (limit << kWeightViewLimitShift) |
           ((static_cast<u32>(view.points) & kWeightViewPointsMask) << kWeightViewPointsShift);
}

// One entry per palette slot; a palette is 256 slots everywhere
// (`animation::kActorPaletteCap`).
//
//   bits  0-23  the slot's colour: `WeightColour(node)`, or a pseudo slot's
//               members' mean;
//   bits 24-27  how many bones the slot stands for: 1, or 5 to 8 for a pseudo
//               slot;
//   bit  28     the slot holds the Bone view's bone.
inline constexpr u32 kWeightSlotCount = 256;
inline constexpr u32 kWeightSlotColourMask = 0x00FFFFFFu;
inline constexpr u32 kWeightSlotCountShift = 24u;
inline constexpr u32 kWeightSlotCountMask = 0x0F000000u;
inline constexpr u32 kWeightSlotIsViewBone = 0x10000000u;

struct WeightSlotTable {
    u32 slots[kWeightSlotCount] = {};

    bool operator==(const WeightSlotTable& other) const {
        for (u32 i = 0; i < kWeightSlotCount; ++i)
            if (slots[i] != other.slots[i])
                return false;
        return true;
    }
};

// What one palette holds, as the CPU knows it.
//
// `slotNode` is per slot: the renderer hierarchy node it stands for, or -1 for
// a slot nothing binds. On Path A the caller passes the identity over the
// nodes; on Path B, the geoset's `subsetNodeIndices`.
//
// `pseudoSlots` names the slots that stand for a group of bones, with the
// group's members. On Path A those are `globalGroupAverages`; on Path B, the
// geoset layout's `groupAverages`, whose `pseudoSlot` is already local.
struct WeightPalette {
    std::span<const i32> slotNode;
    struct Pseudo {
        i32 slot = -1;
        std::span<const i32> nodes;
    };
    std::span<const Pseudo> pseudoSlots;
};

// Builds the table: every slot's colour and bone count, and bit 28 for the
// slots that hold `viewNode` (a pseudo slot does when it has the node among
// its members, and the shader then divides by the count).
WeightSlotTable BuildWeightSlotTable(const WeightPalette& palette, i32 viewNode);

// Rewrites bit 28 alone, which is all a change of bone moves.
void MarkWeightBone(WeightSlotTable& table, const WeightPalette& palette, i32 viewNode);

} // namespace whiteout::flakes::renderer::core

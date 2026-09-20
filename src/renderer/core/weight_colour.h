#pragma once

// The colour a bone is drawn in (EDIT_MODE_SKIN_DESIGN.md §4.1-4.2).
//
// One implementation, in C++, filling both the overlay's slot table and the
// panel's swatches — so a bone's colour in the viewport and in the bone list
// cannot disagree. The shader never hashes a node.

#include "whiteout/flakes/types.h"

namespace whiteout::flakes::renderer::core {

// Packed r | g << 8 | b << 16, as Actor::teamColor and the background setting
// store a colour.
//
// The hue comes off a fixed wheel, and the saturation and value off three
// tiers each, so neighbouring bones land far apart and every colour reads
// against the surface. A negative node is grey: no bone.
inline constexpr u32 WeightColour(i32 node) {
    if (node < 0)
        return 0x808080u;
    // The golden-ratio wheel: consecutive indices step about 137 degrees
    // apart, which is as far as a sequence of hues can spread. The saturation
    // and value then step through three tiers, so neighbouring rungs of the
    // wheel differ in more than hue and no two of the first hundred bones read
    // alike.
    const u32 index = static_cast<u32>(node);
    const f32 hue = static_cast<f32>((index * 40503u) & 0xFFFFu) / 65536.0f;
    const f32 s = 0.55f + 0.14f * static_cast<f32>(index % 3u);
    const f32 v = 0.98f - 0.13f * static_cast<f32>((index / 3u) % 3u);
    const f32 x = (hue - static_cast<f32>(static_cast<i32>(hue))) * 6.0f;
    const i32 sector = static_cast<i32>(x);
    const f32 f = x - static_cast<f32>(sector);
    const f32 p = v * (1.0f - s);
    const f32 q = v * (1.0f - s * f);
    const f32 t = v * (1.0f - s * (1.0f - f));
    f32 r = v;
    f32 g = t;
    f32 b = p;
    switch (sector % 6) {
    case 0:
        r = v, g = t, b = p;
        break;
    case 1:
        r = q, g = v, b = p;
        break;
    case 2:
        r = p, g = v, b = t;
        break;
    case 3:
        r = p, g = q, b = v;
        break;
    case 4:
        r = t, g = p, b = v;
        break;
    default:
        r = v, g = p, b = q;
        break;
    }
    const auto byte = [](f32 c) {
        const i32 value = static_cast<i32>(c * 255.0f + 0.5f);
        return static_cast<u32>(value < 0 ? 0 : (value > 255 ? 255 : value));
    };
    return byte(r) | (byte(g) << 8) | (byte(b) << 16);
}

} // namespace whiteout::flakes::renderer::core

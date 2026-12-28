// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

#pragma once

// What StarCraft II takes of a layer's fields at rest, a zero at its word
// (0x1028ABC80), as the renderer's `io::M3Layer…` do: the multiply under flag
// 0x40 alone, the add under 0x80, and the map alpha and a solid layer's colour
// where they differ from their null, else one and black.
//
// And of a material's three HDR environment multipliers: none of them unless
// the diffuse or the specular one is above zero (0x102B36F9C).

#include <whiteout/models/wem/native/m3_native.h>

#include <array>

namespace whiteout::flakes::sc2layer {

using Layer = ::whiteout::models::wem::native::M3TextureLayer;

constexpr ::whiteout::u32 kReadsMultiply = 0x40u;
constexpr ::whiteout::u32 kReadsAdd = 0x80u;

inline bool Reads(const Layer& layer, ::whiteout::u32 flag) {
    return (static_cast<::whiteout::u32>(layer.flags) & flag) != 0;
}

/// Sets the flag that makes the game read a value just written.
inline void MakeRead(Layer& layer, ::whiteout::u32 flag) {
    layer.flags = static_cast<decltype(layer.flags)>(static_cast<::whiteout::u32>(layer.flags) | flag);
}

inline ::whiteout::f32 Multiply(const Layer& layer) {
    return Reads(layer, kReadsMultiply) ? layer.rgbMultiply.initValue : 1.0f;
}

inline ::whiteout::f32 Add(const Layer& layer) {
    return Reads(layer, kReadsAdd) ? layer.rgbAdd.initValue : 0.0f;
}

inline ::whiteout::f32 MapAlpha(const Layer& layer) {
    return layer.mapAlpha.initValue != layer.mapAlpha.nullValue ? layer.mapAlpha.initValue : 1.0f;
}

/// Red, green, blue, alpha, 0 to 1.
inline std::array<::whiteout::f32, 4> Colour(const Layer& layer) {
    const auto& c = layer.color.initValue;
    const auto& none = layer.color.nullValue;
    if (c.r == none.r && c.g == none.g && c.b == none.b && c.a == none.a)
        return {0.0f, 0.0f, 0.0f, 0.0f};
    return {c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, c.a / 255.0f};
}

/// What the reflection is scaled by, for a target that holds one number: the lit
/// part as under a diffuse light of one.
inline ::whiteout::f32 EnvironmentScale(const ::whiteout::models::wem::native::M3Standard& m) {
    if (m.hdrEnvironmentDiffuse <= 0.0f && m.hdrEnvironmentSpecular <= 0.0f)
        return 1.0f;
    return m.hdrEnvironmentConstant + m.hdrEnvironmentDiffuse;
}

} // namespace whiteout::flakes::sc2layer

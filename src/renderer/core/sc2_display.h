#pragma once

// StarCraft II's colour grading, device-free: the 16³ colour map its tonemap
// ends in (hdr.fx, b_useColorMapping). The game fills it from the frame's light
// (sc2.i64 4.8: fill 0x102838380, one cell 0x102837B40) each time the light's
// Colorization fields change, 8 bits a channel. Cell i stands for i * 16 / 255,
// so the last one is 240 and nothing leaves the frame brighter than its grade.
//
// The `Variations` of six main-menu lights, a list of selective-colour steps
// after the fields, are not read: no light the viewer shades with has one.

#include "whiteout/flakes/types.h"

#include <vector>

namespace whiteout::flakes::renderer::core {

/// A CLight's Colorization fields, under their names in lightdata.xml.
struct Sc2Grade {
    /// Blend towards one tint (hue, saturation) instead of adding the hue, the
    /// saturation and the lightness.
    bool colorize = false;
    f32 inputLow = 0.0f, inputHigh = 1.0f, inputGamma = 1.0f;
    f32 outputLow = 0.0f, outputHigh = 1.0f;
    f32 brightness = 1.0f;
    /// The tonemap's too, except Filmic's.
    f32 contrast = 1.0f;
    f32 hue = 0.0f, saturation = 0.0f, lightness = 0.0f;
    f32 blend = 0.5f;

    bool operator==(const Sc2Grade&) const = default;
};

inline constexpr i32 kSc2GradeSize = 16;

/// One display colour through @p grade, as the game's CPU makes a cell.
void Sc2GradeColor(const Sc2Grade& grade, const f32 in[3], f32 out[3]);

/// The colour map as the GPU reads it: RGBA8, red fastest, one 16 x 16 layer
/// per blue step.
struct Sc2GradeTable {
    Sc2Grade grade;
    std::vector<u8> texels;

    explicit Sc2GradeTable(const Sc2Grade& of);

    /// The tonemap's last step: @p in, a display colour, through the map.
    void Apply(const f32 in[3], f32 out[3]) const;
    /// The colour Apply maps onto @p d. Where the map reaches nothing like it
    /// (white, a saturated colour under a tint), the nearest it has.
    void Invert(const f32 d[3], f32 out[3]) const;
};

} // namespace whiteout::flakes::renderer::core

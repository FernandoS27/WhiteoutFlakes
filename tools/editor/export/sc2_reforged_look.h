// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

#pragma once

// ============================================================================
// StarCraft II's surface as Warcraft III Reforged can show it, found by trying.
//
// No formula takes one game's material to the other's: StarCraft II adds up its
// light in gamma space, tones it by luminance and lays its highlight on top in
// a colour of its own; Reforged lights in linear, reads the reflectance out of
// the albedo and mixes the team colour in by the brightest channel. So both
// games' shading of a small ball is run here, under each game's own noon, and
// the base colour, roughness, metalness and team mask are the ones whose ball
// comes nearest, over a full turn and four team colours.
//
// That is solved for the few dozen colours a material is made of. A texel gets
// a direct estimate plus what the solution changed for the colours nearest it,
// so the art keeps all of its detail.
//
// The measurements and what was tried: specs/SC2_REFORGED_LOOK_RESEARCH.md.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/textures/pbr_bake.h>
#include <whiteout/textures/texture.h>

#include <memory>
#include <optional>

namespace whiteout::flakes {

/// One StarCraft II standard material, every map over its diffuse's
/// coordinates. The inputs are read as the game reads them, undecoded, whatever
/// their `srgb` says. An absent colour is its constant, black unless set.
struct Sc2LookSource {
    using ColorInput = ::whiteout::textures::pbr::ColorInput;
    using ScalarInput = ::whiteout::textures::pbr::ScalarInput;

    bool heroes = false;        ///< Lit by Heroes' light, not StarCraft II's.
    bool doubleLambert = false; ///< `DoubleLambert`: the lights reach only half as far round.

    ColorInput diffuse;
    bool teamMasked = false; ///< The team colour shows by one less the diffuse's alpha.
    ColorInput decal;
    ::whiteout::textures::pbr::DecalOp decalOp = ::whiteout::textures::pbr::DecalOp::Mod;

    ColorInput specular; ///< Its gain the material's HDR multiplier.
    f32 exponent = 20.0f;
    ScalarInput gloss{nullptr, ::whiteout::textures::Channel::A, false, 1.0f};
    bool simulateRoughness = false;

    /// What an `Add` reflection adds: a cube or a sphere map, tinted, by a mask.
    const ::whiteout::textures::Texture* reflection = nullptr;
    f32 reflectionTint[3] = {1.0f, 1.0f, 1.0f};
    f32 reflectionBias = 0.0f;
    ColorInput reflectionMask;

    /// A `TeamColor*Add` emissive: how much of the team colour it adds.
    ScalarInput teamGlow;
    /// The light an additive emissive beside it adds, which shares its map.
    ColorInput glow;

    /// The black Fresnel the layer will wear, which the solution allows for.
    f32 rim = 0.0f;
};

/// A glow the ORM's team mask colours: the emissive map and its gain.
struct Sc2LookGlow {
    ::whiteout::textures::Texture map;
    f32 gain = 1.0f;
    f32 teamShare = 1.0f; ///< Of its light; the rest is the emissive beside it.
};

class Sc2ReforgedLook {
public:
    /// Solves the material; @p source's textures must outlive this.
    explicit Sc2ReforgedLook(const Sc2LookSource& source);
    ~Sc2ReforgedLook();
    Sc2ReforgedLook(Sc2ReforgedLook&&) noexcept;
    Sc2ReforgedLook& operator=(Sc2ReforgedLook&&) noexcept;

    /// Overwrites the roughness, the metalness and the team mask of @p orm, an
    /// RGBA8 map of any size, and leaves its occlusion. Where the material has a
    /// team glow the mask opens under it and the glow comes back, as large.
    std::optional<Sc2LookGlow> PaintOrm(::whiteout::textures::Texture& orm);

    /// Overwrites the colour of @p base, sRGB, and leaves its alpha.
    void PaintBase(::whiteout::textures::Texture& base);

private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace whiteout::flakes

#pragma once

// D4Persona — the colours of a player's body: skin, hair, eyes, marking and
// makeup, as `CBActor_WriteActorParams` (0x140C91A70) writes them into CBActor
// rows 8, 9 and 13..25, and the four textures they add.
//
// Only what the outfit chooses is set. The rest keeps the rows a material was
// built with, the game's for an actor with no persona (FillD4GameActorData), so
// an outfit that chooses nothing has no persona and draws as it did.

#include "renderer/profiles/diablo4/d4_game_constants.h"
#include "whiteout/flakes/types.h"

#include <array>
#include <memory>

namespace whiteout::sno::d4 {
struct Actor;
class Game;
struct Material;
struct ShaderPass;
} // namespace whiteout::sno::d4

namespace whiteout::flakes::io {
struct D4PlayerDesc;
}

namespace whiteout::flakes::renderer::profiles::diablo4 {

/// Which of a persona's textures a program's register reads.
enum class D4PersonaTexture : u8 {
    MarkingFace, ///< slot 228, on any other material: `snoMaskFace`
    MarkingBody, ///< slot 228, on a body material: `snoMaskBody`
    Makeup,      ///< slot 230
    EyeGlow,     ///< slot 233: the eyes' `snoEmissiveMask`
    None,
};
inline constexpr usize kD4PersonaTextures = 4;

/// The slot a skin material carries its colour for skin base @p base in: slot 1
/// for 0, and 234..236 for 1..3, which no program reads [inferred from their
/// names: a dark, a freckled and a vitiligo colour].
inline constexpr i32 D4SkinBaseSlot(i32 base) {
    return base >= 1 && base <= 3 ? 233 + base : 1;
}

/// @brief The persona texture slot @p slot of @p material's @p pass reads.
D4PersonaTexture D4PersonaTextureOf(const sno::d4::Material& material, const sno::d4::ShaderPass& pass, i32 slot);

struct D4Persona {
    static constexpr u32 kFirstRow = 8, kRows = 18; ///< 8..25
    std::array<Vector4f, kRows> rows{};
    /// Bit per lane of each row that is set.
    std::array<u8, kRows> lanes{};
    /// Texture SNOs, by D4PersonaTexture; -1 for none.
    std::array<i32, kD4PersonaTextures> textures{-1, -1, -1, -1};
    /// `eBase`: which of its colours a skin material draws (D4SkinBaseSlot).
    i32 skinBase = 0;

    void Set(u32 row, u32 lane, f32 value);
    void Set(u32 row, const Vector4f& value);
    /// Its lanes over @p cb's.
    void Fill(D4CbActor& cb) const;
};

/// @brief What @p outfit chooses for @p actor's body; null when it is nothing.
std::shared_ptr<const D4Persona> BuildD4Persona(const sno::d4::Game& game, const sno::d4::Actor& actor,
                                                const io::D4PlayerDesc& outfit);

} // namespace whiteout::flakes::renderer::profiles::diablo4

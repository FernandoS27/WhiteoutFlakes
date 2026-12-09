#pragma once

// D4ActorAppearance — an actor's dye block (P5.5).
//
// CBActor rows 26..57 as CBActor_WriteActorParams (0x140C91A70) uploads them:
// a DyeDefinition's 30 linear colours, region k's dark, mid and light at rows
// 3k..3k + 2 (regions 0..7 for the dye mask, 8..9 for VFX), then its 8
// roughness offsets, region k at [k / 4][k % 4]. Row 0's .w <= 0 turns the
// dyes off.

#include "whiteout/flakes/types.h"

#include <array>

namespace whiteout::sno::d4 {
struct Dye;
}

namespace whiteout::flakes::renderer::profiles::diablo4 {

struct D4ActorAppearance {
    std::array<Vector4f, 30> dye{};
    std::array<Vector4f, 2> roughness{};

    /// No dye: Dye_FillShaderConstants' defaults, rows (0, 0, 0, 1) with row
    /// 0's .w 0 and no roughness offset.
    static D4ActorAppearance Off();
    /// @p dye's samples and roughness offsets as stored.
    static D4ActorAppearance FromDye(const sno::d4::Dye& dye);

    bool On() const {
        return dye[0].w > 0.0f;
    }
};

} // namespace whiteout::flakes::renderer::profiles::diablo4

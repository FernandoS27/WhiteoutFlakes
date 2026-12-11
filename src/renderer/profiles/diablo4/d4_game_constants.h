#pragma once

// D4GameConstants — the constant buffers the game's G-buffer programs read
// (route B, D4_ROUTE_B_PLAN.md P12).
//
// The rows of the plan's §9 P10 and §10.1: the view's (CBStatic), the
// object's matrices (CBCommon), the material's values (CBCommon, CBAppearance,
// CBMatTex) and the actor's (CBActor). Matrices are row-vector (p' = p·M), as
// the engine's and Flakes' are. Free of the device: tools/d4_oracle/gbuffer
// fills its rows here too.

#include "renderer/profiles/diablo4/d4_actor_appearance.h"
#include "whiteout/flakes/types.h"

#include <array>
#include <map>
#include <string>

namespace whiteout::sno::d4 {
struct Material;
struct ShaderPass;
struct ShaderPerm;
} // namespace whiteout::sno::d4

namespace whiteout::flakes::renderer::profiles::diablo4 {

// Renderer_InitDeviceResources_CBTables' sizes, in 16-byte rows.
inline constexpr u32 kD4CbStaticRows = 113;     // b0
inline constexpr u32 kD4CbCommonRows = 80;      // b1
inline constexpr u32 kD4CbAppearanceRows = 16;  // b2
inline constexpr u32 kD4CbActorRows = 69;       // b3
inline constexpr u32 kD4CbBonesRows = 384;      // b5 and b6: 128 bones of 3 rows
inline constexpr u32 kD4CbMatTexRows = 192;     // b8
inline constexpr u32 kD4PaletteBones = kD4CbBonesRows / 3;

using D4CbStatic = std::array<Vector4f, kD4CbStaticRows>;
using D4CbCommon = std::array<Vector4f, kD4CbCommonRows>;
using D4CbAppearance = std::array<Vector4f, kD4CbAppearanceRows>;
using D4CbActor = std::array<Vector4f, kD4CbActorRows>;
using D4CbMatTex = std::array<Vector4f, kD4CbMatTexRows>;

struct D4GameView {
    /// The camera's view: right-handed, looking down -z.
    Matrix44f view = Matrix44f::identity();
    Matrix44f projection = Matrix44f::identity();
    /// Last frame's, for RT0's velocity; the current ones on a still frame.
    Matrix44f prevView = Matrix44f::identity();
    Matrix44f prevProjection = Matrix44f::identity();
};

/// @brief CBStatic: Vᵀ at 34..37, V_prevᵀ at 38..41, (V⁻¹)ᵀ at 42..45, Pᵀ at
///        72..75, P_prevᵀ at 80..83 and the
///        gradient scale at 107. The frame counter (10), jitter (52) and the
///        unread globals (54..56) stay 0.
void FillD4GameStatic(D4CbStatic& cb, const D4GameView& v);

/// @brief CBCommon's object rows: the rows of inverse(3×3 of W·V) at 6..8,
///        (W_prev·V_prev)ᵀ at 48..51 and (W·V)ᵀ at 56..59.
void FillD4GameObject(D4CbCommon& cb, const Matrix44f& world, const Matrix44f& prevWorld, const D4GameView& v);

/// The rows a material fixes; a draw copies them and adds its own.
struct D4GameMaterialRows {
    /// The pass's scalars from float 40, its vectors from row 36, the fade at
    /// 70.w and the alpha reference at 71.w.
    D4CbCommon common{};
    /// The appearance's box at 8 and 9, the flags at 10.y (2: two-sided) and
    /// the detail maps at 14 and 15.
    D4CbAppearance appearance{};
    /// UV slot k's transform at rows 4k and 4k + 1.
    D4CbMatTex matTex{};
};

/// @brief @p material's rows under @p pass and @p perm. @p scalars replaces a
///        scalar by name, as gameplay would set it.
D4GameMaterialRows BuildD4GameMaterialRows(const sno::d4::Material& material, const sno::d4::ShaderPass& pass,
                                           const sno::d4::ShaderPerm& perm, const Vector3f& boundsMin,
                                           const Vector3f& boundsMax,
                                           const std::map<std::string, f32>& scalars = {});

/// @brief CBActor: @p look's dyes at 26..57 and an actor at rest
///        (CBActor_WriteActorParams' defaults, §10.1).
void FillD4GameActor(D4CbActor& cb, const D4ActorAppearance& look);

} // namespace whiteout::flakes::renderer::profiles::diablo4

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
class Game;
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
inline constexpr u32 kD4CbOtherRows = 104;      // b4
inline constexpr u32 kD4CbBonesRows = 384;      // b5 and b6: 128 bones of 3 rows
inline constexpr u32 kD4CbMatTexRows = 192;     // b8
inline constexpr u32 kD4CbLightsRows = 747;     // b7
inline constexpr u32 kD4PaletteBones = kD4CbBonesRows / 3;

using D4CbStatic = std::array<Vector4f, kD4CbStaticRows>;
using D4CbCommon = std::array<Vector4f, kD4CbCommonRows>;
using D4CbAppearance = std::array<Vector4f, kD4CbAppearanceRows>;
using D4CbActor = std::array<Vector4f, kD4CbActorRows>;
using D4CbOther = std::array<Vector4f, kD4CbOtherRows>;
using D4CbMatTex = std::array<Vector4f, kD4CbMatTexRows>;
using D4CbLights = std::array<Vector4f, kD4CbLightsRows>;

struct D4LightRig;

/// The temporal anti-aliasing's part of a frame (D4Antialiasing): at rest with
/// it off, and on the first frame a target draws.
struct D4TemporalFrame {
    bool on = false;
    /// Which of the game's eight frames it is: the jitter's place, and the step
    /// of the dithers' blue noise.
    u32 phase = 0;
    /// This frame's shift and the last one's, NDC with y up: in the projections
    /// already, and taken off the velocities.
    Vector2f jitter{0.0f, 0.0f};
    Vector2f prevJitter{0.0f, 0.0f};
};

/// What the hair and skin lights read of the install's settings
/// (sno::d4::AvRenderSettings): CBStatic 0.z and 7..9. Neutral, with no empty
/// range, where the install has none.
struct D4LightSettings {
    f32 translucencyNormalOffset = 0.0f;
    Vector4f hairAlbedo{1.0f, 0.0f, 1.0f, 0.0f};
    Vector4f hairRim{1.0f, 1.0f, 1.0f, 1.0f};
    Vector4f hairScatter{1.0f, 1.0f, 0.0f, 0.0f};
};

struct D4GameView {
    /// The camera's view: right-handed, looking down -z.
    Matrix44f view = Matrix44f::identity();
    Matrix44f projection = Matrix44f::identity();
    /// Last frame's, for RT0's velocity; the current ones on a still frame.
    Matrix44f prevView = Matrix44f::identity();
    Matrix44f prevProjection = Matrix44f::identity();
    /// The bound target's size in pixels (CBStatic 47); 0 leaves the row 0.
    f32 width = 0.0f;
    f32 height = 0.0f;
    /// The sun: toward the light in world space, its linear colour and its
    /// intensity (D4LightRig's sunTint and sunIntensity). Zero leaves it dark.
    Vector3f sunDir{0.0f, 0.0f, 0.0f};
    Vector3f sunTint{0.0f, 0.0f, 0.0f};
    f32 sunIntensity = 0.0f;
    f32 timeOfDay = 0.0f; ///< 0 midnight, 0.5 noon.
    D4TemporalFrame temporal;
};

/// @brief CBStatic: Vᵀ at 34..37, V_prevᵀ at 38..41, (V⁻¹)ᵀ at 42..45, Pᵀ at
///        72..75, P_prevᵀ at 80..83, the eye at 48, the target's size at 46
///        and 47, the depth's unprojection into the view's z at 49 and 50, the
///        sun and the sky's atmosphere at 58..71, the time of day at 54, the
///        gradient scale at 107, and a still scene's world state: no player
///        (11, 12), the world view's start (13), no Helltide (55, 56), no named
///        globals (108, 109); the frame's phase at 10 and the two jitters at
///        52. The wetness (54.yz) and wind (89, 90) stay 0.
void FillD4GameStatic(D4CbStatic& cb, const D4GameView& v);

/// @brief CBStatic as the lights and the forward pass read it: FillD4GameStatic,
///        then the light scales (2, 3), @p settings' (0.z, 7..9), the depth's
///        unprojection again, its z times @p metresPerUnit (49, 50), and the
///        sun's shadow, none unless @p shadowed (53).
void FillD4GameLightStatic(D4CbStatic& cb, const D4GameView& v, f32 metresPerUnit, bool shadowed,
                           const D4LightSettings& settings = {});

/// @brief @p view and @p projection over @p units renderer units per game
///        unit: a game-unit point lands where its renderer-unit point did, at
///        the same depth.
void D4ToGameUnits(Matrix44f& view, Matrix44f& projection, f32 units);

/// @brief @p world's columns 0..2 over @p units: a model's world in the game's units.
Matrix44f D4WorldInGameUnits(Matrix44f world, f32 units);

/// @brief CBCommon 45..47, the global SH: @p rig's ambient.
void FillD4GameAmbientSh(D4CbCommon& cb, const D4LightRig& rig);

/// @brief CBCommon's object rows: Wᵀ at 2..5, the rows of inverse(3×3 of
///        W·V) at 6..8, (W_prev·V_prev)ᵀ at 48..51, (W⁻¹)ᵀ at 52..55, (W·V)ᵀ
///        at 56..59 and W's translation at 78.
void FillD4GameObject(D4CbCommon& cb, const Matrix44f& world, const Matrix44f& prevWorld, const D4GameView& v);

/// The rows a material fixes; a draw copies them and adds its own.
struct D4GameMaterialRows {
    /// The pass's scalars from float 40, its vectors from row 36, the fade at
    /// 70.w and the alpha reference at 71.w.
    D4CbCommon common{};
    /// The box's radius at 6 and centre at 7, the box at 8 and 9, no virtual
    /// texture at 11 and the detail maps at 14 and 15; a draw sets 5 and 10
    /// (FillD4GameLook).
    D4CbAppearance appearance{};
    /// UV slot k's transform at rows 4k and 4k + 1.
    D4CbMatTex matTex{};
    /// The actor rows the game's data fixes (FillD4GameActorData); a draw
    /// adds the actor's own (FillD4GameActor).
    D4CbActor actor{};
};

/// @brief @p material's rows under @p pass and @p perm. @p scalars replaces a
///        scalar by name, as gameplay would set it.
D4GameMaterialRows BuildD4GameMaterialRows(const sno::d4::Material& material, const sno::d4::ShaderPass& pass,
                                           const sno::d4::ShaderPerm& perm, const Vector3f& boundsMin,
                                           const Vector3f& boundsMax,
                                           const std::map<std::string, f32>& scalars = {});

/// @brief CBAppearance's rows of a draw's look. 5 (param 83), its times: .x
///        since the look was applied and .y since the actor froze, which
///        AppearanceInstance_InitLook_q starts together; @p time is both, a
///        viewer's actors taking their look as its scene starts. 10 (param 88,
///        DrawItem_DrawMesh_q): .y 2 when the look entry draws the sub-object
///        two-sided (SOA dwFlags 0x2).
void FillD4GameLook(D4CbAppearance& cb, f32 time, bool lookTwoSided);

/// @brief CBActor: @p look's dyes at 26..57 and an actor at rest
///        (CBActor_WriteActorParams' defaults, §10.1), a druid in form
///        @p druidForm (0 human, 1 bear, 2 wolf), its effect values
///        @p effect at 58 and its dissolve @p dissolve at 0.x
///        (D4SurfaceTable::EffectValues, EffectFade's z).
void FillD4GameActor(D4CbActor& cb, const D4ActorAppearance& look, u8 druidForm = 0,
                     const Vector4f& effect = {1.0f, 1.0f, 1.0f, 0.0f}, f32 dissolve = 1.0f);

/// @brief CBActor's rows from @p game's data: an actor with no persona's
///        fallback hair (8, 9), eyes (13..18) and marking (20..25), and
///        @p pass's BBE formulas at their defaults at 59, as with no actor to
///        evaluate them on (an unhurt one's HP 1, Bloody 0).
void FillD4GameActorData(D4CbActor& cb, const sno::d4::Game& game, const sno::d4::ShaderPass& pass);

/// @brief CBOther's world rows for a scene with no environment: calm water
///        (30..37), the shore's defaults on the clock @p time (38..40), no
///        virtual texture under @p view (42..45) and no force-sim push (46..49).
void FillD4GameOther(D4CbOther& cb, const Matrix44f& view, f32 time);

} // namespace whiteout::flakes::renderer::profiles::diablo4

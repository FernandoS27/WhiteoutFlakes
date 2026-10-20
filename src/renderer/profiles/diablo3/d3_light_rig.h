#pragma once

// Diablo III's lights, as the engine hands them to a program.
//
// `Render_UploadLightConstants` (S:0x71001DE680 / W:0x56DA20) walks the lights
// selected for a draw and writes each into its type's array of CBLights, in
// VIEW space and in the game's own units, scaling every light by the draw's
// MaterialColors (io::D3AmbientScale and its neighbours). The retail programs
// and the fallback shading both read the block this builds.
//
// A model viewer has no level, so the lights are one of the engine's own
// default rigs (D3LightRigs): the in-world hero light, or the friend panel's
// preview light. The host picks which through LightingMode.

#include "io/d3/d3_types.h"
#include "whiteout/flakes/enums.h"
#include "whiteout/flakes/types.h"

#include <whiteout/vector_types.h>

#include <memory>
#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes::io {
class IContentProvider;
}

namespace whiteout::flakes::renderer::profiles::diablo3 {

namespace d3n = ::whiteout::sno::d3::native;

/// @brief CBLights, byte for byte (d3_shaders types/cbuffers.slang): 6,192
///        bytes in HLSL packing, uploaded as is to every backend.
struct D3CBLights {
    struct Directional {
        Vector3f wv;
        f32 pad0;
        Vector4f colDiffuse;
        Vector4f colSpecular;
    };
    struct Point {
        Vector4f wp;
        Vector4f atten;
        Vector4f colAmbient;
        Vector4f colDiffuse;
        Vector4f colSpecular;
    };
    struct Oriented { // spot and cylindrical
        Vector3f wp;
        f32 pad0;
        Vector3f wv;
        f32 pad1;
        Vector4f radii;
        Vector4f colAmbient;
        Vector4f colDiffuse;
        Vector4f colSpecular;
    };
    struct PointLinear {
        Vector3f wp;
        f32 pad0;
        Vector4f colAmbient_radiiA;
        Vector4f colDiffuse_radiiB;
        Vector4f colSpecular;
    };
    Vector4f colAmbient;
    Directional lightDirectionals[16];
    Point lightPoints[16];
    Oriented lightSpots[16];
    Oriented lightCylindricals[16];
    PointLinear lightPointLinears[16];
    u32 numLights[4];
    f32 numLightsFloat[4];
};
static_assert(sizeof(D3CBLights) == 6192, "CBLights is 6,192 bytes");

/// @brief One light of a rig, in world space and the game's units, its colours
///        already ColorPath x FloatPath (`sub_71000A8B30`).
struct D3RigLight {
    d3n::LightType type = d3n::LightType::Point;
    Vector3f position = {0.0f, 0.0f, 0.0f};
    /// The light's forward axis, `quat * (0, 0, 1)`.
    Vector3f direction = {0.0f, 0.0f, 1.0f};
    f32 start = 0.0f;
    f32 end = 0.0f;
    f32 k0 = 1.0f, k1 = 0.0f, k2 = 0.0f;
    f32 cone0 = 0.0f, cone1 = 0.0f;
    Vector4f ambient = {0.0f, 0.0f, 0.0f, 0.0f};
    Vector4f diffuse = {0.0f, 0.0f, 0.0f, 0.0f};
    Vector4f specular = {0.0f, 0.0f, 0.0f, 0.0f};
};

/// @brief How many lights of each type a pass's program takes — its tags
///        0xA000A / 0xA0008 / 0xA0009 / 0xA000C / 0xA000D, registry defaults
///        0 / 1 / 0 / 1 / 7.
struct D3LightCaps {
    u32 directional = 0;
    u32 point = 1;
    u32 spot = 0;
    u32 cylindrical = 1;
    u32 pointLinear = 7;
};
D3LightCaps D3LightCapsOf(const d3n::RenderPass& pass);

/// @brief `Render_UploadLightConstants`, exactly: @p lights in selection order,
///        @p colors the draw's MaterialColors, @p view the world-to-view matrix
///        in the game's units (row vectors, `p * view`).
void D3UploadLights(D3CBLights& out, std::span<const D3RigLight> lights,
                    const d3n::MaterialColors& colors, const D3LightCaps& caps,
                    const Matrix44f& view);

/// @brief The particle draw's MaterialColors stand-in, S:0x7100E3D894: ambient
///        and diffuse unscaled, no specular, no base ambient.
d3n::MaterialColors D3ParticleLightScale();

/// @brief A Light SNO's state 0 as a rig light, unplaced.
D3RigLight D3RigLightOf(const d3n::Light& light);

/// @brief The renderer's matrices in the game's units: the engine lights in
///        those, and its light radii and attenuations are written for them.
///
/// The profile's WorldScale S scales every model up into renderer units, so
/// the same picture comes out of `world * S^-1`, `S * view * S^-1` and
/// `S * projection`, with every view-space distance back in game units.
struct D3UnitMatrices {
    Matrix44f world;
    Matrix44f view;
    Matrix44f projection;
};
D3UnitMatrices D3ToGameUnits(const Matrix44f& scaledWorld, const Matrix44f& view,
                             const Matrix44f& projection, f32 worldScale);

/// @brief Where the hero light hangs on a model with no `HP_light`: 10 units
///        over its origin, actor-local (S:0x710018D258).
inline constexpr Vector3f kD3HeroLightFallback = {0.0f, 0.0f, 10.0f};

/// @brief The turn about world +Z a viewer gives the in-world light.
///
/// The default weather's sun (azimuth 50) and the core irradiance cube's bright
/// faces both come from -X/-Y. The game turns its actors under that light; a
/// viewer shows a model at rest, facing +X, which leaves both at its back. Half
/// a turn puts them in front: the sun by its azimuth, the cube through
/// `matWorldIrrad`'s own rotation (`Render_SetIrradianceRotation`, the identity
/// outside the flagged cameras).
inline constexpr f32 kD3ViewerLightTurn = 3.14159265f;

/// @brief The engine's default rigs, built from their Light SNOs.
///
///   InGame  a level's two lights: its sun, and `D3PlayerLight_Actor`, the
///           hero light every Weather defaults to — a cylinder hanging at the
///           hero's `HP_light` — with the core irradiance cube.
///   Glue    `Battlenet_FriendInfoPanel_Light`, the friend panel's 3D hero
///           preview (the engine's own model viewer), with the character-select
///           irradiance cube.
///
/// Dynamic takes InGame's.
class D3LightRigs {
public:
    /// @brief The rig for @p mode lighting a model whose `HP_light` is at
    ///        @p hero (world, game units). Empty until the storage answers.
    ///
    /// @p scene picks the SCENE lights over the actor ones for a level's own
    /// programs (D3PassState::sceneLights). In a level both sets are its
    /// weather's sun and player light; a viewer has no level, so the sun is the
    /// engine's manual sun template at the default weather's angle.
    std::vector<D3RigLight> Rig(LightingMode mode, const Vector3f& hero,
                                io::IContentProvider* provider, bool scene = false);

    /// @brief Which core cube the mode's irradiance falls back to.
    static io::D3CoreTexture IrradianceFor(LightingMode mode);

    /// @brief How far @p mode turns its light (@ref kD3ViewerLightTurn), and
    ///        the matching rotation `matWorldIrrad` applies after the world
    ///        (row vectors): a normal facing the turned light reads the face
    ///        it came from.
    static f32 LightTurn(LightingMode mode);
    static Matrix44f IrradianceTurn(LightingMode mode);

private:
    const d3n::Light* Load(const char* name, io::IContentProvider* provider);

    struct Entry {
        std::string name;
        std::shared_ptr<d3n::Light> light; ///< Null: looked for, not found.
    };
    std::vector<Entry> lights_;
};

} // namespace whiteout::flakes::renderer::profiles::diablo3

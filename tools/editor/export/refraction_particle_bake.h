#pragma once

// ============================================================================
// World of Warcraft's distortion particles (`ParticleFlag::Refraction`), as the
// map a PopcornFX distortion renderer bends the scene by.
//
// The client draws one as a height, the product of its map's red, green and
// blue under three coordinates (`refraction_mask.slang`), and shifts the scene
// up that height's slope (`refraction_apply.slang`). Warcraft III is told the
// shift itself (corn_bend_map.h), so the slope is taken here, for one distance,
// size and colour, and the effect scales it by its own (`wow.bend`).
//
// A map that says which way to bend cannot turn with its quad: the quad stands
// upright on the screen, and the sheet's variants are what it shows, turned.
// ============================================================================

#include "multitex_particle_bake.h"

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/textures/texture.h>

#include <map>
#include <optional>
#include <string>

namespace whiteout::flakes {

/// When a distortion particle's angle picks the variant it shows.
enum class BendTurn : u8 {
    Fixed,   ///< Never: all of them stand at `BendStance::angle`.
    AtBirth, ///< Once: the angle is drawn at birth and hardly changes.
    Live,    ///< Every frame: it spins, follows its velocity or lies in a plane.
};

struct BendStance {
    BendTurn turn = BendTurn::Fixed;
    f32 angle = 0.0f; ///< `Fixed`'s, in radians.

    /// Whether what it shows is turned, which takes a square quad.
    bool turned() const {
        return turn != BendTurn::Fixed || angle != 0.0f;
    }
};

BendStance M2BendStance(const ::whiteout::models::wem::M2ParticleEmitterPayload& emitter);

/// Whether @p blend weighs a particle's height by its alpha, which holds the
/// mask as well: the height is then the mask squared.
bool M2BendSquares(u32 blend);

struct BendMapSettings {
    bool flipbook = true; ///< A frame per step of the life; otherwise a still.
    f32 framesPerSecond = 12.0f;
    u32 minFrames = 4;
    u32 maxFrames = 16;
    u64 texels = 1u << 19; ///< Every frame of the sheet together.
    bool halve = false;    ///< Each frame at half the width and height.
    u32 maxVariants = 8;   ///< A power of two, halved until the budget holds them.
    f32 yard = 1.0f;       ///< The emitter's units in a yard.
};

struct BendMap {
    /// Red and green how far a texel bends, across and down the screen.
    MultiTexParticleSheet sheet;
    /// The strength a particle draws the map at: this, times its colour, its
    /// distance and what the distance leaves of it, over its half-extent, both
    /// in yards. One where the map is as it was baked and reaches furthest.
    f32 gain = 0.0f;
    bool held = false; ///< Warcraft III's most is less than it asks for.
};

/// Bake distortion particle @p emitter's @p map (RGBA8). Nothing, with
/// @p whyNot, when it bends the scene by nothing.
std::optional<BendMap> BakeBendMap(const ::whiteout::models::wem::M2ParticleEmitterPayload& emitter,
                                   const ::whiteout::textures::Texture& map, const BendMapSettings& settings,
                                   std::string& whyNot);

/// The node native entry a baked distortion particle is known by: the bits of
/// its `BendMap::gain`.
inline constexpr const char* kM2CornBendNative = "m2CornBend";

/// Bake every distortion particle of @p document for the PopcornFX effect it
/// becomes, as `BakeMultiTexParticles` does its own. One that bends the scene by
/// nothing is hidden (`NodeFlags::Hidden`), and one that is not baked is left
/// as it was, which no target draws (`io::DropDistortionEmitters`).
void BakeDistortionParticles(::whiteout::models::wem::Document& document, io::IContentProvider* provider,
                             const MdxExportOptions& options, std::map<u32, BakedTexture>& baked,
                             ::whiteout::models::wem::Diagnostics& diagnostics);

} // namespace whiteout::flakes

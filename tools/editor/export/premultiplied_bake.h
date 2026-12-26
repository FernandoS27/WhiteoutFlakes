#pragma once

// ============================================================================
// World of Warcraft's blend 7, for a game without it.
//
// It adds a texel's colour as it stands and hides the scene by the texel's
// alpha (ONE, INV_SRC_ALPHA), so a texture drawn with it may add plain light
// where its alpha is 0. Warcraft III's layers and particles weigh the colour by
// the alpha, whichever filter they take, and draw such a texel as nothing. So
// the picture is written again for one of the two blends they have, its alpha
// saying how much light there is.
// ============================================================================

#include "baked_texture.h"
#include "export_options.h"

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/document.h>

#include <array>
#include <map>
#include <vector>

namespace whiteout::flakes {

namespace io {
class IContentProvider;
}

/// What a texel adds to the scene (rgb) and the share of it it hides (a).
using TexelLight = std::array<f32, 4>;

f32 Brightest(const TexelLight& light);

/// The alpha @p light is drawn with, straight: what it hides, or how bright it
/// is where that is more -- its brightness alone where it is added.
f32 StraightAlpha(const TexelLight& light, bool adds);

/// Which of the two shows less of a picture wrong: blended, its glow hides the
/// scene; added, its body does not.
struct BlendVote {
    f64 hidden = 0.0;
    f64 hiddenByGlow = 0.0;

    void count(const TexelLight& light);
    bool adds() const {
        return hidden < hiddenByGlow;
    }
};

/// The M2 blend a vote comes to: 4 (SRC_ALPHA, ONE) or 2 (SRC_ALPHA, INV_SRC_ALPHA).
inline u32 StraightBlend(bool adds) {
    return adds ? 4u : 2u;
}

/// @p level, @p width x @p height texels, as a straight-alpha RGBA8 picture
/// with its chain, each level the mean of the light above it. A clear texel
/// takes the level's mean colour, which a filter blends in.
::whiteout::textures::Texture LightPicture(std::vector<TexelLight> level, u32 width, u32 height, bool adds);

/// Restate every blend 7 material of @p document's source set that draws one
/// texture, and with @p particles every blend 7 particle emitter that does:
/// the texture baked anew, the blend one Warcraft III has. A product of
/// textures is `BakeEffectCards`' and `BakeMultiTexParticles`'. Nothing without
/// a provider, or where @p options bakes no effect.
void BakePremultiplied(::whiteout::models::wem::Document& document, io::IContentProvider* provider,
                       const MdxExportOptions& options, bool particles, std::map<u32, BakedTexture>& baked,
                       ::whiteout::models::wem::Diagnostics& diagnostics);

/// What the curves of @p emitter leave of a texel on average over its life:
/// its colour (rgb) and its alpha (a).
TexelLight MeanVertexColour(const ::whiteout::models::wem::M2ParticleEmitterPayload& emitter);

/// Draw @p emitter, blend 7 until now, with the blend @p adds says. The client
/// leaves the colour of such a particle alone when its alpha fades, so one
/// that only adds keeps its light.
void DrawStraight(::whiteout::models::wem::M2ParticleEmitterPayload& emitter, bool adds);

} // namespace whiteout::flakes

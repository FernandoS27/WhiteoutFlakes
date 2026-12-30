#pragma once

// ============================================================================
// A World of Warcraft ribbon restated as one picture Warcraft III's `RIBB`
// plays: the product of its three textures, its premultiplied blend, and a
// life under the quarter second `RIBB` holds every edge for.
// ============================================================================

#include "baked_texture.h"
#include "export_options.h"

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/textures/texture.h>

#include <array>
#include <map>
#include <optional>

namespace whiteout::flakes {

namespace io {
class IContentProvider;
}

/// The shortest life `RIBB` gives an edge, in seconds.
inline constexpr f32 kWc3RibbonLife = 0.25f;

/// The ribbon's strip as one texture, and the record that draws it.
struct RibbonPicture {
    /// RGBA8 with its chain: u along the strip from its head, v across it.
    ::whiteout::textures::Texture pixels;
    u32 blend = 2; ///< The M2 blend the picture is made for.
    f32 glow = 0;  ///< `BakedTexture::glow`.
    f32 lifetime = 0;
};

/// Whether `RIBB` cannot draw @p ribbon from its first texture as it is.
bool RibbonNeedsPicture(const ::whiteout::models::wem::M2RibbonEmitterPayload& ribbon);

/// @p ribbon's strip from its maps (RGBA8; `maps` are its `texture`,
/// `texture2` and `texture3`, the last two null where it draws the first
/// alone). The client starts the second and third at random offsets; the
/// picture takes the pair whose light is nearest the mean of all. @p tint is
/// what it holds of the ribbon's own colour and alpha (`FoldTint`). A blend 7
/// one laid over a scene of @p linear light is `OverLinear`'s.
std::optional<RibbonPicture> BakeWowRibbon(
    const ::whiteout::models::wem::M2RibbonEmitterPayload& ribbon,
    const std::array<const ::whiteout::textures::Texture*, 3>& maps,
    const std::array<f32, 4>& tint = {1, 1, 1, 1}, bool linear = false);

/// Every `M2RibbonEmitter` of @p document that needs a picture, given one.
/// Runs before the MDX conversion; nothing without a provider or with
/// `effectCards` off, and a ribbon it leaves keeps its first texture.
void BakeWowRibbons(::whiteout::models::wem::Document& document, io::IContentProvider* provider,
                    const MdxExportOptions& options, std::map<u32, BakedTexture>& baked,
                    ::whiteout::models::wem::Diagnostics& diagnostics);

} // namespace whiteout::flakes

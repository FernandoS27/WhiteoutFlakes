#pragma once

// ============================================================================
// Diablo IV to WEM: what the viewer draws of an actor, an appearance or an
// assembled player, as one Generic document (D4_SUPPORT_PLAN.md P9.3), built
// from the adapter as d2r_wem_export.h builds a unit.
//
// - Space: the game's, +X forward and +Z up, which is WEM's canonical one,
//   restated from metres by the profile's factor.
// - Nodes: the root and one a bone (an assembled player's merged list), named
//   by hash, since no names ship. The bind is the rest the viewer draws: each
//   bone's `transformSkinningInv`, inverted.
// - Items: each weapon, back item and trophy, its root `item_<hand>` on the
//   body's node at the offset the view hangs it by, its bones under that. They
//   hold still in every clip, as no clip of the body moves them.
// - Geometry: each drawn sub-object at bind, up to four normalised influences.
//   Tangents go as stored: the game's bitangent is w * cross(N, T), as WEM's.
// - Materials: Generic PBR, by the family's maps. A `.wem` names the game's
//   maps (roughness, metal and AO each read in red). Given @p media, the
//   export also composes what pass 0 computes from them and no slot says
//   (d4_standard.slang, d4_layered.slang): the dyed or wet albedo, the glow,
//   the detail maps, two layers as one, and one ORM a material. Skin, hair,
//   lashes and eyes have no map of their colour: it is composed from the
//   outfit's (d4_wem_body.h).
// - Animation: every listed sequence, its rest first, sampled from the
//   adapter's own pose at kD4ExportFps. The actor's bodies and cloth rest on
//   the bones that hold them, or, when asked, move as the viewer moves them.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/fwd.h>
#include <whiteout/textures/texture.h>

#include <map>

namespace whiteout::models::wem {
class Diagnostics;
}

namespace whiteout::flakes::io::adapter_export {
struct Sampling;
}

namespace whiteout::flakes::io {

class D4ModelAdapter;
class IContentProvider;

/// The rate each sequence is sampled at, as D2R's.
inline constexpr u32 kD4ExportFps = 30;

/// @brief @p adapter as it is drawn now, into @p out, its clips as @p sampling
///        asks (adapter_wem_export.h). @p provider reads the items and the maps
///        the composed textures are made from; @p media (null: none) receives
///        them by document texture, @p recolouredOnly keeping those that only
///        pack the game's maps out. False, with the reason in @p diagnostics,
///        when it shows nothing.
bool ExportD4ToWem(D4ModelAdapter& adapter, IContentProvider* provider, const adapter_export::Sampling& sampling,
                   ::whiteout::models::wem::Document& out, ::whiteout::models::wem::Diagnostics& diagnostics,
                   std::map<u32, ::whiteout::textures::Texture>* media = nullptr, bool recolouredOnly = false);

} // namespace whiteout::flakes::io

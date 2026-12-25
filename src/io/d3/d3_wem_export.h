#pragma once

// ============================================================================
// Diablo III to WEM: what a character wears, over the document the library's
// converter makes of its actor (D3_WARDROBE_MODE_DESIGN.md §6.2). Which armour
// draws, in which look and dye, is the adapter's; its helm, shoulders and
// weapons are actors of their own, and each is written into the character's
// model under an attachment of its own at its hardpoint.
// ============================================================================

#include <whiteout/models/wem/fwd.h>

namespace whiteout::models::wem {
class AssetSource;
class D3Converter;
class Diagnostics;
} // namespace whiteout::models::wem

namespace whiteout::flakes::io {

class D3ModelAdapter;

/// Dress @p document, converted from @p adapter, as @p adapter is. Without
/// @p assets the helm, shoulders and weapons stay out.
void DressD3Document(const D3ModelAdapter& adapter, const ::whiteout::models::wem::D3Converter& converter,
                     ::whiteout::models::wem::AssetSource* assets, ::whiteout::models::wem::Document& document,
                     ::whiteout::models::wem::Diagnostics& diagnostics);

} // namespace whiteout::flakes::io

#pragma once

// ============================================================================
// A World of Warcraft model as a WEM document: what its file says, with what
// the spawn made of it — the skins and colours it resolved, the submeshes the
// actor draws — and everything the actor wears or holds, written into the one
// model where it sits.
// ============================================================================

#include <whiteout/models/wem/converter_base.h>
#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/textures/texture.h>

#include <map>

namespace whiteout::flakes::io {

class M2ModelAdapter;

/// @p adapter and all it wears. A slot the game composes at run time stays
/// unnamed until SettleComposedSheets.
::whiteout::models::wem::Result<::whiteout::models::wem::Document> M2ToDocument(M2ModelAdapter& adapter);

/// The slots whose picture no file holds, a character's skin with its armour
/// painted on: named after the sheet and its pixels in @p media, or, with no
/// @p media, left blank and said.
void SettleComposedSheets(::whiteout::models::wem::Document& document, const M2ModelAdapter& adapter,
                          std::map<u32, ::whiteout::textures::Texture>* media,
                          ::whiteout::models::wem::Diagnostics& diagnostics);

} // namespace whiteout::flakes::io

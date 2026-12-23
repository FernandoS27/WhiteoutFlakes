#pragma once

// What the Warcraft III material forms' files share: material_forms.cpp and its
// parts (material_panel.h).

#include "edit/texture_set_view.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/materials/native.h>

#include <iterator>
#include <string>

namespace whiteout::models::wem {
struct Document;
}

namespace whiteout::flakes::material_ui {

namespace native = ::whiteout::models::wem::native;

/// MDX filter modes in file order, as the form names them (§7.3). The first
/// layer's is how the whole stack meets the scene, which its row says.
inline constexpr const char* kFilterKeys[] = {
    "edit.filter.none",      "edit.filter.alpha_key", "edit.filter.blend",     "edit.filter.additive",
    "edit.filter.add_alpha", "edit.filter.modulate",  "edit.filter.modulate2x",
};
static_assert(std::size(kFilterKeys) == static_cast<usize>(native::MdxFilterMode::Count));

/// A texture set's kinds, as its combo names them (§7.6).
struct SetKind {
    edit::TextureSetKind kind;
    const char* key;
    const char* tip = nullptr;
};

inline constexpr SetKind kSetKinds[] = {
    {edit::TextureSetKind::Single, "texset.kind.single"},
    {edit::TextureSetKind::Loop, "texset.kind.loop", "texset.kind.loop.tip"},
    {edit::TextureSetKind::Keyed, "texset.kind.keyed", "texset.kind.keyed.tip"},
};

/// The six Reforged slots, by position — the adapter reads them by position and
/// never looks at their `slot` field, so the rows are fixed (§7.4).
inline constexpr const char* kSlotKeys[] = {"mat.slot.diffuse", "mat.slot.normal", "mat.slot.orm",
                                     "mat.slot.emissive", "mat.slot.team", "mat.slot.environment"};

/// What a set's row calls its texture: the file's stem, a replaceable's name.
std::string TextureStem(const ::whiteout::models::wem::Document& document, u32 texture);

} // namespace whiteout::flakes::material_ui

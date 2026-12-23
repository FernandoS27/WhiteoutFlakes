#pragma once

// ============================================================================
// Copy and Paste of a material's layers in Materials
// (EDIT_MODE_REFINEMENT_PLAN.md §11.2): the picked layers of one Warcraft III
// material into another, or one StarCraft II layer into another slot, in this
// document or another one, with the textures they draw. Their values alone, as
// Duplicate takes them: what animates a layer stays with it. One clipboard for
// the program, as the nodes' (edit/node_clipboard.h) and the keys' are.
// ============================================================================

#include "edit/material_edits.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/native/m3_native.h>
#include <whiteout/models/wem/native/mdx_native.h>

#include <optional>
#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes::edit {

/// What Copy Layers holds: one game's, never both.
struct LayerClipboard {
    /// Their texture indices are into @ref textures.
    std::vector<wem::native::MdxLayer> layers;
    std::vector<wem::TextureRef> textures;
    /// A StarCraft II layer, which names its texture by path.
    std::optional<wem::native::M3TextureLayer> m3;

    bool empty() const {
        return layers.empty() && !m3;
    }
};

/// The program's clipboard.
LayerClipboard& SharedLayerClipboard();

/// @p layers of @p block, ascending; empty when none exists.
LayerClipboard CopyLayersToClipboard(const wem::Document& document, const wem::native::MdxMaterial& block,
                                     std::span<const u32> layers);
/// Slot @p slot's layer of @p block (`M3LayerAt`); empty for an empty slot.
LayerClipboard CopyM3LayerToClipboard(const wem::native::M3Material& block, u32 slot);

/// Why a paste wrote nothing.
enum class LayerPasteRefusal : u8 {
    None,
    Empty,  ///< Nothing is copied.
    Game,   ///< The layer is another game's.
    Shader, ///< This material, or this profile, does not draw that kind of layer.
    Slot,   ///< The slot takes no noise, or a texture alone.
    Block,  ///< The document refused the block; `why` says it.
};

struct LayerPasteOutcome {
    MaterialValueEdit edit;
    LayerPasteRefusal refusal = LayerPasteRefusal::None;
    std::string why;
    /// The layers as pasted, and the map old layers went through
    /// (`LayerEdit::remap`): Warcraft III's alone.
    std::vector<u32> made;
    std::vector<u32> remap;
};

/// The clipboard's layers after layer @p after of @p material, as one entry the
/// caller commits, the textures this document lacks with them.
LayerPasteOutcome PasteLayers(wem::Document& document, u32 model, wem::ProfileId profile, u32 material, u32 after,
                              const LayerClipboard& from);
/// The clipboard's StarCraft II layer in slot @p slot of @p material, in place
/// of the one there. It reads the UVs the slot's own would.
LayerPasteOutcome PasteM3Layer(wem::Document& document, u32 model, wem::ProfileId profile, u32 material, u32 slot,
                               const LayerClipboard& from);

} // namespace whiteout::flakes::edit

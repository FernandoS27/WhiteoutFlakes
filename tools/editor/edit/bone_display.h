#pragma once

// ============================================================================
// How each bone is drawn (EDIT_MODE_RIGGING_DESIGN.md §2-§4): the display
// record's edits, and what a model's skin says the record should be — which
// bones a link joins to their parents, and how big each one is.
//
// Whole records before and after, as `RigEdit` keeps the rig's: a record is a
// few dozen bytes, and Fit to skin rewrites whichever ones it rewrites.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/nodes/display.h>

#include <span>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

using DisplayRecords = std::vector<std::pair<u32, wem::NodeDisplay>>;

struct DisplayEdit {
    DisplayRecords before;
    DisplayRecords after; ///< Parallel.

    bool empty() const {
        return before.empty();
    }
};

void Undo(wem::NodeTree& tree, const DisplayEdit& edit);
void Redo(wem::NodeTree& tree, const DisplayEdit& edit);
void Undo(wem::Document& document, const DisplayEdit& edit, u32 model);
void Redo(wem::Document& document, const DisplayEdit& edit, u32 model);

/// @p nodes' records as they stand: what a gesture captures on its press.
DisplayRecords CaptureDisplays(const wem::NodeTree& tree, std::span<const u32> nodes);

/// @p before paired with what the tree holds now, the records that did not
/// change left out. Empty when the gesture put everything back.
DisplayEdit MakeDisplayEdit(const wem::NodeTree& tree, const DisplayRecords& before);

/// What the skin says of @p bone (§4): its width, and the tip of its own body,
/// toward its linked body child where it has one, and to the next joint of its
/// limb where the skin gives it no size. The other fields as they stand.
/// Exposed for the gates.
wem::NodeDisplay FitBoneToSkin(const wem::Model& model, u32 bone);

/**
 * @brief Fit to skin (§3, §4) over @p nodes: each bone linked to its parent
 *        where the two share a vertex, then sized off its weighted vertices,
 *        marked `Skin`. Other kinds are left alone.
 *
 * A model with no weights at all keeps every link, having nothing to judge
 * by. Returns the entry; empty when nothing changed.
 */
DisplayEdit FitDisplayToSkin(wem::Model& model, std::span<const u32> nodes);

/// @p node's tip at @p length, its direction kept; a node with none runs on
/// from its parent, or along its own Z. Zero takes the tip away.
Vector3f TipAtLength(const wem::NodeTree& tree, u32 node, f32 length);

/// 3ds Max's Bone Tools gradient over @p nodes: @p from at the top of their
/// hierarchy, @p to at its deepest, each between by how far down the tree it
/// stands; in their order where they all stand at one depth. Colours packed
/// as `NodeDisplay::color` packs one, parallel to @p nodes.
std::vector<u32> GradientColors(const wem::NodeTree& tree, std::span<const u32> nodes, u32 from, u32 to);

/// On entry (§3): every bone of @p model fitted to its skin, and every node
/// marked set, when no record was ever set. Nothing is journalled: it runs
/// before the save point, as the rig's detection does.
void EnsureDisplay(wem::Model& model);

} // namespace whiteout::flakes::edit

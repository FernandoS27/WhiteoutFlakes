#pragma once

// ============================================================================
// The node trees' filter row (edit/node_filter.h) and the label every filtered
// row draws: one look for every node tree that narrows — Select from List and
// the Workshop's matching tree.
// ============================================================================

#include "edit/node_filter.h"
#include "whiteout/flakes/types.h"

#include <imgui.h>

#include <span>
#include <string_view>

namespace whiteout::flakes::ui {

namespace wem = ::whiteout::models::wem;

enum class Icon; // imgui_ribbon.h

/// A search box, then a chip per family @p counts holds a node of: a click
/// lists a family or leaves it out, a right-click lists it alone, and the
/// reset at the end of the row lists them all again. @p focus puts the caret
/// in the box (a window that has just opened). True when the filter changed.
bool NodeFilterBar(const char* id, edit::NodeFilter& filter, std::span<const u32> counts,
                   bool focus = false);

/// The bar's chips alone, on @p families (a bit per `NodeFamily`), for a tree
/// that searches more than node names: on the current line, then the reset.
bool NodeFamilyChips(const char* id, u32& families, std::span<const u32> counts);

/// A tree row's label: @p kind's icon in @p ink, then @p name with the part
/// @p found marked. @p dim for a row listed only because a match hangs under
/// it.
void NodeRowLabel(wem::NodeKind kind, ImU32 ink, std::string_view name, std::string_view found, bool dim);
/// The same for a row that is a part of a node, as a camera's target is:
/// @p icon in place of a kind's.
void PartRowLabel(Icon icon, ImU32 ink, std::string_view name, std::string_view found, bool dim);

/// The ink a family's chip and icon wear: its kind's.
ImU32 FamilyInk(edit::NodeFamily family);

} // namespace whiteout::flakes::ui

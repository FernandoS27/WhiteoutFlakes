#pragma once

// ============================================================================
// The node trees' filter: part of a name to look for and the kinds to list, as
// one value every node tree in the editor narrows by — Select from List and
// the Workshop's matching tree — so each is filtered the same way and reads
// the same.
//
// A match is listed with the nodes it hangs from, dimmed, so a filtered tree
// still says where each hit is; everything else is left out. Device-free.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/nodes/tree.h>

#include <array>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

/// The kinds a filter offers, as the viewport draws them alike: every
/// particle system is one family, every ribbon another. In chip order.
enum class NodeFamily : u8 {
    Bone,
    Helper,
    Attachment,
    Light,
    Camera,
    Particles,
    Ribbons,
    Events,
    Collision,
    Fields, ///< StarCraft II's force fields and vertex warps.
    Count
};

inline constexpr u32 kAllNodeFamilies = (1u << static_cast<u32>(NodeFamily::Count)) - 1u;

constexpr u32 NodeFamilyBit(NodeFamily family) {
    return 1u << static_cast<u32>(family);
}

NodeFamily FamilyOf(wem::NodeKind kind);

/// The i18n key of a family's name.
const char* NodeFamilyKey(NodeFamily family);

/// The kind whose icon stands for @p family on its chip.
wem::NodeKind FamilyIconKind(NodeFamily family);

struct NodeFilter {
    /// Part of a name, any case. Empty takes every name.
    std::string text;
    /// Bit per `NodeFamily`.
    u32 families = kAllNodeFamilies;

    bool Active() const {
        return !text.empty() || families != kAllNodeFamilies;
    }
    bool Takes(NodeFamily family) const {
        return (families & NodeFamilyBit(family)) != 0;
    }

    bool operator==(const NodeFilter&) const = default;
};

/// Where @p text holds @p needle, any case: its offset, or `npos`. An empty
/// needle is found at 0.
usize FindName(std::string_view text, std::string_view needle);

/// What one row of a filtered tree is.
enum class FilterRow : u8 {
    Hidden,  ///< Left out.
    Context, ///< Listed, dimmed: a match hangs under it.
    Match,   ///< The filter takes it.
};

/// What each node of a tree is to the filter, beyond its name and kind.
struct NodeFilterInput {
    /// Per node, zero leaves it out whatever the filter says (a node the
    /// profile does not hold, one the tree does not list). Empty lists all.
    std::span<const u8> listed;
    /// Per node, the kind it is listed as (a helper standing in for nodes
    /// under it). Empty: each node's own.
    std::span<const wem::NodeKind> kinds;
    /// Per node, nonzero where the text matched another name the row shows
    /// (the Workshop's donor column). Empty: the node's name alone.
    std::span<const u8> alsoNamed;
};

/// @p tree's rows under @p filter: a node the filter takes by name and family
/// is a Match, a listed node a Match hangs under is Context, the rest Hidden.
/// An unnamed node is found by its kind's name.
std::vector<FilterRow> FilterNodeTree(const wem::NodeTree& tree, const NodeFilter& filter,
                                      const NodeFilterInput& input = {});

/// Per family, how many listed nodes @p tree holds: which chips are worth
/// showing, and what each one's tooltip counts.
std::array<u32, static_cast<usize>(NodeFamily::Count)> FamilyCounts(const wem::NodeTree& tree,
                                                                     const NodeFilterInput& input = {});

/// The name a row shows for @p node: its own, or its kind's when it has none.
std::string_view RowName(const wem::Node& node);

} // namespace whiteout::flakes::edit

#pragma once

// ============================================================================
// A generated CFX file as its lines and blocks: what the steps that work on
// finished effects (corn_effect_table.h, corn_effect_pack.h) read and rewrite.
//
// It knows the one form `CfxWriter` writes — a statement a line, `head {` and
// `}` alone on theirs, four spaces a level — and nothing of the language. A
// text in any other form does not read.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes {

/// A line, or a block: @ref text is its head without the ` {`. A blank line's
/// text is empty.
struct CfxNode {
    std::string text;
    bool block = false;
    std::vector<CfxNode> kids;

    /// The first block among the kids whose head is @p head; null when none is.
    CfxNode* Block(std::string_view head);
    const CfxNode* Block(std::string_view head) const;
};

using CfxTree = std::vector<CfxNode>;

/// @p text as a tree, when writing it back gives the same bytes.
std::optional<CfxTree> ReadCfx(std::string_view text);
std::string WriteCfx(const CfxTree& tree);

/// The first top-level block of @p tree whose head is @p head.
CfxNode* CfxBlock(CfxTree& tree, std::string_view head);
const CfxNode* CfxBlock(const CfxTree& tree, std::string_view head);

/// The statements of a layer's programs, in order: the lines of its `init` and
/// `evolve` that are not a `needs`. @p program is the block they are in.
void ForEachCfxStatement(CfxNode& layer, const std::function<void(CfxNode& program, CfxNode& line)>& visit);

/// @p text with every identifier @p rename answers for spelled as it says.
/// Identifiers in quotes too, and one after a `&`.
std::string RenameCfx(std::string_view text,
                      const std::function<std::optional<std::string>(std::string_view name)>& rename);

/// Whether @p text has @p name as a whole identifier.
bool CfxNames(std::string_view text, std::string_view name);

/// `<kind> <name>...`: the name after @p kind in a head; empty when it starts otherwise.
std::string CfxHeadName(std::string_view head, std::string_view kind);

} // namespace whiteout::flakes

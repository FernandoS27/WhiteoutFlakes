#pragma once

// ============================================================================
// The release notes Help ▸ What's New shows, read from `changelog.md` beside
// the exe (resources/changelog.md): one `# <version>` chapter a release, the
// newest first. A chapter named `Next` is the version being made, until its
// release names it. The Markdown is what that file uses and no more: `##` and
// `###` headings, paragraphs, `- ` bullets, tables, **bold**, *italic*, `code`
// and <kbd>. Device-free; ui/whats_new_window draws it.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::changelog {

/// The chapter of the version being made.
inline constexpr std::string_view kNext = "Next";

enum class Style : u8 { Plain, Bold, Italic, Code };

struct Span {
    std::string text;
    Style style = Style::Plain;
};
using Line = std::vector<Span>;

struct Block {
    enum class Kind : u8 { Heading, Subheading, Paragraph, Bullet, TableHead, TableRow };
    Kind kind = Kind::Paragraph;
    /// One line, or a table row's cells.
    std::vector<Line> cells;
};

struct Release {
    std::string name;
    std::vector<Block> blocks;
};

/// @p markdown's chapters, in the file's order.
std::vector<Release> Parse(std::string_view markdown);

/// Whether the running version is a later release than @p seen, the version of
/// the last launch: by number, so one more commit is no update. An empty
/// @p seen is a version older than this window.
bool UpdatedSince(std::string_view seen, std::string_view running);

} // namespace whiteout::flakes::changelog

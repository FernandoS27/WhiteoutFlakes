// ============================================================================
// Help ▸ What's New: resources/changelog.md reads as the window draws it, and
// the window opens for an update and nothing else.
// ============================================================================

#include "changelog.h"
#include "platform/update_release.h"

#include <catch2/catch_test_macros.hpp>

#include <fstream>
#include <iterator>
#include <string>

using namespace whiteout::flakes;
using changelog::Block;
using changelog::Style;

TEST_CASE("The shipped notes parse with no Markdown left over") {
    std::ifstream file(WDX_CHANGELOG, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    const std::vector<changelog::Release> releases = changelog::Parse(text);
    REQUIRE(releases.size() >= 8);
    for (std::size_t i = 0; i < releases.size(); ++i) {
        const changelog::Release& release = releases[i];
        INFO("version " << release.name);
        // `Next` is the newest or is not there.
        CHECK((release.name != changelog::kNext || i == 0));
        CHECK(release.blocks.size() > 1);
        for (const Block& block : release.blocks) {
            REQUIRE_FALSE(block.cells.empty());
            // The window lays out two columns.
            if (block.kind == Block::Kind::TableHead || block.kind == Block::Kind::TableRow)
                CHECK(block.cells.size() == 2);
            for (const changelog::Line& line : block.cells) {
                CHECK_FALSE(line.empty());
                for (const changelog::Span& span : line) {
                    INFO(span.text);
                    CHECK_FALSE(span.text.empty());
                    CHECK(span.text.find_first_of("*`<>|\r") == std::string::npos);
                    CHECK(span.text.find("](") == std::string::npos);
                }
            }
        }
    }
}

TEST_CASE("Each kind of block and style") {
    const auto releases = changelog::Parse("before\n# 1.0\r\n\nIn *Tools*, press <kbd>F1</kbd>.\n## A\n### B\n"
                                           "- **Bold.** `x.mdx` 2 * 3\n\n| H | I |\n|---|---|\n| **a** | b |\n# 0.9\n");
    REQUIRE(releases.size() == 2);
    CHECK(releases[0].name == "1.0");
    CHECK(releases[1].blocks.empty());
    const std::vector<Block>& blocks = releases[0].blocks;
    using Kind = Block::Kind;
    const Kind kinds[] = {Kind::Paragraph, Kind::Heading,   Kind::Subheading,
                          Kind::Bullet,    Kind::TableHead, Kind::TableRow};
    REQUIRE(blocks.size() == std::size(kinds));
    for (std::size_t i = 0; i < blocks.size(); ++i)
        CHECK(blocks[i].kind == kinds[i]);
    const changelog::Line& prose = blocks[0].cells[0];
    REQUIRE(prose.size() == 5);
    CHECK((prose[1].text == "Tools" && prose[1].style == Style::Italic));
    CHECK((prose[3].text == "F1" && prose[3].style == Style::Code));
    CHECK(prose[4].text == ".");
    const changelog::Line& bullet = blocks[3].cells[0];
    REQUIRE(bullet.size() == 4);
    CHECK((bullet[0].text == "Bold." && bullet[0].style == Style::Bold));
    CHECK(bullet[3].text == " 2 * 3");
    CHECK(blocks[5].cells[0][0].style == Style::Bold);
}

TEST_CASE("A later version is an update, one more commit is not") {
    CHECK(changelog::UpdatedSince("4.0.0", "4.1.0"));
    CHECK(changelog::UpdatedSince("4.0.0-29-gf46dc4a", "4.0.1"));
    CHECK(changelog::UpdatedSince("", "4.1.0"));
    CHECK_FALSE(changelog::UpdatedSince("4.1.0", "4.1.0"));
    CHECK_FALSE(changelog::UpdatedSince("4.0.0", "4.0.0-3-gabc1234"));
    CHECK_FALSE(changelog::UpdatedSince("4.1.0", "4.0.0"));
}

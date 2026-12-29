#include "changelog.h"

#include "platform/update_release.h"

#include <algorithm>
#include <array>
#include <optional>
#include <utility>

namespace whiteout::flakes::changelog {

namespace {

std::string_view Trim(std::string_view s) {
    constexpr std::string_view kBlank = " \t\r";
    const usize first = s.find_first_not_of(kBlank);
    return first == std::string_view::npos ? std::string_view{}
                                           : s.substr(first, s.find_last_not_of(kBlank) - first + 1);
}

struct Mark {
    std::string_view open, close;
    Style style;
};
/// `**` before `*`, which it starts with.
constexpr std::array<Mark, 4> kMarks = {{{"**", "**", Style::Bold},
                                         {"*", "*", Style::Italic},
                                         {"`", "`", Style::Code},
                                         {"<kbd>", "</kbd>", Style::Code}}};

/// @p text's stretches. A mark with no end is text.
Line Spans(std::string_view text) {
    Line out;
    std::string plain;
    const auto flush = [&] {
        if (!plain.empty())
            out.push_back({std::exchange(plain, {}), Style::Plain});
    };
    while (!text.empty()) {
        const auto mark = std::find_if(kMarks.begin(), kMarks.end(), [text](const Mark& m) {
            return text.starts_with(m.open) && text.find(m.close, m.open.size()) != std::string_view::npos;
        });
        if (mark == kMarks.end()) {
            plain += text.front();
            text.remove_prefix(1);
            continue;
        }
        flush();
        const usize end = text.find(mark->close, mark->open.size());
        out.push_back({std::string(text.substr(mark->open.size(), end - mark->open.size())), mark->style});
        text.remove_prefix(end + mark->close.size());
    }
    flush();
    return out;
}

/// `| a | b |` as its cells.
std::vector<Line> Cells(std::string_view row) {
    std::vector<Line> out;
    row.remove_prefix(1);
    for (usize bar = row.find('|'); bar != std::string_view::npos; bar = row.find('|')) {
        out.push_back(Spans(Trim(row.substr(0, bar))));
        row.remove_prefix(bar + 1);
    }
    return out;
}

} // namespace

std::vector<Release> Parse(std::string_view markdown) {
    using Kind = Block::Kind;
    std::vector<Release> out;
    bool inTable = false;
    while (!markdown.empty()) {
        const usize eol = markdown.find('\n');
        const std::string_view line = Trim(markdown.substr(0, eol));
        markdown.remove_prefix(eol == std::string_view::npos ? markdown.size() : eol + 1);
        const bool row = line.starts_with('|');
        if (line.starts_with("# ")) {
            out.push_back({std::string(Trim(line.substr(2))), {}});
        } else if (!line.empty() && !out.empty()) {
            std::vector<Block>& blocks = out.back().blocks;
            if (row) {
                // The rule under a table's head says nothing here.
                if (line.find_first_not_of("|-: ") != std::string_view::npos)
                    blocks.push_back({inTable ? Kind::TableRow : Kind::TableHead, Cells(line)});
            } else if (line.starts_with("### ")) {
                blocks.push_back({Kind::Subheading, {Spans(line.substr(4))}});
            } else if (line.starts_with("## ")) {
                blocks.push_back({Kind::Heading, {Spans(line.substr(3))}});
            } else if (line.starts_with("- ")) {
                blocks.push_back({Kind::Bullet, {Spans(line.substr(2))}});
            } else {
                blocks.push_back({Kind::Paragraph, {Spans(line)}});
            }
        }
        inTable = row;
    }
    return out;
}

bool UpdatedSince(std::string_view seen, std::string_view running) {
    const std::optional<update::Version> now = update::ParseVersion(running);
    const std::optional<update::Version> then = update::ParseVersion(seen);
    return now && (!then || now->parts > then->parts);
}

} // namespace whiteout::flakes::changelog

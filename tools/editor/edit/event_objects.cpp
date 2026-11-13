#include "edit/event_objects.h"

#include <algorithm>
#include <array>
#include <cctype>

namespace whiteout::flakes::edit {

namespace {

constexpr usize kTables = static_cast<usize>(io::EventTable::Count);

char Lower(char c) {
    return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
}

std::string Lowered(std::string_view text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(), Lower);
    return out;
}

bool SameText(std::string_view a, std::string_view b) {
    return a.size() == b.size() &&
           std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return Lower(x) == Lower(y); });
}

/// How well a row answers a query; lower leads.
enum class Rank : u8 { Code, CodeStart, NameStart, Named, File };

} // namespace

const char* EventCategoryKey(wem::EventCategory category) {
    switch (category) {
    case wem::EventCategory::None:
        return "edit.event.category.none";
    case wem::EventCategory::Sound:
        return "edit.event.category.sound";
    case wem::EventCategory::Splat:
        return "edit.event.category.splat";
    case wem::EventCategory::Footprint:
        return "edit.event.category.footprint";
    case wem::EventCategory::UberSplat:
        return "edit.event.category.ubersplat";
    case wem::EventCategory::SpawnModel:
        return "edit.event.category.spawn";
    case wem::EventCategory::MorphShow:
        return "edit.event.category.morph_show";
    case wem::EventCategory::MorphHide:
        return "edit.event.category.morph_hide";
    case wem::EventCategory::Count:
        break;
    }
    return "";
}

std::optional<io::EventTable> EventTableOf(wem::EventCategory category) {
    switch (category) {
    case wem::EventCategory::Sound:
        return io::EventTable::Sound;
    case wem::EventCategory::Splat:
    case wem::EventCategory::Footprint:
        return io::EventTable::Splat;
    case wem::EventCategory::UberSplat:
        return io::EventTable::UberSplat;
    case wem::EventCategory::SpawnModel:
        return io::EventTable::Spawn;
    default:
        break;
    }
    return std::nullopt;
}

const std::vector<io::EventRow>& EventRows(io::EventTable table) {
    static std::array<std::vector<io::EventRow>, kTables> rows;
    static u64 revision = ~u64{0};
    static const std::vector<io::EventRow> none;
    if (table >= io::EventTable::Count)
        return none;
    if (const u64 now = io::EventDataRevision(); now != revision) {
        revision = now;
        for (usize t = 0; t < kTables; ++t)
            rows[t] = io::ListEventRows(static_cast<io::EventTable>(t));
    }
    return rows[static_cast<usize>(table)];
}

const io::EventRow* FindEventRow(std::span<const io::EventRow> rows, std::string_view code) {
    for (const io::EventRow& row : rows)
        if (SameText(row.code, code))
            return &row;
    return nullptr;
}

std::string EventRowTitle(const io::EventRow& row) {
    const std::string_view label = row.label.empty() ? std::string_view(row.code) : std::string_view(row.label);
    std::string out;
    out.reserve(label.size() + 8);
    const auto upper = [](char c) { return std::isupper(static_cast<unsigned char>(c)) != 0; };
    const auto lower = [](char c) { return std::islower(static_cast<unsigned char>(c)) != 0; };
    const auto digit = [](char c) { return std::isdigit(static_cast<unsigned char>(c)) != 0; };
    for (usize i = 0; i < label.size(); ++i) {
        const char c = label[i];
        if (c == '_') {
            out += ' ';
            continue;
        }
        if (i > 0 && !row.label.empty()) {
            const char prev = label[i - 1];
            const char next = i + 1 < label.size() ? label[i + 1] : '\0';
            // A word begins at a capital after a small letter, at the last
            // capital of a run of them ("NEBlood"), and at a number.
            const bool word = (upper(c) && (lower(prev) || digit(prev))) || (upper(c) && upper(prev) && lower(next)) ||
                              (digit(c) && (lower(prev) || upper(prev)));
            if (word)
                out += ' ';
        }
        out += c;
    }
    return out;
}

std::vector<u32> SearchEventRows(std::span<const io::EventRow> rows, std::string_view query,
                                 wem::EventCategory category) {
    while (!query.empty() && query.front() == ' ')
        query.remove_prefix(1);
    while (!query.empty() && query.back() == ' ')
        query.remove_suffix(1);
    // The whole query as one run, for what a row BEGINS with, and its words.
    const std::string whole = Lowered(query);
    std::vector<std::string_view> words;
    for (usize at = 0; at < whole.size();) {
        const usize end = std::min(whole.find(' ', at), whole.size());
        if (end > at)
            words.push_back(std::string_view(whole).substr(at, end - at));
        at = end + 1;
    }

    struct Hit {
        Rank rank;
        bool aside; ///< Not what the category is for: behind the rows that are.
        u32 row;
    };
    std::vector<Hit> hits;
    const bool splats = category == wem::EventCategory::Splat || category == wem::EventCategory::Footprint;
    for (u32 r = 0; r < rows.size(); ++r) {
        const io::EventRow& row = rows[r];
        const std::string code = Lowered(row.code);
        const std::string name = Lowered(row.label);
        const std::string title = Lowered(EventRowTitle(row));
        const std::string file = Lowered(row.asset);
        Rank rank = Rank::Code;
        bool found = true;
        if (!words.empty()) {
            bool named = true;
            for (const std::string_view word : words) {
                const bool inName = code.find(word) != std::string::npos || name.find(word) != std::string::npos ||
                                    title.find(word) != std::string::npos;
                named = named && inName;
                found = found && (inName || file.find(word) != std::string::npos);
            }
            if (!found)
                continue;
            rank = code == whole                                    ? Rank::Code
                   : code.starts_with(whole)                        ? Rank::CodeStart
                   : name.starts_with(whole) || title.starts_with(whole) ? Rank::NameStart
                   : named                                          ? Rank::Named
                                                                    : Rank::File;
        }
        hits.push_back({rank, splats && row.footprint != (category == wem::EventCategory::Footprint), r});
    }
    std::stable_sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) {
        return a.rank != b.rank ? a.rank < b.rank : a.aside < b.aside;
    });
    std::vector<u32> out;
    out.reserve(hits.size());
    for (const Hit& hit : hits)
        out.push_back(hit.row);
    return out;
}

NodeProps WithEvent(const wem::NodeTree& tree, u32 node, wem::EventCategory category, std::string code) {
    NodeProps props = CaptureNodeProps(tree, node);
    auto* event = std::get_if<wem::EventPayload>(&props.payload);
    if (!event)
        return props;
    // Whether the name was only the old event's spelling, read before the
    // payload moves under it.
    const wem::EventName spelled = wem::ParseEventObjectName(props.name);
    const bool follows = event->category != wem::EventCategory::None && spelled.category == event->category &&
                         spelled.code == event->code;
    event->category = category;
    event->code = category == wem::EventCategory::None ? std::string() : std::move(code);
    if (follows && category != wem::EventCategory::None) {
        const char mark = props.name[3];
        props.name = std::string(wem::EventCategoryTag(category)) + mark + event->code;
    }
    return props;
}

std::string EventBrief(const wem::Node& node) {
    const auto* event = std::get_if<wem::EventPayload>(&node.payload);
    if (!event || event->category == wem::EventCategory::None)
        return {};
    std::string out(wem::EventCategoryTag(event->category));
    if (event->code.empty())
        return out;
    out += ' ' + event->code;
    if (const std::optional<io::EventTable> table = EventTableOf(event->category)) {
        const io::EventRow* row = FindEventRow(EventRows(*table), event->code);
        if (row && !row->label.empty())
            out += "  " + EventRowTitle(*row);
    }
    return out;
}

} // namespace whiteout::flakes::edit

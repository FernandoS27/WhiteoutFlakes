#include "io/smart/folder_levels.h"

#include <algorithm>
#include <map>
#include <numeric>
#include <optional>
#include <set>

namespace whiteout::flakes::io {

namespace {

class Pass {
public:
    Pass(std::span<const LevelsIn> rows, const LevelRules& rules) : rows_(rows), rules_(rules), out_(rows.size()) {}

    std::vector<LevelsOut> Run(u32 other) {
        std::map<u32, Rows> tops;
        for (u32 row = 0; row < rows_.size(); ++row)
            tops[rows_[row].levels[0]].push_back(row);
        for (const auto& [top, rows] : tops)
            Divide({top}, 1, rows, 1, rules_.looser, nullptr);
        Headings(other);
        return std::move(out_);
    }

private:
    using Folders = std::array<u32, LevelsIn::kMost>;
    using Rows = std::vector<u32>;
    /// A list by one level: what can be a folder, and the rest.
    struct Parts {
        std::map<u32, Rows> folders;
        Rows rest;
    };

    u32 NameAt(u32 row, usize level) const {
        return level < LevelsIn::kMost ? rows_[row].levels[level] : 0;
    }

    /// The first level from @p level on that tells some rows from others; with
    /// @p empty one that has no name for any is passed over too.
    usize Telling(const Rows& rows, usize level, bool empty) const {
        for (; level < LevelsIn::kMost; ++level) {
            const u32 first = NameAt(rows.front(), level);
            if ((first == 0 && !empty) ||
                !std::all_of(rows.begin(), rows.end(), [&](u32 row) { return NameAt(row, level) == first; }))
                break;
        }
        return level;
    }

    /// Rows that stay in @p folders, with the next level as their heading.
    void Leave(const Folders& folders, const Rows& rows, usize level) {
        std::map<u32, usize> counts;
        if (rules_.longHeading != 0)
            for (const u32 row : rows)
                ++counts[NameAt(row, level)];
        std::map<u32, std::map<u32, usize>> below; // What the long ones say next.
        for (const u32 row : rows)
            if (const u32 name = NameAt(row, level); name != 0 && !counts.empty() && counts[name] > rules_.longHeading)
                ++below[name][NameAt(row, level + 1)];
        for (const u32 row : rows) {
            u32 heading = NameAt(row, level);
            if (const auto parts = below.find(heading); parts != below.end()) {
                const u32 next = NameAt(row, level + 1);
                const auto counted = [&](const auto& part) { return part.first != 0 && part.second >= rules_.heading; };
                if (next != 0 && parts->second.at(next) >= rules_.heading &&
                    std::count_if(parts->second.begin(), parts->second.end(), counted) >= 2)
                    heading = next;
            }
            for (usize at = level + 1; rules_.deeperHeadings && heading == 0 && at < LevelsIn::kMost; ++at)
                heading = NameAt(row, at);
            out_[row].folders = folders;
            out_[row].heading = heading != 0 ? heading : rows_[row].soft;
        }
    }

    /// Nothing when dividing by @p level is not worth it.
    std::optional<Parts> Part(const Rows& rows, usize level, double most, double loose) const {
        if (level >= LevelsIn::kMost)
            return {};
        Parts out;
        for (const u32 row : rows)
            out.folders[(rows_[row].noFolder >> level & 1) != 0 ? 0 : NameAt(row, level)].push_back(row);
        usize largest = 0;
        std::erase_if(out.folders, [&](const auto& part) {
            if (part.first != 0 && part.second.size() >= rules_.smallest) {
                largest = std::max(largest, part.second.size());
                return false;
            }
            out.rest.insert(out.rest.end(), part.second.begin(), part.second.end());
            return true;
        });
        const double all = static_cast<double>(rows.size());
        if (out.folders.size() < 2 || static_cast<double>(largest) > most * all ||
            static_cast<double>(out.rest.size()) > loose * all)
            return {};
        return out;
    }

    /// The names the long ones of @p folders are divided by, when most of them are.
    std::set<u32> NamesBelow(const std::map<u32, Rows>& folders, usize level) const {
        std::set<u32> names;
        usize large = 0, divided = 0;
        for (const auto& [name, rows] : folders) {
            const usize at = Telling(rows, level, true);
            if (rows.size() <= rules_.whole || at >= LevelsIn::kMost)
                continue;
            ++large;
            if (const auto parts = Part(rows, at, rules_.most, rules_.loose)) {
                ++divided;
                for (const auto& part : parts->folders)
                    names.insert(part.first);
            }
        }
        if (divided < 3 || 2 * divided < large)
            names.clear();
        return names;
    }

    /// @param beside The names the folders beside it are divided by; null when
    ///        they are not divided alike.
    void Divide(const Folders& folders, usize depth, const Rows& rows, usize level, double loose,
                const std::set<u32>* beside) {
        if (rules_.deeperHeadings)
            level = Telling(rows, level, true);
        std::optional<Parts> parts;
        if (depth < rules_.deepest && rows.size() > rules_.whole) {
            level = Telling(rows, level, false); // A level that parts nothing is none.
            parts = Part(rows, level, depth >= rules_.mostFrom ? rules_.most : 1.0, loose);
        } else if (depth < rules_.deepest && beside && rows.size() >= rules_.alike) {
            parts = Part(rows, level, rules_.most, rules_.alikeLoose);
            if (parts && !std::all_of(parts->folders.begin(), parts->folders.end(),
                                      [&](const auto& part) { return beside->contains(part.first); }))
                parts.reset();
        }
        if (!parts) {
            Leave(folders, rows, level);
            return;
        }
        Leave(folders, parts->rest, level);
        std::set<u32> names;
        if (rules_.alike != 0 && depth > 1 && depth + 1 < rules_.deepest)
            names = NamesBelow(parts->folders, level + 1);
        for (const auto& [name, part] : parts->folders) {
            Folders below = folders;
            below[depth] = name;
            Divide(below, depth + 1, part, level + 1, names.empty() ? rules_.loose : rules_.looser,
                   names.empty() ? nullptr : &names);
        }
    }

    void Headings(u32 other) {
        std::map<Folders, std::map<u32, usize>> counts;
        for (const LevelsOut& row : out_)
            ++counts[row.folders][row.heading];
        const auto kept = [&](const auto& heading) {
            return heading.first != 0 && heading.second >= rules_.heading;
        };
        std::map<Folders, bool> parted;
        for (const auto& [folder, headings] : counts) {
            const usize large = static_cast<usize>(std::count_if(headings.begin(), headings.end(), kept));
            // One heading over everything says nothing.
            parted[folder] = large > 1 || (large == 1 && headings.size() > 1);
        }
        for (LevelsOut& row : out_) {
            const auto& headings = counts.at(row.folders);
            const bool has = parted.at(row.folders);
            if (has && kept(*headings.find(row.heading)))
                continue;
            row.lost = row.heading;
            row.heading = has ? other : 0;
        }
    }

    std::span<const LevelsIn> rows_;
    const LevelRules& rules_;
    std::vector<LevelsOut> out_;
};

} // namespace

LevelRules FourLevelRules(bool textures) {
    LevelRules rules;
    rules.deepest = 4;
    rules.whole = 100;
    // Nearly all of a top folder may be one part: `Items` is mostly armor and weapons.
    rules.mostFrom = textures ? 3 : 2;
    rules.loose = 0.5;
    rules.looser = 0.6;
    rules.alike = 40;
    rules.longHeading = 40;
    rules.deeperHeadings = true;
    return rules;
}

std::vector<LevelsOut> FoldersOfLevels(std::span<const LevelsIn> rows, u32 other, const LevelRules& rules) {
    return Pass(rows, rules).Run(other);
}

} // namespace whiteout::flakes::io

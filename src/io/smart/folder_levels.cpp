#include "io/smart/folder_levels.h"

#include <algorithm>
#include <map>
#include <numeric>

namespace whiteout::flakes::io {

namespace {

class Pass {
public:
    Pass(std::span<const LevelsIn> rows, const LevelRules& rules) : rows_(rows), rules_(rules), out_(rows.size()) {}

    std::vector<LevelsOut> Run(u32 other) {
        std::vector<u32> all(rows_.size());
        std::iota(all.begin(), all.end(), 0u);
        for (auto& [top, rows] : ByLevel(all, 0))
            Divide({top}, 1, rows, 1);
        Headings(other);
        return std::move(out_);
    }

private:
    using Folders = std::array<u32, LevelsIn::kMost>;

    std::map<u32, std::vector<u32>> ByLevel(const std::vector<u32>& rows, usize level) const {
        std::map<u32, std::vector<u32>> parts;
        for (const u32 row : rows)
            parts[level < LevelsIn::kMost ? rows_[row].levels[level] : 0].push_back(row);
        return parts;
    }

    /// Rows that stay in @p folders; the next level is their heading.
    void Leave(const Folders& folders, const std::vector<u32>& rows, usize level) {
        for (const u32 row : rows) {
            const u32 next = level < LevelsIn::kMost ? rows_[row].levels[level] : 0;
            out_[row].folders = folders;
            out_[row].heading = next != 0 ? next : rows_[row].soft;
        }
    }

    void Divide(const Folders& folders, usize depth, const std::vector<u32>& rows, usize level) {
        if (depth >= rules_.deepest || rows.size() <= rules_.whole || level >= LevelsIn::kMost) {
            Leave(folders, rows, level);
            return;
        }
        const std::map<u32, std::vector<u32>> parts = ByLevel(rows, level);
        if (parts.size() == 1 && parts.begin()->first != 0) {
            Divide(folders, depth, rows, level + 1); // A level that parts nothing is none.
            return;
        }
        const auto large = [&](const auto& part) { return part.first != 0 && part.second.size() >= rules_.smallest; };
        usize count = 0, most = 0;
        for (const auto& part : parts)
            if (large(part)) {
                ++count;
                most = std::max(most, part.second.size());
            }
        if (count < 2 || static_cast<double>(most) > rules_.most * static_cast<double>(rows.size())) {
            Leave(folders, rows, level);
            return;
        }
        for (const auto& part : parts) {
            if (!large(part)) {
                Leave(folders, part.second, level);
                continue;
            }
            Folders below = folders;
            below[depth] = part.first;
            Divide(below, depth + 1, part.second, level + 1);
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

std::vector<LevelsOut> FoldersOfLevels(std::span<const LevelsIn> rows, u32 other, const LevelRules& rules) {
    return Pass(rows, rules).Run(other);
}

} // namespace whiteout::flakes::io

#pragma once

// What Diablo II Resurrected says of its own files, read once for its Smart view:
// the game's tables, its texts, and which models and effects each unit file names.

#include "io/smart/smart_games.h"
#include "io/smart/smart_text.h"

#include "whiteout/flakes/types.h"

#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace whiteout::flakes::io::d2r::smart {

using namespace smart_text;

/// One of `data/global/excel/*.txt`: cells between tabs under a line of names.
class Table {
public:
    Table() = default;
    explicit Table(std::vector<char> text);

    class Row {
    public:
        Row(const Table& table, usize at) : table_(&table), at_(at) {}
        /// @brief The cell under @p column; empty where the row or the table has none.
        std::string_view operator[](std::string_view column) const {
            const auto it = table_->columnAt_.find(column);
            return it == table_->columnAt_.end() ? std::string_view() : (*this)[it->second];
        }
        std::string_view operator[](usize column) const {
            return column < table_->columns_.size() ? table_->cells_[at_ * table_->columns_.size() + column]
                                                    : std::string_view();
        }

    private:
        const Table* table_;
        usize at_;
    };
    usize Count() const {
        return columns_.empty() ? 0 : cells_.size() / columns_.size();
    }
    Row At(usize row) const {
        return Row(*this, row);
    }
    /// The names of its columns, by their number.
    std::span<const std::string_view> Columns() const {
        return columns_;
    }

private:
    std::vector<char> text_;
    std::vector<std::string_view> columns_, cells_;
    std::unordered_map<std::string_view, usize> columnAt_;
};

/// One name of a JSON file that says which files the names of the tables have.
struct NamedValues {
    std::string name;
    std::vector<std::string> values; ///< Paths, in the file's order.
};

class Records {
public:
    /// @brief Null when the storage lacks the tables, or when cancelled.
    static std::unique_ptr<const Records> Read(const SmartGame& game, ProgressMonitor& progress);

    // --- The files. A file is its place among all of the list's, by path.

    usize FileCount() const {
        return files_.size();
    }
    /// @brief `data/hd/objects/chests/x_lod0.model`: lower case.
    std::string_view Path(u32 file) const {
        return files_[file].path;
    }
    /// @brief Its last part.
    std::string_view FileName(u32 file) const;
    /// @brief The parts of its path.
    std::vector<std::string_view> Folders(u32 file) const {
        return SplitAt(Path(file), "/");
    }
    /// @brief Its number in the StorageList.
    u32 ListFile(u32 file) const {
        return files_[file].inList;
    }
    /// @brief kNoIndex for a file the list has not.
    u32 Find(std::string_view path) const;
    /// @brief The files that begin with @p folder, as [first, end).
    std::pair<u32, u32> In(std::string_view folder) const;
    /// @brief The models and effects a unit file names, itself or through the files it
    ///        names. Each once, in the order they are named in.
    std::span<const u32> PartsOf(u32 unit) const;
    /// @brief The models and effects a unit file draws by itself, once for each of its
    ///        entities that has it.
    std::span<const u32> DrawnBy(u32 unit) const;

    /// What a skill or a state puts on a body: files no list has.
    struct Overlay {
        std::string name;
        std::vector<u32> parts;
    };
    std::span<const Overlay> Overlays() const {
        return overlays_;
    }
    /// @brief Whether @p word is what the makers' own folder of effects is called.
    bool IsMaker(std::string_view word) const {
        return makers_.contains(std::string(word));
    }

    // --- What the game says.

    const Table& Of(std::string_view table) const;
    /// @brief One of the JSON files that say which file a name has: `monsters`.
    const std::vector<NamedValues>& Index(std::string_view name) const;

    /// @brief The game's text under @p key in English, without its colors; empty for
    ///        none. Whatever is asked for here, Local can put into the user's language.
    std::string_view Name(std::string_view key) const;
    /// @brief @p english in the language of the user's names, or itself. A name of ours
    ///        that a thing or a place of the game has too is as good as the game's.
    std::string_view Local(std::string_view english) const;
    /// @brief Let Local know that @p english is @p local.
    void Know(std::string_view english, std::string_view local) const {
        if (!english.empty() && !local.empty())
            local_.try_emplace(std::string(english), local);
    }
    /// @brief The other language's text under @p key; the English one where it is.
    std::string_view LocalOf(std::string_view key) const;

    /// @brief Put the words @p word is glued of in @p out: `poisoncloud` is two. It goes
    ///        there whole unless all of it are words of the game's own.
    void Unglue(std::string_view word, std::vector<std::string>& out) const;

private:
    class Reader;
    struct File {
        std::string path;
        u32 inList = 0;
    };
    struct Text {
        std::string english, local;
    };

    std::vector<File> files_;
    std::unordered_map<u32, std::vector<u32>> parts_, drawn_;
    std::vector<Overlay> overlays_;
    std::unordered_set<std::string> makers_;
    std::map<std::string, Table, std::less<>> tables_;
    std::map<std::string, std::vector<NamedValues>, std::less<>> indexes_;
    std::unordered_map<std::string, Text> texts_;
    mutable std::map<std::string, std::string, std::less<>> local_; ///< Filled on one thread, as the rows are made.
    std::unordered_map<std::string, std::string> alike_; ///< Things and places by their English in small letters.
    std::unordered_set<std::string> vocabulary_;
};

} // namespace whiteout::flakes::io::d2r::smart

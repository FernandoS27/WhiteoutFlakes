#pragma once

// What the parts of World of Warcraft's Smart view share: the models of the
// install, the client's tables, names in the user's language, and the rows each
// part makes of its models. A row only says what it is, as a list of levels
// (`World objects`, `Plants`, `Trees`); folder_levels.h makes the folders of all
// of them. specs/WOW_SMART_VIEW_DESIGN.md is the design.

#include "io/smart/smart_words.h"
#include "io/storage_list.h"

#include <whiteout/database/table.h>

#include <array>
#include <deque>
#include <functional>
#include <initializer_list>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace whiteout::flakes::io {
class ProgressMonitor;
}

namespace whiteout::flakes::io::wow::smart {

/// One model: an .m2, or the root of a .wmo.
struct Model {
    u32 id = 0;            ///< FileDataID.
    u32 file = 0;          ///< In the StorageList.
    bool building = false; ///< A .wmo.
    std::string_view path; ///< `creature/bear/bear.m2`: small letters.

    std::string_view Stem() const;   ///< `bear`: the name without its extension.
    std::string_view Folder() const; ///< `bear`: the last folder of the path.
};

/// Every model of the list, by id.
class Models {
public:
    explicit Models(const StorageList& list);
    std::span<const Model> All() const {
        return models_;
    }
    const Model* Find(u32 id) const;

private:
    std::string paths_;
    std::vector<Model> models_;
};

/// The client's tables, read when asked for and not kept.
class ClientTables {
public:
    using Read = std::function<std::optional<std::vector<u8>>(const char* path, u32 fileId)>;
    explicit ClientTables(Read read) : read_(std::move(read)) {}

    /// @brief `dbfilesclient/<name>.db2`. Empty when it is missing or has no field
    ///        @p lastField: what needs it is left out then.
    std::optional<::whiteout::database::Table> Open(const char* name, u32 fileId, u32 lastField) const;

private:
    Read read_;
};

template <typename F>
void EachRow(const ::whiteout::database::Table& table, F&& each) {
    for (usize i = 0; i < table.rowCount(); ++i)
        if (const ::whiteout::database::Row row = table.row(i); !row.isEncrypted())
            each(row);
}
inline u32 U(const ::whiteout::database::Row& row, u32 field, u32 index = 0) {
    return static_cast<u32>(row.getUInt(field, index));
}
inline i32 I(const ::whiteout::database::Row& row, u32 field, u32 index = 0) {
    return static_cast<i32>(row.getInt(field, index));
}
inline std::string_view S(const ::whiteout::database::Row& row, u32 field, u32 index = 0) {
    return row.getString(field, index);
}

/// A text by number: the same text has the same number. 0 is none.
using NameId = u32;

/// The names of folders and headings, in the user's language where they are ours
/// and in the install's where they are the game's.
class Names {
public:
    /// @brief @p tables gives the game's own words for what it has a word for.
    Names(const SmartWords& words, const ClientTables& tables);

    /// @brief One of the names of wow_names.cpp, by its English.
    NameId Own(std::string_view english);
    /// @brief A name that was read from the game.
    NameId Text(std::string_view text);
    std::string_view View(NameId id) const {
        return texts_[id];
    }
    /// @brief The English of an Own name; the text itself of another.
    std::string_view English(NameId id) const;
    /// @brief What Own was asked for and wow_names.cpp has not: shown in English.
    const std::vector<std::string>& Missing() const {
        return missing_;
    }

private:
    std::deque<std::string> texts_{std::string()};
    std::unordered_map<std::string_view, NameId> idOf_, own_;
    std::unordered_map<NameId, std::string_view> english_;
    std::deque<std::string> asked_;
    std::vector<std::string> missing_;
};

inline constexpr usize kExpansions = 12;
/// @brief `Legion` for 6: the English name of an expansion, for Names::Own.
std::string_view ExpansionName(u32 expansion);
/// @brief The expansion a file came with, told from its id: they grow over time.
///        The first three are not told apart, and are 2.
u32 ExpansionOfFile(u32 id);

/// The dungeon journal: every instance, its bosses, and which expansion it is of.
struct Journal {
    static constexpr u32 kNone = 0xFFFFFFFFu;
    enum class Kind : u32 { None = 0, Dungeon = 1, Raid = 2, Battleground = 3, Arena = 4, Scenario = 5 };
    struct Instance {
        u32 id = 0;
        std::string name;
        u32 map = 0;
        u32 expansion = kNone; ///< The journal's word for it; the map's where it has none.
        Kind kind = Kind::None;
        /// Not a place of its own: the world bosses of a continent.
        bool world = false;
    };
    struct Encounter {
        u32 id = 0;
        std::string name;
        u32 instance = 0; ///< Id.
    };
    std::vector<Instance> instances;   ///< In the table's order.
    std::vector<Encounter> encounters; ///< Likewise.
    std::unordered_map<u32, u32> instanceAt, encounterAt; ///< By id, into those.

    void Load(const ClientTables& tables);
    const Instance* FindInstance(u32 id) const;
    const Encounter* FindEncounter(u32 id) const;
    /// @brief The folder of an instance under its expansion: several small ones of
    ///        one place share it.
    static NameId Place(const Instance& instance, Names& names);
};

/// One thing in one place. It opens the first of its looks.
struct Row {
    static constexpr usize kLevels = 5;
    struct Look {
        u32 file = 0;     ///< In the StorageList.
        std::string name; ///< Empty for the one the row is named after.
    };
    std::array<NameId, kLevels> levels{}; ///< The top folder first; 0 after the last.
    /// What parts these rows further where the levels say no more, usually the
    /// expansion. It never makes a folder.
    NameId heading = 0;
    std::string title;
    std::string note;
    std::string words; ///< StorageView::itemWords.
    std::vector<Look> looks;

    usize Depth() const;
};

class Rows {
public:
    /// @brief Add @p file to the row @p key of these levels, made when new. A look
    ///        without a name goes first and names the row; else the first one does.
    Row& Put(std::initializer_list<NameId> levels, NameId heading, std::string_view key, std::string_view title,
             std::string_view note, u32 file, std::string_view look = {});
    Row& Put(std::span<const NameId> levels, NameId heading, std::string_view key, std::string_view title,
             std::string_view note, u32 file, std::string_view look = {});
    /// @brief Leave @p file to the later parts as well: the row it has is a second
    ///        one, a cart of the world among the mounts.
    void LeaveOpen(u32 file) {
        files_.erase(file);
    }
    /// @brief Whether a row has @p file already.
    bool Has(u32 file) const {
        return files_.contains(file);
    }
    std::vector<Row>& All() {
        return rows_;
    }

private:
    std::vector<Row> rows_;
    std::unordered_map<std::string, u32> rowAt_;
    std::unordered_set<u32> files_;
};

/// One more name to find @p row by; the same one once.
void AddWord(Row& row, std::string_view word);

/// What each part works with.
struct Part {
    const Models& models;
    const ClientTables& tables;
    const Journal& journal;
    Names& names;
    Rows& rows;
    ProgressMonitor& progress;
};

/// @brief A spell's effect among the props, `8fx_spell_...`, where the game keeps a
///        thousand of them. What belongs to the scenery, a campfire's smoke, is not.
bool IsEffectOfWorld(const Model& model);

// In this order: a later one leaves out what an earlier one has placed.
void SortItems(Part& part);     ///< item/
void SortCreatures(Part& part); ///< creature/, character/
void SortWorld(Part& part);     ///< world/, dungeons/, housing/, interiors/
void SortEffects(Part& part);   ///< spells/, interface/, environments/, cameras/ and the rest.

} // namespace whiteout::flakes::io::wow::smart

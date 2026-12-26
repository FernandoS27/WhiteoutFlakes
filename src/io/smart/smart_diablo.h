#pragma once

// What Diablo III and Diablo IV have in common. Every model a game places is
// drawn by an actor, and the actor says what kind of thing it is; so the actors
// are the rows, and those that draw one model are one row. In Diablo IV the kinds
// are the folders; Diablo III's say less, and its names decide (d3_names.h). The
// numbers are the games' own, read from the tables in their programs.

#include "io/smart/smart_view_builder.h"

#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace whiteout::flakes::io {

/// `eActorType`, the same in both games.
enum class ActorType : i32 {
    Invalid,
    Monster,
    Gizmo, ///< An object: chests, doors, shrines, all one can click or break.
    ClientEffect,
    ServerProp,
    Environment,
    Critter,
    Player,
    Item,
    AxeSymbol,
    Projectile,
    CustomBrain,
    Foliage,
    MinimapSecret,
    Mount,
};

/// @brief The folder for Diablo IV's objects of @p kind, an eActorGizmoType.
SmartWord ObjectFolderWord(i32 kind);

/// @brief Whether a name is a try-out's, or a file's that is still locked: one for
///        a season to come.
bool IsHiddenName(std::string_view name);
/// @brief Whether a model is only a mark in the editor, or none.
bool IsMarkerModel(std::string_view name);

class DiabloView {
public:
    DiabloView(const StorageList& list, const SmartWords& words);

    struct Actor {
        u32 file = 0;
        ActorType type = ActorType::Invalid;
        i32 object = -1;        ///< Its kind, of a Gizmo.
        std::string_view model; ///< The name of what it draws; empty for nothing.
        std::string_view name;  ///< What the game calls it; empty when it has no name.
        std::string_view region; ///< Of a copy for one region: `JP`.
    };

    /// @brief One of the folders at the top, in the order the user meets them.
    u32 Top(SmartWord word);
    /// @brief A folder of a word of its own in one of those.
    u32 In(SmartWord top, SmartWord word, u32 rank = SmartViewBuilder::kByName) {
        return out_.Folder(Top(top), word, rank);
    }
    u32 In(SmartWord top, std::string_view name) {
        return out_.Folder(Top(top), name);
    }

    u32 Textures() {
        return out_.Folder(0, SmartWord::Textures, SmartViewBuilder::kLast);
    }
    /// @brief The folder of tests and marks, shown on demand.
    u32 Placeholders();

    /// @brief The folder of the items of a type the game calls @p type and has
    ///        @p count of. Those of very few are among the others: the games have
    ///        a hundred such types.
    u32 ItemFolder(std::string_view type, usize count);

    /// @brief The folder an actor's type gives it in Diablo IV. Monsters and items have
    ///        more to say, so these go to the folder of the others.
    u32 FolderOf(const Actor& actor);
    /// @brief Put @p actor in @p folder, or with the placeholders if it is one.
    void Add(const Actor& actor, u32 folder);
    /// One of the files of a row, and what it is called there.
    struct Look {
        u32 file = 0;
        std::string_view name; ///< Empty for the file's own.
    };
    /// @brief A row that is sorted already. It opens the first of @p looks.
    void AddRow(u32 folder, std::string_view title, std::span<const Look> looks);
    /// @brief A file no actor comes with.
    void AddFile(u32 file, u32 folder, std::string_view region = {});
    /// @brief One more copy of the model @p model, wherever that is shown.
    void AddCopy(u32 file, std::string_view model, std::string_view region);
    /// @brief Whether an actor draws @p model.
    bool Draws(std::string_view model) const;

    StorageViewPtr Finish();

private:
    struct Entry {
        u32 folder = 0;
        u32 file = 0;
        u32 model = 0; ///< One number a model; 0 keeps the row to itself.
        std::string name;
    };
    struct Copy {
        u32 file = 0;
        std::string title;
    };
    void WriteRow(const Entry* first, const Entry* last);

    const StorageList& list_;
    SmartViewBuilder out_;
    std::vector<Entry> entries_;
    std::vector<std::string> models_{std::string()};  ///< By their number.
    std::unordered_map<std::string, u32> modelAt_;    ///< By name in lower case.
    std::unordered_map<u32, std::vector<Copy>> copies_; ///< By model.
};

/// @brief A file's name without its extension.
std::string_view FileStem(std::string_view name);
std::string LowerText(std::string_view s);

} // namespace whiteout::flakes::io

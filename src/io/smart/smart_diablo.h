#pragma once

// What Diablo III's Smart view is put together with. Every model a game places is
// drawn by an actor, and the actor says what kind of thing it is; that alone says
// little in Diablo III, so its names decide (d3_names.h). The numbers are the
// game's own, read from the tables in its program.

#include "io/smart/smart_view_builder.h"

#include <span>
#include <string>
#include <string_view>

namespace whiteout::flakes::io {

/// `eActorType`, the same in Diablo IV.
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

/// @brief Whether a name is a try-out's.
bool IsHiddenName(std::string_view name);

class DiabloView {
public:
    DiabloView(const StorageList& list, const SmartWords& words);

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

    /// One of the files of a row, and what it is called there.
    struct Look {
        u32 file = 0;
        std::string_view name; ///< Empty for the file's own.
    };
    /// @brief A row that is sorted already. It opens the first of @p looks.
    void AddRow(u32 folder, std::string_view title, std::span<const Look> looks);
    /// @brief A file no actor comes with.
    void AddFile(u32 file, u32 folder);

    StorageViewPtr Finish();

private:
    const StorageList& list_;
    SmartViewBuilder out_;
};

/// @brief A file's name without its extension.
std::string_view FileStem(std::string_view name);
std::string LowerText(std::string_view s);

} // namespace whiteout::flakes::io

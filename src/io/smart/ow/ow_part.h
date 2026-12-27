#pragma once

// The parts of Overwatch's Smart view: each says in rows what the files it knows
// are, and smart_ow.cpp makes one tree of them.

#include "io/smart/ow/ow_facts.h"
#include "io/smart/ow/ow_listed.h"

#include <deque>
#include <map>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace whiteout::flakes::io::overwatch {

/// Between these, a text is one of ow_name_rows.cpp and is shown in the viewer's
/// language. The rest is the game's, in its own, or the listfile's.
inline constexpr char kOurs = '\1', kOursEnd = '\2';
std::string Ours(std::string_view english);

inline constexpr std::string_view kTextures = "Textures", kHidden = "Placeholders";

struct Row {
    std::vector<std::string> levels; ///< Folders, the top one first.
    bool settled = false;            ///< All of them are folders; else they are as folder_levels.h has them.
    u32 alone = 0;                   ///< Bit i: level i is good for a heading alone.
    std::string heading;             ///< Of a settled one.
    u32 rank = 0;                    ///< Of that heading among those of its folder.
    std::string title, note, words;
    struct Look {
        u32 file = 0;
        std::string title;
    };
    std::vector<Look> looks; ///< The first is what the row opens.
};

/// The names a listfile gives.
class Names {
public:
    Names(const StorageList& list, const Facts& facts);

    bool Given(u32 file) const {
        return at_[file] != kNoIndex;
    }
    /// @brief What the name of @p file says; nothing without one.
    const Listed& Of(u32 file) const {
        static const Listed none;
        return Given(file) ? rows_[at_[file]].listed : none;
    }
    /// @brief The path it gives.
    std::string_view PathOf(u32 file) const {
        return Given(file) ? std::string_view(rows_[at_[file]].path) : std::string_view();
    }

private:
    struct Named {
        std::string path;
        Listed listed;
    };
    std::vector<u32> at_;     ///< By file, into rows_.
    std::deque<Named> rows_;  ///< Which never moves what the views are into.
};

struct Sources {
    const StorageList& list;
    const Facts& facts;
    const Names& names;
};

/// What the heroes' part finds out for the others.
struct HeroNames {
    std::unordered_set<Guid> models;                                  ///< Those it has shown.
    std::unordered_map<std::string_view, std::string> heroes;         ///< By the listfile's folder.
    std::map<std::pair<std::string_view, std::string_view>, std::string> skins; ///< By hero's and own.
};
/// The same of the maps' part.
struct PlaceNames {
    std::unordered_map<std::string_view, std::string> places; ///< By the listfile's folder.
};

HeroNames SortHeroes(const Sources& from, std::vector<Row>& rows);
void SortKeepsakes(const Sources& from, std::unordered_set<Guid>& shown, std::vector<Row>& rows);
PlaceNames SortWorld(const Sources& from, const std::unordered_set<Guid>& shown, std::vector<Row>& rows);
void SortTextures(const Sources& from, const HeroNames& heroes, const PlaceNames& places, std::vector<Row>& rows);

/// @brief "Unnamed 3F2A", for what nothing has a name for.
std::string Unnamed(Guid guid);
/// @brief The skin of the listfile's folder @p skin, for one the game has no name of.
std::string SkinTitle(std::string_view skin);
/// @brief What the listfile calls @p file, as a title; empty without a name.
std::string GivenTitle(const Sources& from, u32 file);
/// @brief A row of @p file in the folders its listfile has for it, below @p top.
Row AsGiven(const Sources& from, u32 file, std::string_view top = {});
/// @brief Settled folders for @p files, which nothing says a thing of: runs of @p run
///        ids, as files that came to the game together are next to each other.
void AddRuns(const Sources& from, std::vector<u32> files, const std::vector<std::string>& levels, usize run,
             std::vector<Row>& rows);

} // namespace whiteout::flakes::io::overwatch

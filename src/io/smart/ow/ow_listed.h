#pragma once

// What a path of the listfile in resources/listfiles/ says (specs/
// OVERWATCH_LISTFILE.md, section 3). One of another scheme says nothing here, and
// its files stay in the folders it has for them.

#include "io/ow/ow_paths.h"

#include <string>
#include <string_view>

namespace whiteout::flakes::io::overwatch {

struct Listed {
    enum class Of : u8 {
        Nothing,
        Hero,
        Npc,
        Charm,
        Souvenir,
        World,   ///< `maps/<place>/<category>/` and `unplaced/<category>/`.
        Surface, ///< `surfaces/<category>/`.
        Clip,    ///< `animations/`, in the folder of what plays it; of it no more than the name.
    };
    Of of = Of::Nothing;
    std::string_view place;    ///< `ana`, `busan`; empty for `shared` and `unplaced`.
    std::string_view skin;     ///< The folder in the hero's; empty for the hero's own.
    std::string_view category;
    std::string_view name;     ///< Beyond the folders it repeats: `biotic_rifle`, `chair_office_wheeled`.
    std::string_view number;   ///< Of one of several with that name: `02`.
    std::string_view role;     ///< Of a texture: `basecolor`, `map_0eee7bae`.
    std::string_view id;       ///< Of a surface, which many share a name but for that, and of a
                               ///< texture whose name says its role alone.
    u32 material = 0;          ///< The `_m03` of a texture, counted from 1.
    bool unsure = false;       ///< The name says `unk`.
};

/// @brief What @p path (its folders parted by either slash) says of @p guid. The views
///        are into @p path.
Listed ListedOf(std::string_view path, ::whiteout::models::ow::Guid guid);

/// @brief A name as a title: `chair_office_wheeled` is "Chair office wheeled".
std::string TitleOf(std::string_view name);

} // namespace whiteout::flakes::io::overwatch

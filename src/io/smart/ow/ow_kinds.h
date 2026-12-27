#pragma once

// What a model of a map is, by the words of its listfile name: the folders of the
// Smart view's Buildings and World objects. All names are in ow_name_rows.cpp.

#include <string_view>

namespace whiteout::flakes::io::overwatch {

struct Kind {
    std::string_view group;    ///< "Buildings", or a part of World objects: "Furniture".
    std::string_view kind;     ///< "Tables and desks"; empty for one of no kind.
    std::string_view material; ///< "Wood", or else a form, "Curved and round"; empty where the name says none.
};

/// @brief The kind of a model called @p name in the listfile's @p category; no group
///        for a category that is not one of its.
Kind KindOf(std::string_view category, std::string_view name);

/// @brief The kind of a surface: the folder for the listfile's `surfaces/<category>/`.
std::string_view SurfaceOf(std::string_view category);

/// @brief What @p role of a texture is, `basecolor`: "Color". Empty for one unknown.
std::string_view RoleOf(std::string_view role);

/// @brief Where a role comes among those of a material: what shows it best first.
int RankOf(std::string_view role);

} // namespace whiteout::flakes::io::overwatch

#pragma once

// Where Smart Explore shows Diablo III's models, told by their names.
//
// The game's data does not say it well. A monster's record has a kind and a race,
// but the angels one can talk to are human by it, and Malthael's reapers are angels;
// a "chest" is all that can be looted, corpses too; and most models are pieces of a
// map or effects, which have no kind at all. The names are regular, so they decide:
// the kinds of the actors that draw a model choose a list, and its name a folder there.

#include "io/smart/smart_words.h"

#include <string>
#include <string_view>

namespace whiteout::flakes::io {

/// One of the game's own texts: a list of them (`Zones`) and a key there.
struct D3Text {
    std::string_view list, key;

    bool operator==(const D3Text&) const = default;
};

struct D3Folder {
    SmartWord top = SmartWord::Other;
    SmartWord in = SmartWord::Other; ///< The same as `top` for no folder of its own there.
    D3Text name;                     ///< What the game calls the folder, instead of `in`.

    bool operator==(const D3Folder&) const = default;
    /// Whether it is the one for what says nothing of itself.
    bool IsRest() const {
        return name.key.empty() && (in == SmartWord::Other || in == SmartWord::Props);
    }
};

/// The actors that draw a model.
struct D3Use {
    u32 types = 0;     ///< A bit for each ActorType there is among them.
    i32 object = -1;   ///< The kind most of the gizmos are.
    i32 monster = -1;  ///< The kind most of the monsters are.
    bool scene = false; ///< Whether a scene is called so: it is a piece of a map.
};

/// @brief A name in small letters, without what only tells its patch: `x1_`, `p6_`.
std::string D3BareName(std::string_view name);

/// @brief Whether a model is a mark in the editor, or a stand-in.
bool IsD3Mark(std::string_view bare);
/// @brief Whether a model is only what particles come from. Each actor with it is
///        another effect.
bool IsD3Emitter(std::string_view bare);

/// @brief The folder of a model, or of what is called @p name and drawn by @p use.
///        Not for items: these have a type.
D3Folder D3FolderOf(std::string_view name, const D3Use& use);

/// @brief The item @p name is a part or a cut of: `shoulderPad_wizF_norm_base_02_L` is
///        of `shoulderPads_norm_base_02`, `Axe_norm_base_flippy_01` of `Axe_norm_base_01`.
std::string D3WholeItem(std::string_view name);
/// @brief What a whole item is by its name: `axe`; empty when it does not say.
std::string D3ItemFamily(std::string_view whole);

} // namespace whiteout::flakes::io

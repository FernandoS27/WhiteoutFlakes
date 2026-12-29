#pragma once

// What a storage is browsed for: which files are worth listing, by game.

#include "whiteout/flakes/enums.h" // ProductId
#include "whiteout/flakes/types.h"

#include <string_view>

namespace whiteout::flakes::io {

// What a storage is worth walking for, one bit per thing a host would offer as
// a checkbox — so the grouping is the user's ("models", "effects"), not the
// file extension's.
//
// Which bits *apply* is a property of the game (BrowseTypesFor): Warcraft III
// ships models and PopcornFX effects, World of Warcraft ships `.m2` and
// nothing else this can draw. Which of them are *on* is the user's choice, and
// changing that re-filters without reopening anything — the tree is built once
// with every type the game has.
enum class BrowseType : u32 {
    None = 0,
    Models = 1u << 0,  // .mdx / .mdl
    Effects = 1u << 1, // .pkb / .pkfx
    M2 = 1u << 2,      // .m2
    M3 = 1u << 3,      // .m3
    Actor = 1u << 4,   // .acr / .app
    // .blp / .dds / .tga — the images the models above sample. Not drawable
    // themselves: a host that browses for one shows a decoded picture, not a
    // rendered scene.
    Textures = 1u << 5,
    // .wmo roots. Appended, never inserted: hosts persist these bits.
    Wmo = 1u << 6,
    // .facefx / .facefx_ingame — the FaceFX actor a Warcraft III model names.
    // Not drawable either, and nothing to browse through: a host lists them
    // only to fill that one field.
    FaceFx = 1u << 7,
    // Diablo II Resurrected's `.model` at its most detailed: `<name>_lod0.model`,
    // or one with no `_lodN` at all. The other LODs are the same model again.
    D2rModel = 1u << 8,
    // Diablo II Resurrected's unit files: a `.json` of a character, an object, an
    // item or a missile, which opens with all its models and effects. The folder is
    // what says so, as every other `.json` in the install is something else.
    D2rUnit = 1u << 9,
    // Diablo II Resurrected's `.particles`: PopcornFX bakes, as `.pkb` is.
    D2rEffect = 1u << 10,
    // An Overwatch hero, listed by name, or one in a skin, and its models. These
    // two go by GUID: nothing else in that install has a name. All are told by the
    // GUID, not the extension.
    OwHero = 1u << 11,
    OwModel = 1u << 12,
    // .m3a, StarCraft II's animations for a model that names none of them. A
    // host lists them only to attach one, as it does a FaceFX actor.
    M3Anims = 1u << 13,
};

constexpr BrowseType operator|(BrowseType a, BrowseType b) {
    return static_cast<BrowseType>(static_cast<u32>(a) | static_cast<u32>(b));
}
constexpr BrowseType operator&(BrowseType a, BrowseType b) {
    return static_cast<BrowseType>(static_cast<u32>(a) & static_cast<u32>(b));
}
constexpr BrowseType operator~(BrowseType a) {
    return static_cast<BrowseType>(~static_cast<u32>(a));
}
constexpr bool Any(BrowseType t) {
    return static_cast<u32>(t) != 0;
}

// Every type @p game ships. Neutral means "no game said", which a loose folder
// is — it gets all of them, because a directory of mixed content is exactly
// what nobody can narrow.
BrowseType BrowseTypesFor(ProductId game);

// Which of @p available a freshly opened storage LISTS: everything but
// Textures, FaceFx and M3Anims. Every game ships far more images than models - a World
// of Warcraft install is mostly `.blp` - so listing them by default buries what
// the browse was opened for. A checkbox turns them on, and a host that persists
// its mask keeps that choice. An actor or an animation file is no more a thing
// to open than an image is.
//
// Unless those are ALL that was walked for (SetOpenTypes(Textures), i.e. a
// texture picker): hiding the only type there is would show an empty grid
// rather than a narrower one.
BrowseType DefaultEnabledTypes(BrowseType available);

// Display name for a single bit, e.g. "Models (.mdx)". Empty for a mask that
// is not exactly one type.
const char* BrowseTypeLabel(BrowseType one);

// Which type @p fileName is, or None when it is not something to browse for.
// A unit file is told by its folder, so that one needs the whole path (any
// separator, ':' included); a bare `.json` name is None.
BrowseType BrowseTypeOfFile(std::string_view fileName);

} // namespace whiteout::flakes::io

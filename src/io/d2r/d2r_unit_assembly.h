#pragma once

// Diablo II Resurrected units: a unit file put together into one drawable.
//
// The unit file is the authority (D2R_MODELS_PLAN.md §2.1, rule 4): its
// skeleton, its base models, every variant of every part slot at LOD 0, and
// every attachment — an item's own unit file, grafted under its bone with the
// attachment transform. One adapter holds them all, and D2rUnitAppearance
// picks what shows. A reference that is not shipped is skipped and logged
// (rule 5): 210 model references and 22 skeletons name nothing shipped.

#include "whiteout/flakes/types.h"

#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::io {

class D2rAssetCache;
class D2rModelAdapter;

/// A player's items by attach location (0 head, 5 right hand, 6 left hand,
/// 7 shield): item unit files, by game path.
using D2rPlayerItems = std::map<i32, std::string>;

/// @brief Whether @p bytes are a unit file: JSON whose `type` is `UnitDefinition`.
bool LooksLikeD2rUnit(std::span<const u8> bytes);

/// @brief The player class (models::d2r::PlayerClass) a unit file in
///        `character/player/` draws, by its name; nullopt for any other unit.
std::optional<i32> D2rPlayerClassOf(std::string_view unitPath);

/// @brief The unit file that draws monster @p name, through
///        `data/hd/character/monsters.json` (`fallen2` -> `.../enemy/fallen1.json`).
std::optional<std::string> D2rUnitForMonster(D2rAssetCache& cache, std::string_view name);

/// @brief The item unit files among @p listing's paths under `data/hd/items/`,
///        sorted, as game paths. By where they sit, not by reading them: not
///        the tables at the top, not `dropped_items/`, and not inside an
///        item's own folder, which holds its state machines (508 of 508 on
///        3.3.93847).
std::vector<std::string> D2rItemUnitPaths(std::span<const std::string> listing);

/// @brief The unit file @p bytes, read from @p path, put together with the
///        player @p items. Null when it does not parse, or has nothing to draw
///        (no skeleton shipped, or no model): the log says which.
std::shared_ptr<D2rModelAdapter> AssembleD2rUnit(std::string_view path, std::span<const u8> bytes,
                                                 D2rAssetCache& cache,
                                                 const D2rPlayerItems& items = {});

} // namespace whiteout::flakes::io

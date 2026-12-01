#pragma once

// Diablo II Resurrected's two spellings of one file.
//
// The game's own files name each other by game path (`data/hd/...`), and its
// storage names every file under a `data:` root (`data:data/hd/...`). Only the
// second resolves. Case and slash direction need no help: the lookup ignores
// both.

#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::io {

/// The root every name in Diablo II Resurrected's storage starts with.
inline constexpr std::string_view kD2rCascRoot = "data:";

/// @brief Whether @p path starts with the storage's root, in any case. No
///        other game's storage names a file under it.
bool D2rIsCascPath(std::string_view path);

/// @brief @p gamePath as the storage names it: `data/hd/x.texture` becomes
///        `data:data/hd/x.texture`. A path that already starts with the root is
///        returned as it is.
std::string D2rCascPath(std::string_view gamePath);

/// @brief One file's name however it was spelled: no `data:` root, lower case,
///        `/` separators. What a cache keys on, since the storage ignores both.
std::string D2rGamePathKey(std::string_view path);

/// @brief Whether @p path names a `.model`, in any case.
bool D2rIsModelPath(std::string_view path);
/// @brief Whether @p path names a `.json` under the game's `data/` tree, where
///        unit files live; whether it is one is its content's to say.
bool D2rIsUnitFilePath(std::string_view path);

/// @brief The storage paths a `.model` name may mean, in the order to try them:
///        the name itself, then its LOD 0 when it has no `_lodN` suffix. Unit
///        files name their parts without one, and every shipped unit model has
///        a `_lod0` (D2R_MODELS_PLAN.md §3, LODs).
std::vector<std::string> D2rModelCandidates(std::string_view path);

} // namespace whiteout::flakes::io

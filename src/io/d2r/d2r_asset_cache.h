#pragma once

// D2rAssetCache — Diablo II Resurrected's parsed files, by game path.
//
// Units share files: 382 model references point into another unit's folder,
// and every part of a unit reads the same skeleton. So a file is read and
// parsed once and handed out shared. Keyed by D2rGamePathKey, since the
// storage ignores case and slash direction and the game's own files spell one
// name several ways (`Fallen_armor_ORM` beside `Fallen_armor_orm`).
//
// Single-threaded, as D3SnoCache is: the loader owns it, and the spawn path
// is its only caller. A name that is not shipped is remembered as such, which
// is the normal case for a stale reference (D2R_MODELS_PLAN.md §2.1, rule 5).

#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/types.h"

#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace whiteout::models::d2r {
class AnimationSet;
struct ModelFile;
struct ItemTransforms;
struct MonsterAliases;
struct Skeleton;
struct StateMachine;
struct UnitDefinition;
} // namespace whiteout::models::d2r

namespace whiteout::flakes::io {

struct D2rHairTable;

/// @brief A Granny file as Diablo II Resurrected ships it: the 64-bit
///        little-endian magic and the game's type tag `0x80000039`. A
///        `.model`, a `.skeleton` or an `.animations` alike.
bool LooksLikeD2r(std::span<const u8> bytes);

class D2rAssetCache {
public:
    explicit D2rAssetCache(IContentProvider* provider) : provider_(provider) {}

    /// @brief Re-point at another provider. Implies @ref Clear: one install's
    ///        files are not another's.
    void SetContentProvider(IContentProvider* provider);
    void Clear();

    /// @brief A `.model` by game or storage path; null when it is not shipped
    ///        or does not parse (the log says which).
    std::shared_ptr<const models::d2r::ModelFile> Model(std::string_view path);
    /// @brief The same, for bytes the caller already read: the spawn sniffed
    ///        them, and reading the file again would be the first load's
    ///        duplicate read.
    std::shared_ptr<const models::d2r::ModelFile> AdoptModel(std::string_view path,
                                                             std::span<const u8> bytes);
    /// @brief A model as a unit file names it, with no LOD suffix: its LOD 0,
    ///        else the name itself. Null when neither is shipped.
    std::shared_ptr<const models::d2r::ModelFile> UnitModel(std::string_view path);
    /// @brief A unit's `.skeleton`.
    std::shared_ptr<const models::d2r::Skeleton> Skeleton(std::string_view path);
    /// @brief A unit or item file. Items are shared by many units.
    std::shared_ptr<const models::d2r::UnitDefinition> Unit(std::string_view path);
    /// @brief An animation state machine.
    std::shared_ptr<const models::d2r::StateMachine> StateMachine(std::string_view path);
    /// @brief A folder's `combined.animations`. 57 units play another unit's
    ///        folder, so a set is shared; its curves unpack per clip, on the
    ///        clip's first sample.
    std::shared_ptr<const models::d2r::AnimationSet> Animations(std::string_view path);
    /// @brief `data/hd/character/monsters.json`, kept once read; null when the
    ///        storage does not ship it.
    const models::d2r::MonsterAliases* Monsters();
    /// @brief `data/hd/global/palette/itemtransforms.json`, what each colour
    ///        does to an item; kept once read, null when it is not shipped.
    std::shared_ptr<const models::d2r::ItemTransforms> ItemTransforms();

    /// @brief A hair material's lighting table (its `ReflectanceTexture`) with
    ///        the mips the game builds for @p selfShadowing; null when it is
    ///        not shipped or not a table.
    std::shared_ptr<const D2rHairTable> HairTable(std::string_view path, f32 selfShadowing);

    /// @brief The file's bytes through the storage, under the `data:` root.
    std::optional<std::vector<u8>> ReadBytes(std::string_view path);

private:
    std::shared_ptr<const models::d2r::ModelFile> ParseModel(const std::string& key,
                                                             std::span<const u8> bytes);
    /// The cached model for @p key, reading it on a first ask; a miss is
    /// remembered, and logged when @p logMiss.
    std::shared_ptr<const models::d2r::ModelFile> Lookup(const std::string& key, bool logMiss);

    IContentProvider* provider_ = nullptr;
    // A null entry is a remembered miss.
    std::unordered_map<std::string, std::shared_ptr<const models::d2r::ModelFile>> models_;
    std::unordered_map<std::string, std::shared_ptr<const models::d2r::Skeleton>> skeletons_;
    std::unordered_map<std::string, std::shared_ptr<const models::d2r::UnitDefinition>> units_;
    std::unordered_map<std::string, std::shared_ptr<const models::d2r::StateMachine>> machines_;
    std::unordered_map<std::string, std::shared_ptr<const models::d2r::AnimationSet>> animations_;
    std::unordered_map<std::string, std::shared_ptr<const D2rHairTable>> hairTables_;
    std::shared_ptr<const models::d2r::MonsterAliases> monsters_;
    std::shared_ptr<const models::d2r::ItemTransforms> itemTransforms_;
};

} // namespace whiteout::flakes::io

#pragma once

// ============================================================================
// StarCraft II and Heroes sounds as the game's GameData spells them: the CSound
// records of sounddata.xml, which an `Evt_Sound` key names by id.
//
// A record resolves as a CLight does (sc2_light_data.h): the class default
// (<CSound default="1"> with no id), then the parent chain root first, then the
// record's own definitions in the order they were added. AssetArray is an
// array: an entry with index= edits that slot, removed="1" empties it, and one
// with no index is its definition's next slot from 0. `##id##` in a file is the
// id being resolved, so a template parent names each child's own file.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace whiteout::flakes::io {

struct Sc2SoundFile {
    std::string path; ///< As written: `Assets\Sounds\...\X0.wav`.
    f32 volumeDb = 0; ///< The entry's own Volume, the middle of its range.
};

struct Sc2SoundInfo {
    std::vector<Sc2SoundFile> files; ///< Only the slots that name a file.
    f32 volumeDb = 0;                ///< The record's Volume, the middle of its range.
};

class Sc2SoundCatalog {
public:
    /// One sounddata.xml, in mod load order.
    void Add(std::string_view xml);

    /// Empty when @p id is no record, or names no file.
    std::optional<Sc2SoundInfo> Resolve(std::string_view id) const;

    bool Empty() const noexcept {
        return records_.empty();
    }

private:
    // Only the fields a sound is played by: the rest of a record is mix and
    // voice data the viewer has no use for.
    struct AssetOp {
        u32 slot = 0;
        bool removed = false;
        std::optional<std::string> path;
        std::optional<f32> volumeDb;
    };
    struct Definition {
        std::optional<f32> volumeDb;
        std::vector<AssetOp> assets;
    };
    struct Record {
        std::string parent;
        std::vector<Definition> definitions;
    };
    static Definition Parse(std::string_view body);
    static void Apply(const Definition& def, std::vector<std::optional<Sc2SoundFile>>& slots, f32& volumeDb);
    void ApplyChain(const std::string& id, std::vector<std::optional<Sc2SoundFile>>& slots, f32& volumeDb,
                    int depth) const;

    std::vector<Definition> classDefault_;
    std::unordered_map<std::string, Record> records_;
};

/// The GameData catalogs named @p file (`sounddata.xml`) among @p listing, an
/// install's paths as ListFiles spells them: every mod's and campaign's of the
/// game @p heroes picks, none of a map's, in load order (the core mod, the
/// other mods, then the campaigns).
std::vector<std::string> Sc2GameDataCatalogs(const std::vector<std::string>& listing, bool heroes,
                                             std::string_view file);

} // namespace whiteout::flakes::io

#pragma once

// ============================================================================
// Which file a replaceable texture is.
//
// A Warcraft III doodad names its bark or its stone by a number alone: the
// destructable that uses the model says which file that is. So the answer
// comes from the install's own tables, by the model's path, the tileset and
// the art tier, and everything that shows or writes such a texture asks here.
// WC3_RENDER_COMPLETION_PLAN.md section 4.1 has the game's side of it.
// ============================================================================

#include "whiteout/flakes/enums.h" // Wc3ArtTier
#include "whiteout/flakes/types.h"
#include "whiteout/flakes/util/replaceable_paths.h" // Tileset

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace whiteout::flakes::io {

/// The letter the game's tables and `_tilesets` overlays name @p ts by. Their
/// case counts: `e` is Lordaeron Capital, and no tileset is `E`.
char TilesetLetter(Tileset ts);
std::optional<Tileset> TilesetOfLetter(char letter);

struct ReplaceableQuery {
    std::string_view modelPath; ///< As the model was opened: stored, relative or on disk.
    std::string_view modelName = {}; ///< Its own name, for a file that was moved or renamed.
    i32 replaceableId = 0;
    ReplaceableMap map = ReplaceableMap::Plain;
    Tileset tileset = Tileset::LordaeronSummer;
    Wc3ArtTier tier = Wc3ArtTier::Classic;
    std::string_view row = {}; ///< One of the model's destructables picked by hand; empty lets the tileset pick.
    bool blighted = false;
};

/// A shown model's part of the question, for what keeps it while it asks about
/// one texture after another: the renderer, an export, a texture list.
struct ReplaceableScene {
    std::string modelPath;
    std::string modelName;
    Tileset tileset = Tileset::LordaeronSummer;
    Wc3ArtTier tier = Wc3ArtTier::Classic;
    std::string row;
    bool blighted = false;

    /// The question for one texture. It points into this.
    ReplaceableQuery Of(i32 replaceableId, ReplaceableMap map = ReplaceableMap::Plain) const {
        return {modelPath, modelName, replaceableId, map, tileset, tier, row, blighted};
    }
    bool operator==(const ReplaceableScene&) const = default;
};

enum class ReplaceableRule : u8 {
    None,       ///< No file: team colour and glow, a cursor's, an unknown number.
    ChosenRow,  ///< The destructable the query named.
    TilesetRow, ///< The model's first destructable of the tileset.
    FirstRow,   ///< None is of the tileset: the model's first one.
    Cliff,      ///< A cliff, which no destructable uses: the tileset's own.
    FixedPath,  ///< A model no table knows: the number's stock tree.
};

struct ReplaceableAnswer {
    std::vector<std::string> files; ///< Best first; the next one stands in for a missing one.
    std::string row;                ///< The destructable that answered, if one did.
    ReplaceableRule rule = ReplaceableRule::None;
};

/// A destructable that uses a model, for a host to choose from.
struct ReplaceableRow {
    std::string id;       ///< `ATtc`.
    std::string name;     ///< As the World Editor shows it.
    std::string tilesets; ///< Their letters, `*` for all.
    std::string texture;  ///< Its file, without extension.
    i32 replaceableId = 0;
};

class ReplaceableTables {
public:
    using ReadFn = std::function<std::optional<std::vector<u8>>(const std::string& path)>;

    /// Reads the destructables and the cliff types. What is missing stays empty,
    /// and Resolve falls back to the fixed paths.
    static std::shared_ptr<const ReplaceableTables> Load(const ReadFn& read);

    ReplaceableAnswer Resolve(const ReplaceableQuery& query) const;

    /// The destructables of the query's model that give its ID a texture, in the
    /// table's order; every one with a texture when the ID is 0.
    std::vector<ReplaceableRow> RowsFor(const ReplaceableQuery& query) const;

    /// Every destructable with a texture in @p tier and the model stem it names.
    void ForEachRow(Wc3ArtTier tier,
                    const std::function<void(const std::string& modelStem, const ReplaceableRow& row)>& each) const;

    bool Empty() const {
        return rows_.empty() && cliffs_.empty();
    }

private:
    struct Tiered {
        std::string file, portrait, texture;
        i32 replaceableId = 0;
    };
    struct Row {
        std::string id, name, tilesets;
        Tiered sd, hd;
    };
    struct Cliff {
        std::string id, modelDir, rampDir, texture, terrainTexture;
    };
    using Index = std::unordered_map<std::string, std::vector<u32>>;

    static const Tiered& Of(const Row& row, Wc3ArtTier tier) {
        return tier == Wc3ArtTier::Classic ? row.sd : row.hd;
    }
    void LoadRows(const ReadFn& read);
    /// Gives each row the text its name's WESTRING_ key stands for.
    void NameRows(const ReadFn& read);
    void LoadCliffs(const ReadFn& read);
    void BuildIndex();
    /// The rows whose model the query's is: by its path, and where no folder of
    /// it is the game's, by the file's name and then the model's.
    const std::vector<u32>* RowsOfModel(const ReplaceableQuery& query) const;
    const Cliff* CliffFor(std::string_view modelPath, Tileset tileset) const;
    /// The terrain's texture for the cliff face @p cliffStem names.
    std::string TerrainCliff(std::string_view cliffStem, Tileset tileset) const;

    std::vector<Row> rows_;
    std::vector<Cliff> cliffs_;
    Index sdIndex_, hdIndex_; ///< By the model's lower-cased stem.
    Index sdLeaf_, hdLeaf_;   ///< By the last part of it.
};

/// The tables LoadGameDataFiles last read; empty ones before it ran. Never null.
std::shared_ptr<const ReplaceableTables> CurrentReplaceableTables();
void SetReplaceableTables(std::shared_ptr<const ReplaceableTables> tables);

/// Resolve asked of the current tables.
ReplaceableAnswer ResolveReplaceable(const ReplaceableQuery& query);

} // namespace whiteout::flakes::io

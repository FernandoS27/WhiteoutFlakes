#pragma once

// ============================================================================
// What the Diablo III wardrobe lists of one install (specs/
// D3_WARDROBE_MODE_DESIGN.md §4): the looks of every class by slot, as the
// game's own transmog list has them, the plain ones beside those; the sets; the
// dyes; the classes; and where each icon is in the interface's atlases.
//
// A look is an Actor: the items that name one draw the same, and the one the
// game would show stands for them. Wings and pennants are each a look of its
// own (io/d3/d3_cosmetics.h). Made off a built io::D3ItemRegistry, whose
// records it copies, so it outlives it; immutable, so any thread may ask.
// ============================================================================

#include "io/d3/d3_item_registry.h"
#include "whiteout/flakes/types.h"

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace whiteout::flakes {

class D3WardrobeCatalog {
public:
    using PlayerClass = io::d3n::PlayerClass;
    using ReadFn = std::function<std::optional<std::vector<u8>>(const std::string& path)>;

    /// @p textures are the storage's `.tex` paths, @p read reads one from any
    /// thread; without either there are no icons.
    static std::shared_ptr<const D3WardrobeCatalog> Make(const io::D3ItemRegistry& registry,
                                                         std::span<const std::string> textures, const ReadFn& read);

    using Item = io::D3ItemRecord;
    const std::vector<Item>& Items() const {
        return items_;
    }
    const Item* Find(u32 gbid) const;
    /// By its record's or its Actor's name, case ignored.
    const Item* FindByName(std::string_view name) const;

    /// The game's name for it. It has none for some of the plain ones, which go
    /// by their type and number, and none for a test record: empty.
    std::string NameOf(const Item& item) const;

    enum class Kind : u8 { Plain, Legendary, Set, Season, OtherClass };
    static constexpr usize kKinds = 5;
    static Kind KindOf(const Item& item);

    struct Look {
        u32 item = 0;          ///< In @ref Items: the one that names it
        std::vector<u32> also; ///< The others that look the same
        Kind kind = Kind::Plain;
    };
    /// @p slot's (of io::kD3WornSlots): plain, then legendary, then of a set, each by
    /// level; those of other classes alone come last.
    std::vector<Look> Looks(PlayerClass cls, i32 slot) const;
    /// The look worn as @p gbid in @p looks, -1 when it is none of them.
    i32 LookOf(std::span<const Look> looks, u32 gbid) const;

    struct Set {
        std::string name;
        std::string key;
        std::array<u32, 8> items{}; ///< A gbid per EVisualSlot, 0 for none
    };
    /// Those with a piece @p cls wears and that shows, by name.
    std::vector<Set> Sets(PlayerClass cls) const;
    /// The one @p item is of.
    std::optional<Set> SetOf(PlayerClass cls, const Item& item) const;

    struct Dye {
        i32 value = 0;    ///< An outfit slot's `dyeType`; 1 hides the piece
        std::string name; ///< Empty where the game has none
        u32 icon = 0;
    };
    /// In the game's order.
    const std::vector<Dye>& Dyes() const {
        return dyes_;
    }

    const std::string& ClassName(PlayerClass cls) const {
        return classes_[static_cast<usize>(cls)];
    }
    /// The handle of a class's portrait.
    static u32 Portrait(PlayerClass cls, bool female);
    /// The handle @p item shows for a class and gender, 0 for none.
    u32 IconOf(const Item& item, PlayerClass cls, bool female) const;

    struct Frame {
        i32 atlas = -1;
        f32 u0 = 0, v0 = 0, u1 = 0, v1 = 0;
    };
    const Frame* FrameOf(u32 handle) const;
    /// The path of @ref Frame::atlas.
    const std::string& AtlasPath(i32 atlas) const {
        return atlases_[static_cast<usize>(atlas)];
    }

private:
    void ReadFrames(std::span<const std::string> textures, const ReadFn& read);
    std::optional<Set> Assemble(PlayerClass cls, const io::D3ItemSet& set) const;

    std::vector<Item> items_;
    bool named_ = false; ///< The names of @ref items_ could be read.
    std::vector<io::D3ItemSet> sets_;
    std::unordered_map<u32, u32> byGbid_;
    std::unordered_map<u32, u32> setByGbid_;
    std::vector<Dye> dyes_;
    std::unordered_map<u32, std::string> types_;
    std::array<std::string, io::d3n::kPlayerClassCount> classes_;
    std::vector<std::string> atlases_;
    std::unordered_map<u32, Frame> frames_;
};

} // namespace whiteout::flakes

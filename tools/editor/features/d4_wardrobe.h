#pragma once

// ============================================================================
// Diablo IV's wardrobe (D4_WARDROBE_MODE_DESIGN.md): what features/wardrobe.h
// says of any game's, and what is this game's alone: the body, the druid's
// forms, an NPC's looks and the characters the game's artists made.
//
// The outfit is the tab's (D4WardrobeState). A change reads the model in it and
// puts it on screen once its textures arrived, in place of the old one.
// MakeD4Wardrobe returns null in a build without Diablo IV.
// ============================================================================

#include "features/wardrobe.h"
#include "whiteout/flakes/types.h"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::io {
class LoadTaskRunner;
struct D4PlayerDesc;
} // namespace whiteout::flakes::io
namespace whiteout::flakes::renderer {
class RenderService;
}

namespace whiteout::flakes {

class DocumentLoader;
class DocumentManager;
class PlaybackController;

class D4Wardrobe : public Wardrobe {
public:
    /// Where a look comes from, as the game files its products: a cell's kind.
    enum class Origin : u8 { Found, Shop, Season, Reliquary, Expansion, Achievement };
    static constexpr usize kOrigins = 6;

    /// A slot's id is the game's body slot.
    static constexpr i32 kHelm = 7, kChest = 8, kOffHand = 9, kMainHand = 10;
    static constexpr i32 kBludgeoning = 11, kSlashing = 12, kRanged = 13, kDualMain = 14, kDualOff = 15;
    static constexpr i32 kGloves = 16, kLegs = 17, kBoots = 18, kBack = 22, kBarding = 30, kTrophy = 31;

    // ---- The body ----

    enum class Body : u8 { Face, Skin, Hair, HairColor, Eyes, Beard, Marking, MarkingColor, Makeup, Jewelry };
    static constexpr usize kBodies = 10;
    /// What the class may be; empty for a mount and an NPC. A face and a skin
    /// have no names: their file is theirs, and their number their place.
    virtual const std::vector<Cell>& Choices(Body body) = 0;
    /// The chosen one's id, -1 for none.
    virtual i32 Chosen(Body body) const = 0;
    virtual void SetBody(Body body, i32 id) = 0;
    /// Whether @p body may be none. A colour that is none is the game's own
    /// fallback.
    static constexpr bool Optional(Body body) {
        return body != Body::Face && body != Body::Hair;
    }
    /// Whether the shading in use draws a body's colours: the simplified one
    /// knows no skin, hair colour, eyes, marking or makeup.
    virtual bool DrawsColours() const = 0;

    /// A druid's form, io::D4Form's number (0 human, 1 werebear, 2 werewolf);
    /// -1 for any other actor.
    virtual i32 Form() const = 0;
    /// Kept when another outfit is worn.
    virtual void SetForm(i32 form) = 0;

    /// The class's looks made by the game's artists, body and outfit, those of
    /// this gender. A cell's id is @ref WearIconic's, its picture their hair's,
    /// its two colours their hair's and their skin's.
    virtual const std::vector<Cell>& Iconic() = 0;
    virtual void WearIconic(i32 look) = 0;
    /// Another body, a set or a mix of one, and a weapon, all of them the
    /// class's and gender's.
    virtual void Randomize() = 0;

    // ---- An NPC ----

    /// An NPC's generated looks (unnamed: the game keeps their names as
    /// hashes); 0 for anything else.
    virtual usize NpcLookCount() const = 0;
    virtual i32 NpcLook() const = 0;
    virtual void SetNpcLook(i32 look) = 0;

    // ---- As text ----

    /// An outfit for the actor at @p path (a storage path or its name), from
    /// text: what DocumentLoader::LoadModel opens it in. Null when no actor of
    /// the open install has that name.
    virtual std::shared_ptr<const io::D4PlayerDesc> ParseOutfit(std::string_view path, std::string_view outfit,
                                                                std::vector<std::string>& issues) = 0;
};

/// Null without Diablo IV support.
std::unique_ptr<D4Wardrobe> MakeD4Wardrobe(renderer::RenderService& service, io::LoadTaskRunner& tasks,
                                           DocumentManager& documents, PlaybackController& playback,
                                           DocumentLoader& loader);

} // namespace whiteout::flakes

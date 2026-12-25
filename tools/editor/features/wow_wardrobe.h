#pragma once

// ============================================================================
// Preview's wardrobe for a World of Warcraft player character
// (features/wardrobe.h), and the body under the clothes: the race, the class,
// and every choice the game's character screen has for them.
//
// A race's body is a model of its own, so another one opens in the tab; all
// else changes the actor where it stands (ModelLoader::PrepareWowRestyle). What
// there is comes off the install's client tables (WowWardrobeCatalog), the
// rules of an outfit are features/wow_outfit.h's.
//
// Abstract so a build without `.m2` support has no implementation to link:
// MakeWowWardrobe returns null there.
// ============================================================================

#include "features/wardrobe.h"

#include <memory>

namespace whiteout::flakes::io {
class LoadTaskRunner;
}
namespace whiteout::flakes::renderer {
class RenderService;
}

namespace whiteout::flakes {

class DocumentLoader;
class DocumentManager;
class PlaybackController;

class WowWardrobe : public Wardrobe {
public:
    /// The World of Warcraft profile's install settings are being re-applied:
    /// what was read is of the old install.
    virtual void OnProfileApplying() = 0;

    // ---- Who ----

    struct RaceRow {
        i32 id = -1; ///< A ChrRaces id
        std::string name;
        u32 portrait = 0; ///< An icon's handle, of the body on screen's sex
        u8 side = 2;      ///< 0 Alliance, 1 Horde, 2 either
        bool operator==(const RaceRow&) const = default;
    };
    /// Those of the install, one of those that share a body.
    virtual std::vector<RaceRow> Races() const = 0;
    virtual i32 Race() const = 0;
    /// The second of the two bodies, which may be one in this form.
    virtual bool Body2() const = 0;
    /// The game's own sign for one of the two, an icon's handle; 0 without one.
    virtual u32 BodySign(bool body2, bool chosen) const = 0;
    /// Another body, in this tab: the outfit, the class, the camera and the
    /// clip stay, and so does a choice both of them have.
    virtual void SetBody(i32 race, bool body2) = 0;

    /// A shape the character takes: a Worgen's human one, a druid's bear.
    struct FormRow {
        std::string word; ///< Empty for the first
        std::string name;
        u32 icon = 0;
    };
    /// None for one that has no other.
    virtual std::vector<FormRow> Forms() const = 0;
    virtual std::string Form() const = 0;
    virtual void SetForm(std::string_view word) = 0;

    // ---- What the body may be ----

    struct Group {
        u32 id = 0;
        std::string name;
        u32 icon = 0, iconChosen = 0;
        bool head = false; ///< On the head, which the camera goes to
    };
    /// Those the options below are of, in their order.
    virtual std::vector<Group> Groups() const = 0;
    struct BodyOption {
        u32 id = 0;
        std::string name;
        u32 group = 0;
        bool toggle = false;       ///< On or off, the first of @ref choices off
        std::vector<Cell> choices; ///< Those the class, the race and the others allow
        i32 now = 0;               ///< Into @ref choices; -1 for none
    };
    /// Group by group. The same list until something of it changes.
    virtual const std::vector<BodyOption>& BodyOptions() const = 0;
    /// @p choice is a cell's id.
    virtual void SetBodyOption(u32 option, i32 choice) = 0;
    /// Any choice of each option that goes with the others, or the first of each.
    virtual void Randomize() = 0;
    virtual void ResetBody() = 0;
};

/// Null without `.m2` support.
std::unique_ptr<WowWardrobe> MakeWowWardrobe(renderer::RenderService& service, io::LoadTaskRunner& tasks,
                                             DocumentManager& documents, PlaybackController& playback,
                                             DocumentLoader& loader);

} // namespace whiteout::flakes

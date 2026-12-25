#pragma once

// How Diablo II Resurrected's inventory colours an item's icon, by its own
// settings (`SpriteColoringHelper` of the interface's globaldatahd.json). Not
// as the model is coloured: a window of hue, saturation and value says which
// pixels change, and those are shifted and tinted.

#include "features/d2r_wardrobe_catalog.h"
#include "features/icon_reader.h"

#include <array>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace whiteout::flakes {

/// @p text without the comments and the commas after a last member that the
/// game's interface files have, which a JSON reader takes for errors.
std::string StrictD2rJson(std::string_view text);

class D2rIconColours {
public:
    /// Null when the install has no such settings.
    static std::shared_ptr<const D2rIconColours> Make(const D2rWardrobeCatalog::ReadFn& read);

    /// @p image, the icon of @p asset (`weapon/axe/hand_axe`), in @p colour as
    /// an item of class @p material takes it.
    void Apply(IconImage& image, std::string_view asset, i32 material, i32 colour) const;

    /// Which pixels take a colour: how far a value may be from the middle, each
    /// way and round from 1 to 0. Nothing does with no reach.
    struct Window {
        struct Range {
            f32 middle = 0.0f, reach = 0.0f;
        };
        Range hue, saturation, value;
    };
    struct Shift {
        std::array<f32, 3> hsv{};  ///< Added to the hue; shares of the others
        std::array<f32, 4> tint{}; ///< sRGB, and how much of it
    };
    /// The icon's own where it has one, else the class's or the colour's.
    Window WindowOf(std::string_view asset, i32 material) const;
    Shift ShiftOf(std::string_view asset, i32 colour) const;

    /// @p rgb, as the icon stores it (0-1), to what is drawn.
    static std::array<f32, 3> Coloured(const std::array<f32, 3>& rgb, const Window& window, const Shift& shift);

private:
    std::array<Window, 9> windows_;
    std::array<Shift, D2rWardrobeCatalog::kColours> shifts_;
    std::map<std::string, Window, std::less<>> ownWindows_;             ///< By asset
    std::map<std::pair<std::string, i32>, Shift, std::less<>> ownShifts_; ///< And by colour
};

} // namespace whiteout::flakes

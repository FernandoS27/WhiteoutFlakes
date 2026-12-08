#pragma once

// ============================================================================
// Which mouse button does what (Preferences ▸ Mouse): a right hand's setup, a
// left hand's, or the user's own.
//
// The panels and the viewport are set apart. Each reads three buttons, as Dear
// ImGui numbers them: on a panel or a menu, the one that clicks, the one that
// opens a menu and the one that pans; in the viewport, the one that selects,
// the one that orbits (and opens the wheel) and the one that pans. Every press
// is routed onto one of those, by where it lands, before Dear ImGui or the
// camera sees it (app/platform_window.cpp), so no panel or overlay knows which
// button the hand pressed. The side buttons each hold a command down as its
// key would, or nothing: on either hand, Back the level bar and Forward the
// tool bar (ui/switch_bar.h).
//
// The setup lives in the settings ini's `[Input]` section.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <array>
#include <filesystem>
#include <optional>

namespace whiteout::flakes::hotkeys {
enum class Hotkey : u16; // ui/hotkeys.h
}

namespace whiteout::flakes::mouse {

enum class Hand : u8 { Right, Left, Custom };

/// A mouse's buttons, numbered as GLFW numbers them. Left, right and middle
/// are the ones a part is put on; back and forward run commands.
enum class Button : u8 { Left, Right, Middle, Back, Forward, Count };
inline constexpr usize kButtons = static_cast<usize>(Button::Count);
inline constexpr usize kSideButtons = 2;

/// Where a press lands: on a panel, a menu or a popup, or in the viewport.
enum class Area : u8 { Panels, View, Count };
inline constexpr usize kAreas = static_cast<usize>(Area::Count);

/// What an area reads, in Dear ImGui's order: click, open a menu and pan on
/// the panels; select, orbit and pan in the viewport.
enum class Part : u8 { Click, Menu, Pan, Count };
inline constexpr usize kParts = static_cast<usize>(Part::Count);

struct AreaSetup {
    /// The button each part is on: left, right and middle, each once.
    std::array<Button, kParts> buttons{Button::Left, Button::Right, Button::Middle};
    /// Rolled forward, the wheel zooms out.
    bool reverseZoom = false;

    bool operator==(const AreaSetup&) const = default;
};

struct Map {
    std::array<AreaSetup, kAreas> areas{};
    /// What the back and forward buttons run.
    std::array<std::optional<hotkeys::Hotkey>, kSideButtons> side{};

    bool operator==(const Map&) const = default;
};

/// The right hand's setup, or the left hand's: its two buttons traded in both
/// areas. Both put the two bars on the side buttons.
Map Preset(Hand hand);

Hand ActiveHand();
/// The setup in use: the hand's, or Custom's.
const Map& Active();
/// Custom's setup, kept while a hand is picked.
const Map& CustomMap();
/// Custom starts from the hand it was picked over, unless its setup is
/// already one of the user's own.
void SetHand(Hand hand);
void SetCustom(const Map& map);

/// Puts @p part of @p area on @p button. The part that had it takes the
/// button @p part leaves, so the area keeps all three.
void Assign(Map& map, Area area, Part part, Button button);

/// Whether the viewport's wheel zooms out when rolled forward. The panels'
/// views read `ui::ZoomWheelReversed()` (imgui_zoom_wheel.h).
bool ViewZoomReversed();

/// What a drag with the viewport's orbit button does: circle the view about
/// what it looks at, or turn it where the camera stands. With Alt held, the
/// other. Apart from the hand: either hand may want either.
enum class Drag : u8 { Orbit, Look };
Drag ViewDrag();
void SetViewDrag(Drag drag);

/// Where GLFW's @p button goes when pressed over @p area: Dear ImGui's number
/// for its part, or -1 when the program reads none. A side button's press runs
/// its command, and holds it down until its release. A release goes where its
/// press went, whatever the setup or the area is by then, and two buttons on
/// one part press it once, until both are up.
i32 Route(i32 button, bool press, Area area);

/// `[Input]` in the settings ini at @p file, `ViewDrag=orbit|look` with it. A
/// `LeftHanded=1` written before Custom existed reads as the left hand.
void Load(const std::filesystem::path& file);
void Save(const std::filesystem::path& file);

} // namespace whiteout::flakes::mouse

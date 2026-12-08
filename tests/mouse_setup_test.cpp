// ============================================================================
// The mouse's setup (tools/editor/ui/mouse_setup.h): what each button
// reaches the program as on the panels and in the viewport, and the `[Input]`
// lines Preferences ▸ Mouse writes.
//
// What it stands against: the viewport's buttons moving the panels' with them,
// a button stuck down because its release went somewhere else than its press,
// a part left with no button, a side button's command held past its release,
// and a setup -- or a left hand saved before Custom existed, or the orbit
// button's drag -- lost across a restart. An ImGui context only where a key
// is read.
// ============================================================================

#include "imgui_zoom_wheel.h"
#include "ui/hotkeys.h"
#include "ui/mouse_setup.h"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <system_error>

using namespace whiteout;
using namespace whiteout::flakes;
using hotkeys::Hotkey;
using mouse::Area;
using mouse::Button;
using mouse::Hand;
using mouse::Part;

namespace fs = std::filesystem;

namespace {

constexpr i32 kLeft = 0;
constexpr i32 kRight = 1;
constexpr i32 kMiddle = 2;
constexpr i32 kBack = 3;
constexpr i32 kForward = 4;
constexpr i32 kClick = 0;
constexpr i32 kMenu = 1;

mouse::AreaSetup& At(mouse::Map& map, Area area) {
    return map.areas[static_cast<usize>(area)];
}

const mouse::AreaSetup& At(const mouse::Map& map, Area area) {
    return map.areas[static_cast<usize>(area)];
}

Button On(mouse::Map& map, Area area, Part part) {
    return At(map, area).buttons[static_cast<usize>(part)];
}

/// The user's own: the panels as a right hand has them, the viewport's
/// select and orbit traded.
mouse::Map ViewTraded() {
    mouse::Map map = mouse::Preset(Hand::Right);
    mouse::Assign(map, Area::View, Part::Click, Button::Right);
    return map;
}

/// Down reads the keys once no button holds a command: a context to read
/// them from, with none down.
struct KeyContext {
    KeyContext() {
        ImGui::CreateContext();
        ImGui::GetIO().IniFilename = nullptr; // Nothing written beside the test.
    }
    ~KeyContext() {
        ImGui::DestroyContext();
    }
};

std::string Read(const fs::path& file) {
    std::ifstream in(file);
    std::stringstream text;
    text << in.rdbuf();
    return text.str();
}

} // namespace

TEST_CASE("the left hand trades the two buttons on the panels and in the viewport", "[mouse]") {
    mouse::Map right = mouse::Preset(Hand::Right);
    mouse::Map left = mouse::Preset(Hand::Left);
    for (const Area area : {Area::Panels, Area::View}) {
        CHECK(On(right, area, Part::Click) == Button::Left);
        CHECK(On(right, area, Part::Menu) == Button::Right);
        CHECK(On(left, area, Part::Click) == Button::Right);
        CHECK(On(left, area, Part::Menu) == Button::Left);
        CHECK(On(right, area, Part::Pan) == Button::Middle);
        CHECK(On(left, area, Part::Pan) == Button::Middle);
        CHECK_FALSE(At(left, area).reverseZoom);
    }
    // Back opens the level bar and Forward the tool bar, on either hand.
    CHECK(left.side[0] == Hotkey::SwitchLevel);
    CHECK(left.side[1] == Hotkey::SwitchTool);
    CHECK(right.side == left.side);
}

TEST_CASE("a button picked for a part trades places with the part that had it", "[mouse]") {
    mouse::Map map = ViewTraded();
    CHECK(On(map, Area::View, Part::Click) == Button::Right);
    CHECK(On(map, Area::View, Part::Menu) == Button::Left);
    CHECK(On(map, Area::View, Part::Pan) == Button::Middle);
    // The panels keep theirs.
    CHECK(At(map, Area::Panels) == At(mouse::Preset(Hand::Right), Area::Panels));
    mouse::Assign(map, Area::View, Part::Pan, Button::Right);
    CHECK(On(map, Area::View, Part::Click) == Button::Middle);
    CHECK(On(map, Area::View, Part::Pan) == Button::Right);
}

TEST_CASE("a press reads the buttons of where it lands", "[mouse]") {
    mouse::SetCustom(ViewTraded());
    mouse::SetHand(Hand::Custom);
    // The panels click with the left button and open menus with the right...
    CHECK(mouse::Route(kLeft, true, Area::Panels) == kClick);
    CHECK(mouse::Route(kLeft, false, Area::Panels) == kClick);
    CHECK(mouse::Route(kRight, true, Area::Panels) == kMenu);
    CHECK(mouse::Route(kRight, false, Area::Panels) == kMenu);
    // ...while the viewport selects with the right and orbits with the left.
    CHECK(mouse::Route(kRight, true, Area::View) == kClick);
    CHECK(mouse::Route(kRight, false, Area::View) == kClick);
    CHECK(mouse::Route(kLeft, true, Area::View) == kMenu);
    CHECK(mouse::Route(kLeft, false, Area::View) == kMenu);
    CHECK(mouse::Route(kMiddle, true, Area::View) == kMiddle);
    CHECK(mouse::Route(kMiddle, false, Area::View) == kMiddle);
    // A side button reaches no part, and a sixth is no part of the setup.
    CHECK(mouse::Route(kBack, true, Area::View) == -1);
    CHECK(mouse::Route(kBack, false, Area::View) == -1);
    CHECK(mouse::Route(5, true, Area::Panels) == 5);
    CHECK(mouse::Route(5, false, Area::Panels) == 5);
    hotkeys::EndFrame();
    mouse::SetCustom(mouse::Preset(Hand::Right));
    mouse::SetHand(Hand::Right);
}

TEST_CASE("a release goes where its press went", "[mouse]") {
    mouse::SetHand(Hand::Right);
    CHECK(mouse::Route(kLeft, true, Area::View) == kClick);
    // Picked while the button is held, as a click on Left hand is.
    mouse::SetHand(Hand::Left);
    CHECK(mouse::Route(kLeft, false, Area::Panels) == kClick);
    CHECK(mouse::Route(kLeft, true, Area::Panels) == kMenu);
    CHECK(mouse::Route(kLeft, false, Area::View) == kMenu);
    // A release with no press before it reaches nothing.
    CHECK(mouse::Route(kMiddle, false, Area::View) == -1);
    mouse::SetHand(Hand::Right);
}

TEST_CASE("two buttons on one part press it once, until both are up", "[mouse]") {
    // The viewport's select is the right button, the panels' click the left:
    // one held down in each lands on the same part.
    mouse::SetCustom(ViewTraded());
    mouse::SetHand(Hand::Custom);
    CHECK(mouse::Route(kRight, true, Area::View) == kClick);
    CHECK(mouse::Route(kLeft, true, Area::Panels) == -1);
    CHECK(mouse::Route(kRight, false, Area::View) == -1);
    CHECK(mouse::Route(kLeft, false, Area::Panels) == kClick);
    // And a second press with no release between is still the one press.
    CHECK(mouse::Route(kLeft, true, Area::Panels) == kClick);
    CHECK(mouse::Route(kLeft, true, Area::Panels) == -1);
    CHECK(mouse::Route(kLeft, false, Area::Panels) == kClick);
    mouse::SetCustom(mouse::Preset(Hand::Right));
    mouse::SetHand(Hand::Right);
}

TEST_CASE("a side button runs its command and holds it down as its key would", "[mouse]") {
    const KeyContext keys;
    mouse::Map custom = mouse::Preset(Hand::Right);
    custom.side[1] = Hotkey::Redo;
    mouse::SetCustom(custom);
    mouse::SetHand(Hand::Custom);
    CHECK(mouse::Route(kForward, true, Area::View) == -1);
    CHECK(hotkeys::Pressed(Hotkey::Redo));
    hotkeys::EndFrame();
    // Pressed once, and down until let go: what a bar's release reads.
    CHECK_FALSE(hotkeys::Pressed(Hotkey::Redo));
    CHECK(hotkeys::Down(Hotkey::Redo));
    // Let go of what its press took, whatever the button runs by then.
    custom.side[1] = Hotkey::Undo;
    mouse::SetCustom(custom);
    CHECK(mouse::Route(kForward, false, Area::View) == -1);
    CHECK_FALSE(hotkeys::Down(Hotkey::Redo));
    CHECK_FALSE(hotkeys::Down(Hotkey::Undo));

    // A mode its key holds is held by the button too, and two buttons on one
    // command hold it until both are up.
    custom.side = {Hotkey::IsolateHold, Hotkey::IsolateHold};
    mouse::SetCustom(custom);
    CHECK(mouse::Route(kBack, true, Area::View) == -1);
    CHECK(mouse::Route(kForward, true, Area::View) == -1);
    CHECK(mouse::Route(kBack, false, Area::View) == -1);
    CHECK(hotkeys::Down(Hotkey::IsolateHold));
    CHECK(mouse::Route(kForward, false, Area::View) == -1);
    CHECK_FALSE(hotkeys::Down(Hotkey::IsolateHold));
    hotkeys::EndFrame();
    mouse::SetCustom(mouse::Preset(Hand::Right));
    mouse::SetHand(Hand::Right);
}

TEST_CASE("each area zooms its own way", "[mouse]") {
    mouse::Map custom = mouse::Preset(Hand::Right);
    At(custom, Area::View).reverseZoom = true;
    mouse::SetCustom(custom);
    mouse::SetHand(Hand::Custom);
    CHECK(mouse::ViewZoomReversed());
    CHECK_FALSE(ui::ZoomWheelReversed());
    mouse::SetHand(Hand::Right);
    CHECK_FALSE(mouse::ViewZoomReversed());
    mouse::SetCustom(mouse::Preset(Hand::Right));
}

TEST_CASE("Custom starts from the hand it is picked over, until it is the user's own", "[mouse]") {
    mouse::SetCustom(mouse::Preset(Hand::Right));
    mouse::SetHand(Hand::Left);
    mouse::SetHand(Hand::Custom);
    CHECK(mouse::CustomMap() == mouse::Preset(Hand::Left));
    CHECK(mouse::Active() == mouse::Preset(Hand::Left));

    mouse::Map own = mouse::CustomMap();
    At(own, Area::Panels).reverseZoom = true;
    mouse::SetCustom(own);
    CHECK(ui::ZoomWheelReversed());
    // A hand picked uses the hand's wheel; Custom picked again finds its own.
    mouse::SetHand(Hand::Right);
    CHECK_FALSE(ui::ZoomWheelReversed());
    mouse::SetHand(Hand::Custom);
    CHECK(mouse::CustomMap() == own);
    CHECK(ui::ZoomWheelReversed());

    mouse::SetCustom(mouse::Preset(Hand::Right));
    mouse::SetHand(Hand::Right);
}

TEST_CASE("the ini keeps the setup, and reads an old left hand", "[mouse]") {
    std::error_code ec;
    const fs::path file = fs::temp_directory_path(ec) / "wdx_mouse_setup_test.ini";
    fs::remove(file, ec);
    // `nothing` is a side button's own word, never a command's.
    CHECK_FALSE(hotkeys::Find("nothing").has_value());
    // The bars are named in the ini as every command is.
    CHECK(hotkeys::Find("switch_tool") == Hotkey::SwitchTool);
    CHECK(hotkeys::Find("switch_level") == Hotkey::SwitchLevel);

    // Nothing saved is the right hand.
    mouse::SetHand(Hand::Left);
    mouse::Load(file);
    CHECK(mouse::ActiveHand() == Hand::Right);

    mouse::Map own = ViewTraded();
    mouse::Assign(own, Area::Panels, Part::Pan, Button::Right);
    At(own, Area::View).reverseZoom = true;
    own.side[0] = Hotkey::Undo;
    own.side[1].reset();
    mouse::SetCustom(own);
    mouse::SetHand(Hand::Custom);
    mouse::Save(file);
    mouse::SetHand(Hand::Right);
    mouse::SetCustom(mouse::Preset(Hand::Right));
    mouse::Load(file);
    CHECK(mouse::ActiveHand() == Hand::Custom);
    CHECK(mouse::CustomMap() == own);
    CHECK(mouse::ViewZoomReversed());

    // A hand picked keeps Custom's setup for later.
    mouse::SetHand(Hand::Right);
    mouse::Save(file);
    mouse::SetCustom(mouse::Preset(Hand::Right));
    mouse::Load(file);
    CHECK(mouse::ActiveHand() == Hand::Right);
    CHECK(mouse::CustomMap() == own);
    CHECK_FALSE(mouse::ViewZoomReversed());

    // A setup that is only a hand's writes no lines of its own.
    mouse::SetCustom(mouse::Preset(Hand::Left));
    mouse::Save(file);
    CHECK(Read(file).find("ViewSelect") == std::string::npos);

    // Saved before Custom existed.
    {
        std::ofstream out(file, std::ios::trunc);
        out << "[Input]\nLeftHanded=1\n";
    }
    mouse::Load(file);
    CHECK(mouse::ActiveHand() == Hand::Left);
    mouse::Save(file);
    const std::string saved = Read(file);
    CHECK(saved.find("LeftHanded") == std::string::npos);
    CHECK(saved.find("Mouse=left") != std::string::npos);

    // A button on two parts leaves one with none: that area starts over. A
    // held command is read, a side button holding it; a side button the ini
    // leaves out keeps the hand's.
    {
        std::ofstream out(file, std::ios::trunc);
        out << "[Input]\nMouse=custom\nViewSelect=right\nViewOrbit=right\nPanelClick=right\nPanelMenu=left\n"
               "MouseBack=fly_forward\n";
    }
    mouse::Load(file);
    CHECK(mouse::ActiveHand() == Hand::Custom);
    mouse::Map read = mouse::CustomMap();
    CHECK(At(read, Area::View) == At(mouse::Preset(Hand::Right), Area::View));
    CHECK(At(read, Area::Panels) == At(mouse::Preset(Hand::Left), Area::Panels));
    CHECK(read.side[0] == Hotkey::FlyForward);
    CHECK(read.side[1] == Hotkey::SwitchTool);

    mouse::SetCustom(mouse::Preset(Hand::Right));
    mouse::SetHand(Hand::Right);
    fs::remove(file, ec);
}

TEST_CASE("the orbit button's drag is kept apart from the hand", "[mouse]") {
    std::error_code ec;
    const fs::path file = fs::temp_directory_path(ec) / "wdx_mouse_drag_test.ini";
    fs::remove(file, ec);
    // Nothing saved orbits.
    mouse::SetViewDrag(mouse::Drag::Look);
    mouse::Load(file);
    CHECK(mouse::ViewDrag() == mouse::Drag::Orbit);

    // Either hand, even one that writes no lines of its own, keeps it.
    mouse::SetHand(Hand::Left);
    mouse::SetViewDrag(mouse::Drag::Look);
    mouse::Save(file);
    mouse::SetViewDrag(mouse::Drag::Orbit);
    mouse::SetHand(Hand::Right);
    mouse::Load(file);
    CHECK(mouse::ActiveHand() == Hand::Left);
    CHECK(mouse::ViewDrag() == mouse::Drag::Look);
    CHECK(Read(file).find("ViewDrag=look") != std::string::npos);

    mouse::SetViewDrag(mouse::Drag::Orbit);
    mouse::SetHand(Hand::Right);
    fs::remove(file, ec);
}

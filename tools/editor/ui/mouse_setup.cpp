#include "ui/mouse_setup.h"

#include "imgui_zoom_wheel.h"
#include "ini_file.h"
#include "ui/hotkeys.h"

#include <algorithm>
#include <string>
#include <string_view>

namespace whiteout::flakes::mouse {

namespace {

constexpr i8 kUnpressed = -1;

struct State {
    Hand hand = Hand::Right;
    Map custom = Preset(Hand::Right);
    Drag drag = Drag::Orbit;
    /// The part each press went to, until its release.
    std::array<i8, kParts> pressedAs{kUnpressed, kUnpressed, kUnpressed};
    std::array<u8, kParts> held{};
    /// The command each side button's press holds down, until its release.
    std::array<std::optional<hotkeys::Hotkey>, kSideButtons> holding{};
};

State& Live() {
    static State state;
    return state;
}

bool IsPreset(const Map& map) {
    return map == Preset(Hand::Right) || map == Preset(Hand::Left);
}

void Applied() {
    ui::ZoomWheelReversed() = Active().areas[static_cast<usize>(Area::Panels)].reverseZoom;
}

/// Left, right and middle, each once: no part without a button.
bool Whole(const AreaSetup& area) {
    std::array<Button, kParts> sorted = area.buttons;
    std::sort(sorted.begin(), sorted.end());
    return sorted == AreaSetup{}.buttons;
}

constexpr const char* kButtonNames[] = {"left", "right", "middle"};
constexpr const char* kPartKeys[kAreas][kParts] = {
    {"Input.PanelClick", "Input.PanelMenu", "Input.PanelPan"},
    {"Input.ViewSelect", "Input.ViewOrbit", "Input.ViewPan"},
};
constexpr const char* kWheelKeys[kAreas] = {"Input.PanelWheel", "Input.ViewWheel"};
constexpr const char* kSideKeys[kSideButtons] = {"Input.MouseBack", "Input.MouseForward"};

std::optional<Button> ParseButton(std::string_view text) {
    for (usize i = 0; i < std::size(kButtonNames); ++i)
        if (text == kButtonNames[i])
            return static_cast<Button>(i);
    return std::nullopt;
}

} // namespace

Map Preset(Hand hand) {
    Map map;
    map.side = {hotkeys::Hotkey::SwitchLevel, hotkeys::Hotkey::SwitchTool};
    if (hand == Hand::Left)
        for (AreaSetup& area : map.areas)
            std::swap(area.buttons[static_cast<usize>(Part::Click)], area.buttons[static_cast<usize>(Part::Menu)]);
    return map;
}

Hand ActiveHand() {
    return Live().hand;
}

const Map& Active() {
    static const Map kRight = Preset(Hand::Right);
    static const Map kLeft = Preset(Hand::Left);
    switch (Live().hand) {
    case Hand::Left: return kLeft;
    case Hand::Custom: return Live().custom;
    default: return kRight;
    }
}

const Map& CustomMap() {
    return Live().custom;
}

void SetHand(Hand hand) {
    State& s = Live();
    if (hand == Hand::Custom && s.hand != Hand::Custom && IsPreset(s.custom))
        s.custom = Preset(s.hand);
    s.hand = hand;
    Applied();
}

void SetCustom(const Map& map) {
    Live().custom = map;
    Applied();
}

void Assign(Map& map, Area area, Part part, Button button) {
    std::array<Button, kParts>& buttons = map.areas[static_cast<usize>(area)].buttons;
    Button& mine = buttons[static_cast<usize>(part)];
    if (const auto other = std::find(buttons.begin(), buttons.end(), button); other != buttons.end())
        *other = mine;
    mine = button;
}

bool ViewZoomReversed() {
    return Active().areas[static_cast<usize>(Area::View)].reverseZoom;
}

Drag ViewDrag() {
    return Live().drag;
}

void SetViewDrag(Drag drag) {
    Live().drag = drag;
}

i32 Route(i32 button, bool press, Area area) {
    // GLFW's sixth button and on are no part of the setup, and go as they came.
    if (button < 0 || static_cast<usize>(button) >= kButtons)
        return button;
    State& s = Live();
    // A side button holds its command down as its key would, and lets go of
    // what its own press took, whatever the setup is by then.
    if (static_cast<usize>(button) >= kParts) {
        std::optional<hotkeys::Hotkey>& holding = s.holding[static_cast<usize>(button) - kParts];
        if (!press) {
            const std::optional<hotkeys::Hotkey> let = holding;
            holding.reset();
            if (let && std::find(s.holding.begin(), s.holding.end(), let) == s.holding.end())
                hotkeys::Hold(*let, false);
        } else if (!holding) {
            if (const std::optional<hotkeys::Hotkey>& command = Active().side[static_cast<usize>(button) - kParts]) {
                hotkeys::Trigger(*command);
                hotkeys::Hold(*command, true);
                holding = command;
            }
        }
        return -1;
    }
    i8& as = s.pressedAs[static_cast<usize>(button)];
    if (!press) {
        const i8 to = as;
        as = kUnpressed;
        if (to == kUnpressed)
            return -1;
        return --s.held[static_cast<usize>(to)] == 0 ? to : -1;
    }
    // Pressed again with no release between: still the one press.
    if (as != kUnpressed)
        return -1;
    const std::array<Button, kParts>& buttons = Active().areas[static_cast<usize>(area)].buttons;
    const auto part = std::find(buttons.begin(), buttons.end(), static_cast<Button>(button));
    if (part == buttons.end())
        return -1;
    as = static_cast<i8>(part - buttons.begin());
    return s.held[static_cast<usize>(as)]++ == 0 ? as : -1;
}

void Load(const std::filesystem::path& file) {
    ini::IniMap ini;
    ini.Load(file);
    State& s = Live();
    s.custom = Preset(Hand::Right);
    for (usize a = 0; a < kAreas; ++a) {
        AreaSetup& area = s.custom.areas[a];
        for (usize p = 0; p < kParts; ++p)
            if (const std::string* value = ini.Get(kPartKeys[a][p]))
                if (const std::optional<Button> button = ParseButton(*value))
                    area.buttons[p] = *button;
        // A button on two parts leaves one with none: the area starts over.
        if (!Whole(area))
            area.buttons = AreaSetup{}.buttons;
        if (const std::string* wheel = ini.Get(kWheelKeys[a]))
            area.reverseZoom = *wheel == "zoom-reversed";
    }
    // `nothing`, or a command no longer known, runs nothing.
    for (usize i = 0; i < kSideButtons; ++i)
        if (const std::string* value = ini.Get(kSideKeys[i]))
            s.custom.side[i] = hotkeys::Find(*value);
    const std::string* hand = ini.Get("Input.Mouse");
    const std::string* leftHanded = ini.Get("Input.LeftHanded");
    if (hand != nullptr && *hand == "custom")
        s.hand = Hand::Custom;
    else if (hand != nullptr ? *hand == "left" : leftHanded != nullptr && *leftHanded == "1")
        s.hand = Hand::Left;
    else
        s.hand = Hand::Right;
    const std::string* drag = ini.Get("Input.ViewDrag");
    s.drag = drag != nullptr && *drag == "look" ? Drag::Look : Drag::Orbit;
    Applied();
}

void Save(const std::filesystem::path& file) {
    ini::IniMap ini;
    ini.Load(file);
    const State& s = Live();
    ini.Remove("Input.LeftHanded");
    ini.Set("Input.Mouse", s.hand == Hand::Custom ? "custom" : s.hand == Hand::Left ? "left" : "right");
    // Custom's setup only once it is the user's own: until then it follows
    // the hand it is picked over.
    const bool own = !IsPreset(s.custom);
    for (usize a = 0; a < kAreas; ++a) {
        const AreaSetup& area = s.custom.areas[a];
        for (usize p = 0; p < kParts; ++p) {
            ini.Remove(kPartKeys[a][p]);
            if (own)
                ini.Set(kPartKeys[a][p], kButtonNames[static_cast<usize>(area.buttons[p])]);
        }
        ini.Remove(kWheelKeys[a]);
        if (own)
            ini.Set(kWheelKeys[a], area.reverseZoom ? "zoom-reversed" : "zoom");
    }
    for (usize i = 0; i < kSideButtons; ++i) {
        ini.Remove(kSideKeys[i]);
        if (own)
            ini.Set(kSideKeys[i], s.custom.side[i] ? hotkeys::Info(*s.custom.side[i]).name : "nothing");
    }
    ini.Set("Input.ViewDrag", s.drag == Drag::Look ? "look" : "orbit");
    ini.Save(file);
}

} // namespace whiteout::flakes::mouse

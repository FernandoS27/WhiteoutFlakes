// ============================================================================
// The hotkeys registry (tools/basic_viewer/ui/hotkeys.h): the table the
// viewer's keys and tooltips both read, and the `[Hotkeys]` lines a rebinding
// in Preferences ▸ Hotkeys writes.
//
// What it stands against: two commands shipped on one key where both are live,
// a binding that does not read back as itself, and an ini line that loses a
// rebinding -- or an unbinding -- across a restart. No ImGui context: nothing
// here reads the keyboard.
// ============================================================================

#include "ui/hotkeys.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <set>
#include <string>
#include <system_error>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
using hotkeys::Binding;
using hotkeys::Hotkey;

namespace fs = std::filesystem;

TEST_CASE("every command has its own name and its row", "[hotkeys]") {
    std::set<std::string> names;
    for (usize i = 0; i < hotkeys::Commands().size(); ++i) {
        const hotkeys::Command& c = hotkeys::Commands()[i];
        CHECK(static_cast<usize>(c.id) == i);
        CHECK(names.insert(c.name).second);
        CHECK(hotkeys::Find(c.name) == c.id);
    }
    CHECK(hotkeys::Commands().size() == static_cast<usize>(Hotkey::Count));
}

TEST_CASE("the defaults put no two commands on one key where both are live", "[hotkeys]") {
    hotkeys::ResetAll();
    for (const hotkeys::Command& c : hotkeys::Commands())
        for (const Binding& b : hotkeys::Bindings(c.id)) {
            INFO(c.name << " " << hotkeys::Text(b));
            CHECK(hotkeys::Conflicts(c.id, b).empty());
        }
}

TEST_CASE("a binding reads back as itself", "[hotkeys]") {
    hotkeys::ResetAll();
    for (const hotkeys::Command& c : hotkeys::Commands())
        for (const Binding& b : hotkeys::Bindings(c.id)) {
            INFO(c.name << " " << hotkeys::Text(b));
            CHECK(hotkeys::Parse(hotkeys::Text(b)) == b);
        }
    CHECK(hotkeys::Text(*hotkeys::Parse("Ctrl+Shift+Z")) == "Ctrl+Shift+Z");
    CHECK(hotkeys::Parse("','")->character == ',');
    // Alt is the orbit camera's, and a key has to be one ImGui names.
    CHECK_FALSE(hotkeys::Parse("Alt+X"));
    CHECK_FALSE(hotkeys::Parse("Ctrl+NotAKey"));
}

TEST_CASE("a conflict is found where the scopes meet, and only there", "[hotkeys]") {
    hotkeys::ResetAll();
    // X runs Cycle Depth in Nodes: a Nodes command moved onto it clashes...
    const Binding x = *hotkeys::Parse("X");
    const std::vector<Hotkey> nodes = hotkeys::Conflicts(Hotkey::Hide, x);
    CHECK(std::find(nodes.begin(), nodes.end(), Hotkey::CycleDepth) != nodes.end());
    // ...a UV command does not: X is free in the UV workspace.
    CHECK(hotkeys::Conflicts(Hotkey::UvPin, x).empty());
    // Pick-walk's Ctrl is loose, so Ctrl+Up is the walk's key too.
    const std::vector<Hotkey> walk = hotkeys::Conflicts(Hotkey::Hide, *hotkeys::Parse("Ctrl+UpArrow"));
    CHECK(std::find(walk.begin(), walk.end(), Hotkey::WalkParent) != walk.end());
}

TEST_CASE("the ini keeps a rebinding and an unbinding, and nothing else", "[hotkeys]") {
    std::error_code ec;
    const fs::path file = fs::temp_directory_path(ec) / "wdx_hotkeys_test.ini";
    fs::remove(file, ec);

    hotkeys::ResetAll();
    hotkeys::SetBindings(Hotkey::Undo, {*hotkeys::Parse("Ctrl+U")});
    hotkeys::SetBindings(Hotkey::Hide, {});
    hotkeys::SetBindings(Hotkey::PlayPause, {*hotkeys::Parse("Space"), *hotkeys::Parse("','")});
    hotkeys::Save(file);

    hotkeys::ResetAll();
    CHECK(hotkeys::IsDefault(Hotkey::Undo));
    hotkeys::Load(file);
    REQUIRE(hotkeys::Bindings(Hotkey::Undo).size() == 1);
    CHECK(hotkeys::Text(hotkeys::Bindings(Hotkey::Undo)[0]) == "Ctrl+U");
    CHECK(hotkeys::Bindings(Hotkey::Hide).empty());
    REQUIRE(hotkeys::Bindings(Hotkey::PlayPause).size() == 2);
    CHECK(hotkeys::Bindings(Hotkey::PlayPause)[1].character == ',');
    // Untouched commands are not written, so a later default reaches them.
    CHECK(hotkeys::IsDefault(Hotkey::Redo));

    // Back to the defaults, the section empties.
    hotkeys::ResetAll();
    hotkeys::Save(file);
    hotkeys::SetBindings(Hotkey::Undo, {});
    hotkeys::Load(file);
    CHECK(hotkeys::Bindings(Hotkey::Undo).empty());
    hotkeys::ResetAll();
    fs::remove(file, ec);
}

TEST_CASE("a hint's tokens become the keys bound now", "[hotkeys]") {
    hotkeys::ResetAll();
    CHECK(hotkeys::Expand("{mesh_inset}: inset") == "I: inset");
    hotkeys::SetBindings(Hotkey::Inset, {*hotkeys::Parse("N")});
    CHECK(hotkeys::Expand("{mesh_inset}: inset") == "N: inset");
    // What is not a command's name is left as it was written.
    CHECK(hotkeys::Expand("{not_a_command} {") == "{not_a_command} {");
    hotkeys::ResetAll();
}

TEST_CASE("L opens a list in Nodes, Animations and Physics, and keeps its other work elsewhere", "[hotkeys]") {
    // EDIT_MODE_PHYSICS_REDESIGN.md D4: Select from List where there is a
    // list; Mesh and UV keep Select Linked, and Skin the lasso.
    const Binding l{ImGuiKey_L, 0};
    const hotkeys::Command& list = hotkeys::Info(Hotkey::SelectList);
    CHECK(list.scope == (hotkeys::kNodes | hotkeys::kAnimations | hotkeys::kPhysics));
    CHECK(list.defaults[0] == l);
    CHECK(hotkeys::Conflicts(Hotkey::SelectList, l).empty());
    CHECK(hotkeys::Info(Hotkey::SelectLinked).defaults[0] == l);
    CHECK((hotkeys::Info(Hotkey::SelectLinked).scope & (hotkeys::kMesh | hotkeys::kUv)) ==
          (hotkeys::kMesh | hotkeys::kUv));
    CHECK(hotkeys::Info(Hotkey::SkinLasso).defaults[0] == l);
    CHECK((hotkeys::Info(Hotkey::SkinLasso).scope & hotkeys::kSkin) != 0);
}

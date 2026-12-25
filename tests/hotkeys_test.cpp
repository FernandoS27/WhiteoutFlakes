// ============================================================================
// The hotkeys registry (tools/editor/ui/hotkeys.h): the table the
// viewer's keys and tooltips both read, and the `[Hotkeys]` lines a rebinding
// in Preferences ▸ Hotkeys writes.
//
// What it stands against: two commands shipped on one key where both are live,
// a binding that does not read back as itself, and an ini line that loses a
// rebinding -- or an unbinding -- across a restart. No ImGui context: nothing
// here reads the keyboard.
// ============================================================================

#include "localization.h"
#include "ui/hotkeys.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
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
    // The Mac's Control key reads back everywhere, so an ini carried across
    // keeps its line.
    CHECK(hotkeys::Text(*hotkeys::Parse("Super+Shift+M")) == "Super+Shift+M");
}

constexpr const char* kShippedDefaults =
    "file_new=Ctrl+N\n"
    "file_open=Ctrl+O\n"
    "file_save=Ctrl+S\n"
    "file_save_as=Ctrl+Shift+S\n"
    "undo=Ctrl+Z\n"
    "redo=Ctrl+Y, Ctrl+Shift+Z\n"
    "delete=Delete\n"
    "rename=F2\n"
    "apply=Enter, KeypadEnter\n"
    "apply_repeat=Ctrl+Enter, Ctrl+KeypadEnter\n"
    "cancel=Escape\n"
    "move=W\n"
    "rotate=E\n"
    "scale=R\n"
    "rigging=B\n"
    "hide=H\n"
    "isolate=Shift+H\n"
    "show_all=Ctrl+H\n"
    "frame=Z\n"
    "frame_all=Shift+Z\n"
    "frame_window=F\n"
    "isolate_hold=Q\n"
    "cycle_depth=X\n"
    "repose_compare=Space\n"
    "wardrobe=I\n"
    "select_all=Ctrl+A\n"
    "select_none=Ctrl+D\n"
    "select_invert=Ctrl+I\n"
    "select_grow=Ctrl+PageUp\n"
    "select_shrink=Ctrl+PageDown\n"
    "select_linked=L\n"
    "select_loop=Shift+L\n"
    "select_ring=Ctrl+Shift+L\n"
    "walk_parent=UpArrow\n"
    "walk_child=DownArrow\n"
    "walk_previous=LeftArrow\n"
    "walk_next=RightArrow\n"
    "level_1=1\n"
    "level_2=2\n"
    "level_3=3\n"
    "level_4=4\n"
    "level_none=5\n"
    "level_mesh=6\n"
    "auto_ik=T\n"
    "chain_longer=PageUp\n"
    "chain_shorter=PageDown\n"
    "set_key=K\n"
    "go_to_start=Home\n"
    "go_to_end=End\n"
    "play_pause='/'\n"
    "step_back=','\n"
    "step_forward='.'\n"
    "previous_key='<'\n"
    "next_key='>'\n"
    "mesh_inset=I\n"
    "mesh_cut=K\n"
    "mesh_connect=J\n"
    "mesh_weld=M\n"
    "mesh_target_weld=T, Shift+M\n"
    "mesh_make_face=F\n"
    "mesh_remove=X, Backspace\n"
    "mesh_detach=P\n"
    "mesh_extrude=A, Shift+E\n"
    "mesh_duplicate=Shift+D\n"
    "mesh_flip=Shift+N\n"
    "mesh_to_quads=Q\n"
    "mesh_bridge=N, Shift+B\n"
    "mesh_chamfer=B, Ctrl+B\n"
    "mesh_loop_cut=G, Ctrl+R\n"
    "mesh_hinge=Ctrl+Shift+G\n"
    "mesh_collapse=C\n"
    "mesh_insert_vertex=V\n"
    "mesh_divide=D\n"
    "mesh_turn=Shift+T\n"
    "mesh_hard=Shift+S\n"
    "mesh_soft=S\n"
    "mesh_slice=Shift+K\n"
    "mesh_symmetrize=Ctrl+M\n"
    "mesh_symmetry=Shift+X\n"
    "mesh_make_planar=Shift+F\n"
    "mesh_primitive=Shift+A\n"
    "mesh_to_polygons=Shift+Q\n"
    "mesh_edit_triangulation=Shift+J\n"
    "mesh_triangulate=Ctrl+T\n"
    "mesh_retriangulate=Ctrl+Shift+T\n"
    "mesh_retopologize=Ctrl+Shift+Q\n"
    "mesh_control_gizmo=Ctrl+G\n"
    "mesh_mirror=Ctrl+Shift+M\n"
    "mesh_repeat_extrude=Shift+R\n"
    "uv_select_tool=Q\n"
    "uv_cut_tool=K\n"
    "uv_mark_seam=C\n"
    "uv_clear_seam=Shift+C\n"
    "uv_unwrap=U\n"
    "uv_resolve=Ctrl+U\n"
    "uv_relax=Shift+U\n"
    "uv_pin=P\n"
    "uv_pack=Shift+P\n"
    "uv_stack_mirrored=Shift+S\n"
    "uv_lock=Ctrl+L\n"
    "uv_path=J\n"
    "uv_mark_around=Ctrl+Shift+C\n"
    "uv_straighten=T\n"
    "uv_rectangle=Shift+T\n"
    "uv_orient=O\n"
    "uv_match_density=D\n"
    "uv_set_density=Shift+D\n"
    "skin_select_tool=Q\n"
    "skin_paint_tool=B\n"
    "skin_envelopes_tool=V\n"
    "skin_pose_tool=T\n"
    "skin_eyedropper=I\n"
    "skin_previous_bone=X\n"
    "skin_radius=F\n"
    "skin_strength=Shift+F\n"
    "skin_radius_down=LeftBracket\n"
    "skin_radius_up=RightBracket\n"
    "skin_strength_down=Shift+LeftBracket\n"
    "skin_strength_up=Shift+RightBracket\n"
    "skin_copy=Ctrl+C\n"
    "skin_paste=Ctrl+V\n"
    "skin_lasso=L\n"
    "skin_rigid=R\n"
    "skin_smooth=S\n"
    "skin_soften=Shift+S\n"
    "skin_normalize=N\n"
    "skin_prune=P\n"
    "skin_mirror=M\n"
    "skin_select_mirror=Shift+M\n"
    "physics_add_body=B\n"
    "physics_ragdoll=Shift+B\n"
    "physics_add_collider=C\n"
    "physics_fit=F\n"
    "physics_mirror=M\n"
    "physics_pin_brush=P\n"
    "physics_free_brush=Shift+P\n"
    "physics_connect=J\n"
    "select_list=L\n"
    "physics_lock=Ctrl+L\n"
    "physics_grow=RightBracket\n"
    "physics_shrink=LeftBracket\n"
    "physics_symmetric=Shift+M\n"
    "physics_switch=K\n"
    "fly_forward=W\n"
    "fly_back=S\n"
    "fly_left=A\n"
    "fly_right=D\n"
    "fly_down=Q\n"
    "fly_up=E\n"
    "effects_tool_1=1\n"
    "effects_tool_2=2\n"
    "effects_tool_3=3\n"
    "effects_tool_4=4\n"
    "effects_previous=PageUp\n"
    "effects_next=PageDown\n"
    "effects_slower='['\n"
    "effects_faster=']'\n"
    "workshop_previous=PageUp\n"
    "workshop_next=PageDown\n"
    "skin_select_loop=\n"
    "skin_select_ring=\n"
    "fracture_static=S\n"
    "fracture_dynamic=D\n"
    "fracture_pick_meshes=1\n"
    "fracture_pick_pieces=2\n"
    "normals_select_tool=Q\n"
    "normals_aim=W\n"
    "normals_rotate=E\n"
    "normals_level_auto=5\n"
    "normals_auto_smooth=A\n"
    "normals_group=G\n"
    "normals_favor=F\n"
    "normals_reset=X\n"
    "curve_move=M\n"
    "curve_add=A\n"
    "curve_scale_time=S\n"
    "curve_scale_values=V\n"
    "curve_smooth=Shift+S\n"
    "curve_flat=Shift+F\n"
    "curve_linear=Shift+L\n"
    "curve_normalize=N\n"
    "settings=\n"
    "close_tab=\n"
    "tvanim_open=\n"
    "guide=F1\n"
    "view_edges=F4\n"
    "view_wireframe=F3\n"
    "view_overlays=\n"
    "soft_choose=C\n"
    "soft_paint=B\n"
    "copy_key=Shift+K\n"
    "multicopy_keys=Ctrl+Shift+K\n"
    "effects_tool_5=5\n"
    "effects_tool_6=6\n"
    "switch_tool=\n"
    "switch_level=\n"
    "copy_nodes=Ctrl+C\n"
    "paste_nodes=Ctrl+V\n"
    "copy_meshes=Ctrl+C\n"
    "paste_meshes=Ctrl+V\n"
    "tween=Shift+E\n"
    "mirror_drag=Shift+M\n"
    "stepped_preview=Shift+P\n"
    "physics_mode_rig=Ctrl+1\n"
    "physics_mode_cloth=Ctrl+2\n"
    "physics_mode_test=Ctrl+3\n"
    "physics_mode_simulate=Ctrl+4\n"
    "physics_anchor=A\n"
    "language_reload=\n"
    "language_install=\n"
    "language_template=\n"
    "language_folder=\n"
    "mesh_soft_selection=O\n"
    "mesh_soft_falloff=Shift+O\n"
    "mesh_soft_radius_down=LeftBracket\n"
    "mesh_soft_radius_up=RightBracket\n"
    "mesh_relax=Shift+U\n"
    "mesh_set_flow=Shift+W\n"
    "mesh_conform=Shift+P\n"
    "mesh_solidify=Shift+G\n"
    "mesh_straighten=Shift+I\n"
    "mesh_space_evenly=Shift+V\n"
    "mesh_circularize=Shift+C\n"
    "mesh_pivot_next=Period\n"
    "mesh_pivot_place=Shift+Period\n"
    "mesh_snap=Comma\n"
    "mesh_snap_next=Shift+Comma\n"
    "soft_radius_down=LeftBracket\n"
    "soft_radius_up=RightBracket\n"
    "soft_strength_down=Shift+LeftBracket\n"
    "soft_strength_up=Shift+RightBracket\n"
    "normals_copy=Ctrl+C\n"
    "normals_paste=Ctrl+V\n"
    "repeat_command=Shift+R\n"
    "keys_copy=Ctrl+C\n"
    "keys_paste=Ctrl+V\n"
    "layer_copy=Ctrl+C\n"
    "layer_paste=Ctrl+V\n";

// The keys every platform but the Mac ships, as the ini spells them: a default
// that moves is seen here, whichever table it was meant for.
TEST_CASE("the defaults are the ones shipped", "[hotkeys]") {
    hotkeys::ResetAll();
    std::string all;
    for (const hotkeys::Command& c : hotkeys::Commands()) {
        std::string keys;
        for (const Binding& b : c.defaults)
            if (!b.Empty())
                keys += (keys.empty() ? "" : ", ") + hotkeys::Text(b);
        all += std::string(c.name) + "=" + keys + "\n";
        // What Reset puts back is the table's, except where a Mac has its own.
#if !defined(__APPLE__)
        std::string live;
        for (const Binding& b : hotkeys::Bindings(c.id))
            live += (live.empty() ? "" : ", ") + hotkeys::Text(b);
        INFO(c.name);
        CHECK(live == keys);
#endif
    }
    CHECK(all == kShippedDefaults);
}

#if defined(__APPLE__)
TEST_CASE("a Mac moves what Cmd cannot reach, and nothing else", "[hotkeys]") {
    hotkeys::ResetAll();
    const auto keys = [](Hotkey hotkey) {
        std::string s;
        for (const Binding& b : hotkeys::Bindings(hotkey))
            s += (s.empty() ? "" : ", ") + hotkeys::Text(b);
        return s;
    };
    CHECK(keys(Hotkey::Redo) == "Ctrl+Shift+Z, Ctrl+Y");
    CHECK(keys(Hotkey::Delete) == "Ctrl+Backspace, Delete");
    CHECK(keys(Hotkey::ShowAll) == "Super+H");
    CHECK(keys(Hotkey::Symmetrize) == "Super+M");
    CHECK(keys(Hotkey::Mirror) == "Super+Shift+M");
    CHECK(keys(Hotkey::Retopologize) == "Super+Shift+Q");
    CHECK(keys(Hotkey::Settings) == "Ctrl+Comma");
    CHECK(keys(Hotkey::CloseTab) == "Ctrl+W");
    // Cmd+H, Cmd+M and Shift+Cmd+Q are the system's: nothing ships on them.
    for (const hotkeys::Command& c : hotkeys::Commands())
        for (const Binding& b : hotkeys::Bindings(c.id)) {
            const std::string text = hotkeys::Text(b);
            INFO(c.name);
            CHECK(text != "Ctrl+H");
            CHECK(text != "Ctrl+M");
            CHECK(text != "Ctrl+Shift+Q");
            CHECK(text != "Ctrl+Q");
        }
    CHECK(hotkeys::IsDefault(Hotkey::Redo));
    CHECK(hotkeys::Defaults(Hotkey::Undo).size() == 1);
}
#endif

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

TEST_CASE("a catalog's modifier tokens are named for this keyboard at load", "[hotkeys]") {
    std::error_code ec;
    const fs::path dir = fs::temp_directory_path(ec) / "wdx_hotkeys_lang";
    fs::create_directories(dir, ec);
    {
        std::ofstream out(dir / "en.ini", std::ios::binary);
        out << "hotkey.mod.ctrl=Strg\n"
               "hint={mod.cmd}+click adds, {mod.cmd}+Shift removes, {mod.alt} pans, {cancel} cancels\n";
    }
    i18n::Localizer::instance().load(dir.string());
#if defined(__APPLE__)
    CHECK(std::string(i18n::tr("hint")) == "Cmd+click adds, Cmd+Shift removes, Option pans, {cancel} cancels");
#else
    // The catalog's own word for the key, so the sentence reads as it was written.
    CHECK(std::string(i18n::tr("hint")) == "Strg+click adds, Strg+Shift removes, Alt pans, {cancel} cancels");
#endif
    i18n::Localizer::instance().load({});
    fs::remove_all(dir, ec);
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

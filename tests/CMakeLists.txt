# ============================================================================
# Unit tests — Catch2 v3.
#
# Scope: the pure, headless parts of the engine — parsers, curves, spawn
# shapes, classification rules, path/format policy. No gfx device, no window,
# no game archives, so a test run is a plain executable and works on a CI
# box with no GPU.
#
# Every test links the real WhiteoutFlakesLib rather than recompiling the
# sources it exercises, so a behaviour change shows up here instead of in a
# screenshot diff.
#
# Catch2 is fetched at configure time (same version WhiteoutLib's own suite
# uses, so the two FetchContent declarations agree when both are enabled).
# ============================================================================

include(FetchContent)
FetchContent_Declare(
    Catch2
    GIT_REPOSITORY https://github.com/catchorg/Catch2.git
    GIT_TAG        v3.7.1
    GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(Catch2)
list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
include(Catch)

# Viewer sources a couple of tests compile directly are named off
# WhiteoutFlakes_SOURCE_DIR rather than CMAKE_SOURCE_DIR: the two are the same
# in a standalone build and different when a host adds this repo with
# add_subdirectory, where CMAKE_SOURCE_DIR is the host's root and every one of
# those paths misses.

# One executable per test file, auto-registered with CTest so `ctest` runs
# each TEST_CASE as its own test. Every ctest name is prefixed with its
# program (`particle_sim_test.<case>`), so `-R "^particle_sim_test\."` selects
# the whole program: without the prefix `-R` matches case TITLES alone, and a
# filter meant for a suite silently runs whichever cases happen to name it.
# CornSyrup's library and its cfxlib beside the tests, before discovery starts
# one: a test that reaches the converters loads the library at start. Copied
# once for the whole suite, which shares one folder: a copy per test collided
# with its neighbours' in a parallel build. The folder is the one the tests'
# RUNTIME_OUTPUT_DIRECTORY properties below name.
get_property(_wdx_multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(_wdx_multi_config)
    set(_wdx_test_dir "${CMAKE_BINARY_DIR}/tests$<$<NOT:$<OR:$<CONFIG:Debug>,$<CONFIG:Release>>>:/$<CONFIG>>")
else()
    set(_wdx_test_dir "${CMAKE_BINARY_DIR}/tests")
endif()
add_custom_target(wdx_test_runtime
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${_wdx_test_dir}"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${cornsyrup_LIBRARY}" "${_wdx_test_dir}"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory "${cornsyrup_CFXLIB_DIR}" "${_wdx_test_dir}/cfxlib"
    VERBATIM)

function(wdx_add_test TARGET)
    add_executable(${TARGET} ${ARGN})
    add_dependencies(${TARGET} wdx_test_runtime)
    set_target_properties(${TARGET} PROPERTIES
        CXX_STANDARD          20
        CXX_STANDARD_REQUIRED ON
        RUNTIME_OUTPUT_DIRECTORY         "${CMAKE_BINARY_DIR}/tests"
        RUNTIME_OUTPUT_DIRECTORY_DEBUG   "${CMAKE_BINARY_DIR}/tests"
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/tests"
    )
    target_link_libraries(${TARGET} PRIVATE WhiteoutFlakesLib Catch2::Catch2WithMain)
    # command_log.cpp names its file by it.
    target_compile_definitions(${TARGET} PRIVATE WDX_TEST_NAME="${TARGET}")
    if(MSVC)
        target_compile_options(${TARGET} PRIVATE
            /W3 /EHsc
            /wd4100 /wd4127 /wd4244 /wd4267
        )
    endif()
    catch_discover_tests(${TARGET} WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
                         TEST_PREFIX "${TARGET}.")
    set_property(GLOBAL APPEND PROPERTY WDX_TEST_TARGETS ${TARGET})
endfunction()

# A test that drives the editor: it links the edit layer (WhiteoutFlakesEditCore,
# every device-free source under tools/editor/edit/) rather than naming
# those sources, so each is compiled once for the whole suite. A viewer source
# outside that library is still named here, by the test that needs it.
function(wdx_add_edit_test TARGET)
    wdx_add_test(${TARGET} ${ARGN})
    target_link_libraries(${TARGET} PRIVATE WhiteoutFlakesEditCore)
endfunction()

# ---- io ----
wdx_add_test(slk_test           slk_test.cpp)
wdx_add_test(path_utils_test    path_utils_test.cpp)
wdx_add_test(wc3_replaceable_test wc3_replaceable_test.cpp)
wdx_add_test(wc3_post_config_test wc3_post_config_test.cpp)
wdx_add_test(texture_usage_test texture_usage_test.cpp)
# The sphere-map -> cubemap projection StarCraft II's Spherical envio
# mappings are decoded through. Device-free, so it is unconditional.
wdx_add_test(env_cube_test     env_cube_test.cpp)
# The camera's view volume as culling planes. Device-free.
wdx_add_test(view_frustum_test view_frustum_test.cpp)
# The orbit camera's fly and look moves (the viewer's right-button fly).
wdx_add_test(camera_fly_test camera_fly_test.cpp)
wdx_add_test(content_ref_test   content_ref_test.cpp)
# gfx handle generations: a stale handle never resolves, even past the wrap.
wdx_add_test(slot_map_test      slot_map_test.cpp)
# WEM save/load: the profile table, the option list, and the identity gate
# reaching an adapter. Every fixture is built in memory, so it needs no install
# and no GPU. See WEM_INTEGRATION_DESIGN.md §6.
wdx_add_test(wem_integration_test wem_integration_test.cpp)
# A model's FaceFX actor in Edit Mode (FACEFX_WRITER_DESIGN.md §8): the model
# side always; with FrostFace, the fit, Regenerate, Align and the bones the
# optimize pass keeps, on actors FrostFace writes and, in the [corpus] and
# [casc] cases, on the .mdx corpus and the game's own.
wdx_add_edit_test(facefx_edit_test facefx_edit_test.cpp)
# The face step against FrostFace's own blends, and on hand-made skeletons
# (FACE_PLAYER_DESIGN.md §3).
if(WDX_HAVE_FACE)
    wdx_add_test(face_pose_test face_pose_test.cpp)
    target_link_libraries(face_pose_test PRIVATE WhiteoutFlakesFace FrostFace::frostface_lib)
    # How a face's lines group into sets, and the one a model is offered first.
    wdx_add_test(face_sets_test face_sets_test.cpp)
    target_link_libraries(face_sets_test PRIVATE WhiteoutFlakesFace)
    target_link_libraries(facefx_edit_test PRIVATE WhiteoutFlakesFace FrostFace::frostface_lib)
    target_compile_definitions(facefx_edit_test PRIVATE WDX_HAVE_FACE=1)
endif()
# glTF import/export: the crossing out of the Blizzard family, reaching the
# same adapter through the same seams. Device-free. See GLTF_DESIGN.md §11.
wdx_add_test(gltf_integration_test gltf_integration_test.cpp)
# FBX and OBJ, the same crossing, plus the host half of their images: the
# embedded-image cache, the SDK texture search, the packed map a Reforged
# derive needs. Device-free. See FBX_OBJ_DESIGN.md §11.
wdx_add_test(interchange_integration_test interchange_integration_test.cpp)
# Event-data SLK tables, keyed per render mode so a flip back to a mode the
# session already parsed re-reads nothing.
wdx_add_test(event_data_mode_test event_data_mode_test.cpp)
# Which clock jumps fire an event object and which only move its cursor.
wdx_add_test(event_emitter_pool_test event_emitter_pool_test.cpp)
# Per-product storage routing. Policy assertions run everywhere; the parts
# that need a real WoW / SC2 / Heroes install skip without one.
wdx_add_test(content_provider_games_test content_provider_games_test.cpp)
# A Wait off the Pump thread returns only once the read's callback has run.
wdx_add_test(content_provider_wait_test content_provider_wait_test.cpp)
wdx_add_test(progress_test progress_test.cpp)
# The layer under it: path spelling, each game's archive rules, and what the
# builder assembles. Opens no storage, so it needs no install at all.
wdx_add_test(game_storage_test game_storage_test.cpp)
wdx_add_test(storage_browser_test storage_browser_test.cpp)
# The flat list under it, the lists kept between runs, the filter over whole paths,
# and the folders Smart Explore makes from names. No install needed.
wdx_add_test(storage_list_test storage_list_test.cpp)
target_compile_definitions(storage_list_test PRIVATE
    WDX_LISTFILE_DIR="${WhiteoutFlakes_SOURCE_DIR}/resources/listfiles")
# Sound bytes to PCM: every stream in the synthetic cases is built in the test,
# so they need no install; the [corpus] cases decode Warcraft III's own sounds
# and skip without one. Compiles the host's audio_decode.cpp directly, as the
# viewer, ModelExplorer and the Max plugin do. See AUDIO_OGG_PLAN.md.
wdx_add_test(audio_decode_test audio_decode_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/common/audio_decode.cpp")
target_include_directories(audio_decode_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/common"
                           "${WhiteoutFlakes_SOURCE_DIR}/externals/dr_libs"
                           "${WhiteoutFlakes_SOURCE_DIR}/externals/stb_vorbis")
wdx_add_test(wc3_art_tier_test wc3_art_tier_test.cpp)
# The viewer's settings file, which now stores one IO section per game.
# Compiles the viewer's settings_io.cpp directly — it belongs to the viewer
# executable, not to WhiteoutFlakesLib. Its display-settings sibling
# (settings_ini.cpp) is deliberately NOT here: that one links RenderService,
# which would drag a gfx backend into a device-free test.
wdx_add_edit_test(settings_ini_test settings_ini_test.cpp
                  "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/settings_io.cpp"
                  "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/storage_explorer_ini.cpp"
                  "${WhiteoutFlakes_SOURCE_DIR}/tools/common/imgui_saved_sizes.cpp"
                  "${WhiteoutFlakes_SOURCE_DIR}/tools/common/imgui_window_chrome.cpp")
target_include_directories(settings_ini_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/editor"
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/common"
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/model_explorer"
                           "${WhiteoutFlakes_SOURCE_DIR}/src")
# The animation-export recipe: the schedule arithmetic (clip boundaries,
# fill-to-duration, drift compensation, loop closure), the name templates and
# the ini round trip. Same precedent as settings_ini_test above — both viewer
# TUs link nothing, so this is a G0 test with no device and no corpus.
# settings_io.cpp comes along for SettingsIniPath(), which export_ini.cpp uses.
wdx_add_test(export_recipe_test export_recipe_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/capture/export_recipe.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/capture/export_ini.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/settings_io.cpp")
target_include_directories(export_recipe_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/editor"
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/common")
# The 11 UI catalogs against AGENTS.md's i18n rules: one key set, UTF-8 with
# no BOM, and per key the printf conversions and ImGui ids English has.
# The rules are the ones the Localizer drops a pack's value by (catalog_rules).
wdx_add_test(lang_parity_test lang_parity_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/catalog_rules.cpp")
target_include_directories(lang_parity_test PRIVATE "${WhiteoutFlakes_SOURCE_DIR}/tools/editor")
target_compile_definitions(lang_parity_test PRIVATE
    WDX_LANG_DIR="${WhiteoutFlakes_SOURCE_DIR}/resources/lang")
# ---- Edit Mode (EDIT_MODE_DESIGN.md §15) ----
# Four device-free gates over the editor's own arithmetic. They compile the
# viewer TUs directly, for the same reason settings_ini_test does: those files
# belong to the viewer executable, not to WhiteoutFlakesLib. None of them needs a
# device, a window or an ImGui context.
#
# G0 — the scope gate and the edit buffer.
wdx_add_edit_test(edit_session_test edit_session_test.cpp)
# An answer kept with what it was made from, on a worker or on the spot.
wdx_add_edit_test(derived_value_test derived_value_test.cpp)
# The viewport bar's table: each workspace's rows, what its view remembers, and
# the one function that resolves the two for the renderer
# (VIEWPORT_MENU_REDESIGN.md §10).
wdx_add_edit_test(viewport_profile_test viewport_profile_test.cpp)
target_compile_definitions(viewport_profile_test PRIVATE
    WDX_LANG_DIR="${WhiteoutFlakes_SOURCE_DIR}/resources/lang")
# A PopcornFX emitter's animation-visibility guide, as the Nodes form edits it.
wdx_add_edit_test(corn_guide_test corn_guide_test.cpp)
target_include_directories(corn_guide_test PRIVATE "${WhiteoutFlakes_SOURCE_DIR}/tools/editor")
# What a Warcraft III event object plays: the game tables' rows found by what is
# typed, and a pick written without taking the node's own name.
wdx_add_edit_test(event_objects_test event_objects_test.cpp)
target_include_directories(event_objects_test PRIVATE "${WhiteoutFlakes_SOURCE_DIR}/tools/editor")
# G1 — the edit kernel: the pose delta and the pivot re-derive. The important one.
wdx_add_edit_test(node_edit_test node_edit_test.cpp)
# G8 — creation and the property edits, and the journal stepping through three
# kinds of entry in both directions; and Create's types, their working defaults
# and what each click measures (§11.9).
wdx_add_edit_test(node_create_test node_create_test.cpp)
# File ▸ New: that a model made from nothing is one §1.1's predicate OPENS —
# in every profile the prompt offers, and nowhere else (EDIT_MODE_DESIGN.md §1.3).
wdx_add_edit_test(model_create_test model_create_test.cpp)
# G9 — removal: the one edit that renumbers the tree, and every referencer
# (skin, sections, channels, clip events) that has to follow it.
wdx_add_edit_test(node_remove_test node_remove_test.cpp)
# G10 — Link and Unlink: a new parent that keeps every node where it was, and
# the reorder (with every referencer) a link under a later node needs.
wdx_add_edit_test(node_link_test node_link_test.cpp)
# G-R1 — the emphasis chokepoint (EDIT_MODE_READABILITY_DESIGN.md §4): which
# nodes are focused, which are beside them and which are the rest of the rig.
# Every reader downstream asks this one function, so this is the one place the
# answer is checked.
#
# `ComputeEmphasis` itself needs a tree and a selection, but `IndexSelection`
# lives in edit_session.cpp beside `EditSession`, and that reaches the whole
# journal — which is why every edit gate carries this same list.
wdx_add_edit_test(node_emphasis_test node_emphasis_test.cpp)
# ---- Edit Mode: the node wheel (EDIT_MODE_WHEEL_PLAN.md) ----
# G-W1 — the command layer: what "selectable" means once a node can be hidden
# or frozen, and Expand Chain's walk. Device-free, and the only thing it needs
# beside the session is the tree.
wdx_add_edit_test(node_commands_test node_commands_test.cpp)
# Node groups (EDIT_MODE_NODE_GROUPS_DESIGN.md): made, renamed, joined, left and
# ungrouped as one undo step each, their names numbered as 3ds Max numbers
# them, a group's display written through its members' view sets, and a group
# step, which nothing outside the editor reads, asking for no rebuild.
wdx_add_edit_test(node_group_test node_group_test.cpp)
# The reference planes in the .wem: their undo step, their pictures' paths from
# its folder, and the settings file's planes from before.
wdx_add_edit_test(reference_save_test reference_save_test.cpp)
# G-W5 — Copy and Mirror: the componentwise reflection against the matrix one
# (C1), §4.2's model-space payload table, the 79-byte names (C2), and the undo
# to byte-identical reflection. G-W6 — the copies' animation, held to the host
# sampler, and the corpus arm, whose missing corpus FAILS as A1's does.
wdx_add_edit_test(node_copy_test node_copy_test.cpp)
# Copy and Paste between two models: the emitters' texture and material named by
# file in the target's export, the slot and texture shared on a second paste,
# Don't Copy linking by name, a paste back home, and every undo whole; a mesh
# with its bones copied, swapped for the target's, or on a new one (Create's).
wdx_add_edit_test(node_clipboard_test node_clipboard_test.cpp)
# The keys' and the material layers' clipboards (EDIT_MODE_REFINEMENT_PLAN.md 11.2).
wdx_add_edit_test(key_clipboard_test key_clipboard_test.cpp)
# Several nodes of a kind edited through one's form (EDIT_MODE_REFINEMENT_PLAN.md 11.2).
wdx_add_edit_test(node_spread_test node_spread_test.cpp)
# A force field's shape is the bake's law (export/pose_stage_physics).
target_link_libraries(node_spread_test PRIVATE WhiteoutFlakesConvert)
wdx_add_edit_test(material_spread_test material_spread_test.cpp)
# The ribbon and its icons, for the tests that draw a ring or a field.
set(WDX_RIBBON_SOURCES
    "${WhiteoutFlakes_SOURCE_DIR}/tools/common/imgui_ribbon.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/common/ribbon_tile_art.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/common/icon_paint.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/common/icons/bodies.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/common/icons/brush.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/common/icons/document.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/common/icons/draw_icon.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/common/icons/edges.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/common/icons/forces.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/common/icons/joints.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/common/icons/keys.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/common/icons/modelling.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/common/icons/pen.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/common/icons/playback.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/common/icons/select.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/common/icons/states.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/common/icons/transform.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/common/icons/uv.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/common/icons/view.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/common/icons/weights.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/common/icons/workspaces.cpp")
# G-W3 — the ring's geometry: which sector a pointer is in. Header-only apart
# from ImGui, and it needs no ImGui context.
wdx_add_test(wheel_geometry_test wheel_geometry_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/common/imgui_wheel.cpp"
             ${WDX_RIBBON_SOURCES})
target_include_directories(wheel_geometry_test PRIVATE "${WhiteoutFlakes_SOURCE_DIR}/tools/common")
# The icons the pen draws, held to the rules they are drawn by, on the CPU.
wdx_add_test(icon_rules_test icon_rules_test.cpp ${WDX_RIBBON_SOURCES})
target_include_directories(icon_rules_test PRIVATE "${WhiteoutFlakes_SOURCE_DIR}/tools/common")
# When the viewer draws its next frame, on a clock of the test's own.
wdx_add_test(frame_pace_test frame_pace_test.cpp "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/app/frame_pace.cpp")
target_include_directories(frame_pace_test PRIVATE "${WhiteoutFlakes_SOURCE_DIR}/tools/editor")
wdx_add_test(stream_vertex_buffer_test stream_vertex_buffer_test.cpp)
# G3 — §7's picking rules, over points somebody else projected.
wdx_add_test(node_pick_test node_pick_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/edit/node_pick.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/edit/drag_region.cpp")
# G7 — §5.2's node bodies: the world-space geometry the scene is handed, which
# is what the depth buffer then hides half of.
# And the picker over them.
wdx_add_edit_test(node_shapes_test node_shapes_test.cpp)
wdx_add_edit_test(bone_display_test bone_display_test.cpp)
# A force field's body is the Physics wire's, which reads the bake's
# (export/pose_stage_physics); so is the profile masks' below.
target_link_libraries(node_shapes_test PRIVATE WhiteoutFlakesConvert)
target_link_libraries(bone_display_test PRIVATE WhiteoutFlakesConvert)
# RIGGING §10: where each size handle stands on the drawn body, and what a
# drag along it writes.
wdx_add_edit_test(shape_handles_test shape_handles_test.cpp)
target_link_libraries(shape_handles_test PRIVATE WhiteoutFlakesConvert)
# G11 — the Materials workspace (EDIT_MODE_MATERIALS_DESIGN.md §14): make, copy,
# name and delete materials and textures, each undone to byte-identical
# reflection, and every value read back where the exporter writes it.
# S6.0: the names the games compile into their executables, read from the
# installed ones and compared with edit/names/*.inc. Hidden: it needs the games.
wdx_add_edit_test(game_names_test game_names_test.cpp)
target_compile_definitions(game_names_test PRIVATE WDX_SOURCE_DIR="${WhiteoutFlakes_SOURCE_DIR}")
wdx_add_edit_test(material_edits_test material_edits_test.cpp)
# The TVAnim Editor's device-free half (EDIT_MODE_TVANIM_PLAN.md §7): the solve
# against the matrix the renderer composes, the gesture's one entry, Remove and
# Convert to Keys as one undo step each, a material with no block, and a track
# typed another game's way.
wdx_add_edit_test(tvanim_test tvanim_test.cpp)
# The Storage Picker's selection of several files (EDIT_MODE_MATERIALS_DESIGN.md
# 5.5): what plain, Ctrl and Shift clicks make of it, apart from the panel.
wdx_add_test(explorer_selection_test explorer_selection_test.cpp)
target_include_directories(explorer_selection_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/model_explorer")
# The panel's texts against the English catalog, and the rows of its tree view.
wdx_add_test(explorer_panel_test explorer_panel_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/model_explorer/explorer_outline.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/model_explorer/explorer_text.cpp")
target_include_directories(explorer_panel_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/model_explorer"
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/common")
target_compile_definitions(explorer_panel_test PRIVATE
    WDX_LANG_DIR="${WhiteoutFlakes_SOURCE_DIR}/resources/lang")
# A layer's texture set (EDIT_MODE_MATERIALS_DESIGN.md 7.6): a file's flipbooks
# read as a loop or a keyed set, and each verb written where toMdx reads it.
wdx_add_edit_test(texture_sets_test texture_sets_test.cpp)
# The Profiles workspace: Add derives a set that is drawn where its source is,
# Delete takes its channels and keys with it, Make Active moves the session and
# the document's default, and every one undoes to the byte.
# U6: the UV sets -- Add copies the active set, Delete shifts the ones above
# it and brings every reader down with them, and both undo to the byte.
wdx_add_edit_test(uv_sets_test uv_sets_test.cpp)

# U7: Transfer's plan and run over a fake provider and a temp folder. The
# run decodes and writes through the export layer, so it links the
# converters as uv_charts_test does.
wdx_add_edit_test(uv_transfer_test uv_transfer_test.cpp)
target_link_libraries(uv_transfer_test PRIVATE WhiteoutFlakesConvert)

wdx_add_edit_test(profile_edits_test profile_edits_test.cpp)
# The Workshop's Pose Stages edits (WEM_ANIMATION_RUNTIME_PLAN.md §9).
wdx_add_edit_test(pose_stage_edits_test pose_stage_edits_test.cpp)
# IK goals fitted to animations, baked back, switched; and a foot held over a
# range (EDIT_MODE_ANIMATION_NEXT_PLAN.md K3, K4).
wdx_add_edit_test(ik_goals_test ik_goals_test.cpp)
# StarCraft II's Max IK limbs rebuilt on shipped units (EDIT_MODE_SC2_RIG_REBUILD_PLAN.md
# R2-R4). Hidden: `[.sc2-rebuild]`, against the installed game.
wdx_add_edit_test(sc2_rig_rebuild_test sc2_rig_rebuild_test.cpp)
# G-E: the Physics workspace's edits (WEM_PHYSICS_DESIGN.md §9).
wdx_add_edit_test(physics_edits_test physics_edits_test.cpp)
# Physics ▸ Cloth (EDIT_MODE_PHYSICS_CLOTH_DESIGN.md): its gates G-C0..G-C7.
wdx_add_edit_test(physics_cloth_test physics_cloth_test.cpp)
target_link_libraries(physics_cloth_test PRIVATE WhiteoutFlakesConvert)
# G-S — the Physics workspace's one selection (EDIT_MODE_PHYSICS_REDESIGN.md
# §5): Resolve's table, the modifier rule on picks, rays against solids, the
# walk, the chain and the journal.
wdx_add_edit_test(physics_select_test physics_select_test.cpp)
# G-F — every shape kind fitted to a cloud, a kind changed, every kind
# weighed, and the range presets (EDIT_MODE_PHYSICS_REDESIGN.md §8.8, §13).
wdx_add_edit_test(physics_fit_test physics_fit_test.cpp)
# G-SL — Select from List's rows and the one list click over physics picks
# (EDIT_MODE_PHYSICS_REDESIGN.md §6).
wdx_add_edit_test(physics_list_test physics_list_test.cpp)
# G-A — a joint's Pivot & axes (EDIT_MODE_PHYSICS_REDESIGN.md §13.6).
wdx_add_edit_test(physics_tune_test physics_tune_test.cpp)
# G-P — Problems (EDIT_MODE_PHYSICS_REDESIGN.md §15).
wdx_add_edit_test(physics_problems_test physics_problems_test.cpp)
# The bake's rows' fixes run the span edits, beside the recorder's host.
target_link_libraries(physics_problems_test PRIVATE WhiteoutFlakesConvert)
# G-W — the Physics wheel's rings, and the Select and View verbs the keys share
# with it (EDIT_MODE_PHYSICS_REDESIGN.md §9).
wdx_add_edit_test(physics_wheel_test physics_wheel_test.cpp)
# G-M0 and on — the four modes: what a change of mode puts down, and each mode's
# device-free tables (EDIT_MODE_PHYSICS_MODES_PLAN.md).
wdx_add_edit_test(physics_modes_test physics_modes_test.cpp)
target_link_libraries(physics_modes_test PRIVATE WhiteoutFlakesConvert)
# G-C and G-E — the Create tab's verbs (EDIT_MODE_PHYSICS_REDESIGN.md §7), each
# one entry that undoes to the byte.
wdx_add_edit_test(physics_create_test physics_create_test.cpp)
# G-F — force fields drawn, edited and sized, the channels bodies take them on,
# and the Test's wind and blast (EDIT_MODE_PHYSICS_REDESIGN.md §25).
wdx_add_edit_test(physics_forces_test physics_forces_test.cpp)
# The wind and the blast are the bake's law (export/pose_stage_physics).
target_link_libraries(physics_forces_test PRIVATE WhiteoutFlakesConvert)
# G13 — the Materials workspace's preview document: a sample wearing a copy of
# one material, exported through toMdx and read back (§9.1, §9.2).
wdx_add_edit_test(material_preview_test material_preview_test.cpp)
# ---- Edit Mode: the Effects workspace (EDIT_MODE_EFFECTS_PLAN.md) ----
# G1 and the clock: the stage document and the helpers the stage, the panel
# and the keyed drags share, device-free.
wdx_add_edit_test(effect_stage_test effect_stage_test.cpp)
# G5 — the gizmos' math against the particle runtime itself: the area's axes,
# the cone's latitude, the line emitter's fan, the flight path and the squares;
# G9 — the Paths lens's back-projected birth against the sim.
wdx_add_edit_test(effect_gizmo_test effect_gizmo_test.cpp)
# StarCraft II effects' form tables (EDIT_MODE_SC2_EFFECTS_PLAN.md X1): every
# reflected field in one row, the hiding rules, the units, the wave targets.
wdx_add_edit_test(sc2_effect_fields_test sc2_effect_fields_test.cpp)
# ---- Edit Mode: the Mesh workspace (EDIT_MODE_MESH_DESIGN.md §14) ----
# G15 — a mesh's colour, alpha, flags, name and LOD, each read in the exported
# model on the record found by geosetId, and merge: its result, its refusals
# at one past each limit, and its undo to byte-identical reflection.
wdx_add_edit_test(mesh_edits_test mesh_edits_test.cpp)
# Mesh > Boolean: one step, kept operands, refusals, the material rule.
wdx_add_edit_test(boolean_edits_test boolean_edits_test.cpp)
# G16 — the pick: a CPU cast against the document's rest positions through
# DocumentToRender, on a document in StarCraft II space at half scale.
wdx_add_edit_test(mesh_pick_test mesh_pick_test.cpp)
# ---- Edit Mode: the Skin workspace (EDIT_MODE_SKIN_DESIGN.md) ----
# S4 — the posed cast: the identity trap on a StarCraft II document at a
# non-unit scale, `deform` against the export's own hierarchy skinning, the
# Connected walk that does not cross a gap, and visibility.
wdx_add_edit_test(skin_pick_test skin_pick_test.cpp)
# S6 - the journal: one gesture is one entry, every setup kind undone to a
# byte-identical reflection, a mixed history, and the primary bone past a removal.
wdx_add_edit_test(skin_edits_test skin_edits_test.cpp)
# ---- Edit Mode: what a click does in a list of picks, and in one of boxes ----
wdx_add_edit_test(list_picks_test list_picks_test.cpp)

# ---- Edit Mode: the Skin workspace made quick to use (EDIT_MODE_SKIN_UX_PLAN.md) ----
# G-U1 - the editor's one selection rule: what Shift, Ctrl and both do for every
# gesture, and how a gesture over several meshes replaces once.
wdx_add_edit_test(skin_select_test skin_select_test.cpp)
target_include_directories(skin_select_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/editor"
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/common"
                           "${WhiteoutFlakes_SOURCE_DIR}/src")
# G-U2 - asking before destroying: which commands ask, and only when they would
# rewrite weights on points nobody pointed at.
wdx_add_edit_test(skin_ask_test skin_ask_test.cpp)
target_include_directories(skin_ask_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/editor"
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/common"
                           "${WhiteoutFlakes_SOURCE_DIR}/src")
# G-U4 - the bone palette as a tree: its order, the path rows, Used, the filter,
# the folds, and where the arrow keys walk.
wdx_add_edit_test(skin_bone_tree_test skin_bone_tree_test.cpp)
target_include_directories(skin_bone_tree_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/editor"
                           "${WhiteoutFlakes_SOURCE_DIR}/src")
# G-U5 - the Skin wheel's rings: the eight sectors of each in order, what
# refuses and stays up, Bones Here's order, and that every id can be run.
wdx_add_edit_test(skin_wheel_test skin_wheel_test.cpp)
target_include_directories(skin_wheel_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/editor"
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/common"
                           "${WhiteoutFlakes_SOURCE_DIR}/src")
# The Mesh wheel's rings: the eight sectors of each level in order, the
# directions every ring shares, what refuses with nothing selected, and the plane
# and axis arguments no other control reaches.
wdx_add_edit_test(mesh_wheel_test mesh_wheel_test.cpp)
target_include_directories(mesh_wheel_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/editor"
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/common"
                           "${WhiteoutFlakes_SOURCE_DIR}/src")
# SK4, the organic tools - a dab is the command it applies, Connected stops at
# the surface, a stroke of many dabs is one entry that Esc puts back, and an
# envelope drag is one entry with its Apply another.
wdx_add_edit_test(skin_organic_test skin_organic_test.cpp)
# S6, the pose arms - posing writes nothing and saving one is an entry, two
# writers sharing one override vector, a joint bounding the stress test, a clip
# removal remapping a saved pose, and New Part undoing whole.
wdx_add_edit_test(skin_pose_test skin_pose_test.cpp)
# The view half: every Problems kind on a fixture, and the element mapping
# against `toMdx`'s vertex order, geoset by geoset.
wdx_add_edit_test(skin_view_test skin_view_test.cpp)
# G2 — the camera arithmetic the markers, the picker and the gizmo share, and
# G4/G6 — the space formula and the rest pose, the two that decide whether a
# marker lands on the model. Header-only apart from the engine.
# The widget itself for G-R6 (EDIT_MODE_READABILITY_PLAN.md R7): the rings'
# facing predicate, which the draw and the hit test now share.
# G-A4 (EDIT_MODE_READABILITY_PLAN.md A5): the Chain tool's two-bone solve,
# which has no WEM in it and so needs nothing else.
wdx_add_test(ik_solve_test ik_solve_test.cpp)
# EDIT_MODE_TPOSE_PLAN.md T1 — `BPOS` across the WEM converter: the frame's
# layout, the schema entry it becomes, and the whole corpus both ways.
wdx_add_test(bind_pose_test bind_pose_test.cpp)
# EDIT_MODE_TPOSE_PLAN.md T2 — the hinge a joint bends about, measured off the
# clips and read through the ladder.
wdx_add_test(tpose_test tpose_test.cpp)
# T3 — the stored pose: its round trip, an older `NODE` and `MODL`, a removal,
# a re-solve over a correction, and the exporters.
# T6 — the re-bind as one journal entry: undo and redo byte-identical by
# reflection on the whole document.
wdx_add_edit_test(tpose_edits_test tpose_edits_test.cpp)
target_include_directories(tpose_edits_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/editor"
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/common"
                           "${WhiteoutFlakes_SOURCE_DIR}/src"
                           "${WhiteoutFlakes_SOURCE_DIR}/externals/WhiteoutLib/src")
# EDIT_MODE_REPOSING_PLAN.md P2-P6: the pending repose -- one reading of the
# pose, the press that empties it, the gestures, take the change, a clip frame.
wdx_add_edit_test(repose_edits_test repose_edits_test.cpp)
target_include_directories(repose_edits_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/editor"
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/common"
                           "${WhiteoutFlakes_SOURCE_DIR}/src"
                           "${WhiteoutFlakes_SOURCE_DIR}/externals/WhiteoutLib/src")
# G-mesh (EDIT_MODE_REPOSING_PLAN.md P0): the DE footman opened as the viewer
# opens it, posed, and skinned both through the renderer's hierarchy and WEM's
# influences. Reads the install and skips without one.
wdx_add_edit_test(repose_mesh_test repose_mesh_test.cpp)
target_include_directories(repose_mesh_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/editor"
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/common"
                           "${WhiteoutFlakes_SOURCE_DIR}/src"
                           "${WhiteoutFlakes_SOURCE_DIR}/externals/WhiteoutLib/src")
# T4 — `Rebind`: the animations evaluated the way the runtime does, before and
# after, at every key time and every midpoint.
wdx_add_test(rebind_test rebind_test.cpp)
# G4 — the same claim through the RENDERER: the export read back by
# `MdxHierarchy` before and after, a millisecond at a time.
wdx_add_test(tpose_render_test tpose_render_test.cpp)
target_include_directories(tpose_render_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/editor"
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/common"
                           "${WhiteoutFlakes_SOURCE_DIR}/src")
# BO3 — a carrier's bind turn written as keys, read back by `MdxHierarchy`
# a millisecond at a time (EDIT_MODE_BIND_ORIENTATION_PLAN.md).
wdx_add_test(bind_orientation_test bind_orientation_test.cpp)
target_include_directories(bind_orientation_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/editor"
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/common"
                           "${WhiteoutFlakes_SOURCE_DIR}/src")
wdx_add_edit_test(tpose_record_test tpose_record_test.cpp)
target_include_directories(tpose_record_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/editor"
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/common"
                           "${WhiteoutFlakes_SOURCE_DIR}/src"
                           "${WhiteoutFlakes_SOURCE_DIR}/externals/WhiteoutLib/src")
# The canon, measured on the install (EDIT_MODE_TPOSE_REDESIGN_PLAN.md R1): HD
# medians pin `TPoseCanon`, the solve is measured on HD (G-HD) and on the DE
# units against their HD twin (G-twin). Reads the Warcraft III install through
# the shared CASC storage and skips without one.
wdx_add_edit_test(tpose_canon_test tpose_canon_test.cpp)
target_include_directories(tpose_canon_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/editor"
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/common"
                           "${WhiteoutFlakes_SOURCE_DIR}/src")
# The footman's actor bones, for the optimize case, are read through FrostFace.
if(WDX_HAVE_FACE)
    target_link_libraries(tpose_canon_test PRIVATE WhiteoutFlakesFace FrostFace::frostface_lib)
    target_compile_definitions(tpose_canon_test PRIVATE WDX_HAVE_FACE=1)
endif()
# EDIT_MODE_AUTO_IK_PLAN.md A2 — the rig record in WEM: its round trip, an older
# `NODE`, the referencer row, validation and the exporters; `DetectRig` on
# hand-built trees; and on the corpus, through the real converters.
wdx_add_test(rig_record_test rig_record_test.cpp)
target_include_directories(rig_record_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/externals/WhiteoutLib/src")
wdx_add_test(rig_detect_test rig_detect_test.cpp)
wdx_add_edit_test(rig_corpus_test rig_corpus_test.cpp)
target_include_directories(rig_corpus_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/editor"
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/common"
                           "${WhiteoutFlakes_SOURCE_DIR}/src")
wdx_add_test(gizmo_math_test gizmo_math_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/common/imgui_gizmo.cpp")
# The other half of the same widget: a handle's grab through press, drag and
# RELEASE, which needs an ImGui context and so cannot live beside the
# device-free arithmetic above.
wdx_add_test(gizmo_handle_test gizmo_handle_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/common/imgui_gizmo.cpp")
# Edit core: a node is drawn on its bind frame (`NodeFrame`).
wdx_add_edit_test(edit_space_test edit_space_test.cpp)
# R0 — the rest pose answers geoset and layer tracks with their static values
# (EDIT_MODE_MESH_PLAN.md): every scoped track keyed at 0, a PRE2 left playing.
wdx_add_test(mdx_rest_pose_test mdx_rest_pose_test.cpp)
# ---- Edit Mode: the Animations workspace (EDIT_MODE_ANIMATIONS_DESIGN.md §14) ----
# A1 — the host sampler against the renderer's evaluation of the export: every
# interpolation and window case at every millisecond, a rig with every
# don't-inherit flag, and the corpus, whose arm FAILS when there is none.
wdx_add_edit_test(anim_sample_test anim_sample_test.cpp)
# Q16 — what Warcraft III plays at a sequence's edges, read off the 3.0 binary,
# held against the renderer's track arithmetic: its own keys only, the wrap past
# the last, the wrap extrapolated backwards before the first, and the slerp's order.
wdx_add_test(mdx_track_edge_test mdx_track_edge_test.cpp)
# A3 — the MDX round trip, read the way the renderer reads the export: a detach
# that leaves the picture alone, the export's holds, stretch and trim.
wdx_add_edit_test(anim_mdx_roundtrip_test anim_mdx_roundtrip_test.cpp)
# A2 and A4 — keys and the tools: where a key lands and what it brings, and
# that each tool writes one channel and lands the node where the gizmo put it.
wdx_add_edit_test(anim_key_test anim_key_test.cpp)
# What the rig record detects across a game's shipped models, by hand
# against a real install (`[.rig-census]`).
wdx_add_test(rig_census_test rig_census_test.cpp)
# G-M: what StarCraft II's and Heroes' shipped bodies are made of, from the
# storages (EDIT_MODE_PHYSICS_REDESIGN.md §2.1). Hidden: `[.physics-material-census]`.
wdx_add_test(physics_material_census_test physics_material_census_test.cpp)
wdx_add_test(physics_cloth_census_test physics_cloth_census_test.cpp)
# What a shipped .m3 keeps through WEM and back out, over one game's whole
# storage (EDIT_MODE_SC2_PROFILE_PLAN.md S0.1). Hidden: `[.m3-carry]`.
wdx_add_test(m3_carry_census_test m3_carry_census_test.cpp)
# Which shipped models carry each material, particle and ribbon axis the SC2
# render plan changes (SC2_RENDER_PLAN.md Phase 0.2). Hidden: `[.m3-render-census]`.
wdx_add_test(m3_render_census_test m3_render_census_test.cpp)
# G-S3a: a shipped .m3 entered as Edit Mode enters it, saved and exported, is
# the file it was (EDIT_MODE_SC2_PROFILE_PLAN.md S3a); and G-S3e, the pose feed
# on it is the game's playback. Hidden: `[.sc2-entry]`.
wdx_add_edit_test(sc2_entry_test sc2_entry_test.cpp)
# The Workshop's Anim Transfer: the equivalence and the bake, judged by the
# sampler.
wdx_add_edit_test(anim_transfer_test anim_transfer_test.cpp)
# The Workshop's scene tools: the Scene Merger's merge and placement and the
# Scene Rescaler, judged by the sampler and undone to the byte.
wdx_add_edit_test(scene_tools_test scene_tools_test.cpp)
# The Scene Merger's options (EDIT_MODE_SCENE_MERGER_DESIGN.md): the plan, its
# defaults and its visibility grid, and the merge it runs, judged by the
# sampler and the export.
wdx_add_edit_test(merge_plan_test merge_plan_test.cpp)
# The Workshop's Portrait Maker: the client's portrait projection, the camera
# it looks through, and a camera replaced or swapped first, undone to the byte.
wdx_add_edit_test(portrait_test portrait_test.cpp)
# Animations' Auto Animate Camera: a move of the view keyed onto the camera.
wdx_add_edit_test(camera_animate_test camera_animate_test.cpp)
# Profile masks on nodes and meshes: what each profile writes, the export
# map, the derive, the journal entry and the selections; the node trees'
# filter; the PopcornFX and particle emitter 1 gizmos.
wdx_add_edit_test(profile_mask_test profile_mask_test.cpp)
target_link_libraries(profile_mask_test PRIVATE WhiteoutFlakesConvert)
# The Workshop's Track Sets: the sets, their tracks, the clips that play them.
wdx_add_edit_test(track_set_edits_test track_set_edits_test.cpp)
# What a Workshop tool holds of the model, across every renumbering, and its
# own undo in one order with the model's (EDIT_MODE_REFINEMENT_PLAN.md §4).
wdx_add_edit_test(index_follower_test index_follower_test.cpp)
wdx_add_edit_test(tool_history_test tool_history_test.cpp)
# A6 — animations: New, Duplicate, Delete and each field through the journal,
# and the numbering a delete moves.
wdx_add_edit_test(anim_clip_test anim_clip_test.cpp)
# A8 — the live mesh: the pre-commit export's hierarchy with the drag's
# override against the committed export's.
# The mix beside the timeline's clip, and Bake mix as clip
# (WEM_ANIMATION_RUNTIME_PLAN.md §8).
wdx_add_edit_test(mix_test mix_test.cpp)
# The Workshop's Anim Layers: the weight curve, the bars, the layered pose
# against the plays it lays, the bake against the pose, and the strip's
# arithmetic.
wdx_add_edit_test(anim_layers_test anim_layers_test.cpp
                  "${WhiteoutFlakes_SOURCE_DIR}/tools/common/imgui_clip_bars.cpp")
wdx_add_edit_test(anim_live_mesh_test anim_live_mesh_test.cpp)
# C2–C4, C6 — every track of EDIT_MODE_CURVE_EDITOR_DESIGN.md §1.2: the table
# against the export and the import, and every edit on every value type; and,
# hidden ("[.bench]"), §14's drawing cost, which draws the graph widget into an
# ImGui context with no window.
wdx_add_edit_test(anim_track_test anim_track_test.cpp
                  "${WhiteoutFlakes_SOURCE_DIR}/tools/common/imgui_curves.cpp"
                  "${WhiteoutFlakes_SOURCE_DIR}/tools/common/imgui_timeline.cpp")
# A5 — the timeline's arithmetic: imgui_timeline's pure functions, which need
# no ImGui context, and the columns and key selection the viewer builds on them.
wdx_add_edit_test(timeline_math_test timeline_math_test.cpp
                  "${WhiteoutFlakes_SOURCE_DIR}/tools/common/imgui_timeline.cpp")
# C5 — the curve graph's arithmetic: imgui_curves' pure functions, which
# need no ImGui context (EDIT_MODE_CURVE_EDITOR_DESIGN.md §16).
wdx_add_test(curve_math_test curve_math_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/common/imgui_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/common/imgui_timeline.cpp")
target_include_directories(curve_math_test PRIVATE "${WhiteoutFlakes_SOURCE_DIR}/tools/common")
# Recompute Extents: a rig with answers in closed form, the export writing
# them, the journal stepping them to the byte, and the corpus beside what
# Blizzard's tools wrote.
wdx_add_edit_test(extent_edits_test extent_edits_test.cpp)
# The command registry (MCP_SERVER_PLAN.md M1.2): every editor verb a command.
# The commands themselves are in the edit layer; this is the source beside it
# that they call, and the command log (scripts/command-log.py).
set(WDX_COMMAND_SOURCES
    "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/localization.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/catalog_rules.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/command_log.cpp")
# G-S6 runs `clip_sc2` through the registry, which reaches every command.
target_sources(sc2_entry_test PRIVATE ${WDX_COMMAND_SOURCES})
target_link_libraries(sc2_entry_test PRIVATE WhiteoutFlakesConvert)
target_include_directories(sc2_entry_test PRIVATE "${WhiteoutFlakes_SOURCE_DIR}/tools/common")
# SC2_CURVE_LIFT_DESIGN.md B6 runs rig_rebuild_ik through the registry, and
# reads the zergling sample.
target_sources(sc2_rig_rebuild_test PRIVATE ${WDX_COMMAND_SOURCES})
target_link_libraries(sc2_rig_rebuild_test PRIVATE WhiteoutFlakesConvert)
target_compile_definitions(sc2_rig_rebuild_test PRIVATE WDX_SOURCE_DIR="${WhiteoutFlakes_SOURCE_DIR}")
# Each tool's controls as data, the caddy's and the panel's one description
# (EDIT_MODE_MODELLING_UX_DESIGN.md §11).
wdx_add_edit_test(tool_fields_test tool_fields_test.cpp)
# And what one frame of those rows reports, press to release, which needs an
# ImGui context: the release frame names the field it deactivated, so the
# amount it carries has to be the one on screen (UX §3).
wdx_add_edit_test(tool_caddy_test tool_caddy_test.cpp
                  "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/ui/tool_caddy.cpp"
                  "${WhiteoutFlakes_SOURCE_DIR}/tools/common/number_fields.cpp"
                  "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/ui/hotkeys.cpp"
                  "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/ui/text_layout.cpp"
                  "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/text_shaping.cpp"
                  "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/localization.cpp"
                  "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/catalog_rules.cpp"
                  ${WDX_RIBBON_SOURCES})
target_link_libraries(tool_caddy_test PRIVATE wdx_harfbuzz wdx_sheenbidi)
# The command keys: the table, its text in the ini, and where two collide.
# The order a host tries the graphics backends in, and the software renderer
# at its end.
wdx_add_test(backend_order_test backend_order_test.cpp)
target_include_directories(backend_order_test PRIVATE "${WhiteoutFlakes_SOURCE_DIR}/tools/common"
                                                      "${WhiteoutFlakes_SOURCE_DIR}/src")
wdx_add_test(hotkeys_test hotkeys_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/ui/hotkeys.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/localization.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/catalog_rules.cpp")
# The catalogs and packs the Localizer finds, how it layers and checks them
# (LANGUAGE_PACKS_DESIGN.md D1-D7), and the language a first launch opens in.
wdx_add_test(localization_test localization_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/localization.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/catalog_rules.cpp")
target_include_directories(localization_test PRIVATE "${WhiteoutFlakes_SOURCE_DIR}/tools/editor")
target_compile_definitions(localization_test PRIVATE
    WDX_LANG_DIR="${WhiteoutFlakes_SOURCE_DIR}/resources/lang"
    WDX_TEST_LANG_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data/lang")
# Its packs are written in their own scripts.
if(MSVC)
    target_compile_options(localization_test PRIVATE /utf-8)
endif()
# The mouse's setup: where each button's press and release go, and its ini.
wdx_add_test(mouse_setup_test mouse_setup_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/ui/mouse_setup.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/ui/hotkeys.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/localization.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/catalog_rules.cpp")
# What each tool asks for, step by step: the click order the node editor set
# (EDIT_MODE_MODELLING_UX_DESIGN.md §2).
wdx_add_edit_test(mesh_steps_test mesh_steps_test.cpp)
# And what each of Create's steps MEASURES: where a shape is placed, how its
# base is sized from that point and how it grows up from it (UX 7.6).
wdx_add_edit_test(mesh_primitive_test mesh_primitive_test.cpp)
# A mesh may wear no material at all, and is written a blank SD material when
# it does: the one thing an MDX geoset can name that draws plain white.
wdx_add_test(mesh_no_material_test mesh_no_material_test.cpp)
# G26's element pick and selections (EDIT_MODE_MODELLING_PLAN.md MV1): an edge
# across a seam is one edge, a diagonal is never one, a twin point comes with its
# point, a marquee takes a face only whole; the commands, the retention rule, the
# publisher, and the drawn maps against the renderer's edge list. Device-free.
wdx_add_edit_test(element_pick_test element_pick_test.cpp)
wdx_add_edit_test(element_selection_test element_selection_test.cpp)
# G26's journal, settling and commands (MV2): the session's gesture, the
# snapshots and their sharing, and the command layer over the views.
wdx_add_edit_test(element_edits_test element_edits_test.cpp)
# Live geometry (EDIT_MODE_LIVE_GEOMETRY_DESIGN.md §6): which steps keep the
# actor and which rebuild it, and the shape-keeping move's re-shade.
wdx_add_edit_test(live_geometry_test live_geometry_test.cpp)
# The undo list's memory limit: what a step keeps, and which steps go.
wdx_add_edit_test(undo_limit_test undo_limit_test.cpp)
# U8: the UV workspace's commands through the chokepoint, over the element
# levels' views (EDIT_MODE_UV_PLAN.md §13.2). Charts by shape reaches
# xatlas through the converters.
wdx_add_edit_test(uv_edits_test uv_edits_test.cpp)
target_link_libraries(uv_edits_test PRIVATE WhiteoutFlakesConvert)
# The UV tools held to what each one makes, not to its journal entry.
wdx_add_edit_test(uv_tools_test uv_tools_test.cpp)
target_link_libraries(uv_tools_test PRIVATE WhiteoutFlakesConvert)
# R6: EDIT_MODE_UV_REDESIGN.md §13's workflows W1-W17, each driven through the
# commands in its diagram's order and held to the state it ends in.
wdx_add_edit_test(uv_workflow_test uv_workflow_test.cpp)
target_link_libraries(uv_workflow_test PRIVATE WhiteoutFlakesConvert)
# The presets' corpus case reads the Warcraft III install when the loose copy
# is gone (io/file_content_provider.h).
target_include_directories(uv_workflow_test PRIVATE "${WhiteoutFlakes_SOURCE_DIR}/src")
# U8: the UV wheel's rings -- the fixed directions, what each level lacks,
# what refuses with nothing selected (EDIT_MODE_UV_PLAN.md §13.5).
wdx_add_edit_test(uv_wheel_test uv_wheel_test.cpp)
target_include_directories(uv_wheel_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/editor"
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/common"
                           "${WhiteoutFlakes_SOURCE_DIR}/src")
# The Normals wheel's rings (EDIT_MODE_NORMALS_DESIGN.md §12): one ring whatever
# is selected, and each entry dim exactly where its command would refuse.
wdx_add_edit_test(normals_wheel_test normals_wheel_test.cpp)
target_include_directories(normals_wheel_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/editor"
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/common"
                           "${WhiteoutFlakes_SOURCE_DIR}/src")
# The colour themes (Preferences > Themes): each one's colours stay apart for
# the eye it is for, under a simulation of that eye.
wdx_add_test(color_theme_test color_theme_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/ui/color_theme.cpp")
target_include_directories(color_theme_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/editor"
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/common"
                           "${WhiteoutFlakes_SOURCE_DIR}/src")
# The interface's themes, which a colour theme goes with any of: Midnight's
# numbers, Carbon's black, the light one's contrast, and a view's grounds the
# same under Midnight and Light. imgui_theme.cpp also bakes the fonts, hence the embedded Roboto
# header WhiteoutFlakesEmbedded generates.
wdx_add_test(interface_theme_test interface_theme_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/ui/color_theme.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/common/imgui_theme.cpp")
target_include_directories(interface_theme_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/editor"
                           "${WhiteoutFlakes_SOURCE_DIR}/src"
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/common"
                           "${EMBED_OUT_DIR}")
add_dependencies(interface_theme_test WhiteoutFlakesEmbedded)
# The fonts the viewer bakes, on the CPU: every alphabet a language pack can be
# written in, the shipped catalogs drawn as before, and the atlas within
# 8192 x 8192 up to 300 % (LANGUAGE_PACKS_PLAN.md P1). It writes
# font_proof.png beside the tests. Its alphabets are UTF-8 literals, hence
# /utf-8.
wdx_add_test(font_coverage_test font_coverage_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/common/imgui_theme.cpp")
target_include_directories(font_coverage_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/common"
                           "${EMBED_OUT_DIR}")
add_dependencies(font_coverage_test WhiteoutFlakesEmbedded)
target_compile_definitions(font_coverage_test PRIVATE
    WDX_FONTS_DIR="${WhiteoutFlakes_SOURCE_DIR}/resources/fonts"
    WDX_LANG_DIR="${WhiteoutFlakes_SOURCE_DIR}/resources/lang"
    WDX_TEST_OUTPUT_DIR="${CMAKE_BINARY_DIR}/tests")
if(MSVC)
    target_compile_options(font_coverage_test PRIVATE /utf-8)
endif()
# Thai, Devanagari, Arabic and Hebrew shaped into the atlas (LANGUAGE_PACKS_PLAN.md
# P5, P6): the pre-baked set, right-to-left values in drawn order and i18n::Format
# with them, the way back to the text as written, and the atlas size with every
# shaped glyph in it. Its samples are UTF-8 literals, hence /utf-8.
wdx_add_test(text_shaping_test text_shaping_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/text_shaping.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/localization.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/catalog_rules.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/common/imgui_theme.cpp")
target_include_directories(text_shaping_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/editor"
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/common"
                           "${EMBED_OUT_DIR}")
add_dependencies(text_shaping_test WhiteoutFlakesEmbedded)
target_link_libraries(text_shaping_test PRIVATE wdx_harfbuzz wdx_sheenbidi)
target_compile_definitions(text_shaping_test PRIVATE
    WDX_FONTS_DIR="${WhiteoutFlakes_SOURCE_DIR}/resources/fonts"
    WDX_LANG_DIR="${WhiteoutFlakes_SOURCE_DIR}/resources/lang"
    WDX_TEST_LANG_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data/lang")
if(MSVC)
    target_compile_options(text_shaping_test PRIVATE /utf-8)
endif()
# Wrapped right-to-left text broken in the order it is read, its item as big as
# its measure, and English wrapped as ImGui wraps it (LANGUAGE_PACKS_PLAN.md P7).
wdx_add_test(text_layout_test text_layout_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/ui/text_layout.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/text_shaping.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/localization.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/catalog_rules.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/common/imgui_theme.cpp")
target_include_directories(text_layout_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/editor"
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/common"
                           "${EMBED_OUT_DIR}")
add_dependencies(text_layout_test WhiteoutFlakesEmbedded)
target_link_libraries(text_layout_test PRIVATE wdx_harfbuzz wdx_sheenbidi)
target_compile_definitions(text_layout_test PRIVATE
    WDX_FONTS_DIR="${WhiteoutFlakes_SOURCE_DIR}/resources/fonts"
    WDX_LANG_DIR="${WhiteoutFlakes_SOURCE_DIR}/resources/lang"
    WDX_TEST_LANG_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data/lang")
if(MSVC)
    target_compile_options(text_layout_test PRIVATE /utf-8)
endif()
# What can be typed into a number field, and that every host's UI takes its
# numbers through those fields.
wdx_add_test(number_fields_test number_fields_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/common/number_fields.cpp")
target_include_directories(number_fields_test PRIVATE "${WhiteoutFlakes_SOURCE_DIR}/tools/common"
                                                      "${WhiteoutFlakes_SOURCE_DIR}/src")
target_compile_definitions(number_fields_test PRIVATE WDX_TOOLS_DIR="${WhiteoutFlakes_SOURCE_DIR}/tools")
# No value with two or more arguments read through tr(): a right-to-left catalog
# draws them in another order, which only i18n::Format follows (P6).
wdx_add_test(i18n_source_check_test i18n_source_check_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/catalog_rules.cpp")
target_include_directories(i18n_source_check_test PRIVATE "${WhiteoutFlakes_SOURCE_DIR}/tools/editor")
target_compile_definitions(i18n_source_check_test PRIVATE
    WDX_LANG_DIR="${WhiteoutFlakes_SOURCE_DIR}/resources/lang"
    WDX_TOOLS_DIR="${WhiteoutFlakes_SOURCE_DIR}/tools")
# U8: the UV window's pick, device-free (EDIT_MODE_UV_PLAN.md §13.3), and the
# 3D view's over the element casts (EDIT_MODE_UV_REDESIGN_PLAN.md R1).
wdx_add_edit_test(uv_pick_test uv_pick_test.cpp)
# P5: outline ghosts, a mesh's feature edges and their skinned ends
# (EDIT_MODE_ANIMATION_NEXT_PLAN.md).
wdx_add_edit_test(ghost_outline_test ghost_outline_test.cpp)
# The UV window's gizmo without ImGui: which handle a point is on, and what a
# drag from each one means (EDIT_MODE_UV_DESIGN.md §7.1).
wdx_add_test(uv_gizmo_test uv_gizmo_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/ui/uv_gizmo.cpp")
foreach(_edit_test edit_session_test viewport_profile_test node_edit_test node_create_test node_remove_test
                   node_commands_test node_group_test reference_save_test node_copy_test node_clipboard_test key_clipboard_test node_spread_test material_spread_test facefx_edit_test
                   node_link_test node_pick_test node_shapes_test node_emphasis_test bone_display_test shape_handles_test
                   gizmo_math_test gizmo_handle_test
                   edit_space_test material_edits_test texture_sets_test material_preview_test profile_edits_test
                   anim_sample_test anim_mdx_roundtrip_test anim_clip_test anim_key_test anim_transfer_test track_set_edits_test scene_tools_test merge_plan_test portrait_test camera_animate_test profile_mask_test effect_stage_test effect_gizmo_test sc2_effect_fields_test
                   timeline_math_test anim_live_mesh_test mix_test anim_layers_test pose_stage_edits_test ik_goals_test physics_edits_test physics_select_test physics_fit_test physics_list_test physics_create_test physics_forces_test physics_wheel_test physics_modes_test physics_tune_test physics_problems_test physics_cloth_test extent_edits_test anim_track_test
                   mesh_edits_test mesh_pick_test skin_pick_test skin_view_test
                   skin_edits_test skin_pose_test skin_organic_test element_pick_test
                   element_selection_test element_edits_test live_geometry_test undo_limit_test tool_fields_test tool_caddy_test hotkeys_test mouse_setup_test
                   mesh_steps_test mesh_primitive_test model_create_test
                   uv_sets_test uv_transfer_test uv_edits_test uv_tools_test uv_workflow_test uv_pick_test
                   uv_gizmo_test ghost_outline_test sc2_rig_rebuild_test)
    target_include_directories(${_edit_test} PRIVATE
                               "${WhiteoutFlakes_SOURCE_DIR}/tools/editor"
                               "${WhiteoutFlakes_SOURCE_DIR}/tools/common"
                               "${WhiteoutFlakes_SOURCE_DIR}/src")
endforeach()

# The viewer's command line: the option table replayed against what the
# `strcmp` chain it replaced did with 471 argument vectors
# (tests/data/viewer_cli_characterisation.txt), the run-mode precedence and
# the generated help.
wdx_add_test(viewer_cli_options_test viewer_cli_options_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/cli/cli_options.cpp")
target_include_directories(viewer_cli_options_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/editor"
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/common")
target_compile_definitions(viewer_cli_options_test PRIVATE
    WDX_VIEWER_CLI_CHARACTERISATION="${CMAKE_CURRENT_SOURCE_DIR}/data/viewer_cli_characterisation.txt")
# The updater's reading of GitHub: the releases list, which release is newer
# than a build, each channel's offer, and the zip names it writes; then a
# package unpacked and moved over an install, and put back when a move fails.
# No network. `[.package]` unpacks a real one, named by WDX_UPDATE_PACKAGE;
# `[.network]` asks GitHub itself (update_live_test.cpp).
wdx_add_test(update_release_test update_release_test.cpp update_package_test.cpp update_live_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/platform/update_release.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/platform/update_package.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/platform/app_update.cpp")
target_include_directories(update_release_test PRIVATE "${WhiteoutFlakes_SOURCE_DIR}/tools/editor"
                           "${EMBED_OUT_DIR}")
add_dependencies(update_release_test WhiteoutFlakesVersion)
if(WIN32)
    target_link_libraries(update_release_test PRIVATE winhttp bcrypt)
endif()
# Help ▸ What's New: the notes as they ship, and which launch shows them.
wdx_add_test(changelog_test changelog_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/changelog.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/platform/update_release.cpp")
target_include_directories(changelog_test PRIVATE "${WhiteoutFlakes_SOURCE_DIR}/tools/editor")
target_compile_definitions(changelog_test PRIVATE
    WDX_CHANGELOG="${WhiteoutFlakes_SOURCE_DIR}/resources/changelog.md")
# The viewer's scalar setting descriptors against the [Display] keys and value
# spellings the hand-written ini code wrote (tests/data/viewer_settings_display.ini).
wdx_add_test(viewer_setting_descriptors_test viewer_setting_descriptors_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/settings/setting_descriptors.cpp")
target_include_directories(viewer_setting_descriptors_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/editor")
target_compile_definitions(viewer_setting_descriptors_test PRIVATE
    WDX_VIEWER_SETTINGS_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/data/viewer_settings_display.ini")
# Diablo III outfit presets: the d3_outfits.ini round trip, and the visual
# slot names the command line shares with the equip popup.
wdx_add_test(d3_outfit_presets_test d3_outfit_presets_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/features/d3_outfit_presets.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/features/outfit_presets.cpp")
target_include_directories(d3_outfit_presets_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/editor")
# Diablo IV outfit presets: the d4_outfits.ini round trip.
wdx_add_test(d4_outfit_presets_test d4_outfit_presets_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/features/d4_outfit_presets.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/features/outfit_presets.cpp")
target_include_directories(d4_outfit_presets_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/editor")
# The viewer's model-format table: extensions, kinds, games and the Open
# dialog filters this build's WDX_ENABLE_* configuration produces.
wdx_add_test(model_formats_test model_formats_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/documents/model_formats.cpp")
target_include_directories(model_formats_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/editor"
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/common")
# Which textures the M3 and MDX exports write: the paths a written model reads,
# the MDX table pruning, and the same-picture test that lets a Warcraft III
# export name War3 (Mod)'s copy. Hand-built models and pixels, so a G0 test.
wdx_add_test(export_texture_set_test export_texture_set_test.cpp)
target_link_libraries(export_texture_set_test PRIVATE WhiteoutFlakesConvert)
# A Warcraft III texture sequence as a StarCraft II video layer: the Theora
# round trip the export writes and the viewer plays, on made frames.
wdx_add_test(ogv_video_test ogv_video_test.cpp)
target_link_libraries(ogv_video_test PRIVATE WhiteoutFlakesConvert)
# Commit: an export published into a map, a campaign, a mod or an MPQ.
wdx_add_test(archive_commit_test archive_commit_test.cpp)
target_link_libraries(archive_commit_test PRIVATE WhiteoutFlakesConvert)
# The effect-card unwrap the MDX export bakes WoW's two-texture cards into:
# each texel reads its chart's UVs, cells turned or not, the atlas narrowed or
# not. Hand-built cards, so a G0 test.
wdx_add_test(card_atlas_test card_atlas_test.cpp)
target_link_libraries(card_atlas_test PRIVATE WhiteoutFlakesConvert)
# The 3D print's colour evaluator: a Warcraft III stack over its team plate,
# combiner chains, Reforged's team blend, light left out. Hand-built, G0.
wdx_add_test(print_colour_test print_colour_test.cpp)
target_link_libraries(print_colour_test PRIVATE WhiteoutFlakesConvert)
# The 3D print's cut-outs: a keyed card cut at its threshold, a two-sided pair
# cut alike so its solid closes, an even blend solid, a bare picture left out. G0.
wdx_add_test(print_cut_test print_cut_test.cpp)
target_link_libraries(print_cut_test PRIVATE WhiteoutFlakesConvert)
# The 3D print's vertex colours and filaments: the split keeps the solid
# closed, two filaments found, the user's own as given, a no-area face mended. G0.
wdx_add_test(print_paint_test print_paint_test.cpp)
target_link_libraries(print_paint_test PRIVATE WhiteoutFlakesConvert)
# WoW's three-texture particles baked into a sheet PRE2 plays: the cells as the
# client interpolates them, the scroll across the frames, the gains on the
# vertex colour and the crossing's runs on the frames. Hand-built maps, G0.
wdx_add_test(multitex_particle_bake_test multitex_particle_bake_test.cpp)
target_link_libraries(multitex_particle_bake_test PRIVATE WhiteoutFlakesConvert)
# WoW's distortion particles as the map a PopcornFX distortion bends by: its way,
# its size against the client's, its turned variants. Hand-built maps, G0.
wdx_add_test(refraction_particle_bake_test refraction_particle_bake_test.cpp)
target_link_libraries(refraction_particle_bake_test PRIVATE WhiteoutFlakesConvert)
# WoW's ribbons as the picture RIBB plays: the three-texture product, the
# premultiplied blend, a life under a quarter second. Hand-built maps, G0.
wdx_add_test(ribbon_bake_test ribbon_bake_test.cpp)
target_link_libraries(ribbon_bake_test PRIVATE WhiteoutFlakesConvert)
# WoW's effect cards and its blend 7: UVs inside the sheet, light in the alpha;
# and the cards it projects on the ground.
wdx_add_test(effect_card_bake_test effect_card_bake_test.cpp)
target_link_libraries(effect_card_bake_test PRIVATE WhiteoutFlakesConvert)
# A Ragdoll stage naming a rig, built from the document's own bodies and joints
# and baked for a game without physics (WEM_PHYSICS_DESIGN.md §7).
if(TARGET snowball)
    wdx_add_edit_test(pose_stage_physics_test pose_stage_physics_test.cpp)
    target_link_libraries(pose_stage_physics_test PRIVATE WhiteoutFlakesConvert)
    # G-R: a ragdoll from the rig holds together and settles (§9.1).
    wdx_add_edit_test(physics_ragdoll_test physics_ragdoll_test.cpp)
    target_link_libraries(physics_ragdoll_test PRIVATE WhiteoutFlakesConvert)
    # G-R2's golden: today's Ragdoll from rig on the synthetic humanoid.
    target_compile_definitions(physics_ragdoll_test PRIVATE
        WDX_PHYSICS_GOLDENS="${CMAKE_CURRENT_SOURCE_DIR}/data/physics")
    # G-X: WoW and Diablo III physics crossed to StarCraft II and run there.
    wdx_add_test(physics_crossing_test physics_crossing_test.cpp)
    target_link_libraries(physics_crossing_test PRIVATE WhiteoutFlakesConvert)
    target_include_directories(physics_crossing_test PRIVATE ${CMAKE_SOURCE_DIR}/externals/WhiteoutLib/tests)
    # Physics baked into clips (EDIT_MODE_PHYSICS_BAKE_DESIGN.md); G-B0 is hidden.
    wdx_add_edit_test(physics_bake_test physics_bake_test.cpp)
    target_link_libraries(physics_bake_test PRIVATE WhiteoutFlakesConvert)
    # The Fracture's physics on a document (EDIT_MODE_FRACTURE_DESIGN.md §9): G-F4.
    wdx_add_edit_test(fracture_edits_test fracture_edits_test.cpp)
    target_link_libraries(fracture_edits_test PRIVATE WhiteoutFlakesConvert)
    # Workshop > Soft Body on a document (EDIT_MODE_SOFTBODY_DESIGN.md §18): G-S4.
    wdx_add_edit_test(soft_edits_test soft_edits_test.cpp)
    target_link_libraries(soft_edits_test PRIVATE WhiteoutFlakesConvert)
endif()
# G-F3: the Fracture census (EDIT_MODE_FRACTURE_DESIGN.md §17), hidden: FRACTURE_LIST.
wdx_add_test(fracture_census_test fracture_census_test.cpp)
target_link_libraries(fracture_census_test PRIVATE WhiteoutFlakesConvert)
# The Normals census (EDIT_MODE_NORMALS_PLAN.md P17), hidden: 56 shipped models
# read from the install, one path a line from NORMALS_LIST.
wdx_add_test(normals_census_test normals_census_test.cpp)
# G-S6 (EDIT_MODE_SOFTBODY_PLAN.md §8): what a soft body's region is on shipped
# models, read from the installs. Hidden: `[.soft-census]`, its list in
# SOFT_LIST (data/soft_census.txt).
wdx_add_test(soft_census_test soft_census_test.cpp)
target_link_libraries(soft_census_test PRIVATE WhiteoutFlakesConvert)
# WoW particle emitters as PopcornFX effects (M2_CORN_EMITTER_PLAN.md). G5, the
# corpus census, is `[.corpus]`: run by name, skipped without the corpus.
wdx_add_test(m2_corn_census_test m2_corn_census_test.cpp)
target_link_libraries(m2_corn_census_test PRIVATE WhiteoutFlakesConvert)
# G0: the crossing's text, bundles (goldens in data/m2_corn/), refusals and
# lanes. Pure; nothing built.
wdx_add_test(m2_corn_emitters_test m2_corn_emitters_test.cpp)
target_link_libraries(m2_corn_emitters_test PRIVATE WhiteoutFlakesConvert)
target_compile_definitions(m2_corn_emitters_test PRIVATE
    WDX_M2_CORN_GOLDENS="${CMAKE_CURRENT_SOURCE_DIR}/data/m2_corn")
# G1: the `wow` CFX library built with CornSyrup and stepped in our PopcornFX
# runtime (corn_sim), plus the P0 probes (`[.p0]`).
wdx_add_test(wow_cfx_library_test wow_cfx_library_test.cpp corn_sim.cpp)
target_link_libraries(wow_cfx_library_test PRIVATE WhiteoutFlakesConvert)
target_include_directories(wow_cfx_library_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/src/renderer/corn_effects"
                           "${WhiteoutFlakes_SOURCE_DIR}/src/renderer/corn_effects/cornflakes/internal")
# The Diablo III crossing's writer, built with CornSyrup and stepped in our
# PopcornFX runtime (D3_CORN_EXPORT_DESIGN.md §11).
wdx_add_test(d3_corn_export_test d3_corn_export_test.cpp corn_sim.cpp)
target_link_libraries(d3_corn_export_test PRIVATE WhiteoutFlakesConvert)
target_include_directories(d3_corn_export_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/src/renderer/corn_effects"
                           "${WhiteoutFlakes_SOURCE_DIR}/src/renderer/corn_effects/cornflakes/internal")
# The StarCraft II crossing's writer the same way, its library held to the
# viewer's SC2 kernels (SC2_CORN_EXPORT_DESIGN.md §13).
wdx_add_test(sc2_corn_export_test sc2_corn_export_test.cpp sc2_corn_shape_test.cpp sc2_corn_sheet_test.cpp
             sc2_corn_ground_test.cpp sc2_corn_force_test.cpp sc2_corn_pose_test.cpp corn_sim.cpp)
target_link_libraries(sc2_corn_export_test PRIVATE WhiteoutFlakesConvert)
target_include_directories(sc2_corn_export_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/src/renderer/corn_effects"
                           "${WhiteoutFlakes_SOURCE_DIR}/src/renderer/corn_effects/cornflakes/internal")
# StarCraft II's GL* sequences as Warcraft III's global sequences.
wdx_add_test(sc2_loops_test sc2_loops_test.cpp)
target_link_libraries(sc2_loops_test PRIVATE WhiteoutFlakesConvert)
target_include_directories(sc2_loops_test PRIVATE "${WhiteoutFlakes_SOURCE_DIR}/tools/editor")
# A StarCraft II curve written as thinned lines (SC2_CURVE_LIFT_DESIGN.md §3.5).
wdx_add_test(sc2_curve_export_test sc2_curve_export_test.cpp)
target_link_libraries(sc2_curve_export_test PRIVATE WhiteoutFlakesConvert)
target_compile_definitions(sc2_curve_export_test PRIVATE WDX_SOURCE_DIR="${WhiteoutFlakes_SOURCE_DIR}")
# Warcraft III effects as StarCraft II particles (WC3_CORN_TO_SC2_PLAN.md):
# the reader (G0, G1).
wdx_add_test(corn_sc2_read_test corn_sc2_read_test.cpp corn_sim.cpp)
target_link_libraries(corn_sc2_read_test PRIVATE WhiteoutFlakesConvert WhiteoutFlakesRecord)
target_include_directories(corn_sc2_read_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/src/renderer/corn_effects"
                           "${WhiteoutFlakes_SOURCE_DIR}/src/renderer/corn_effects/cornflakes/internal")
# Where the runtime keeps its particles: slots, pages, births.
wdx_add_test(corn_particle_pool_test corn_particle_pool_test.cpp)
target_include_directories(corn_particle_pool_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/src/renderer/corn_effects"
                           "${WhiteoutFlakes_SOURCE_DIR}/src/renderer/corn_effects/cornflakes/internal")
# A frame's effects side by side: the same as one after the other.
wdx_add_test(corn_steps_test corn_steps_test.cpp corn_sim.cpp)
target_link_libraries(corn_steps_test PRIVATE WhiteoutFlakesConvert)
target_compile_definitions(corn_steps_test PRIVATE
    WDX_M2_CORN_GOLDENS="${CMAKE_CURRENT_SOURCE_DIR}/data/m2_corn")
target_include_directories(corn_steps_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/src/renderer/corn_effects"
                           "${WhiteoutFlakes_SOURCE_DIR}/src/renderer/corn_effects/cornflakes/internal")
# A model's effects as rows of one, and as one file (WOW_CORN_EFFECT_REUSE_PLAN.md).
wdx_add_test(corn_effect_pack_test corn_effect_pack_test.cpp corn_sim.cpp)
target_link_libraries(corn_effect_pack_test PRIVATE WhiteoutFlakesConvert)
target_include_directories(corn_effect_pack_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/src/renderer/corn_effects"
                           "${WhiteoutFlakes_SOURCE_DIR}/src/renderer/corn_effects/cornflakes/internal")
# Its recorder: what an effect drew, frame by frame (P0.3).
wdx_add_test(corn_record_test corn_record_test.cpp corn_sim.cpp)
target_link_libraries(corn_record_test PRIVATE WhiteoutFlakesConvert WhiteoutFlakesRecord)
target_include_directories(corn_record_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/src/renderer/corn_effects"
                           "${WhiteoutFlakes_SOURCE_DIR}/src/renderer/corn_effects/cornflakes/internal")
# And the StarCraft II recorder the crossing is checked with (P0.6).
if(WDX_ENABLE_M3)
    wdx_add_test(sc2_record_test sc2_record_test.cpp)
    target_link_libraries(sc2_record_test PRIVATE WhiteoutFlakesRecord)
    # The crossing end to end: the walking skeleton through G3 (P0.7).
    wdx_add_test(corn_sc2_export_test corn_sc2_export_test.cpp corn_sim.cpp)
    target_link_libraries(corn_sc2_export_test PRIVATE WhiteoutFlakesConvert WhiteoutFlakesRecord)
    # G3 to G7 in one file: past MSVC's default section count.
    if(MSVC)
        target_compile_options(corn_sc2_export_test PRIVATE /bigobj)
    endif()
    target_include_directories(corn_sc2_export_test PRIVATE
                               "${WhiteoutFlakes_SOURCE_DIR}/src/renderer/corn_effects"
                               "${WhiteoutFlakes_SOURCE_DIR}/src/renderer/corn_effects/cornflakes/internal")
endif()
# Its material bake against made textures (§7). Headless.
wdx_add_test(d3_corn_sheet_test d3_corn_sheet_test.cpp)
target_link_libraries(d3_corn_sheet_test PRIVATE WhiteoutFlakesConvert)
# G3: WoW emitters through a Reforged MDX export with PopcornFX particles on,
# the effects built beside the model, and read back with CornSyrup's decompile.
wdx_add_test(m2_corn_export_test m2_corn_export_test.cpp corn_sim.cpp)
target_link_libraries(m2_corn_export_test PRIVATE WhiteoutFlakesConvert cornsyrup::cornsyrup)
target_include_directories(m2_corn_export_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/src/renderer/corn_effects"
                           "${WhiteoutFlakes_SOURCE_DIR}/src/renderer/corn_effects/cornflakes/internal")
# Warcraft III attachment names in StarCraft II's vocabulary: the §4.1 table of
# WC3_TO_SC2_COMPLETION_PLAN.md, one pure function.
wdx_add_test(wc3_attachment_names_test wc3_attachment_names_test.cpp)
target_link_libraries(wc3_attachment_names_test PRIVATE WhiteoutFlakesConvert)
# The conversion library itself: the shared texture reads, keys and encodes,
# the mip policies, the WEM hop, and a hand-built model through each exporter
# into a temporary folder. Every public header also compiles on its own: one
# translation unit per header, each including nothing else.
# Save As rides along: `mdx_save.cpp` lives in the viewer's own library because
# its actor half reaches for a template, but the half that writes a document the
# viewer HOLDS takes no service at all — and the version it writes at is what
# separates a Warcraft III file from the model the renderer was handed.
wdx_add_test(viewer_convert_test viewer_convert_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/export/mdx_save.cpp")
target_link_libraries(viewer_convert_test PRIVATE WhiteoutFlakesConvert)
target_include_directories(viewer_convert_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/editor"
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/common")
set(WDX_CONVERT_HEADERS
    archive_commit.h baked_texture.h cfx_program.h cfx_text.h color_math.h corn_bend_map.h corn_effect_build.h corn_lanes.h
    export_common.h export_options.h
    export_text.h export_texture_set.h gltf_export.h interchange_export.h fbx_export.h obj_export.h lod_simplify.h m2_corn_emitters.h
    m2_corn_lanes.h m2_corn_writer.h m3_export.h mdx_export.h multitex_layers.h refraction_particle_bake.h restated_particle_bake.h sc2_corn_build.h sc2_corn_lanes.h
    sc2_corn_gains.h sc2_corn_reads.h sc2_corn_sheet.h sc2_corn_writer.h sc2_loops.h sc2_passes.h
    sc2_pbr_export.h sc2_reforged_look.h
    sc2_corn_surface.h sc2_layer_rest.h sc2_ribbon_writer.h sc2_sheet_layer.h
    texture_codec.h texture_io.h wc3_attachment_names.h wc3_to_sc2_export.h)
if(WDX_ENABLE_M3)
    list(APPEND WDX_CONVERT_HEADERS m3_save.h)
endif()
set(WDX_CONVERT_HEADER_TUS)
foreach(header IN LISTS WDX_CONVERT_HEADERS)
    get_filename_component(stem "${header}" NAME_WE)
    set(tu "${CMAKE_CURRENT_BINARY_DIR}/convert_headers/${stem}_header.cpp")
    file(CONFIGURE OUTPUT "${tu}" CONTENT "#include \"export/${header}\"\n")
    list(APPEND WDX_CONVERT_HEADER_TUS "${tu}")
endforeach()
target_sources(viewer_convert_test PRIVATE ${WDX_CONVERT_HEADER_TUS})
# G29's ladder and simplifier (EDIT_MODE_MODELLING_PLAN.md MX2): the export's
# ladder policy on a hand-built model, meshoptimizer's output held to the
# design's claims on the HD footman's meshes, and a written footman's geosets
# counted per level as the client counts them.
wdx_add_test(lod_ladder_test lod_ladder_test.cpp)
target_link_libraries(lod_ladder_test PRIVATE WhiteoutFlakesConvert)
# G-U5: charting by shape and the occlusion unwrap (EDIT_MODE_UV_PLAN.md §10),
# the xatlas half of the UV workspace, reached through the converters as
# the simplifier is.
wdx_add_test(uv_charts_test uv_charts_test.cpp)
target_link_libraries(uv_charts_test PRIVATE WhiteoutFlakesConvert)
# Only when the format is compiled in — the adapter it exercises does not
# exist otherwise. The test itself skips without a configured WoW install.
if(WDX_ENABLE_M2)
    wdx_add_test(m2_geometry_test m2_geometry_test.cpp)
    # Half pure tables, half corpus sweep — see the file header.
    wdx_add_test(m2_animation_test m2_animation_test.cpp)
    # Corpus only: lazy `.anim` loading has to match the eager parse exactly.
    wdx_add_test(m2_lazy_animation_test m2_lazy_animation_test.cpp)
    # Corpus + a WoW install: every SKPD child against its parent model.
    wdx_add_test(m2_parent_skeleton_test m2_parent_skeleton_test.cpp)
    # Pure tables — no device, no corpus. These are the ones that catch a
    # transcription slip in the shader-selection or material-state rules.
    wdx_add_test(m2_shader_select_test m2_shader_select_test.cpp)
    wdx_add_test(m2_material_test m2_material_test.cpp)
    wdx_add_test(wmo_material_test wmo_material_test.cpp)
    wdx_add_test(wmo_doodad_test wmo_doodad_test.cpp)
    # A WMO through every export an `.m2` takes; skips without a WoW install.
    wdx_add_test(wmo_export_test wmo_export_test.cpp)
    target_link_libraries(wmo_export_test PRIVATE WhiteoutFlakesConvert)
    target_include_directories(wmo_export_test PRIVATE
                               "${WhiteoutFlakes_SOURCE_DIR}/tools/editor"
                               "${WhiteoutFlakes_SOURCE_DIR}/tools/common")
    wdx_add_test(wmo_lights_test wmo_lights_test.cpp)
    wdx_add_test(wmo_liquid_test wmo_liquid_test.cpp)
    # 12.1's detail doodads (MDDL) against goldens recorded from the client's own
    # code under Unicorn; the install supplies the roots and groups.
    wdx_add_test(wmo_detail_doodad_test wmo_detail_doodad_test.cpp)
    target_compile_definitions(wmo_detail_doodad_test PRIVATE
        WDX_WMO_DETAIL_GOLDEN="${CMAKE_CURRENT_SOURCE_DIR}/../tools/wmo_detail_oracle/golden/wmo_detail.json")
    # Bone billboards. Pure: a hand-built model through the real adapter,
    # with every assertion written on the view-space basis the client pins
    # down rather than on our model-space palette.
    wdx_add_test(m2_billboard_test m2_billboard_test.cpp)
    # The 12.1 global and bone flags, each with and without. Pure.
    wdx_add_test(m2_flags_test m2_flags_test.cpp)
    # 12.1's transparent sort keys, comparator and additive regroup. Pure.
    wdx_add_test(m2_sort_test m2_sort_test.cpp)
    # 12.1's bone emitters: the source's table, which model is the source, none. Pure.
    wdx_add_test(m2_bone_emitter_test m2_bone_emitter_test.cpp)
    # 12.1's ground alignment: the frame, the ramp, the normal, AnimationData.
    wdx_add_test(wow_ground_align_test wow_ground_align_test.cpp)
    # 12.1's vegetation phantom (PHYT 2): push, relax, sway, and local + offset.
    wdx_add_test(wow_vegetation_test wow_vegetation_test.cpp)
    # 12.1's model render state (global 0x4): the fold and what reaches draws.
    wdx_add_test(wow_render_state_test wow_render_state_test.cpp)
    # 12.1's skin LOD: the formula, the skins, the tiers, the draw.
    wdx_add_test(m2_lod_test m2_lod_test.cpp)
    # 12.1's depth copy and its soft fades: the copy's depth, p.w, routing, exemption.
    wdx_add_test(wow_soft_edge_test wow_soft_edge_test.cpp)
    # 12.1's M2 box decal: stencil, marks, box, planar map, routing.
    wdx_add_test(m2_decal_test m2_decal_test.cpp)
    # 12.1's zone light: the sun, the key walk, byte lerps; the real tables with an install.
    wdx_add_test(wow_zone_light_test wow_zone_light_test.cpp)
    # 12.1's shadow map: the presets, the CVars' limits, the cascades. Pure.
    wdx_add_test(wow_shadow_test wow_shadow_test.cpp)
    # 12.1's ASSAO: its settings, sizes and cb0 per pass. Pure.
    wdx_add_test(wow_assao_test wow_assao_test.cpp)
    # 12.1's shadow casters: the batch rules, and a real model's lists with an install.
    wdx_add_test(m2_shadow_test m2_shadow_test.cpp)
    # 12.1's own pixel programs, read from the install, as the oracle for ours: both run
    # through the Wc3Shaders interpreter (wow_shader_oracle.py). Needs Python and fxc.
    find_package(Python3 QUIET COMPONENTS Interpreter)
    get_filename_component(_wdx_sdk_bin "${CMAKE_RC_COMPILER}" DIRECTORY)
    find_program(WDX_FXC_EXECUTABLE fxc HINTS "${_wdx_sdk_bin}")
    wdx_add_test(wow_shader_oracle_test wow_shader_oracle_test.cpp)
    # The chunks 12.1's light reads from real models (AFRA, EDGF). Corpus only.
    wdx_add_test(m2_light_chunks_test m2_light_chunks_test.cpp)
    target_compile_definitions(wow_shader_oracle_test PRIVATE
        WDX_ORACLE_PYTHON="${Python3_EXECUTABLE}"
        WDX_ORACLE_FXC="${WDX_FXC_EXECUTABLE}"
        WDX_ORACLE_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
        WDX_ORACLE_SHADER_DIR="${SHADER_OUT_DIR}")
    # WebGPU's view of a depth-stencil texture's depth, which the depth copy samples.
    if(WDX_ENABLE_WEBGPU AND TARGET webgpu)
        wdx_add_test(webgpu_translate_test webgpu_translate_test.cpp)
        target_include_directories(webgpu_translate_test PRIVATE
            ${CMAKE_SOURCE_DIR}/src
            $<TARGET_PROPERTY:webgpu,INTERFACE_INCLUDE_DIRECTORIES>)
    endif()
    wdx_add_test(m2_lighting_test m2_lighting_test.cpp)
    wdx_add_test(wow_character_test wow_character_test.cpp)
    # `.m2` particle emitters. Half pure translation, half a corpus sweep — the
    # sweep is what stops a green render-diff M2 arm from being read as proof
    # that particles work when the corpus might carry none.
    wdx_add_test(m2_particle_test m2_particle_test.cpp)
    # Corpus only: needs the `dbfilesclient/` dump beside the models.
    wdx_add_test(wow_creature_skin_test wow_creature_skin_test.cpp)
    wdx_add_test(wow_item_appearance_test wow_item_appearance_test.cpp)
    # What worn items do to a character: 12.1's rules by hand, the tables with an install.
    wdx_add_test(wow_equipment_test wow_equipment_test.cpp)
    # What it wears written into its own model, for every export.
    wdx_add_test(wow_worn_export_test wow_worn_export_test.cpp)
    # The wardrobe's lists, its outfit words and the game's own outfit text.
    wdx_add_test(wow_wardrobe_test wow_wardrobe_test.cpp
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/features/wow_wardrobe_catalog.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/features/wow_outfit.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/features/wow_rows.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/features/wardrobe_text.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/localization.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/catalog_rules.cpp")
    target_compile_definitions(wow_wardrobe_test PRIVATE
        WDX_LANG_DIR="${WhiteoutFlakes_SOURCE_DIR}/resources/lang")
    target_include_directories(wow_wardrobe_test PRIVATE
        "${WhiteoutFlakes_SOURCE_DIR}/tools/editor"
        "${WhiteoutFlakes_SOURCE_DIR}/tools/common")
    # ParticleColor x particleColorIndex: the skin recolours emitters.
    wdx_add_test(wow_particle_color_test wow_particle_color_test.cpp)
    # Bone wind: modifiers, the zone's wind walk, and the shader's sway.
    wdx_add_test(wow_bone_wind_test wow_bone_wind_test.cpp)
    # `.phys` -> Snowball, end to end. Only exists when physics is compiled in;
    # without it there is no stage to test and the adapter returns nothing.
    if(WDX_ENABLE_PHYSICS)
        wdx_add_test(wow_physics_test wow_physics_test.cpp)
    endif()
endif()
if(WDX_ENABLE_M3)
    wdx_add_test(m3_geometry_test m3_geometry_test.cpp)
    # Half synthetic fixtures (m3_anim_builders.h), half corpus sweep — the
    # sweep is what checks shipped files agree with the animRef encoding the
    # reader indexes typed arrays with.
    wdx_add_test(m3_animation_test m3_animation_test.cpp)
    # Layered blending, asserted as poses through the real Evaluate path.
    wdx_add_test(m3_blend_test m3_blend_test.cpp)
    # Export to M3A: one skeleton's clips keyed for another's, played back
    # attached to it through the same Evaluate.
    wdx_add_test(m3a_export_test m3a_export_test.cpp)
    target_link_libraries(m3a_export_test PRIVATE WhiteoutFlakesConvert)
    # G-A: WEM's Animator blends as that Evaluate does (WEM_ANIMATION_RUNTIME_PLAN §4).
    wdx_add_test(animator_blend_test animator_blend_test.cpp)
    # Skeleton + palettes. Mostly guards the *absence* of a per-vertex decode.
    wdx_add_test(m3_skinning_test m3_skinning_test.cpp)
    # Non-bone channels: hierarchical bone visibility, geoset gating, lights.
    wdx_add_test(m3_billboard_test m3_billboard_test.cpp)
    wdx_add_test(m3_channels_test m3_channels_test.cpp)
    # The `.m3` -> `.m3a` join, which lives in the game's GameData catalog and
    # not in the model. Half synthetic catalog, half measured against a real
    # StarCraft II / Heroes install when one is there.
    wdx_add_test(sc2_model_catalog_test sc2_model_catalog_test.cpp)
    # Discrete keyframe events: the shared crossing arithmetic (previously
    # untested and private to EventEmitterPool) plus the `.m3` SDEV decode.
    wdx_add_test(m3_events_test m3_events_test.cpp)
    # Post-skeleton pose stages: terrain IK and the turret. Device-free —
    # a stage reads a FrameState and plain values, so the real solver runs
    # with no model, no adapter and no GPU.
    wdx_add_test(m3_solver_test m3_solver_test.cpp)
    # PHRB/PHYJ -> Snowball. Only exists when physics is compiled in; without
    # it the adapter appends no physics stage and there is nothing to test.
    if(WDX_ENABLE_PHYSICS)
        wdx_add_test(sc2_physics_test sc2_physics_test.cpp)
        # PHCL -> Snowball's cloth solver, and back into the skinning palette.
        # Unlike the rigid-body test this one reads the built records, so it
        # needs Snowball's headers — `Sc2ClothPiece` carries the cooked
        # `ClothAsset` by value rather than hiding it, because the record *is* the
        # result.
        wdx_add_test(sc2_cloth_test sc2_cloth_test.cpp)
        target_link_libraries(sc2_cloth_test PRIVATE snowball)
        # StarCraft II's physics against the editor's over the installs: the
        # switch rule's parity and a paused stage's return
        # (EDIT_MODE_SC2_PHYSICS_PLAN.md S8a, S8b), and an export's bake against the
        # game. Hidden: `[.sc2-switch-parity]`, `[.sc2-stage-pause]`, `[.sc2-export-bake]`.
        wdx_add_edit_test(sc2_physics_census_test sc2_physics_census_test.cpp)
        target_link_libraries(sc2_physics_census_test PRIVATE snowball WhiteoutFlakesConvert)
        # G-C3: the editor's cloth host against that stage (EDIT_MODE_PHYSICS_CLOTH_DESIGN.md §15).
        wdx_add_test(physics_cloth_sc2_test physics_cloth_sc2_test.cpp)
        target_link_libraries(physics_cloth_sc2_test PRIVATE snowball WhiteoutFlakesConvert)
        # The four modes' gates on shipped models (EDIT_MODE_PHYSICS_MODES_PLAN.md
        # G-M2b, M3, W5, M5, M6). Hidden: `[.physics-bone-fit]`,
        # `[.physics-cloth-shipped]`, `[.physics-whole-model]`,
        # `[.physics-own-bodies]`, `[.physics-worker-cost]`.
        wdx_add_edit_test(physics_modes_census_test physics_modes_census_test.cpp)
        target_link_libraries(physics_modes_census_test PRIVATE snowball WhiteoutFlakesConvert)
    endif()
    # The simple material system's table: batch→MATM→material resolution,
    # the canonical texture set, layer fallbacks, classification. Synthetic
    # models, no device.
    wdx_add_test(m3_surface_table_test m3_surface_table_test.cpp)
    # StarCraft II's tonemap operators and their inverses, and the
    # lightdata.xml reader's layering on a synthetic catalog. No device.
    wdx_add_test(sc2_tonemap_test sc2_tonemap_test.cpp)
    # Its Extreme preset's ambient occlusion, drawn on every backend.
    wdx_add_test(sc2_ssao_test    sc2_ssao_test.cpp)
    # What its shadow maps see, and how soft their edges are. No device.
    wdx_add_test(sc2_shadow_test  sc2_shadow_test.cpp)
    # The depth of field of its model cameras, drawn on every backend.
    wdx_add_test(sc2_dof_test     sc2_dof_test.cpp)
    # The SC2 ribbon module measured against the ORIGINAL: replays the goldens
    # `tools/sc2_ribbon_oracle/` recorded from the real 4.8 client under
    # Unicorn. No emulator or binary needed at test time — that is the point.
    wdx_add_test(sc2_ribbon_oracle_test sc2_ribbon_oracle_test.cpp)
    target_compile_definitions(sc2_ribbon_oracle_test PRIVATE
        WDX_SC2_RIBBON_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../tools/sc2_ribbon_oracle/golden")
    # SC2 ribbon load plumbing: desc conversion rules, the surface table's
    # appended per-RIB_ block, and the HotS corpus registration sweep (which
    # is what catches the emitterShape/ribbonType label swap).
    wdx_add_test(sc2_ribbon_sim_test sc2_ribbon_sim_test.cpp)
    # The ribbon forecast is the live strip, and what the workspace finds on
    # it (EDIT_MODE_SC2_EFFECTS_PLAN.md X8, X8b).
    wdx_add_edit_test(ribbon_forecast_test ribbon_forecast_test.cpp)
    target_compile_definitions(ribbon_forecast_test PRIVATE
        WDX_SC2_RIBBON_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../tools/sc2_ribbon_oracle/golden")
    # The SC2 particle module against the same kind of oracle:
    # `tools/sc2_particle_oracle/` recorded these from the 4.8 client under
    # Unicorn, and this replays them with no emulator at test time.
    wdx_add_test(sc2_particle_oracle_test sc2_particle_oracle_test.cpp)
    target_compile_definitions(sc2_particle_oracle_test PRIVATE
        WDX_SC2_PARTICLE_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../tools/sc2_particle_oracle/golden")
    # SC2 particle load plumbing: the conversion rules, the appended per-PAR_
    # surface block, and the registration sweep over BOTH corpora (which is
    # what catches a PARC copy list read as an emitter list).
    wdx_add_test(sc2_particle_sim_test sc2_particle_sim_test.cpp)
    # Warcraft III -> StarCraft II equivalence (WC3_TO_SC2_COMPLETION_PLAN.md §3):
    # both renderers' kernels on one input, the Warcraft III result restated
    # through the export's basis change. Device-free.
    wdx_add_test(wc3_sc2_equivalence_test wc3_sc2_equivalence_test.cpp)
endif()
if(WDX_ENABLE_D3)
    # Gates D3-G1 (geometry in range) and D3-G2 (the two bind poses, and the
    # divergent-bone COUNT that is the whole of why tTransform4 is the palette).
    # Offline: no CASC, no device.
    wdx_add_test(d3_geometry_test d3_geometry_test.cpp)
    # Rigid-first, global influence indices, and the palette read back off the
    # adapter on a model whose two bind poses actually differ.
    wdx_add_test(d3_skinning_test d3_skinning_test.cpp)
    # Looks, the material-name join, the EMaterialTextureType census the slot
    # mapping is corrected against, and the per-look sub-object visibility bit.
    wdx_add_test(d3_surface_table_test d3_surface_table_test.cpp)
    # A weather's lights: their reach and places; the install's own.
    wdx_add_test(d3_weather_test d3_weather_test.cpp)
    # Gate D3-G4: the signed quaternion decode, WITH the unsigned one failing
    # the same test — otherwise the gate is a formality.
    wdx_add_test(d3_animation_test d3_animation_test.cpp)
    # Gate D3-G5: read/parse counters over a stub provider. The one gate that
    # can prove "nothing is read twice" rather than measure that it got faster.
    wdx_add_test(d3_cache_test d3_cache_test.cpp)
    # `.tex` through the shared dispatcher, on the installed client.
    wdx_add_test(d3_texture_test d3_texture_test.cpp)
    # The pass -> retail program hash, over every shipped pass on the installed client.
    wdx_add_test(d3_program_key_test d3_program_key_test.cpp)
    # Gate D3-G6: a player Appearance ships its whole wardrobe and the file
    # never says which of it draws. Counts what dressing hides, and checks that
    # a model with no wardrobe is left completely alone.
    wdx_add_test(d3_character_test d3_character_test.cpp)
    # Gate D3-G7: equip by in-game name. The GameBalance registry over the
    # corpus snapshot, the item -> look resolver against measured tags, and
    # draw-set parity between item dressing and manual dressing.
    wdx_add_test(d3_item_equip_test d3_item_equip_test.cpp)
    # The wardrobe's catalogue and outfit words over the install
    # (D3_WARDROBE_MODE_DESIGN.md 4).
    wdx_add_test(d3_wardrobe_catalog_test d3_wardrobe_catalog_test.cpp
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/features/d3_wardrobe_catalog.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/features/d3_outfit.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/features/d3_icons.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/features/wardrobe_text.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/features/icon_reader.cpp")
    target_include_directories(d3_wardrobe_catalog_test PRIVATE
        "${WhiteoutFlakes_SOURCE_DIR}/tools/editor"
        "${WhiteoutFlakes_SOURCE_DIR}/tools/common")
    # The rig census the CollisionShape renames are corrected against, plus the
    # physics gates. Registered outside the WDX_ENABLE_PHYSICS guard on purpose:
    # the census reads shipped records and needs no solver, so a build without
    # Snowball still gets to disagree with the decompile.
    wdx_add_test(d3_physics_test d3_physics_test.cpp)
    # Gates D3-P0..P4 of D3_PARTICLE_DESIGN.md: the path evaluator, the
    # nine random distributions, the emitter-shape samplers, the emission
    # accumulator, the five motion models and the orientation pair. The
    # corpus sweeps skip without an extracted D3 corpus; the rest are
    # synthetic and run everywhere.
    wdx_add_test(d3_particle_test d3_particle_test.cpp)
    # The same module measured against the ORIGINAL rather than against its own
    # description: `tools/d3_particle_oracle/` runs the real 2.6.2 Switch binary
    # under Unicorn and records what it computed; this replays those goldens.
    # No emulator and no binary needed to run it — that is the point.
    wdx_add_test(d3_particle_oracle_test d3_particle_oracle_test.cpp)
    target_compile_definitions(d3_particle_oracle_test PRIVATE
        WDX_D3_ORACLE_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../tools/d3_particle_oracle/golden")
    # How a `.prt` reaches an actor: the EffectGroup parser, the census that
    # ranks the three routes, and the resolver's item selection.
    wdx_add_test(d3_effect_test d3_effect_test.cpp)
    # The playback half of the same route: frames to milliseconds, and the pool
    # that fires them. Corpus-backed on purpose — the shortest path to a
    # ClipAttachments call runs through four assets, and faking them would be
    # faking the thing under test.
    wdx_add_test(d3_attachment_test d3_attachment_test.cpp)
    # The rig through Snowball. Only exists when physics is compiled in; without
    # it the adapter appends no stage and there is nothing to step.
    if(WDX_ENABLE_PHYSICS)
        wdx_add_test(d3_physics_sim_test d3_physics_sim_test.cpp)
        # Snowball's headers, because the joint mapping is checked directly
        # rather than through a settled pose: a frame pre-rotated by the wrong
        # quaternion still hangs, still collides and still settles.
        target_link_libraries(d3_physics_sim_test PRIVATE snowball)
        # Cloth. Under the same option and for the same reason as the profile
        # source -- it links no Snowball at all, but it is the simulation the
        # option turns off.
        wdx_add_test(d3_cloth_test d3_cloth_test.cpp)
        # Diablo III's physics exported over the install: the bake for a game
        # with none, the restatement for StarCraft II (D3_PHYSICS_PLAN.md
        # *Export bake*). Hidden: `[.d3-export-bake]`, `[.d3-cloth-parity]`,
        # `[.d3-cloth-rest]`, `[.d3-cloth-seed]`, `[.d3-ragdoll-events]`.
        if(WDX_ENABLE_M3)
            wdx_add_edit_test(d3_physics_export_test d3_physics_export_test.cpp)
            target_link_libraries(d3_physics_export_test PRIVATE snowball WhiteoutFlakesConvert)
            target_include_directories(d3_physics_export_test PRIVATE ${CMAKE_SOURCE_DIR}/externals/WhiteoutLib/tests)
        endif()
    endif()
endif()
if(WDX_ENABLE_D2R)
    # One part, one item and one prop through the adapter, on the installed
    # game: counts, bounds, UVs, tangent signs, the basis and the bitangent.
    wdx_add_test(d2r_geometry_test d2r_geometry_test.cpp)
    # Units put together from their unit files, and what the appearance shows
    # of them; `[.d2r-sweep]` assembles every unit file the install ships.
    wdx_add_test(d2r_unit_adapter_test d2r_unit_adapter_test.cpp)
    # What a unit plays: the bind composition against the stored binds, the
    # clip list from the state machine, crossfades and root motion.
    wdx_add_test(d2r_animation_test d2r_animation_test.cpp)
    # Hair tables: the mips the game builds below a baked table, the layers
    # the viewer uploads, and a shipped hair material reaching its table.
    wdx_add_test(d2r_hair_test d2r_hair_test.cpp)
    # A unit as a Generic WEM document: what is shown, its materials, a clip
    # per sequence, and the poses the adapter plays.
    wdx_add_test(d2r_wem_export_test d2r_wem_export_test.cpp)
    # The wardrobe's catalogue, its rules and its words, over small tables and
    # the install (D2R_WARDROBE_MODE_DESIGN.md 4).
    wdx_add_test(d2r_wardrobe_catalog_test d2r_wardrobe_catalog_test.cpp
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/features/d2r_wardrobe_catalog.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/features/d2r_outfit.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/features/d2r_icon_colours.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/features/d2r_icons.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/features/wardrobe_text.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/features/icon_reader.cpp")
    target_include_directories(d2r_wardrobe_catalog_test PRIVATE
        "${WhiteoutFlakes_SOURCE_DIR}/tools/editor")
    # The game's `.particles` through cornflakes: read, bound and run headless.
    wdx_add_test(d2r_effect_test d2r_effect_test.cpp corn_sim.cpp)
    target_link_libraries(d2r_effect_test PRIVATE WhiteoutFlakesConvert)
    target_include_directories(d2r_effect_test PRIVATE
                               "${WhiteoutFlakes_SOURCE_DIR}/src/renderer/corn_effects"
                               "${WhiteoutFlakes_SOURCE_DIR}/src/renderer/corn_effects/cornflakes/internal")
endif()
if(WDX_ENABLE_M3)
    # StarCraft II's surfaces solved for Reforged's shader, from maps made here.
    wdx_add_test(sc2_reforged_look_test sc2_reforged_look_test.cpp)
    target_link_libraries(sc2_reforged_look_test PRIVATE WhiteoutFlakesConvert)
    target_include_directories(sc2_reforged_look_test PRIVATE
        "${WhiteoutFlakes_SOURCE_DIR}/tools/editor"
        "${WhiteoutFlakes_SOURCE_DIR}/tools/common")
endif()
# Metallic-roughness materials written as Warcraft III's and StarCraft II's.
wdx_add_test(pbr_encode_test pbr_encode_test.cpp)
target_link_libraries(pbr_encode_test PRIVATE WhiteoutFlakesConvert)
target_include_directories(pbr_encode_test PRIVATE
    "${WhiteoutFlakes_SOURCE_DIR}/tools/editor"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/common")
if(WDX_ENABLE_OVERWATCH OR WDX_ENABLE_D4)
    # Heroes and actors of the installed games written as both and read back.
    wdx_add_test(pbr_export_test pbr_export_test.cpp)
    target_link_libraries(pbr_export_test PRIVATE WhiteoutFlakesConvert)
    target_include_directories(pbr_export_test PRIVATE
        "${WhiteoutFlakes_SOURCE_DIR}/tools/editor"
        "${WhiteoutFlakes_SOURCE_DIR}/tools/common")
endif()
if(WDX_ENABLE_OVERWATCH)
    # Storage names, the catalog, what a material asks for, the split by bones,
    # and heroes of the installed game through the adapter and its clips.
    wdx_add_test(ow_model_test ow_model_test.cpp)
    target_compile_definitions(ow_model_test PRIVATE
        WDX_LISTFILE_DIR="${WhiteoutFlakes_SOURCE_DIR}/resources/listfiles")
    # Heroes to WEM and, through it, glTF; the maps restated for both.
    wdx_add_test(ow_wem_export_test ow_wem_export_test.cpp)
    target_link_libraries(ow_wem_export_test PRIVATE WhiteoutFlakesConvert)
    target_include_directories(ow_wem_export_test PRIVATE
        "${WhiteoutFlakes_SOURCE_DIR}/tools/editor"
        "${WhiteoutFlakes_SOURCE_DIR}/tools/common")
    if(WIN32)
        # Every program of the installed game, through the viewer's own drawing
        # of them (OVERWATCH_MATERIAL_PLAN.md M6).
        wdx_add_test(ow_game_program_test ow_game_program_test.cpp)
    endif()
endif()
if(WDX_ENABLE_D4)
    # A monster, a weapon and a prop through the adapter, on the installed
    # game: counts, bounds, UVs, tangent signs, the basis and the bind.
    wdx_add_test(d4_geometry_test d4_geometry_test.cpp)
    # The display transform's table reads and the actor's dye block; no game.
    wdx_add_test(d4_shading_test d4_shading_test.cpp)
    # A weather's lights by the clock; the install's own.
    wdx_add_test(d4_weather_test d4_weather_test.cpp)
    # The particle path runtime's rules; the install's systems run and a
    # `.prt` opened alone.
    wdx_add_test(d4_particle_test d4_particle_test.cpp)
    # The particle runtime against the game's own answers (tools/d4_oracle).
    wdx_add_test(d4_particle_oracle_test d4_particle_oracle_test.cpp)
    target_compile_definitions(d4_particle_oracle_test PRIVATE
        WDX_D4_PARTICLE_GOLDEN="${CMAKE_CURRENT_SOURCE_DIR}/data/d4/particle_golden.json"
        WDX_D4_TIMING_GOLDEN="${CMAKE_CURRENT_SOURCE_DIR}/data/d4/timing_golden.json"
        WDX_D4_UPDATE_GOLDEN="${CMAKE_CURRENT_SOURCE_DIR}/data/d4/update_golden.json"
        WDX_D4_SYSTEM_GOLDEN="${CMAKE_CURRENT_SOURCE_DIR}/data/d4/system_golden.json"
        WDX_D4_SURFACE_GOLDEN="${CMAKE_CURRENT_SOURCE_DIR}/data/d4/surface_golden.json"
        WDX_D4_RECORD_GOLDEN="${CMAKE_CURRENT_SOURCE_DIR}/data/d4/record_golden.json"
        WDX_D4_DECAL_GOLDEN="${CMAKE_CURRENT_SOURCE_DIR}/data/d4/decal_golden.json"
        WDX_D4_TRAIL_GOLDEN="${CMAKE_CURRENT_SOURCE_DIR}/data/d4/trail_golden.json"
        WDX_D4_ROPE_GOLDEN="${CMAKE_CURRENT_SOURCE_DIR}/data/d4/rope_golden.json")
    # What actors play on themselves: the resolver over the install, and the
    # effect player's timing.
    wdx_add_test(d4_effect_test d4_effect_test.cpp)
    # Trails and lights against the game's own answers (tools/d4_oracle).
    wdx_add_test(d4_effect_oracle_test d4_effect_oracle_test.cpp)
    target_compile_definitions(d4_effect_oracle_test PRIVATE
        WDX_D4_EFFECT_GOLDEN="${CMAKE_CURRENT_SOURCE_DIR}/data/d4/effect_golden.json"
        WDX_D4_GROUP_GOLDEN="${CMAKE_CURRENT_SOURCE_DIR}/data/d4/group_golden.json")
    # Where a system stands and how it follows, against the game's own rows
    # (tools/d4_oracle/record_placement.py).
    wdx_add_test(d4_placement_oracle_test d4_placement_oracle_test.cpp)
    target_compile_definitions(d4_placement_oracle_test PRIVATE
        WDX_D4_PLACEMENT_GOLDEN="${CMAKE_CURRENT_SOURCE_DIR}/data/d4/placement_golden.json")
    # Every actor's effects counted by where they land and how they draw
    # (D4_PARTICLE_AUDIT_PLAN.md A0); hidden, `[.d4-fx-census]`.
    wdx_add_test(d4_fx_census_test d4_fx_census_test.cpp)
    # SpeedTree's wind against the game's own rows (tools/d4_oracle).
    wdx_add_test(d4_tree_wind_test d4_tree_wind_test.cpp)
    target_compile_definitions(d4_tree_wind_test PRIVATE
        WDX_D4_WIND_GOLDEN="${CMAKE_CURRENT_SOURCE_DIR}/data/d4/wind_golden.json")
    # Players dressed from their parts, on the installed game.
    wdx_add_test(d4_player_test d4_player_test.cpp)
    # What the wardrobe lists of the installed game, and its icons.
    wdx_add_test(d4_wardrobe_catalog_test d4_wardrobe_catalog_test.cpp
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/features/d4_wardrobe_catalog.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/features/d4_icons.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/features/wardrobe_text.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/features/icon_reader.cpp")
    target_include_directories(d4_wardrobe_catalog_test PRIVATE
        "${WhiteoutFlakes_SOURCE_DIR}/tools/editor")
    # Actors to WEM and, through it, glTF (D4_SUPPORT_PLAN.md P9.3).
    wdx_add_test(d4_wem_export_test d4_wem_export_test.cpp)
    target_link_libraries(d4_wem_export_test PRIVATE WhiteoutFlakesConvert)
    target_include_directories(d4_wem_export_test PRIVATE
        "${WhiteoutFlakes_SOURCE_DIR}/tools/editor"
        "${WhiteoutFlakes_SOURCE_DIR}/tools/common")
    if(WIN32)
        # Programs on their own registers, and the game's frame programs on
        # them (D4_ROUTE_B_PLAN.md P11).
        wdx_add_test(d3d12_native_test d3d12_native_test.cpp)
        target_link_libraries(d3d12_native_test PRIVATE d3dcompiler.lib)
        # Route B's G-buffer on the installed game's actors (P12), and our own
        # programs from prebuilt/'s bundles against it (P18).
        wdx_add_test(d4_game_gbuffer_test d4_game_gbuffer_test.cpp)
        target_compile_definitions(d4_game_gbuffer_test PRIVATE WDX_SOURCE_DIR="${WhiteoutFlakes_SOURCE_DIR}")
        # Its lights over that G-buffer (P13), and our own frame programs
        # against the game's (P21).
        wdx_add_test(d4_game_lights_test d4_game_lights_test.cpp)
        target_link_libraries(d4_game_lights_test PRIVATE d3dcompiler.lib)
        target_compile_definitions(d4_game_lights_test PRIVATE WDX_SOURCE_DIR="${WhiteoutFlakes_SOURCE_DIR}")
        # The game's programs against our own on WARP, per output channel
        # (D4_EXACT_SHADERS_PLAN.md P17). DXC compiles its pass-through vertex
        # programs; the slots are Wc3Shaders' d4_perms/.
        get_filename_component(_wdx_d4_sdk_bin "${CMAKE_RC_COMPILER}" DIRECTORY)
        find_file(WDX_DXCOMPILER_DLL dxcompiler.dll HINTS "${_wdx_d4_sdk_bin}" NO_DEFAULT_PATH)
        if(NOT WDX_DXCOMPILER_DLL)
            set(WDX_DXCOMPILER_DLL "")
        endif()
        wdx_add_test(d4_retail_shaders_test d4_retail_shaders_test.cpp)
        target_link_libraries(d4_retail_shaders_test PRIVATE d3d12.lib dxgi.lib)
        target_compile_definitions(d4_retail_shaders_test PRIVATE
            WDX_DXCOMPILER="${WDX_DXCOMPILER_DLL}"
            WDX_D4_PERMS_DIR="${CMAKE_SOURCE_DIR}/externals/Wc3Shaders/d4_perms")
    endif()
endif()
# The settle helper the SC2 and D3 stages share, against a bare Snowball scene.
if(WDX_ENABLE_PHYSICS AND (WDX_ENABLE_M2 OR WDX_ENABLE_M3 OR WDX_ENABLE_D3 OR WDX_ENABLE_D4))
    wdx_add_test(rig_settle_test rig_settle_test.cpp)
    target_link_libraries(rig_settle_test PRIVATE snowball)
    # What Diablo IV's ragdolls add to Snowball's joints (D4_PHYSICS_PLAN.md §1).
    wdx_add_test(snowball_d4_joints_test snowball_d4_joints_test.cpp)
    target_link_libraries(snowball_d4_joints_test PRIVATE snowball)
    # StarCraft II's force fields on bodies (EDIT_MODE_PHYSICS_REDESIGN.md §25.1).
    wdx_add_test(force_fields_test force_fields_test.cpp)
    target_link_libraries(force_fields_test PRIVATE snowball)
endif()

# The baked-vertex-buffer description check. Compiled unconditionally — it
# #ifdefs its two halves internally, so a build with neither format still
# links and reports honestly rather than vanishing from the suite.
if(WDX_ENABLE_M2 OR WDX_ENABLE_M3)
    wdx_add_test(mesh_buffer_test mesh_buffer_test.cpp)
    # Which way the normals point. mesh_buffer_test pins that they are unit
    # length; this pins the half that a length check cannot see, and measures
    # both formats together so the known-good one calibrates the other.
    wdx_add_test(normal_orientation_test normal_orientation_test.cpp)
endif()

# ---- renderer ----
wdx_add_test(coordinate_system_test coordinate_system_test.cpp)
wdx_add_test(pose_request_test       pose_request_test.cpp)
# The shared playback layer. Its parity case carries a transcription of the
# pre-refactor Actor::Advance — that copy is the point, see the file header.
wdx_add_test(clip_playlist_test     clip_playlist_test.cpp)
# Warcraft III's sequence-switch blend, folded in MdxHierarchy.
wdx_add_test(mdx_transition_test    mdx_transition_test.cpp)
# Kernels shared between format adapters. Values pinned by hand, not captured
# from the copies the extraction replaced.
wdx_add_test(anim_math_test         anim_math_test.cpp)
wdx_add_test(draw_trace_test        draw_trace_test.cpp)
wdx_add_test(render_profile_test    render_profile_test.cpp)
# Debug views: the frame policy, the menus' families and the shaders' CB layout.
wdx_add_test(debug_view_test        debug_view_test.cpp)
wdx_add_test(mesh_overlay_test      mesh_overlay_test.cpp)
# The weight views' slot table (EDIT_MODE_SKIN_PLAN.md SR1).
wdx_add_test(weight_slots_test      weight_slots_test.cpp)
wdx_add_test(live_skin_test         live_skin_test.cpp)
# G17's actor half (EDIT_MODE_MESH_PLAN.md R1): geoset marks repack nothing,
# and a tint override lands by geoset id.
wdx_add_test(geoset_marks_test      geoset_marks_test.cpp)
wdx_add_test(wc3_classify_test      wc3_classify_test.cpp)
# The 3.0.0 BLS permuters against the shader repo's own permutation labels
# (generated/wc3_perm_labels.inc, from tools/gen_wc3_perm_labels.py).
wdx_add_test(bls_permuter_test      bls_permuter_test.cpp)
# Shaders made on first use, once, shared by equal bytes (WEB_VIEWER_LOAD_TIME_PLAN.md L1).
wdx_add_test(bls_shader_cache_test  bls_shader_cache_test.cpp)
target_compile_definitions(bls_shader_cache_test PRIVATE WDX_SOURCE_DIR="${WhiteoutFlakes_SOURCE_DIR}")
# Warcraft III's anti-aliasing and the texture writes under it, on every backend.
wdx_add_test(cmaa_service_test      cmaa_service_test.cpp)
target_compile_definitions(cmaa_service_test PRIVATE WDX_SOURCE_DIR="${WhiteoutFlakes_SOURCE_DIR}")
# A closed scene gives back every asset it held (PERFORMANCE_FIX_DESIGN.md 3).
wdx_add_test(asset_claim_test       asset_claim_test.cpp)
target_include_directories(asset_claim_test PRIVATE "${WhiteoutFlakes_SOURCE_DIR}/src/renderer/corn_effects")
if(WIN32)
    # Buffers sharing graphics memory blocks (PERFORMANCE_FIX_DESIGN.md 7.2).
    wdx_add_test(buffer_blocks_test buffer_blocks_test.cpp)
    target_link_libraries(buffer_blocks_test PRIVATE d3dcompiler.lib)
endif()
# What a scene needs is read side by side and committed in order (PERFORMANCE_FIX_DESIGN.md 7.1).
wdx_add_test(asset_fetch_test       asset_fetch_test.cpp)
target_include_directories(asset_fetch_test PRIVATE "${WhiteoutFlakes_SOURCE_DIR}/src/renderer/corn_effects")
# The 3.0.0 HD lighting inputs: cull radius, cluster records, main light rows.
wdx_add_test(wc3_lighting_frame_test wc3_lighting_frame_test.cpp)
target_include_directories(bls_permuter_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/src/renderer/corn_effects"
                           "${WhiteoutFlakes_SOURCE_DIR}/src/renderer/corn_effects/cornflakes/internal")
wdx_add_test(particle_curve_test    particle_curve_test.cpp)
# The WC3/WoW dialect POD. Pins Wc3()'s defaults, which are the MDX contract
# every "this did not move WC3" claim rests on.
wdx_add_test(particle_dialect_test  particle_dialect_test.cpp)
wdx_add_test(particle_shape_test    particle_shape_test.cpp)
wdx_add_test(particle_sim_test      particle_sim_test.cpp)
# Trail emitters (M2 RPID) and the random-spacing defect they rest on. No
# reference image of this feature exists, so the arithmetic is the contract.
wdx_add_test(particle_trail_test    particle_trail_test.cpp)
# Refraction emitters (M2 Refraction): the two scrolling texture layers and the
# routing that keeps a distortion mask out of the scene's colour.
wdx_add_test(particle_refraction_test particle_refraction_test.cpp)
# Multi-texture emitters (M2 MultiTexture): the same UV state as refraction,
# but the draw stays in the sorted transparent queue.
wdx_add_test(particle_multitex_test particle_multitex_test.cpp)
wdx_add_test(particle_trace_test    particle_trace_test.cpp)
wdx_add_test(ribbon_sim_test        ribbon_sim_test.cpp)

# Every engine shader translates for Metal. Only a macOS build compiles the
# metallib, so otherwise a shader Slang cannot emit for Metal breaks macOS alone.
# One test per source file, so `ctest -j` spreads the slangc runs.
if(SLANGC)
    set(_metal_sources "")
    foreach(entry IN LISTS SHADER_ENTRIES)
        string(REPLACE "|" ";" parts "${entry}")
        list(GET parts 0 src)
        list(APPEND _metal_sources ${src})
    endforeach()
    list(REMOVE_DUPLICATES _metal_sources)
    string(REPLACE ";" "," _metal_flags "${SLANG_COMMON_FLAGS}")
    foreach(src IN LISTS _metal_sources)
        set(_metal_entries "")
        foreach(entry IN LISTS SHADER_ENTRIES)
            string(FIND "${entry}" "${src}|" at)
            if(at EQUAL 0)
                list(APPEND _metal_entries "${entry}")
            endif()
        endforeach()
        string(REPLACE ";" "," _metal_entries "${_metal_entries}")
        get_filename_component(name ${src} NAME_WE)
        add_test(NAME shader_metal_test.${name}
                 COMMAND "${CMAKE_COMMAND}" "-DSLANGC=${SLANGC}"
                         "-DSHADER_DIR=${SHADER_SRC_DIR}"
                         "-DWC3_DIR=${WhiteoutFlakes_SOURCE_DIR}/externals/Wc3Shaders/wc3_shaders"
                         "-DOW_DIR=${OW_SHADER_DIR}"
                         "-DFLAGS=${_metal_flags}" "-DENTRIES=${_metal_entries}"
                         "-DOUT_DIR=${CMAKE_CURRENT_BINARY_DIR}/shader_metal"
                         -P "${CMAKE_CURRENT_SOURCE_DIR}/shader_metal_translate.cmake")
    endforeach()
endif()

# EDIT_MODE_RETOPOLOGY_DESIGN.md R4/R7: the retopology with libSatsuma, and the
# corpus sweep (`[.retopocorpus]`) the design's numbers come from.
wdx_add_test(retopo_test retopo_test.cpp)
target_link_libraries(retopo_test PRIVATE WhiteoutFlakesConvert)

# MCP_SERVER_PLAN.md G-M5: a picture brought in as a game texture reads back.
wdx_add_test(texture_import_test texture_import_test.cpp)
target_link_libraries(texture_import_test PRIVATE WhiteoutFlakesConvert)

# ---- The MCP server (MCP_SERVER_PLAN.md G-M0) ----
# The protocol core is device- and transport-free, so these compile its few
# files directly, as the edit gates compile theirs.
if(WDX_ENABLE_MCP)
    set(WDX_MCP_CORE_SOURCES
        "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/mcp/json_rpc.cpp"
        "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/mcp/mcp_server.cpp"
        "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/mcp/schema_check.cpp")
    # The curated tools' metadata, which holds no app code; M1's routers read
    # the command registry, which needs the edit layer.
    set(WDX_MCP_TOOL_DEF_SOURCES
        "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/mcp/tool_defs.cpp"
        "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/mcp/tool_defs_edit.cpp"
        ${WDX_COMMAND_SOURCES})
    wdx_add_test(mcp_protocol_test mcp_protocol_test.cpp ${WDX_MCP_CORE_SOURCES})
    # Phase 3: any record as JSON and back, and record_get / record_set.
    wdx_add_edit_test(reflect_json_test reflect_json_test.cpp)
    wdx_add_edit_test(record_commands_test record_commands_test.cpp ${WDX_MCP_CORE_SOURCES} ${WDX_MCP_TOOL_DEF_SOURCES}
                      "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/mcp/command_batch.cpp")
    # Phase 4: the Physics workspace's verbs as commands, each one undo step.
    wdx_add_edit_test(physics_commands_test physics_commands_test.cpp ${WDX_MCP_CORE_SOURCES} ${WDX_MCP_TOOL_DEF_SOURCES}
                      "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/mcp/command_batch.cpp")
    # Workshop > Soft Body as commands (EDIT_MODE_SOFTBODY_DESIGN.md §17), each one undo step.
    wdx_add_edit_test(soft_commands_test soft_commands_test.cpp ${WDX_MCP_CORE_SOURCES} ${WDX_MCP_TOOL_DEF_SOURCES}
                      "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/mcp/command_batch.cpp")
    wdx_add_edit_test(mcp_schema_test mcp_schema_test.cpp ${WDX_MCP_CORE_SOURCES} ${WDX_MCP_TOOL_DEF_SOURCES})
    # Every command's name, hints and schema as a file (scripts/schema-diff.py).
    add_executable(command_schema_dump command_schema_dump.cpp ${WDX_COMMAND_SOURCES})
    add_dependencies(command_schema_dump wdx_test_runtime)
    set_target_properties(command_schema_dump PROPERTIES
        CXX_STANDARD 20
        CXX_STANDARD_REQUIRED ON
        RUNTIME_OUTPUT_DIRECTORY         "${CMAKE_BINARY_DIR}/tests"
        RUNTIME_OUTPUT_DIRECTORY_DEBUG   "${CMAKE_BINARY_DIR}/tests"
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/tests")
    target_compile_definitions(command_schema_dump PRIVATE WDX_TEST_NAME="command_schema_dump")
    target_link_libraries(command_schema_dump PRIVATE WhiteoutFlakesLib WhiteoutFlakesEditCore
                          WhiteoutFlakesConvert)
    target_include_directories(command_schema_dump PRIVATE
                               "${WhiteoutFlakes_SOURCE_DIR}/tools/editor"
                               "${WhiteoutFlakes_SOURCE_DIR}/tools/common"
                               "${WhiteoutFlakes_SOURCE_DIR}/src")
    if(MSVC)
        target_compile_options(command_schema_dump PRIVATE /W3 /EHsc /wd4100 /wd4127 /wd4244 /wd4267)
    endif()
    # Phase 5: the other workspaces' verbs as commands, each one undo step, and
    # every edit verb reachable or exempt with a reason.
    wdx_add_edit_test(track_commands_test track_commands_test.cpp ${WDX_MCP_CORE_SOURCES} ${WDX_MCP_TOOL_DEF_SOURCES}
                      "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/mcp/command_batch.cpp")
    wdx_add_edit_test(workspace_commands_test workspace_commands_test.cpp ${WDX_MCP_CORE_SOURCES}
                      ${WDX_MCP_TOOL_DEF_SOURCES} "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/mcp/command_batch.cpp")
    wdx_add_test(command_coverage_test command_coverage_test.cpp)
    # Phase 7: the journal read, what each step touched, and a scoped restore.
    wdx_add_edit_test(journal_summary_test journal_summary_test.cpp ${WDX_MCP_CORE_SOURCES} ${WDX_MCP_TOOL_DEF_SOURCES}
                      "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/mcp/command_batch.cpp")
    wdx_add_edit_test(checkpoint_restore_test checkpoint_restore_test.cpp ${WDX_MCP_CORE_SOURCES}
                      ${WDX_MCP_TOOL_DEF_SOURCES} "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/mcp/command_batch.cpp")
    target_compile_definitions(command_coverage_test PRIVATE WDX_SOURCE_DIR="${WhiteoutFlakes_SOURCE_DIR}")
    # Phase 6: script_run's runtime (MCP_SERVER_PLAN.md N8): the sandbox, the
    # limits, the undo step, the conversions, and no destructor jumped over.
    if(TARGET wdx_lua)
        wdx_add_edit_test(lua_script_test lua_script_test.cpp ${WDX_MCP_CORE_SOURCES} ${WDX_MCP_TOOL_DEF_SOURCES}
                          "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/mcp/command_batch.cpp"
                          "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/mcp/lua_runner.cpp")
        target_link_libraries(lua_script_test PRIVATE wdx_lua WhiteoutFlakesConvert)
        target_compile_definitions(lua_script_test PRIVATE
            WDX_MCP_LUA_DIR="${WhiteoutFlakes_SOURCE_DIR}/resources/mcp/lua")
        target_include_directories(lua_script_test PRIVATE
                                   "${WhiteoutFlakes_SOURCE_DIR}/tools/editor"
                                   "${WhiteoutFlakes_SOURCE_DIR}/tools/common"
                                   "${WhiteoutFlakes_SOURCE_DIR}/src")
    endif()
    # G-M1: the registry's calls, each one Undo, and edit_batch, headless.
    wdx_add_edit_test(command_registry_test command_registry_test.cpp ${WDX_MCP_CORE_SOURCES} ${WDX_MCP_TOOL_DEF_SOURCES}
                      "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/mcp/command_batch.cpp")
    # G-M2: selection by query, every mesh_op one Undo, refusals in English,
    # stale ids refused, and meshes from arrays, headless.
    wdx_add_edit_test(mesh_commands_test mesh_commands_test.cpp ${WDX_MCP_CORE_SOURCES} ${WDX_MCP_TOOL_DEF_SOURCES}
                      "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/mcp/command_batch.cpp")
    # The Mesh workspace audit (EDIT_MODE_MESH_AUDIT_PLAN.md): the edit layer's
    # suspects, one test each, a confirmed one [!shouldfail] until its fix.
    foreach(_audit_test mesh_audit_edit_test mesh_audit_document_test)
        wdx_add_edit_test(${_audit_test} ${_audit_test}.cpp ${WDX_MCP_CORE_SOURCES} ${WDX_MCP_TOOL_DEF_SOURCES}
                          "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/mcp/command_batch.cpp")
        target_compile_definitions(${_audit_test} PRIVATE
            WDX_LANG_DIR="${WhiteoutFlakes_SOURCE_DIR}/resources/lang")
    endforeach()
    # The Normals workspace's commands (EDIT_MODE_NORMALS_PLAN.md N3-N5): each
    # level's Hard and Soft, Auto smooth, the first write in the entry, a border
    # between two meshes, the normals set by hand, tangents and Check.
    wdx_add_edit_test(normal_edits_test normal_edits_test.cpp ${WDX_MCP_CORE_SOURCES} ${WDX_MCP_TOOL_DEF_SOURCES}
                      "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/mcp/command_batch.cpp")
    target_compile_definitions(normal_edits_test PRIVATE
        WDX_LANG_DIR="${WhiteoutFlakes_SOURCE_DIR}/resources/lang")
    # The Effects workspace's commands (EDIT_MODE_EFFECTS_PLAN.md §1.1 item 15).
    wdx_add_edit_test(effect_commands_test effect_commands_test.cpp ${WDX_MCP_CORE_SOURCES} ${WDX_MCP_TOOL_DEF_SOURCES}
                      "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/mcp/command_batch.cpp")
    # G6: a drag is one entry and Esc puts it back; a keyed one moves the
    # whole track, detaches no clip, and undoes byte for byte.
    wdx_add_edit_test(effect_edits_test effect_edits_test.cpp ${WDX_MCP_CORE_SOURCES} ${WDX_MCP_TOOL_DEF_SOURCES})
    # G-M3: rig templates read back as meant, IK and the T-pose from them.
    wdx_add_edit_test(rig_template_test rig_template_test.cpp ${WDX_MCP_CORE_SOURCES} ${WDX_MCP_TOOL_DEF_SOURCES}
                      "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/mcp/command_batch.cpp")
    # G-M3: heat through the job's steps, injected skin problems found.
    wdx_add_edit_test(skin_commands_test skin_commands_test.cpp ${WDX_MCP_CORE_SOURCES} ${WDX_MCP_TOOL_DEF_SOURCES}
                      "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/mcp/command_batch.cpp")
    # G-M4: pose_key, ik_reach and the cycle helpers.
    wdx_add_edit_test(pose_tools_test pose_tools_test.cpp ${WDX_MCP_CORE_SOURCES} ${WDX_MCP_TOOL_DEF_SOURCES}
                      "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/mcp/command_batch.cpp")
    target_compile_definitions(mesh_commands_test PRIVATE
        WDX_LANG_DIR="${WhiteoutFlakes_SOURCE_DIR}/resources/lang")
    target_compile_definitions(mcp_schema_test PRIVATE
        WDX_MCP_INSTRUCTIONS="${WhiteoutFlakes_SOURCE_DIR}/resources/mcp/instructions.md"
        WDX_MCP_HOST_SOURCE="${WhiteoutFlakes_SOURCE_DIR}/tools/editor/mcp/mcp_host.cpp")
    wdx_add_test(mcp_guard_test mcp_guard_test.cpp ${WDX_MCP_CORE_SOURCES}
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/editor/mcp/http_guard.cpp")
    # The commands reach Quick unwrap's charts through the converters, as
    # uv_edits_test does.
    foreach(_mcp_test mcp_schema_test command_registry_test mesh_commands_test normal_edits_test rig_template_test mesh_audit_edit_test mesh_audit_document_test
                      skin_commands_test
                      pose_tools_test effect_commands_test effect_edits_test reflect_json_test record_commands_test
                      physics_commands_test track_commands_test workspace_commands_test journal_summary_test
                      checkpoint_restore_test soft_commands_test)
        target_link_libraries(${_mcp_test} PRIVATE WhiteoutFlakesConvert)
    endforeach()
    foreach(_mcp_test mcp_protocol_test mcp_schema_test mcp_guard_test command_registry_test mesh_commands_test mesh_audit_edit_test mesh_audit_document_test
                      normal_edits_test
                      rig_template_test skin_commands_test pose_tools_test effect_commands_test effect_edits_test
                      reflect_json_test record_commands_test physics_commands_test track_commands_test
                      workspace_commands_test journal_summary_test checkpoint_restore_test soft_commands_test)
        target_include_directories(${_mcp_test} PRIVATE
                                   "${WhiteoutFlakes_SOURCE_DIR}/tools/editor"
                                   "${WhiteoutFlakes_SOURCE_DIR}/tools/common"
                                   "${WhiteoutFlakes_SOURCE_DIR}/src")
    endforeach()
endif()

# How far the viewer's hub headers reach (COMPILE_TIME_PLAN.md): a header that
# grows back past scripts/include-budget.txt fails here. Reads sources only.
find_package(Python3 QUIET COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    add_test(NAME include_budget
             COMMAND "${Python3_EXECUTABLE}" "${WhiteoutFlakes_SOURCE_DIR}/scripts/include-graph.py" check
             WORKING_DIRECTORY "${WhiteoutFlakes_SOURCE_DIR}")
    # The production files and functions against their ceilings, and the
    # census counts (MAINTAINABILITY_REDESIGN_PLAN.md §3.1): fails only under a
    # prefix scripts/code-budget.txt enforces, and on an #include spelt in
    # another case than its file. Reads sources only.
    add_test(NAME code_budget
             COMMAND "${Python3_EXECUTABLE}" "${WhiteoutFlakes_SOURCE_DIR}/scripts/code-budget.py" check
             WORKING_DIRECTORY "${WhiteoutFlakes_SOURCE_DIR}")
    # The corn fitter stays a pipeline of small stages (CORN_FIT_REDESIGN.md
    # §5.3): a file or a function of it past its ceiling fails here.
    add_test(NAME corn_fit_budget
             COMMAND "${Python3_EXECUTABLE}" "${WhiteoutFlakes_SOURCE_DIR}/scripts/corn-fit-budget.py" check
             WORKING_DIRECTORY "${WhiteoutFlakes_SOURCE_DIR}")
    # The guide's pages against their sources (GUIDE_DESIGN.md §6): a page
    # edited by hand, or a label or default key the guide names that changed
    # since `scripts/guide.py build`, fails here. Reads sources only.
    add_test(NAME guide_check
             COMMAND "${Python3_EXECUTABLE}" "${WhiteoutFlakes_SOURCE_DIR}/scripts/guide.py" check
             WORKING_DIRECTORY "${WhiteoutFlakes_SOURCE_DIR}")
    # Overwatch's prebuilt shaders and their tables are of the sources in
    # externals/Wc3Shaders (scripts/gen-ow-slots.py). Compiles nothing.
    add_test(NAME ow_slots_check
             COMMAND "${Python3_EXECUTABLE}" "${WhiteoutFlakes_SOURCE_DIR}/scripts/gen-ow-slots.py" --check
             WORKING_DIRECTORY "${WhiteoutFlakes_SOURCE_DIR}")
    # The viewer's shot table (harness/shots/shot_table.h): a name it does not
    # list is no shot, so every panel the guide's pictures name must be listed,
    # and no id twice. Prints the table; opens no window.
    if(TARGET WhiteoutFlakesStandalone)
        add_test(NAME shot_table
                 COMMAND "${Python3_EXECUTABLE}" "${WhiteoutFlakes_SOURCE_DIR}/scripts/shot-digest.py" table
                         "$<TARGET_FILE:WhiteoutFlakesStandalone>"
                 WORKING_DIRECTORY "${WhiteoutFlakes_SOURCE_DIR}")
        # It starts on Windows 7, and without a Vulkan driver or Direct3D 12:
        # all of it in the releases' build, and in any other all but what the
        # compiler brings. No release has WebGPU, whose DLL is not checked.
        if(MSVC AND NOT WDX_ENABLE_WEBGPU)
            set(_wdx_released "$<AND:$<BOOL:${WDX_TARGET_WINDOWS7}>,$<NOT:$<CONFIG:Debug>>>")
            add_test(NAME required_dlls
                     COMMAND "${Python3_EXECUTABLE}" "${WhiteoutFlakes_SOURCE_DIR}/scripts/required-dlls.py"
                             "$<TARGET_FILE:WhiteoutFlakesStandalone>"
                             "$<IF:${_wdx_released},--windows7,--windows7-any-toolset>")
        endif()
    endif()
endif()

# `cmake --build build --target wdx_tests` builds every test binary;
# `--target check` builds them and runs the suite through CTest.
get_property(_wdx_test_targets GLOBAL PROPERTY WDX_TEST_TARGETS)
add_custom_target(wdx_tests DEPENDS ${_wdx_test_targets})

add_custom_target(check
    COMMAND "${CMAKE_CTEST_COMMAND}" --output-on-failure --build-config $<CONFIG>
    DEPENDS wdx_tests
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
    COMMENT "Running the WhiteoutFlakes unit tests"
    USES_TERMINAL
)

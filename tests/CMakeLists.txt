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
function(wdx_add_test TARGET)
    add_executable(${TARGET} ${ARGN})
    set_target_properties(${TARGET} PROPERTIES
        CXX_STANDARD          20
        CXX_STANDARD_REQUIRED ON
        RUNTIME_OUTPUT_DIRECTORY         "${CMAKE_BINARY_DIR}/tests"
        RUNTIME_OUTPUT_DIRECTORY_DEBUG   "${CMAKE_BINARY_DIR}/tests"
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/tests"
    )
    target_link_libraries(${TARGET} PRIVATE WhiteoutFlakesLib Catch2::Catch2WithMain)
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

# ---- io ----
wdx_add_test(slk_test           slk_test.cpp)
wdx_add_test(path_utils_test    path_utils_test.cpp)
wdx_add_test(texture_usage_test texture_usage_test.cpp)
# The sphere-map -> cubemap projection StarCraft II's Spherical envio
# mappings are decoded through. Device-free, so it is unconditional.
wdx_add_test(env_cube_test     env_cube_test.cpp)
# The camera's view volume as culling planes. Device-free.
wdx_add_test(view_frustum_test view_frustum_test.cpp)
# The orbit camera's fly and look moves (the viewer's right-button fly).
wdx_add_test(camera_fly_test camera_fly_test.cpp)
wdx_add_test(content_ref_test   content_ref_test.cpp)
# WEM save/load: the profile table, the option list, and the identity gate
# reaching an adapter. Every fixture is built in memory, so it needs no install
# and no GPU. See WEM_INTEGRATION_DESIGN.md §6.
wdx_add_test(wem_integration_test wem_integration_test.cpp)
# The FaceFX actor reader, and that the optimize pass keeps what an actor
# binds. The fixtures are archives built in memory; the corpus cases need the
# .mdx corpus, and one of them a Warcraft III install.
wdx_add_test(facefx_actor_test facefx_actor_test.cpp)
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
wdx_add_test(progress_test progress_test.cpp)
# The layer under it: path spelling, each game's archive rules, and what the
# builder assembles. Opens no storage, so it needs no install at all.
wdx_add_test(game_storage_test game_storage_test.cpp)
wdx_add_test(storage_browser_test storage_browser_test.cpp)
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
wdx_add_test(settings_ini_test settings_ini_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/settings_io.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/storage_explorer_ini.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_defaults.cpp")
target_include_directories(settings_ini_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer"
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/common"
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/model_explorer"
                           "${WhiteoutFlakes_SOURCE_DIR}/src")
# The animation-export recipe: the schedule arithmetic (clip boundaries,
# fill-to-duration, drift compensation, loop closure), the name templates and
# the ini round trip. Same precedent as settings_ini_test above — both viewer
# TUs link nothing, so this is a G0 test with no device and no corpus.
# settings_io.cpp comes along for SettingsIniPath(), which export_ini.cpp uses.
wdx_add_test(export_recipe_test export_recipe_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/capture/export_recipe.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/capture/export_ini.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/settings_io.cpp")
target_include_directories(export_recipe_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer"
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/common")
# The 11 UI catalogs against AGENTS.md's i18n rules: one key set, UTF-8 with
# no BOM, and per key the printf conversions and ImGui ids English has.
wdx_add_test(lang_parity_test lang_parity_test.cpp)
target_compile_definitions(lang_parity_test PRIVATE
    WDX_LANG_DIR="${WhiteoutFlakes_SOURCE_DIR}/resources/lang")
# ---- Edit Mode (EDIT_MODE_DESIGN.md §15) ----
# Four device-free gates over the editor's own arithmetic. They compile the
# viewer TUs directly, for the same reason settings_ini_test does: those files
# belong to the viewer executable, not to WhiteoutFlakesLib. None of them needs a
# device, a window or an ImGui context.
#
# G0 — the scope gate and the edit buffer.
wdx_add_test(edit_session_test edit_session_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_scope.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_session.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/handle_table.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_step.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_sets.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_edit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/tpose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/repose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/rig_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/geometry_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/profile_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_view.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/extent_edits.cpp")
# A PopcornFX emitter's animation-visibility guide, as the Nodes form edits it.
wdx_add_test(corn_guide_test corn_guide_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/corn_guide.cpp")
target_include_directories(corn_guide_test PRIVATE "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer")
# G1 — the edit kernel: the pose delta and the pivot re-derive. The important one.
wdx_add_test(node_edit_test node_edit_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp")
# G8 — creation and the property edits, and the journal stepping through three
# kinds of entry in both directions; and Create's types, their working defaults
# and what each click measures (§11.9).
wdx_add_test(node_create_test node_create_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_session.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/handle_table.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_step.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_sets.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_edit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/tpose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/repose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/rig_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/geometry_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/profile_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_scope.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_view.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_create.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/extent_edits.cpp")
# File ▸ New: that a model made from nothing is one §1.1's predicate OPENS —
# in every profile the prompt offers, and nowhere else (EDIT_MODE_DESIGN.md §1.3).
wdx_add_test(model_create_test model_create_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/model_create.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_create.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/profile_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_scope.cpp")
# G9 — removal: the one edit that renumbers the tree, and every referencer
# (skin, sections, channels, clip events) that has to follow it.
wdx_add_test(node_remove_test node_remove_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_session.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/handle_table.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_step.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_sets.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_edit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/tpose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/repose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/rig_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/geometry_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/profile_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_scope.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_view.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/extent_edits.cpp")
# G10 — Link and Unlink: a new parent that keeps every node where it was, and
# the reorder (with every referencer) a link under a later node needs.
wdx_add_test(node_link_test node_link_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_session.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/handle_table.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_step.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_sets.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_edit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/tpose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/repose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/rig_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/geometry_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/profile_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_scope.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_view.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/extent_edits.cpp")
# G-R1 — the emphasis chokepoint (EDIT_MODE_READABILITY_DESIGN.md §4): which
# nodes are focused, which are beside them and which are the rest of the rig.
# Every reader downstream asks this one function, so this is the one place the
# answer is checked.
#
# `ComputeEmphasis` itself needs a tree and a selection, but `IndexSelection`
# lives in edit_session.cpp beside `EditSession`, and that reaches the whole
# journal — which is why every edit gate carries this same list.
wdx_add_test(node_emphasis_test node_emphasis_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_emphasis.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_session.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/handle_table.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_step.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_sets.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_edit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/tpose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/repose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/rig_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/geometry_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/profile_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_scope.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_view.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/extent_edits.cpp")
# ---- Edit Mode: the node wheel (EDIT_MODE_WHEEL_PLAN.md) ----
# G-W1 — the command layer: what "selectable" means once a node can be hidden
# or frozen, and Expand Chain's walk. Device-free, and the only thing it needs
# beside the session is the tree.
wdx_add_test(node_commands_test node_commands_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_commands.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/wheel_commands.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_emphasis.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_view.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_session.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/handle_table.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_step.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_sets.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_edit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/tpose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/repose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/rig_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/geometry_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/profile_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_scope.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/extent_edits.cpp")
# G-W5 — Copy and Mirror: the componentwise reflection against the matrix one
# (C1), §4.2's model-space payload table, the 79-byte names (C2), and the undo
# to byte-identical reflection. G-W6 — the copies' animation, held to the host
# sampler, and the corpus arm, whose missing corpus FAILS as A1's does.
wdx_add_test(node_copy_test node_copy_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_session.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/handle_table.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_step.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_sets.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_edit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/tpose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/repose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/rig_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/geometry_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/profile_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_scope.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_view.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/extent_edits.cpp")
# G-W3 — the ring's geometry: which sector a pointer is in. Header-only apart
# from ImGui, and it needs no ImGui context.
wdx_add_test(wheel_geometry_test wheel_geometry_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/common/imgui_wheel.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/common/imgui_ribbon.cpp")
target_include_directories(wheel_geometry_test PRIVATE "${WhiteoutFlakes_SOURCE_DIR}/tools/common")
# G3 — §7's picking rules, over points somebody else projected.
wdx_add_test(node_pick_test node_pick_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_pick.cpp")
# G7 — §5.2's node bodies: the world-space geometry the scene is handed, which
# is what the depth buffer then hides half of.
wdx_add_test(node_shapes_test node_shapes_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_shapes.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_session.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/handle_table.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_step.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_sets.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_edit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/tpose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/repose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/rig_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/geometry_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/profile_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_scope.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_view.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/extent_edits.cpp")
# G11 — the Materials workspace (EDIT_MODE_MATERIALS_DESIGN.md §14): make, copy,
# name and delete materials and textures, each undone to byte-identical
# reflection, and every value read back where the exporter writes it.
wdx_add_test(material_edits_test material_edits_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_session.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/handle_table.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_step.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_sets.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_edit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/tpose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/repose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/rig_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/geometry_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/profile_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_scope.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_view.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/extent_edits.cpp")
# The Storage Picker's selection of several files (EDIT_MODE_MATERIALS_DESIGN.md
# 5.5): what plain, Ctrl and Shift clicks make of it, apart from the panel.
wdx_add_test(explorer_selection_test explorer_selection_test.cpp)
target_include_directories(explorer_selection_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/model_explorer")
# A layer's texture set (EDIT_MODE_MATERIALS_DESIGN.md 7.6): a file's flipbooks
# read as a loop or a keyed set, and each verb written where toMdx reads it.
wdx_add_test(texture_sets_test texture_sets_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/texture_sets.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_session.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/handle_table.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_step.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_sets.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_edit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/tpose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/repose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/rig_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/geometry_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/profile_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_scope.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_view.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/extent_edits.cpp")
# The Profiles workspace: Add derives a set that is drawn where its source is,
# Delete takes its channels and keys with it, Make Active moves the session and
# the document's default, and every one undoes to the byte.
# U6: the UV sets -- Add copies the active set, Delete shifts the ones above
# it and brings every reader down with them, and both undo to the byte.
wdx_add_test(uv_sets_test uv_sets_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_session.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/handle_table.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_step.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_sets.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_edit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/tpose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/repose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/rig_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/geometry_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/profile_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_scope.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_view.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/extent_edits.cpp")

# U7: Transfer's plan and run over a fake provider and a temp folder. The
# run decodes and writes through the export layer, so it links the
# converters as uv_charts_test does.
wdx_add_test(uv_transfer_test uv_transfer_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_session.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/handle_table.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_step.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_sets.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_edit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_transfer.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/tpose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/repose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/rig_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/geometry_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/profile_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_scope.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_view.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/extent_edits.cpp")
target_link_libraries(uv_transfer_test PRIVATE WhiteoutFlakesConvert)

wdx_add_test(profile_edits_test profile_edits_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/profile_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_scope.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_session.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/handle_table.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_step.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_sets.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_edit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/tpose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/repose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/rig_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/geometry_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_view.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/extent_edits.cpp")
# The Workshop's Pose Stages edits (WEM_ANIMATION_RUNTIME_PLAN.md §9).
wdx_add_test(pose_stage_edits_test pose_stage_edits_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/pose_stage_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/profile_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_scope.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_session.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/handle_table.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_step.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_sets.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_edit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/tpose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/repose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/rig_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/geometry_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_view.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/extent_edits.cpp")
# G-E: the Physics workspace's edits (WEM_PHYSICS_DESIGN.md §9).
wdx_add_test(physics_edits_test physics_edits_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_ragdoll.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_tune.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_fit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_select.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/profile_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_scope.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_session.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/handle_table.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_step.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_sets.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_edit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/tpose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/repose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/rig_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/geometry_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_view.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/extent_edits.cpp")
# Physics ▸ Cloth (EDIT_MODE_PHYSICS_CLOTH_DESIGN.md): its gates G-C0..G-C7.
wdx_add_test(physics_cloth_test physics_cloth_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_cloth.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_simulate.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_problems.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_create.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_ragdoll.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_tune.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_fit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_select.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/profile_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_scope.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_session.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/handle_table.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_step.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_sets.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_edit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/tpose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/repose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/rig_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/geometry_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_view.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/extent_edits.cpp")
target_link_libraries(physics_cloth_test PRIVATE WhiteoutFlakesConvert)
# G-S — the Physics workspace's one selection (EDIT_MODE_PHYSICS_REDESIGN.md
# §5): Resolve's table, the modifier rule on picks, rays against solids, the
# walk, the chain and the journal.
wdx_add_test(physics_select_test physics_select_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_select.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_fit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/profile_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_scope.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_session.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/handle_table.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_step.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_sets.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_edit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/tpose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/repose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/rig_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/geometry_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_view.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/extent_edits.cpp")
# G-F — every shape kind fitted to a cloud, a kind changed, every kind
# weighed, and the range presets (EDIT_MODE_PHYSICS_REDESIGN.md §8.8, §13).
wdx_add_test(physics_fit_test physics_fit_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_fit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_tune.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_edits.cpp")
# G-SL — Select from List's rows and the one list click over physics picks
# (EDIT_MODE_PHYSICS_REDESIGN.md §6).
wdx_add_test(physics_list_test physics_list_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_list.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_select.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_tune.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_fit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_ragdoll.cpp")
# G-A — a joint's Pivot & axes (EDIT_MODE_PHYSICS_REDESIGN.md §13.6).
wdx_add_test(physics_tune_test physics_tune_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_tune.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_create.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_select.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_ragdoll.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_fit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_edits.cpp")
# G-P — Problems (EDIT_MODE_PHYSICS_REDESIGN.md §15).
wdx_add_test(physics_problems_test physics_problems_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_problems.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_create.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_ragdoll.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_tune.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_select.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_fit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_simulate.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp")
# The bake's rows' fixes run the span edits, beside the recorder's host.
target_link_libraries(physics_problems_test PRIVATE WhiteoutFlakesConvert)
# G-W — the Physics wheel's rings, and the Select and View verbs the keys share
# with it (EDIT_MODE_PHYSICS_REDESIGN.md §9).
wdx_add_test(physics_wheel_test physics_wheel_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_wheel_commands.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_list.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_select.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_tune.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_fit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_ragdoll.cpp")
# G-C and G-E — the Create tab's verbs (EDIT_MODE_PHYSICS_REDESIGN.md §7), each
# one entry that undoes to the byte.
wdx_add_test(physics_create_test physics_create_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_create.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_tune.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_select.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_ragdoll.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_fit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/profile_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_scope.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_session.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/handle_table.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_step.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_sets.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_edit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/tpose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/repose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/rig_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/geometry_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_view.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/extent_edits.cpp")
# G-F — force fields drawn, edited and sized, the channels bodies take them on,
# and the Test's wind and blast (EDIT_MODE_PHYSICS_REDESIGN.md §25).
wdx_add_test(physics_forces_test physics_forces_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_forces.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_list.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_create.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_tune.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_select.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_ragdoll.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_fit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/profile_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_scope.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_session.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/handle_table.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_step.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_sets.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_edit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/tpose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/repose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/rig_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/geometry_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_view.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/extent_edits.cpp")
# The wind and the blast are the bake's law (export/pose_stage_physics).
target_link_libraries(physics_forces_test PRIVATE WhiteoutFlakesConvert)
# G13 — the Materials workspace's preview document: a sample wearing a copy of
# one material, exported through toMdx and read back (§9.1, §9.2).
wdx_add_test(material_preview_test material_preview_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_preview.cpp")
# ---- Edit Mode: the Effects workspace (EDIT_MODE_EFFECTS_PLAN.md) ----
# G1 and the clock: the stage document and the helpers the stage, the panel
# and the keyed drags share, device-free.
wdx_add_test(effect_stage_test effect_stage_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/effect_clock.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/effect_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/effect_stage_doc.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_preview.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_create.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp")
# G5 — the gizmos' math against the particle runtime itself: the area's axes,
# the cone's latitude, the line emitter's fan, the flight path and the squares;
# G9 — the Paths lens's back-projected birth against the sim.
wdx_add_test(effect_gizmo_test effect_gizmo_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/effect_gizmo_math.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/effect_inspect.cpp")
# ---- Edit Mode: the Mesh workspace (EDIT_MODE_MESH_DESIGN.md §14) ----
# G15 — a mesh's colour, alpha, flags, name and LOD, each read in the exported
# model on the record found by geosetId, and merge: its result, its refusals
# at one past each limit, and its undo to byte-identical reflection.
wdx_add_test(mesh_edits_test mesh_edits_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_session.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/handle_table.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_step.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_sets.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_edit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/tpose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/repose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/rig_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/geometry_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/profile_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_scope.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_view.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/extent_edits.cpp")
# G16 — the pick: a CPU cast against the document's rest positions through
# DocumentToRender, on a document in StarCraft II space at half scale.
wdx_add_test(mesh_pick_test mesh_pick_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_pick.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_scope.cpp")
# ---- Edit Mode: the Skin workspace (EDIT_MODE_SKIN_DESIGN.md) ----
# S4 — the posed cast: the identity trap on a StarCraft II document at a
# non-unit scale, `deform` against the export's own hierarchy skinning, the
# Connected walk that does not cross a gap, and visibility.
wdx_add_test(skin_pick_test skin_pick_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_pick.cpp")
# S6 - the journal: one gesture is one entry, every setup kind undone to a
# byte-identical reflection, a mixed history, and the primary bone past a removal.
wdx_add_test(skin_edits_test skin_edits_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_session.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/handle_table.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_step.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_sets.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_edit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/tpose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/repose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/rig_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/geometry_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/profile_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_scope.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_view.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/extent_edits.cpp")
# ---- Edit Mode: the Skin workspace made quick to use (EDIT_MODE_SKIN_UX_PLAN.md) ----
# G-U1 - the editor's one selection rule: what Shift, Ctrl and both do for every
# gesture, and how a gesture over several meshes replaces once.
wdx_add_test(skin_select_test skin_select_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_session.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/handle_table.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_step.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_sets.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_edit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/tpose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/repose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/rig_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/geometry_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/profile_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_scope.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_view.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/extent_edits.cpp")
target_include_directories(skin_select_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer"
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/common"
                           "${WhiteoutFlakes_SOURCE_DIR}/src")
# G-U2 - asking before destroying: which commands ask, and only when they would
# rewrite weights on points nobody pointed at.
wdx_add_test(skin_ask_test skin_ask_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_session.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/handle_table.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_step.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_sets.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_edit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/tpose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/repose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/rig_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/geometry_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/profile_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_scope.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_view.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/extent_edits.cpp")
target_include_directories(skin_ask_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer"
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/common"
                           "${WhiteoutFlakes_SOURCE_DIR}/src")
# G-U4 - the bone palette as a tree: its order, the path rows, Used, the filter,
# the folds, and where the arrow keys walk.
wdx_add_test(skin_bone_tree_test skin_bone_tree_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_bone_tree.cpp")
target_include_directories(skin_bone_tree_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer"
                           "${WhiteoutFlakes_SOURCE_DIR}/src")
# G-U5 - the Skin wheel's rings: the eight sectors of each in order, what
# refuses and stays up, Bones Here's order, and that every id can be run.
wdx_add_test(skin_wheel_test skin_wheel_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_wheel_commands.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_bone_tree.cpp")
target_include_directories(skin_wheel_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer"
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/common"
                           "${WhiteoutFlakes_SOURCE_DIR}/src")
# The Mesh wheel's rings: the eight sectors of each level in order, the
# directions every ring shares, what refuses with nothing selected, and the plane
# and axis arguments no other control reaches.
wdx_add_test(mesh_wheel_test mesh_wheel_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_wheel_commands.cpp")
target_include_directories(mesh_wheel_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer"
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/common"
                           "${WhiteoutFlakes_SOURCE_DIR}/src")
# SK4, the organic tools - a dab is the command it applies, Connected stops at
# the surface, a stroke of many dabs is one entry that Esc puts back, and an
# envelope drag is one entry with its Apply another.
wdx_add_test(skin_organic_test skin_organic_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_session.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/handle_table.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_step.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_sets.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_edit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/tpose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/repose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/rig_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/geometry_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/profile_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_scope.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_view.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/extent_edits.cpp")
# S6, the pose arms - posing writes nothing and saving one is an entry, two
# writers sharing one override vector, a joint bounding the stress test, a clip
# removal remapping a saved pose, and New Part undoing whole.
wdx_add_test(skin_pose_test skin_pose_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_session.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/handle_table.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_step.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_sets.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_edit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/tpose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/repose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/rig_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/geometry_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/profile_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_scope.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_view.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/extent_edits.cpp")
# The view half: every Problems kind on a fixture, and the element mapping
# against `toMdx`'s vertex order, geoset by geoset.
wdx_add_test(skin_view_test skin_view_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_view.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_pick.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_session.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/handle_table.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_step.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_sets.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_edit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/tpose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/repose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/rig_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/geometry_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/profile_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_scope.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/extent_edits.cpp")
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
wdx_add_test(tpose_edits_test tpose_edits_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/tpose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/repose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/auto_ik.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_view.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_session.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/handle_table.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_step.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_sets.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_edit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_scope.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/rig_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/geometry_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/profile_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/extent_edits.cpp")
target_include_directories(tpose_edits_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer"
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/common"
                           "${WhiteoutFlakes_SOURCE_DIR}/src"
                           "${WhiteoutFlakes_SOURCE_DIR}/externals/WhiteoutLib/src")
# EDIT_MODE_REPOSING_PLAN.md P2-P6: the pending repose -- one reading of the
# pose, the press that empties it, the gestures, take the change, a clip frame.
wdx_add_test(repose_edits_test repose_edits_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/tpose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/repose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/auto_ik.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_view.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_session.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/handle_table.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_step.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_sets.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_edit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_scope.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/rig_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/geometry_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/profile_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/extent_edits.cpp")
target_include_directories(repose_edits_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer"
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/common"
                           "${WhiteoutFlakes_SOURCE_DIR}/src"
                           "${WhiteoutFlakes_SOURCE_DIR}/externals/WhiteoutLib/src")
# G-mesh (EDIT_MODE_REPOSING_PLAN.md P0): the DE footman opened as the viewer
# opens it, posed, and skinned both through the renderer's hierarchy and WEM's
# influences. Reads the install and skips without one.
wdx_add_test(repose_mesh_test repose_mesh_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/tpose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/repose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/pose_feed.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/auto_ik.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_view.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_session.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/handle_table.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_step.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_sets.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_edit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_scope.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/rig_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/geometry_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/profile_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/extent_edits.cpp")
target_include_directories(repose_mesh_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer"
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
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer"
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/common"
                           "${WhiteoutFlakes_SOURCE_DIR}/src")
wdx_add_test(tpose_record_test tpose_record_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/tpose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/repose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_view.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_session.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/handle_table.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_step.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_sets.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_edit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_scope.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/rig_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/geometry_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/profile_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/extent_edits.cpp")
target_include_directories(tpose_record_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer"
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/common"
                           "${WhiteoutFlakes_SOURCE_DIR}/src"
                           "${WhiteoutFlakes_SOURCE_DIR}/externals/WhiteoutLib/src")
# The canon, measured on the install (EDIT_MODE_TPOSE_REDESIGN_PLAN.md R1): HD
# medians pin `TPoseCanon`, the solve is measured on HD (G-HD) and on the DE
# units against their HD twin (G-twin). Reads the Warcraft III install through
# the shared CASC storage and skips without one.
wdx_add_test(tpose_canon_test tpose_canon_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp")
target_include_directories(tpose_canon_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer"
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/common"
                           "${WhiteoutFlakes_SOURCE_DIR}/src")
# EDIT_MODE_AUTO_IK_PLAN.md A2 — the rig record in WEM: its round trip, an older
# `NODE`, the referencer row, validation and the exporters; `DetectRig` on
# hand-built trees; and on the corpus, through the real converters.
wdx_add_test(rig_record_test rig_record_test.cpp)
target_include_directories(rig_record_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/externals/WhiteoutLib/src")
wdx_add_test(rig_detect_test rig_detect_test.cpp)
wdx_add_test(rig_corpus_test rig_corpus_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp")
target_include_directories(rig_corpus_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer"
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/common"
                           "${WhiteoutFlakes_SOURCE_DIR}/src")
wdx_add_test(gizmo_math_test gizmo_math_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/common/imgui_gizmo.cpp")
# The other half of the same widget: a handle's grab through press, drag and
# RELEASE, which needs an ImGui context and so cannot live beside the
# device-free arithmetic above.
wdx_add_test(gizmo_handle_test gizmo_handle_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/common/imgui_gizmo.cpp")
wdx_add_test(edit_space_test edit_space_test.cpp)
# R0 — the rest pose answers geoset and layer tracks with their static values
# (EDIT_MODE_MESH_PLAN.md): every scoped track keyed at 0, a PRE2 left playing.
wdx_add_test(mdx_rest_pose_test mdx_rest_pose_test.cpp)
# ---- Edit Mode: the Animations workspace (EDIT_MODE_ANIMATIONS_DESIGN.md §14) ----
# A1 — the host sampler against the renderer's evaluation of the export: every
# interpolation and window case at every millisecond, a rig with every
# don't-inherit flag, and the corpus, whose arm FAILS when there is none.
wdx_add_test(anim_sample_test anim_sample_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp")
# Q16 — what Warcraft III plays at a sequence's edges, read off the 3.0 binary,
# held against the renderer's track arithmetic: its own keys only, the wrap past
# the last, the wrap extrapolated backwards before the first, and the slerp's order.
wdx_add_test(mdx_track_edge_test mdx_track_edge_test.cpp)
# A3 — the MDX round trip, read the way the renderer reads the export: a detach
# that leaves the picture alone, the export's holds, stretch and trim.
wdx_add_test(anim_mdx_roundtrip_test anim_mdx_roundtrip_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp")
# A2 and A4 — keys and the tools: where a key lands and what it brings, and
# that each tool writes one channel and lands the node where the gizmo put it.
wdx_add_test(anim_key_test anim_key_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/auto_ik.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_pose.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_session.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/handle_table.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_step.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_sets.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_edit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/tpose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/repose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/rig_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/geometry_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/profile_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_scope.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_view.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/extent_edits.cpp")
# What the rig record detects across a game's shipped models, by hand
# against a real install (`[.rig-census]`).
wdx_add_test(rig_census_test rig_census_test.cpp)
# G-M: what StarCraft II's and Heroes' shipped bodies are made of, from the
# storages (EDIT_MODE_PHYSICS_REDESIGN.md §2.1). Hidden: `[.physics-material-census]`.
wdx_add_test(physics_material_census_test physics_material_census_test.cpp)
wdx_add_test(physics_cloth_census_test physics_cloth_census_test.cpp)
# The Workshop's Anim Transfer: the equivalence and the bake, judged by the
# sampler.
wdx_add_test(anim_transfer_test anim_transfer_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_transfer.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/workshop_donor.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/auto_ik.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_pose.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_session.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/handle_table.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_step.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_sets.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_edit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/tpose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/repose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/rig_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/geometry_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/profile_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_scope.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_view.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/extent_edits.cpp")
# The Workshop's scene tools: the Scene Merger's merge and placement and the
# Scene Rescaler, judged by the sampler and undone to the byte.
wdx_add_test(scene_tools_test scene_tools_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_pose.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_session.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/handle_table.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_step.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_sets.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_edit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/tpose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/repose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/rig_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/geometry_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/profile_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_scope.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_view.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/extent_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/workshop_donor.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/scene_edits.cpp")
# The Scene Merger's options (EDIT_MODE_SCENE_MERGER_DESIGN.md): the plan, its
# defaults and its visibility grid, and the merge it runs, judged by the
# sampler and the export.
wdx_add_test(merge_plan_test merge_plan_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/merge_plan.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_mirror.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_transfer.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/workshop_donor.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/auto_ik.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_pose.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_session.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/handle_table.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_step.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_sets.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_edit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/tpose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/repose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/rig_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/geometry_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/profile_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_scope.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_view.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/extent_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/scene_edits.cpp")
# The Workshop's Portrait Maker: the client's portrait projection, the camera
# it looks through, and a camera replaced or swapped first, undone to the byte.
wdx_add_test(portrait_test portrait_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_pose.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_session.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/handle_table.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_step.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_sets.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_edit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/tpose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/repose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/rig_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/geometry_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/profile_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_scope.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_view.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/extent_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/scene_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/portrait.cpp")
# Profile masks on nodes and meshes: what each profile writes, the export
# map, the derive, the journal entry and the selections; the node trees'
# filter; the PopcornFX and particle emitter 1 gizmos.
wdx_add_test(profile_mask_test profile_mask_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_shapes.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_session.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/handle_table.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_step.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_sets.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_edit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/tpose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/repose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/rig_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/geometry_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/profile_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_scope.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_view.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/extent_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/profile_mask.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_filter.cpp")
# The Workshop's Track Sets: the sets, their tracks, the clips that play them.
wdx_add_test(track_set_edits_test track_set_edits_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/track_set_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp")
# A6 — animations: New, Duplicate, Delete and each field through the journal,
# and the numbering a delete moves.
wdx_add_test(anim_clip_test anim_clip_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_pose.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_session.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/handle_table.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_step.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_sets.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_edit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/tpose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/repose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/rig_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/geometry_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/profile_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_scope.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_view.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/extent_edits.cpp")
# A8 — the live mesh: the pre-commit export's hierarchy with the drag's
# override against the committed export's.
# The mix beside the timeline's clip, and Bake mix as clip
# (WEM_ANIMATION_RUNTIME_PLAN.md §8).
wdx_add_test(mix_test mix_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_mix.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp")
# The Workshop's Anim Layers: the weight curve, the bars, the layered pose
# against the plays it lays, the bake against the pose, and the strip's
# arithmetic.
wdx_add_test(anim_layers_test anim_layers_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_layers.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_mirror.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/common/imgui_clip_bars.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp")
wdx_add_test(anim_live_mesh_test anim_live_mesh_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/pose_feed.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp")
# C2–C4, C6 — every track of EDIT_MODE_CURVE_EDITOR_DESIGN.md §1.2: the table
# against the export and the import, and every edit on every value type; and,
# hidden ("[.bench]"), §14's drawing cost, which draws the graph widget into an
# ImGui context with no window.
wdx_add_test(anim_track_test anim_track_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/common/imgui_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/common/imgui_timeline.cpp")
# A5 — the timeline's arithmetic: imgui_timeline's pure functions, which need
# no ImGui context, and the columns and key selection the viewer builds on them.
wdx_add_test(timeline_math_test timeline_math_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/common/imgui_timeline.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_trail.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_session.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/handle_table.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_step.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_sets.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_edit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/tpose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/repose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/rig_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/geometry_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/profile_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_scope.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_view.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/extent_edits.cpp")
# C5 — the curve graph's arithmetic: imgui_curves' pure functions, which
# need no ImGui context (EDIT_MODE_CURVE_EDITOR_DESIGN.md §16).
wdx_add_test(curve_math_test curve_math_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/common/imgui_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/common/imgui_timeline.cpp")
target_include_directories(curve_math_test PRIVATE "${WhiteoutFlakes_SOURCE_DIR}/tools/common")
# Recompute Extents: a rig with answers in closed form, the export writing
# them, the journal stepping them to the byte, and the corpus beside what
# Blizzard's tools wrote.
wdx_add_test(extent_edits_test extent_edits_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_session.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/handle_table.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_step.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_sets.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_edit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/tpose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/repose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/rig_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/geometry_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/profile_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_scope.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_view.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/extent_edits.cpp")
# G26's element pick and selections (EDIT_MODE_MODELLING_PLAN.md MV1): an edge
# across a seam is one edge, a diagonal is never one, a twin point comes with its
# point, a marquee takes a face only whole; the commands, the retention rule, the
# publisher, and the drawn maps against the renderer's edge list. Device-free.
set(WDX_ELEMENT_SOURCES
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/element_pick.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/element_selection.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/element_view.cpp")
# The command registry (MCP_SERVER_PLAN.md M1.2): every editor verb a command,
# and the edit layer it runs on. Device-free, like the element sources above.
set(WDX_COMMAND_SOURCES
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/commands/anim_commands.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/commands/check_commands.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/commands/command_args.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/commands/command_registry.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/commands/element_offer.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/commands/material_commands.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/commands/mesh_commands.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/commands/pose_commands.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/commands/rig_commands.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/commands/skin_commands.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/commands/node_commands.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/commands/selection_commands.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/commands/selection_query.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/commands/uv_commands.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/commands/effect_commands.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/commands/record_commands.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/commands/reflect_json.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/commands/scene_commands.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/commands/physics_commands.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/commands/pose_stage_commands.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/commands/profile_commands.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/commands/scene_edit_commands.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_mirror.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/key_reduce_tool.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/merge_plan.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_transfer.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/portrait.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/retopo_edits.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_projector.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_edits.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_ragdoll.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_tune.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_fit.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_select.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_create.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_cloth.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_simulate.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_problems.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_forces.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/fracture_draft.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/fracture_edits.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_list.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_test.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_wire.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/effect_clock.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/effect_edits.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/effect_field_edit.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/scene_edits.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/workshop_donor.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/effect_stage_doc.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_preview.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/texture_sets.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_scope.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_session.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/handle_table.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_step.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_sets.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_edit.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/tpose_edits.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/repose_edits.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/rig_edits.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/geometry_edits.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/profile_edits.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/profile_mask.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/checkpoint_restore.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/pose_metrics.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_edits.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_view.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_edits.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_edits.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/extent_edits.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_create.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/pose_stage_edits.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/model_create.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/element_edits.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/element_refresh.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_stats.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/rig_templates.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_cycle.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_pose.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/auto_ik.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_edits.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_pick.cpp"
    "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/localization.cpp"
    ${WDX_ELEMENT_SOURCES})
# Each tool's controls as data, the caddy's and the panel's one description
# (EDIT_MODE_MODELLING_UX_DESIGN.md §11).
wdx_add_test(tool_fields_test tool_fields_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/tool_fields.cpp")
# And what one frame of those rows reports, press to release, which needs an
# ImGui context: the release frame names the field it deactivated, so the
# amount it carries has to be the one on screen (UX §3).
wdx_add_test(tool_caddy_test tool_caddy_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/ui/tool_caddy.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/ui/hotkeys.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/tool_fields.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/localization.cpp")
# The command keys: the table, its text in the ini, and where two collide.
wdx_add_test(hotkeys_test hotkeys_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/ui/hotkeys.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/localization.cpp")
# What each tool asks for, step by step: the click order the node editor set
# (EDIT_MODE_MODELLING_UX_DESIGN.md §2).
wdx_add_test(mesh_steps_test mesh_steps_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_steps.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/tool_fields.cpp")
# And what each of Create's steps MEASURES: where a shape is placed, how its
# base is sized from that point and how it grows up from it (UX 7.6).
wdx_add_test(mesh_primitive_test mesh_primitive_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_primitive.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_steps.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/tool_fields.cpp")
# A mesh may wear no material at all, and is written a blank SD material when
# it does: the one thing an MDX geoset can name that draws plain white.
wdx_add_test(mesh_no_material_test mesh_no_material_test.cpp)
wdx_add_test(element_pick_test element_pick_test.cpp ${WDX_ELEMENT_SOURCES})
wdx_add_test(element_selection_test element_selection_test.cpp ${WDX_ELEMENT_SOURCES})
# G26's journal, settling and commands (MV2): the session's gesture, the
# snapshots and their sharing, and the command layer over the views.
wdx_add_test(element_edits_test element_edits_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_scope.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_session.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/handle_table.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_step.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_sets.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_edit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/tpose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/repose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/geometry_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/rig_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/profile_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_view.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/extent_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/element_edits.cpp"
             ${WDX_ELEMENT_SOURCES})
# U8: the UV workspace's commands through the chokepoint, over the element
# levels' views (EDIT_MODE_UV_PLAN.md §13.2). Charts by shape reaches
# xatlas through the converters.
wdx_add_test(uv_edits_test uv_edits_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_scope.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_session.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/handle_table.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_step.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_sets.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_edit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/tpose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/repose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/geometry_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/rig_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/profile_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_view.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/extent_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/element_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_pick.cpp"
             ${WDX_ELEMENT_SOURCES})
target_link_libraries(uv_edits_test PRIVATE WhiteoutFlakesConvert)
# The UV tools held to what each one makes, not to its journal entry.
wdx_add_test(uv_tools_test uv_tools_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_scope.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_session.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/handle_table.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_step.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_sets.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_edit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/tpose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/repose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/geometry_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/rig_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/profile_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_view.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/extent_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/element_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_pick.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_projector.cpp"
             ${WDX_ELEMENT_SOURCES})
target_link_libraries(uv_tools_test PRIVATE WhiteoutFlakesConvert)
# R6: EDIT_MODE_UV_REDESIGN.md §13's workflows W1-W17, each driven through the
# commands in its diagram's order and held to the state it ends in.
wdx_add_test(uv_workflow_test uv_workflow_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_scope.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_session.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/handle_table.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/edit_step.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_sets.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_edit.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/tpose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/repose_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/geometry_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/rig_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/profile_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_view.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/mesh_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/extent_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/element_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_edits.cpp"
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_pick.cpp"
             ${WDX_ELEMENT_SOURCES})
target_link_libraries(uv_workflow_test PRIVATE WhiteoutFlakesConvert)
# The presets' corpus case reads the Warcraft III install when the loose copy
# is gone (io/file_content_provider.h).
target_include_directories(uv_workflow_test PRIVATE "${WhiteoutFlakes_SOURCE_DIR}/src")
# U8: the UV wheel's rings -- the fixed directions, what each level lacks,
# what refuses with nothing selected (EDIT_MODE_UV_PLAN.md §13.5).
wdx_add_test(uv_wheel_test uv_wheel_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_wheel_commands.cpp")
target_include_directories(uv_wheel_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer"
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/common"
                           "${WhiteoutFlakes_SOURCE_DIR}/src")
# U8: the UV window's pick, device-free (EDIT_MODE_UV_PLAN.md §13.3), and the
# 3D view's over the element casts (EDIT_MODE_UV_REDESIGN_PLAN.md R1).
wdx_add_test(uv_pick_test uv_pick_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/uv_pick.cpp"
             ${WDX_ELEMENT_SOURCES})
# The UV window's gizmo without ImGui: which handle a point is on, and what a
# drag from each one means (EDIT_MODE_UV_DESIGN.md §7.1).
wdx_add_test(uv_gizmo_test uv_gizmo_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/ui/uv_gizmo.cpp")
foreach(_edit_test edit_session_test node_edit_test node_create_test node_remove_test
                   node_commands_test node_copy_test
                   node_link_test node_pick_test node_shapes_test node_emphasis_test
                   gizmo_math_test gizmo_handle_test
                   edit_space_test material_edits_test texture_sets_test material_preview_test profile_edits_test
                   anim_sample_test anim_mdx_roundtrip_test anim_clip_test anim_key_test anim_transfer_test track_set_edits_test scene_tools_test merge_plan_test portrait_test profile_mask_test effect_stage_test effect_gizmo_test
                   timeline_math_test anim_live_mesh_test mix_test anim_layers_test pose_stage_edits_test physics_edits_test physics_select_test physics_fit_test physics_list_test physics_create_test physics_forces_test physics_wheel_test physics_tune_test physics_problems_test physics_cloth_test extent_edits_test anim_track_test
                   mesh_edits_test mesh_pick_test skin_pick_test skin_view_test
                   skin_edits_test skin_pose_test skin_organic_test element_pick_test
                   element_selection_test element_edits_test tool_fields_test tool_caddy_test hotkeys_test
                   mesh_steps_test mesh_primitive_test model_create_test
                   uv_sets_test uv_transfer_test uv_edits_test uv_tools_test uv_workflow_test uv_pick_test
                   uv_gizmo_test)
    target_include_directories(${_edit_test} PRIVATE
                               "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer"
                               "${WhiteoutFlakes_SOURCE_DIR}/tools/common"
                               "${WhiteoutFlakes_SOURCE_DIR}/src")
endforeach()

# The viewer's command line: the option table replayed against what the
# `strcmp` chain it replaced did with 471 argument vectors
# (tests/data/viewer_cli_characterisation.txt), the run-mode precedence and
# the generated help.
wdx_add_test(viewer_cli_options_test viewer_cli_options_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/cli/cli_options.cpp")
target_include_directories(viewer_cli_options_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer"
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/common")
target_compile_definitions(viewer_cli_options_test PRIVATE
    WDX_VIEWER_CLI_CHARACTERISATION="${CMAKE_CURRENT_SOURCE_DIR}/data/viewer_cli_characterisation.txt")
# The viewer's scalar setting descriptors against the [Display] keys and value
# spellings the hand-written ini code wrote (tests/data/viewer_settings_display.ini).
wdx_add_test(viewer_setting_descriptors_test viewer_setting_descriptors_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/settings/setting_descriptors.cpp")
target_include_directories(viewer_setting_descriptors_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer")
target_compile_definitions(viewer_setting_descriptors_test PRIVATE
    WDX_VIEWER_SETTINGS_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/data/viewer_settings_display.ini")
# Diablo III outfit presets: the d3_outfits.ini round trip, and the visual
# slot names the command line shares with the equip popup.
wdx_add_test(d3_outfit_presets_test d3_outfit_presets_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/features/d3_outfit_presets.cpp")
target_include_directories(d3_outfit_presets_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer")
# The viewer's model-format table: extensions, kinds, games and the Open
# dialog filters this build's WDX_ENABLE_* configuration produces.
wdx_add_test(model_formats_test model_formats_test.cpp
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/documents/model_formats.cpp")
target_include_directories(model_formats_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer"
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/common")
# Which textures the M3 and MDX exports write: the paths a written model reads,
# the MDX table pruning, and the same-picture test that lets a Warcraft III
# export name War3 (Mod)'s copy. Hand-built models and pixels, so a G0 test.
wdx_add_test(export_texture_set_test export_texture_set_test.cpp)
target_link_libraries(export_texture_set_test PRIVATE WhiteoutFlakesConvert)
# Commit: an export published into a map, a campaign, a mod or an MPQ.
wdx_add_test(archive_commit_test archive_commit_test.cpp)
target_link_libraries(archive_commit_test PRIVATE WhiteoutFlakesConvert)
# The effect-card unwrap the MDX export bakes WoW's two-texture cards into:
# each texel reads its chart's UVs, cells turned or not, the atlas narrowed or
# not. Hand-built cards, so a G0 test.
wdx_add_test(card_atlas_test card_atlas_test.cpp)
target_link_libraries(card_atlas_test PRIVATE WhiteoutFlakesConvert)
# WoW's three-texture particles baked into a sheet PRE2 plays: the cells as the
# client interpolates them, the scroll across the frames, the gains on the
# vertex colour and the crossing's runs on the frames. Hand-built maps, G0.
wdx_add_test(multitex_particle_bake_test multitex_particle_bake_test.cpp)
target_link_libraries(multitex_particle_bake_test PRIVATE WhiteoutFlakesConvert)
# A Ragdoll stage naming a rig, built from the document's own bodies and joints
# and baked for a game without physics (WEM_PHYSICS_DESIGN.md §7).
if(TARGET snowball)
    wdx_add_test(pose_stage_physics_test pose_stage_physics_test.cpp
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_tune.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_fit.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_edits.cpp")
    target_link_libraries(pose_stage_physics_test PRIVATE WhiteoutFlakesConvert)
    # G-R: a ragdoll from the rig holds together and settles (§9.1).
    wdx_add_test(physics_ragdoll_test physics_ragdoll_test.cpp
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_edits.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_ragdoll.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_tune.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_fit.cpp")
    target_link_libraries(physics_ragdoll_test PRIVATE WhiteoutFlakesConvert)
    # G-R2's golden: today's Ragdoll from rig on the synthetic humanoid.
    target_compile_definitions(physics_ragdoll_test PRIVATE
        WDX_PHYSICS_GOLDENS="${CMAKE_CURRENT_SOURCE_DIR}/data/physics")
    # G-X: WoW and Diablo III physics crossed to StarCraft II and run there.
    wdx_add_test(physics_crossing_test physics_crossing_test.cpp)
    target_link_libraries(physics_crossing_test PRIVATE WhiteoutFlakesConvert)
    target_include_directories(physics_crossing_test PRIVATE ${CMAKE_SOURCE_DIR}/externals/WhiteoutLib/tests)
    # Physics baked into clips (EDIT_MODE_PHYSICS_BAKE_DESIGN.md); G-B0 is hidden.
    wdx_add_test(physics_bake_test physics_bake_test.cpp
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_simulate.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_edits.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_ragdoll.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_tune.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_fit.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_problems.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_create.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_select.cpp")
    target_link_libraries(physics_bake_test PRIVATE WhiteoutFlakesConvert)
    # The Fracture's physics on a document (EDIT_MODE_FRACTURE_DESIGN.md §9): G-F4.
    wdx_add_test(fracture_edits_test fracture_edits_test.cpp
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/fracture_edits.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/material_edits.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_forces.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_simulate.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/node_edits.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_edits.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_channels.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_curves.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/anim_sample.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_motion.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/skin_brush.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_edits.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_ragdoll.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_tune.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_fit.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_problems.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_create.cpp"
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/physics_select.cpp")
    target_link_libraries(fracture_edits_test PRIVATE WhiteoutFlakesConvert)
endif()
# G-F3: the Fracture census (EDIT_MODE_FRACTURE_DESIGN.md §17), hidden: FRACTURE_LIST.
wdx_add_test(fracture_census_test fracture_census_test.cpp)
target_link_libraries(fracture_census_test PRIVATE WhiteoutFlakesConvert)
# WoW particle emitters as PopcornFX effects (M2_CORN_EMITTER_PLAN.md). G5, the
# corpus census, is `[.corpus]`: run by name, skipped without the corpus.
wdx_add_test(m2_corn_census_test m2_corn_census_test.cpp)
target_link_libraries(m2_corn_census_test PRIVATE WhiteoutFlakesConvert)
# G0: the crossing's text, bundles (goldens in data/m2_corn/), refusals and
# lanes. Pure; no cornsyrup.
wdx_add_test(m2_corn_emitters_test m2_corn_emitters_test.cpp)
target_link_libraries(m2_corn_emitters_test PRIVATE WhiteoutFlakesConvert)
target_compile_definitions(m2_corn_emitters_test PRIVATE
    WDX_M2_CORN_GOLDENS="${CMAKE_CURRENT_SOURCE_DIR}/data/m2_corn")
# The process runner: exit codes, captured output, the timeout. Headless.
wdx_add_test(process_run_test process_run_test.cpp)
target_link_libraries(process_run_test PRIVATE WhiteoutFlakesConvert)
# G1: the `wow` CFX library built with cornsyrup.exe and stepped in our
# PopcornFX runtime (corn_sim), plus the P0 probes (`[.p0]`). Skips without
# cornsyrup.
wdx_add_test(wow_cfx_library_test wow_cfx_library_test.cpp corn_sim.cpp)
target_link_libraries(wow_cfx_library_test PRIVATE WhiteoutFlakesConvert)
target_include_directories(wow_cfx_library_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/src/renderer/corn_effects"
                           "${WhiteoutFlakes_SOURCE_DIR}/src/renderer/corn_effects/cornflakes/internal")
# G3: WoW emitters through a Reforged MDX export with PopcornFX particles on,
# the effects built beside the model. Skips without cornsyrup.
wdx_add_test(m2_corn_export_test m2_corn_export_test.cpp corn_sim.cpp)
target_link_libraries(m2_corn_export_test PRIVATE WhiteoutFlakesConvert)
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
             "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/export/mdx_save.cpp")
target_link_libraries(viewer_convert_test PRIVATE WhiteoutFlakesConvert)
target_include_directories(viewer_convert_test PRIVATE
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer"
                           "${WhiteoutFlakes_SOURCE_DIR}/tools/common")
set(WDX_CONVERT_HEADERS
    archive_commit.h baked_texture.h cfx_text.h color_math.h corn_effect_build.h export_common.h export_options.h
    export_text.h export_texture_set.h gltf_export.h interchange_export.h fbx_export.h obj_export.h lod_simplify.h m2_corn_emitters.h
    m2_corn_lanes.h m2_corn_writer.h m3_export.h mdx_export.h process_run.h sc2_pbr_export.h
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
                               "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer"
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
        # G-C3: the editor's cloth host against that stage (EDIT_MODE_PHYSICS_CLOTH_DESIGN.md §15).
        wdx_add_test(physics_cloth_sc2_test physics_cloth_sc2_test.cpp)
        target_link_libraries(physics_cloth_sc2_test PRIVATE snowball WhiteoutFlakesConvert)
    endif()
    # The simple material system's table: batch→MATM→material resolution,
    # the canonical texture set, layer fallbacks, classification. Synthetic
    # models, no device.
    wdx_add_test(m3_surface_table_test m3_surface_table_test.cpp)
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
    # Gate D3-G4: the signed quaternion decode, WITH the unsigned one failing
    # the same test — otherwise the gate is a formality.
    wdx_add_test(d3_animation_test d3_animation_test.cpp)
    # Gate D3-G5: read/parse counters over a stub provider. The one gate that
    # can prove "nothing is read twice" rather than measure that it got faster.
    wdx_add_test(d3_cache_test d3_cache_test.cpp)
    # `.tex` through the shared dispatcher, on the installed client.
    wdx_add_test(d3_texture_test d3_texture_test.cpp)
    # Gate D3-G6: a player Appearance ships its whole wardrobe and the file
    # never says which of it draws. Counts what dressing hides, and checks that
    # a model with no wardrobe is left completely alone.
    wdx_add_test(d3_character_test d3_character_test.cpp)
    # Gate D3-G7: equip by in-game name. The GameBalance registry over the
    # corpus snapshot, the item -> look resolver against measured tags, and
    # draw-set parity between item dressing and manual dressing.
    wdx_add_test(d3_item_equip_test d3_item_equip_test.cpp)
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
    endif()
endif()
# The settle helper the SC2 and D3 stages share, against a bare Snowball scene.
if(WDX_ENABLE_PHYSICS AND (WDX_ENABLE_M2 OR WDX_ENABLE_M3 OR WDX_ENABLE_D3))
    wdx_add_test(rig_settle_test rig_settle_test.cpp)
    target_link_libraries(rig_settle_test PRIVATE snowball)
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
        "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/mcp/json_rpc.cpp"
        "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/mcp/mcp_server.cpp"
        "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/mcp/schema_check.cpp")
    # The curated tools' metadata, which holds no app code; M1's routers read
    # the command registry, which needs the edit layer.
    set(WDX_MCP_TOOL_DEF_SOURCES
        "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/mcp/tool_defs.cpp"
        "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/mcp/tool_defs_edit.cpp"
        ${WDX_COMMAND_SOURCES})
    wdx_add_test(mcp_protocol_test mcp_protocol_test.cpp ${WDX_MCP_CORE_SOURCES})
    # Phase 3: any record as JSON and back, and record_get / record_set.
    wdx_add_test(reflect_json_test reflect_json_test.cpp
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/edit/commands/reflect_json.cpp")
    wdx_add_test(record_commands_test record_commands_test.cpp ${WDX_MCP_CORE_SOURCES} ${WDX_MCP_TOOL_DEF_SOURCES}
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/mcp/command_batch.cpp")
    # Phase 4: the Physics workspace's verbs as commands, each one undo step.
    wdx_add_test(physics_commands_test physics_commands_test.cpp ${WDX_MCP_CORE_SOURCES} ${WDX_MCP_TOOL_DEF_SOURCES}
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/mcp/command_batch.cpp")
    wdx_add_test(mcp_schema_test mcp_schema_test.cpp ${WDX_MCP_CORE_SOURCES} ${WDX_MCP_TOOL_DEF_SOURCES})
    # Phase 5: the other workspaces' verbs as commands, each one undo step, and
    # every edit verb reachable or exempt with a reason.
    wdx_add_test(track_commands_test track_commands_test.cpp ${WDX_MCP_CORE_SOURCES} ${WDX_MCP_TOOL_DEF_SOURCES}
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/mcp/command_batch.cpp")
    wdx_add_test(workspace_commands_test workspace_commands_test.cpp ${WDX_MCP_CORE_SOURCES}
                 ${WDX_MCP_TOOL_DEF_SOURCES} "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/mcp/command_batch.cpp")
    wdx_add_test(command_coverage_test command_coverage_test.cpp)
    # Phase 7: the journal read, what each step touched, and a scoped restore.
    wdx_add_test(journal_summary_test journal_summary_test.cpp ${WDX_MCP_CORE_SOURCES} ${WDX_MCP_TOOL_DEF_SOURCES}
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/mcp/command_batch.cpp")
    wdx_add_test(checkpoint_restore_test checkpoint_restore_test.cpp ${WDX_MCP_CORE_SOURCES}
                 ${WDX_MCP_TOOL_DEF_SOURCES} "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/mcp/command_batch.cpp")
    target_compile_definitions(command_coverage_test PRIVATE WDX_SOURCE_DIR="${WhiteoutFlakes_SOURCE_DIR}")
    # Phase 6: script_run's runtime (MCP_SERVER_PLAN.md N8): the sandbox, the
    # limits, the undo step, the conversions, and no destructor jumped over.
    if(TARGET wdx_lua)
        wdx_add_test(lua_script_test lua_script_test.cpp ${WDX_MCP_CORE_SOURCES} ${WDX_MCP_TOOL_DEF_SOURCES}
                     "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/mcp/command_batch.cpp"
                     "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/mcp/lua_runner.cpp")
        target_link_libraries(lua_script_test PRIVATE wdx_lua WhiteoutFlakesConvert)
        target_compile_definitions(lua_script_test PRIVATE
            WDX_MCP_LUA_DIR="${WhiteoutFlakes_SOURCE_DIR}/resources/mcp/lua")
        target_include_directories(lua_script_test PRIVATE
                                   "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer"
                                   "${WhiteoutFlakes_SOURCE_DIR}/tools/common"
                                   "${WhiteoutFlakes_SOURCE_DIR}/src")
    endif()
    # G-M1: the registry's calls, each one Undo, and edit_batch, headless.
    wdx_add_test(command_registry_test command_registry_test.cpp ${WDX_MCP_CORE_SOURCES} ${WDX_MCP_TOOL_DEF_SOURCES}
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/mcp/command_batch.cpp")
    # G-M2: selection by query, every mesh_op one Undo, refusals in English,
    # stale ids refused, and meshes from arrays, headless.
    wdx_add_test(mesh_commands_test mesh_commands_test.cpp ${WDX_MCP_CORE_SOURCES} ${WDX_MCP_TOOL_DEF_SOURCES}
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/mcp/command_batch.cpp")
    # The Effects workspace's commands (EDIT_MODE_EFFECTS_PLAN.md §1.1 item 15).
    wdx_add_test(effect_commands_test effect_commands_test.cpp ${WDX_MCP_CORE_SOURCES} ${WDX_MCP_TOOL_DEF_SOURCES}
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/mcp/command_batch.cpp")
    # G6: a drag is one entry and Esc puts it back; a keyed one moves the
    # whole track, detaches no clip, and undoes byte for byte.
    wdx_add_test(effect_edits_test effect_edits_test.cpp ${WDX_MCP_CORE_SOURCES} ${WDX_MCP_TOOL_DEF_SOURCES})
    # G-M3: rig templates read back as meant, IK and the T-pose from them.
    wdx_add_test(rig_template_test rig_template_test.cpp ${WDX_MCP_CORE_SOURCES} ${WDX_MCP_TOOL_DEF_SOURCES}
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/mcp/command_batch.cpp")
    # G-M3: heat through the job's steps, injected skin problems found.
    wdx_add_test(skin_commands_test skin_commands_test.cpp ${WDX_MCP_CORE_SOURCES} ${WDX_MCP_TOOL_DEF_SOURCES}
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/mcp/command_batch.cpp")
    # G-M4: pose_key, ik_reach and the cycle helpers.
    wdx_add_test(pose_tools_test pose_tools_test.cpp ${WDX_MCP_CORE_SOURCES} ${WDX_MCP_TOOL_DEF_SOURCES}
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/mcp/command_batch.cpp")
    target_compile_definitions(mesh_commands_test PRIVATE
        WDX_LANG_DIR="${WhiteoutFlakes_SOURCE_DIR}/resources/lang")
    target_compile_definitions(mcp_schema_test PRIVATE
        WDX_MCP_INSTRUCTIONS="${WhiteoutFlakes_SOURCE_DIR}/resources/mcp/instructions.md")
    wdx_add_test(mcp_guard_test mcp_guard_test.cpp ${WDX_MCP_CORE_SOURCES}
                 "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer/mcp/http_guard.cpp")
    # The commands reach Quick unwrap's charts through the converters, as
    # uv_edits_test does.
    foreach(_mcp_test mcp_schema_test command_registry_test mesh_commands_test rig_template_test skin_commands_test
                      pose_tools_test effect_commands_test effect_edits_test reflect_json_test record_commands_test
                      physics_commands_test track_commands_test workspace_commands_test journal_summary_test
                      checkpoint_restore_test)
        target_link_libraries(${_mcp_test} PRIVATE WhiteoutFlakesConvert)
    endforeach()
    foreach(_mcp_test mcp_protocol_test mcp_schema_test mcp_guard_test command_registry_test mesh_commands_test
                      rig_template_test skin_commands_test pose_tools_test effect_commands_test effect_edits_test
                      reflect_json_test record_commands_test physics_commands_test track_commands_test
                      workspace_commands_test journal_summary_test checkpoint_restore_test)
        target_include_directories(${_mcp_test} PRIVATE
                                   "${WhiteoutFlakes_SOURCE_DIR}/tools/basic_viewer"
                                   "${WhiteoutFlakes_SOURCE_DIR}/tools/common"
                                   "${WhiteoutFlakes_SOURCE_DIR}/src")
    endforeach()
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

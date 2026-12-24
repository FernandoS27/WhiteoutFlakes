# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 Fernando Sahmkow
#
# Self-contained build of the renderer + its C ABI, for the published
# `whiteoutflakes-sys` crate. Deliberately NOT the repository's top-level
# CMakeLists: that one configures a viewer (GLFW, Dear ImGui, cubeb,
# nativefiledialog, Tracy, Dawn), drives the Slang shader toolchain, and
# takes ~100 s to configure. A crate consumer wants none of it.
#
# What this drops, and what each costs:
#
#   Dear ImGui    The renderer's ImGui adapter (src/renderer/imgui/) is
#                 excluded and WDX_ENABLE_IMGUI=0. ImGuiRenderer::Render
#                 already no-ops without a context, so a non-C++ host
#                 loses nothing.
#   Tracy         Profiler instrumentation compiles out.
#   WebGPU/Dawn   Dawn arrives via FetchContent — a network fetch during a
#                 build script, which is not acceptable in a published
#                 crate. WDX_HAS_WEBGPU=0.
#   Vulkan        Needs an SDK this build can't vendor. Off by default;
#                 WFS_ENABLE_VULKAN=ON opts in if find_package finds one.
#   Metal         Apple-only; WFS_ENABLE_METAL=ON builds it from the
#                 macOS SDK the toolchain already has.
#   CASC / MPQ    Pulled through WhiteoutLib's vcpkg ports. Off by
#                 default — see WFS_ENABLE_CASC below for what that costs
#                 at runtime.
#
# Everything here is globbed rather than listed, so the vendored tree
# stays the single source of truth. `scripts/vendor-rust.ps1` cross-checks
# the glob against the real target's source list and fails on drift.

cmake_minimum_required(VERSION 3.20)
project(whiteoutflakes_native LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

option(WFS_ENABLE_VULKAN "Build the Vulkan backend (requires a Vulkan SDK)" OFF)
option(WFS_ENABLE_METAL  "Build the Metal backend (Apple only)"              OFF)
if(WFS_ENABLE_METAL AND NOT APPLE)
    message(FATAL_ERROR "WFS_ENABLE_METAL=ON needs an Apple target.")
endif()
# WebGPU needs a Dawn distribution. The repository fetches one by cloning
# eliemichel/WebGPU-distribution at configure time; a published crate must
# not do that, so here the path is supplied and nothing is downloaded.
# WFS_DAWN_DIR points at an unpacked distribution containing include/ and
# lib/ (what WebGPU-distribution's prebuilt zip unpacks to).
option(WFS_ENABLE_WEBGPU "Build the WebGPU backend (requires WFS_DAWN_DIR)" OFF)
set(WFS_DAWN_DIR "" CACHE PATH "Unpacked Dawn distribution (include/ + lib/)")
# WhiteoutLib implements CASC itself — no CascLib, no external package — so
# this costs compile time and nothing else. On by default: without it the
# renderer sees only loose files, and a Reforged model whose textures live
# in the game's storage renders as untextured placeholder pink.
option(WFS_ENABLE_CASC   "Build CASC storage support"                       ON)
# MPQ is the classic (pre-Reforged) archive format. Same deal as CASC —
# WhiteoutLib implements it directly, so it costs compile time and nothing
# else. Off by default: only StorageBrowser needs it, and a host pointed at
# a modern install never sees one.
option(WFS_ENABLE_MPQ    "Build MPQ storage support"                        OFF)

# WhiteoutLib can come from here (the vendored copy, default) or from the
# `whiteoutlib` crate, which owns `whiteout_native` and publishes where it
# put it. Building both copies links — MSVC silently keeps one definition
# per duplicated COMDAT — but compiles WhiteoutLib twice and leaves the
# choice of surviving copy to the linker. See BINDINGS.md §17.
option(WFS_EXTERNAL_WHITEOUTLIB
    "Compile against an externally-built WhiteoutLib instead of the vendored copy" OFF)
set(WFS_WHITEOUTLIB_INCLUDE "" CACHE PATH "WhiteoutLib headers (external mode)")

# ── Sources ───────────────────────────────────────────────────────────────
# `src/` holds library code only — the viewer, Max plugin and explorer all
# live under tools/, which is not vendored. So the whole tree is in scope
# apart from the backends and adapters excluded above.

file(GLOB_RECURSE _flakes_src CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")
# The Metal backend is all Obj-C++. Only its .mm files are wanted: the
# WebGPU one needs GLFW (see WFS_ENABLE_WEBGPU below).
set(_metal_mm)
if(WFS_ENABLE_METAL)
    file(GLOB _metal_mm CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/gfx/metal/*.mm")
    # ARC is what the backend is written against; scoped to the .mm files
    # so the C++ TUs never see the flag.
    set_source_files_properties(${_metal_mm} PROPERTIES COMPILE_FLAGS "-fobjc-arc")
endif()
if(WFS_EXTERNAL_WHITEOUTLIB)
    if(NOT WFS_WHITEOUTLIB_INCLUDE OR NOT EXISTS "${WFS_WHITEOUTLIB_INCLUDE}")
        message(FATAL_ERROR
            "WFS_EXTERNAL_WHITEOUTLIB=ON needs WFS_WHITEOUTLIB_INCLUDE pointing "
            "at WhiteoutLib's headers. The whiteoutlib crate publishes this as "
            "DEP_WHITEOUT_NATIVE_INCLUDE.")
    endif()
    # Not one translation unit of WhiteoutLib: only its headers, and the
    # archive the other crate already built and linked.
    set(_wlib_src)
else()
    file(GLOB_RECURSE _wlib_src CONFIGURE_DEPENDS
         "${CMAKE_CURRENT_SOURCE_DIR}/whiteoutlib/src/*.cpp")
endif()

set(_excluded_dirs
    "/src/renderer/imgui/"      # needs externals/imgui
    # M2 / M3 / D3 support is gated on WDX_ENABLE_M2 / _M3 / _D3 in the real
    # build, and needs WhiteoutLib's m2/m3 parsers and client-database
    # reader — which the exclusions further down deliberately drop, because
    # the renderer reads MDX only. A glob has no gate, so without these the
    # vendored build would sweep in sources that cannot compile against the
    # parsers it is not vendoring. Drop them together or not at all.
    #
    # One directory per format and host, which is how the real build groups
    # them: WoW reaches .m2, Heroes/SC2 reaches .m3, Diablo III its own
    # actors, Overwatch its install's models, and src/io/<fmt>/ is the loader
    # half of each.
    "/src/renderer/profiles/wow/"
    "/src/renderer/profiles/sc2_heroes/"
    "/src/renderer/profiles/diablo3/"
    "/src/renderer/profiles/overwatch/"
    "/src/io/m2/"
    "/src/io/m3/"
    "/src/io/d3/"
    "/src/io/ow/"
    "/src/io/wow/"
    # Snowball is the rigid-body/cloth engine, an add_subdirectory library
    # with its own include root (`#include <snowball/...>`) that the real
    # build only configures when one of the three formats above is on —
    # physics reaches the renderer through their profiles and nowhere else.
    # Globbed in without that include root, every file fails on its own
    # first line, and so does the profiles' shared helper beside it.
    "/src/renderer/physics/"
)
if(NOT WFS_ENABLE_WEBGPU)
    list(APPEND _excluded_dirs "/src/gfx/webgpu/")
endif()
if(NOT WFS_ENABLE_VULKAN)
    list(APPEND _excluded_dirs "/src/gfx/vulkan/")
endif()
if(NOT WIN32)
    list(APPEND _excluded_dirs "/src/gfx/d3d11/" "/src/gfx/d3d12/")
endif()

foreach(_dir IN LISTS _excluded_dirs)
    list(FILTER _flakes_src EXCLUDE REGEX "${_dir}")
    list(FILTER _wlib_src   EXCLUDE REGEX "${_dir}")
endforeach()

# Two more format-gated files, which sit in directories that are otherwise
# unconditional and so cannot be dropped by directory: the Diablo III
# attachment pool lives beside the shared effect pools, and the .m3
# deferred-light service beside SC2 code that is not gated at all.
list(FILTER _flakes_src EXCLUDE REGEX "d3_attachment_pool\\.cpp$")
list(FILTER _flakes_src EXCLUDE REGEX "m3_deferred_light_service\\.cpp$")
# A standalone D3D11 reflection tool with its own main(), built by the real
# build as a separate Windows executable — never part of the library.
list(FILTER _flakes_src EXCLUDE REGEX "bls_reflect_tool\\.cpp$")

# WhiteoutLib's storage headers `#error` unless their feature macro is set,
# so every TU that reaches them has to go. Consumers guard their includes
# with `#if WHITEOUT_HAS_CASC` (file_content_provider.cpp does); the storage
# implementations themselves do not, and neither do the *_file_system
# adapters, which live outside the storage directories.
if(NOT WFS_ENABLE_CASC)
    list(FILTER _wlib_src EXCLUDE REGEX "/casc/")
    list(FILTER _wlib_src EXCLUDE REGEX "casc_file_system\\.cpp$")
endif()
if(NOT WFS_ENABLE_MPQ)
    list(FILTER _wlib_src EXCLUDE REGEX "/mpq/")
endif()
# The adapter reaches storage headers through a path nothing here uses, and
# it is not guarded by the feature macro the way its consumers are.
list(FILTER _wlib_src EXCLUDE REGEX "mpq_file_system\\.cpp$")

# The DEFLATE codec has two implementations; the built-in one is the
# upstream default (WHITEOUT_USE_ZLIBNG=OFF) and needs no external header.
list(FILTER _wlib_src EXCLUDE REGEX "deflate_zlibng\\.cpp$")

# WhiteoutLib's model parsers are all vendored, and that is not an oversight.
#
# WEM is not droppable: `src/io/wem/` is unconditional in the real build and
# `ModelLoader::TrySpawnForeign` tries WEM before anything else —
# deliberately, because WhiteoutLib carries the module whatever the rest of
# the build enables (see model_loader.h). Excluding it compiled fine and
# failed at link with 38 unresolved WEM symbols, which only a consumer
# *binary* discovers: a static library links nothing, so the crate's own
# `cargo build` never saw it.
#
# And WEM brings the M2 and M3 parsers with it, however little the renderer
# here reads them. `converter_registry.cpp` defines `FormatConverter`'s base
# methods *and* `RegisterBuiltinConverters`, so a vtable for any converter
# pulls that object in, and it names every converter — which is how asking
# for `MdxConverter` ends up needing `m2::Writer` and `m3::Parser`. The
# flakes side gates its own M2/M3/D3 arms behind WDX_ENABLE_*; the library
# side is one object graph and cannot be sliced from out here.
#
# Cost: ~78 translation units, i.e. a consumer's build goes from roughly
# three minutes to four. Splitting `FormatConverter` out of the registry
# upstream would let this drop the two parsers again.

# The client-database reader (DB2/WDB/WDBC) is gated on
# WHITEOUT_ENABLE_DATABASE upstream, and <whiteout/database/types.h>
# `#error`s without it. Only the .m2 path reads client databases — that is
# where WoW's appearance and skin tables come from — so it goes with the
# format that needs it.
list(FILTER _wlib_src EXCLUDE REGEX "/database/")

# whiteout/sno/ (Diablo asset naming) looks equally droppable, and isn't:
# the CASC layer's d3_root.cpp / d4_root.cpp link against it
# unconditionally. Keep it whenever CASC is on.
if(NOT WFS_ENABLE_CASC)
    list(FILTER _wlib_src EXCLUDE REGEX "/sno/")
endif()

# Diablo IV .tex has two implementations, as upstream's WHITEOUT_TEXTURES_D4
# picks: the reader needs the SNO tables kept above, and the stand-in reads
# every D4 .tex as a failure.
if(WFS_ENABLE_CASC)
    list(FILTER _wlib_src EXCLUDE REGEX "d4_parser_none\\.cpp$")
else()
    list(FILTER _wlib_src EXCLUDE REGEX "d4_parser\\.cpp$")
endif()

# sno/sno_defs.cpp is orphaned upstream — WhiteoutLib's CMakeLists builds
# sno/d3/sno_defs.cpp and sno/d4/sno_defs.cpp but not this one, and it does
# not compile on its own (references an undeclared D4SnoTypeRegistry). A
# glob picks it up where an explicit source list would not.
list(FILTER _wlib_src EXCLUDE REGEX "/sno/sno_defs\\.cpp$")

set(_c_abi
    "${CMAKE_CURRENT_SOURCE_DIR}/c/whiteout_flakes.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/c/whiteout_flakes_common.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/c/whiteout_flakes_shims.cpp"
)

add_library(whiteoutflakes_native STATIC ${_flakes_src} ${_metal_mm} ${_wlib_src} ${_c_abi})

target_include_directories(whiteoutflakes_native PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/renderer"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/io"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/renderer/corn_effects"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/renderer/corn_effects/cornflakes/internal"
    "${CMAKE_CURRENT_SOURCE_DIR}/embedded"
    "${CMAKE_CURRENT_SOURCE_DIR}/c"
)

# WhiteoutLib headers: the external tree when the other crate owns the
# library, the vendored copy otherwise.
if(WFS_EXTERNAL_WHITEOUTLIB)
    # Headers only. This target is a static archive, which cannot absorb
    # another one, and the linking happens a level up: the `whiteoutlib`
    # crate already tells cargo to link its archives, and cargo passes a
    # dependency's link directives on to the final binary.
    target_include_directories(whiteoutflakes_native PUBLIC "${WFS_WHITEOUTLIB_INCLUDE}")
else()
    target_include_directories(whiteoutflakes_native PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/whiteoutlib/include")
endif()

target_compile_definitions(whiteoutflakes_native PUBLIC
    WDX_ENABLE_IMGUI=0
    # Diablo II Resurrected is the one foreign format kept: it needs neither
    # physics nor a client database, only WhiteoutLib's d2r reader, which the
    # glob already takes. Without the macro its sources compile and nothing
    # routes a `.model`, a unit or a `.particles` to them.
    WDX_ENABLE_D2R=1
    # cornflakes asserts this is defined in every TU that includes
    # core/determinism.hpp.
    CORNFLAKES_DETERMINISM_FLAGS_APPLIED=1
)
# WDX_DEFAULT_COORD_SPACE is deliberately NOT defined: coordinate_system.h
# pastes it after `CoordSpace::`, so it has to be an enumerator name rather
# than a number, and the header already defaults it to Blizzard.

if(WFS_ENABLE_VULKAN)
    find_package(Vulkan REQUIRED)
    target_link_libraries(whiteoutflakes_native PUBLIC Vulkan::Vulkan)
    # VMA ships under <Vulkan SDK>/Include/vma/vk_mem_alloc.h — a directory
    # the Vulkan::Vulkan target does not put on the include path. The
    # default silent SDK install omits the VMA component entirely, so a
    # missing vk_mem_alloc.h here means the SDK needs reinstalling with it.
    target_include_directories(whiteoutflakes_native PRIVATE
        "${Vulkan_INCLUDE_DIRS}/vma")
    target_compile_definitions(whiteoutflakes_native PUBLIC WDX_HAS_VULKAN=1)
    # vulkan.hpp is configured by macros, not headers: without these the
    # RAII wrappers return exception-throwing types instead of the
    # result-carrying ones the backend is written against, and every call
    # site fails with "'result' is not a member of vk::raii::…". Must match
    # the top-level CMakeLists exactly.
    target_compile_definitions(whiteoutflakes_native PRIVATE
        VULKAN_HPP_NO_EXCEPTIONS
        VULKAN_HPP_NO_SMART_HANDLE
        VULKAN_HPP_NO_CONSTRUCTORS)
    if(WIN32)
        target_compile_definitions(whiteoutflakes_native PRIVATE
            VK_USE_PLATFORM_WIN32_KHR=1
            NOMINMAX
            WIN32_LEAN_AND_MEAN)
    endif()
else()
    target_compile_definitions(whiteoutflakes_native PUBLIC WDX_HAS_VULKAN=0)
endif()

if(WFS_ENABLE_METAL)
    # Recorded for completeness; as with Vulkan, cargo only links what
    # build.rs prints, and that is where the frameworks actually come from.
    target_link_libraries(whiteoutflakes_native PUBLIC
        "-framework Metal" "-framework QuartzCore" "-framework Foundation" "-framework Cocoa")
    target_compile_definitions(whiteoutflakes_native PUBLIC WDX_HAS_METAL=1)
else()
    target_compile_definitions(whiteoutflakes_native PUBLIC WDX_HAS_METAL=0)
endif()

if(WFS_ENABLE_WEBGPU)
    if(NOT WFS_DAWN_DIR OR NOT EXISTS "${WFS_DAWN_DIR}/include")
        message(FATAL_ERROR
            "WFS_ENABLE_WEBGPU=ON needs WFS_DAWN_DIR pointing at an unpacked "
            "Dawn distribution (include/ + lib/). Nothing is downloaded here: "
            "fetch one yourself, e.g. from eliemichel/WebGPU-distribution's "
            "prebuilt releases, and set WHITEOUTFLAKES_DAWN_DIR.")
    endif()
    if(NOT WIN32)
        # The macOS and Linux surface paths call glfwGetCocoaWindow /
        # glfwGetX11Display / glfwGetWaylandDisplay to assemble handle pairs
        # that don't fit in one void*. GLFW is not vendored, and a binding
        # host has its own windowing library, so those paths need to take
        # raw handles before this can build off Windows.
        message(FATAL_ERROR
            "WFS_ENABLE_WEBGPU is Windows-only in this build: the macOS and "
            "Linux surface paths in src/gfx/webgpu/webgpu_swap_chain.cpp go "
            "through GLFW, which is not vendored.")
    endif()
    target_include_directories(whiteoutflakes_native PUBLIC "${WFS_DAWN_DIR}/include")
    find_library(WFS_DAWN_LIB NAMES webgpu_dawn dawn
                 PATHS "${WFS_DAWN_DIR}/lib" REQUIRED NO_DEFAULT_PATH)
    target_link_libraries(whiteoutflakes_native PUBLIC "${WFS_DAWN_LIB}")
    target_compile_definitions(whiteoutflakes_native PUBLIC WDX_HAS_WEBGPU=1)
else()
    target_compile_definitions(whiteoutflakes_native PUBLIC WDX_HAS_WEBGPU=0)
endif()

if(WFS_ENABLE_MPQ)
    target_compile_definitions(whiteoutflakes_native PUBLIC WHITEOUT_HAS_MPQ=1)
endif()
if(WFS_ENABLE_CASC)
    target_compile_definitions(whiteoutflakes_native PUBLIC WHITEOUT_HAS_CASC=1)
endif()

if(WIN32)
    target_link_libraries(whiteoutflakes_native PUBLIC
        d3d11 d3d12 dxgi user32 gdi32 ole32 advapi32 shell32 dbghelp ws2_32)
endif()

if(MSVC)
    # /EHsc is normally in CMake's own default CXX flags, but the `cmake`
    # crate replaces CMAKE_CXX_FLAGS wholesale, so it has to be restored
    # here. Without it MSVC compiles the STL and the MDX parser's throw
    # sites with unwind semantics disabled (warning C4530) and a thrown
    # exception terminates instead of unwinding.
    #
    # /fp:precise + /fp:except- match the main build: cornflakes evaluation
    # has to stay bit-deterministic.
    target_compile_options(whiteoutflakes_native PRIVATE
        /EHsc /fp:precise /fp:except- /bigobj)
else()
    target_compile_options(whiteoutflakes_native PRIVATE -ffp-contract=off)
endif()

install(TARGETS whiteoutflakes_native ARCHIVE DESTINATION lib)

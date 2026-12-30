# ============================================================================
# WhiteoutFlakes — standalone renderer + editor tool.
# ============================================================================

cmake_minimum_required(VERSION 3.20)
project(WhiteoutFlakes LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# ---- Emscripten / WebAssembly target ----
# Configured via `emcmake cmake ...`. The web build is a lean subset:
# WebGPU only, no desktop windowing/audio/UI, no native game archives.
# Every gating decision below keys off EMSCRIPTEN; the desktop build is
# unaffected.
if(EMSCRIPTEN)
    set(WDX_ENABLE_TRACY  OFF CACHE BOOL "" FORCE)  # no web transport
    set(WDX_ENABLE_IMGUI  OFF CACHE BOOL "" FORCE)  # JS owns all UI chrome
    set(WDX_ENABLE_WEBGPU ON  CACHE BOOL "" FORCE)  # only web backend
    set(WDX_ENABLE_WEBP   OFF CACHE BOOL "" FORCE)  # viewer-only export
    set(WDX_ENABLE_MESHOPT OFF CACHE BOOL "" FORCE) # viewer-only export
    set(WDX_ENABLE_XATLAS OFF CACHE BOOL "" FORCE)  # viewer-only export
    set(WDX_ENABLE_SATSUMA OFF CACHE BOOL "" FORCE) # viewer-only edit
    # The web package ships Warcraft III, StarCraft II and WoW model loaders.
    set(WDX_ENABLE_M3  ON  CACHE BOOL "Enable StarCraft II .m3 loading" FORCE)
    set(WDX_ENABLE_D3  OFF CACHE BOOL "Enable Diablo III actor loading" FORCE)
    set(WDX_ENABLE_D2R OFF CACHE BOOL "Enable Diablo II Resurrected loading" FORCE)
    set(WDX_ENABLE_D4  OFF CACHE BOOL "Enable Diablo IV loading" FORCE)
    set(WDX_ENABLE_OVERWATCH OFF CACHE BOOL "Enable Overwatch loading" FORCE)
    set(WDX_ENABLE_PHYSICS ON CACHE BOOL "Enable rigid-body simulation (needs Snowball)" FORCE)
    # Exceptions: -fno-exceptions everywhere. The renderer doesn't throw
    # and WhiteoutLib has been adjusted to compile without `throw` under
    # Emscripten — so there's no reason to ship EH machinery. This is
    # what avoids the Chrome wasm-compile freeze we hit with both
    # -fexceptions (JS-trampolined invoke_*) and -fwasm-exceptions
    # (native try_table) — both emit code Chrome's wasm compiler stalls
    # on for >60 s, while the equivalent EH-free wasm compiles in ms.
    add_compile_options(-fno-exceptions)
    add_link_options(-fno-exceptions)
    # Compile-time: -O2 for better per-function codegen quality (register
    # allocation, CSE, loop opts, constant propagation). Link-time: -Oz
    # to keep the wasm binary small via wasm-opt. The Chrome V8 freeze we
    # used to hit was caused by *huge inlined functions* (50k+ wasm
    # instructions per func, e.g. PIMPL ctors absorbing their whole
    # subsystem graph) tipping V8 into synchronous TurboFan — that's
    # already blocked by `-fno-inline-functions` + `-fno-lto`, which we
    # keep. With those guards in place, -O2 produces faster code without
    # creating the giant functions V8 chokes on.
    #
    # Was -Oz globally; the Firefox profile showed 73% of frame time in
    # our WASM (Firefox WGPU/SpiderMonkey is more sensitive to AOT code
    # quality than Chrome/V8, which JIT-optimizes hot paths at run time).
    # Lifting compile -O to O2 closes a meaningful chunk of the gap.
    #
    # Flags retained:
    #   -fno-lto           : no cross-TU inlining at link time
    #   -fno-inline-functions: no intra-TU inlining of large funcs
    # Combined with `-O2`, individual function sizes stay manageable.
    add_compile_options(-O2 -fno-lto -fno-inline-functions)
    add_link_options(-Oz -fno-lto)
    message(STATUS "WhiteoutFlakes: Emscripten/WebAssembly build "
                   "(no exceptions, compile -O2 / link -Oz, no inlining/LTO)")
endif()

# Disable vcpkg's user-wide MSBuild integration (`vcpkg integrate install`)
# for every generated .vcxproj. WhiteoutFlakes pulls all its dependencies via
# FetchContent / add_subdirectory and uses no vcpkg toolchain or manifest, but
# a machine-wide vcpkg integration would otherwise auto-link every installed
# vcpkg package into our binaries — e.g. silently importing vcpkg's shared
# libwebp.dll alongside our own statically-built libwebp. Emitted into the
# Globals PropertyGroup, which vcpkg.user.targets honours. (VS generator only;
# harmless elsewhere, where the integration does not apply anyway.)
set(CMAKE_VS_GLOBALS "VcpkgEnabled=false")

# The releases' Windows build: programs that start on Windows 7 SP1. The C
# runtime is linked in, as an old Windows has none for them. Visual Studio
# 2022's toolset is the last that builds for one: 2026's std::filesystem calls
# CreateFile2 and CopyFile2, which are Windows 8's, and a program that imports
# a function Windows lacks does not start. Debug keeps the DLL runtime, the one
# FrostFace's Debug library is built for.
option(WDX_TARGET_WINDOWS7
    "Build programs that start on Windows 7 SP1 (MSVC with the v143 toolset; links the C runtime in)"
    OFF)
if(WDX_TARGET_WINDOWS7)
    if(NOT MSVC OR MSVC_VERSION GREATER_EQUAL 1950)
        message(FATAL_ERROR "WDX_TARGET_WINDOWS7 needs Visual Studio 2022's toolset: configure with -T v143.")
    endif()
    # Also for the fetched libraries that ask for a CMake older than the policy.
    set(CMAKE_POLICY_DEFAULT_CMP0091 NEW)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:DebugDLL>")
endif()

# The Visual Studio generators run projects side by side but hand each
# project's files to one cl.exe; /MP lets that one use every core. Per target
# rather than directory-wide: the tests are hundreds of small projects that
# `--parallel` already spreads, and /MP inside each would multiply the two.
# Capped, because a bare /MP starts one cl.exe per hardware thread and their
# memory adds up.
set(WDX_COMPILE_JOBS 8 CACHE STRING "Files each large target compiles at once with MSVC (0 = one per hardware thread)")
function(wdx_parallel_compile)
    if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
        return()
    endif()
    set(_mp /MP)
    if(WDX_COMPILE_JOBS GREATER 0)
        set(_mp "/MP${WDX_COMPILE_JOBS}")
    endif()
    foreach(target IN LISTS ARGN)
        if(TARGET ${target})
            get_target_property(_type ${target} TYPE)
            if(NOT _type STREQUAL "INTERFACE_LIBRARY")
                target_compile_options(${target} PRIVATE ${_mp})
            endif()
        endif()
    endforeach()
endfunction()

# Pull in WhiteoutLib (provides whiteout_lib; optionally whiteout_casc, whiteout_mpq).
# CASC/MPQ are native file-I/O + threading — disabled under Emscripten; the web
# build receives bytes from JS via FetchContentProvider instead.
if(EMSCRIPTEN)
    set(WHITEOUT_ENABLE_CASC OFF CACHE BOOL "Enable CASC archive support" FORCE)
    set(WHITEOUT_ENABLE_MPQ  OFF CACHE BOOL "Enable MPQ archive support"  FORCE)
    # WhiteoutLib auto-enables embind bindings under EMSCRIPTEN. Those
    # bindings register every public C++ class/method into JS via a
    # massive static-init constructor — easily 40k+ wasm instructions in
    # a single function, which trips V8's synchronous-compile fallback
    # and freezes the page. We have our own `wf_*` C facade and never
    # call into JS-bound WhiteoutLib symbols, so the bindings are pure
    # dead weight here.
    set(WHITEOUT_BUILD_WASM_BINDINGS OFF CACHE BOOL "" FORCE)
else()
    set(WHITEOUT_ENABLE_CASC ON CACHE BOOL "Enable CASC archive support" FORCE)
    set(WHITEOUT_ENABLE_MPQ  ON CACHE BOOL "Enable MPQ archive support"  FORCE)
endif()
# DBC / DB2. Pure parsing over bytes the content provider hands it, so unlike
# CASC/MPQ it costs the web build nothing to keep on. World of Warcraft's
# replaceable textures are read out of these; see WowReplaceableTextures.
set(WHITEOUT_ENABLE_DATABASE ON CACHE BOOL "Enable WoW client database support" FORCE)
# WhiteoutLib leaves its authoring module off; Edit Mode's modelling, rigging,
# skinning, UV and physics tools are built on it.
set(WHITEOUT_WEM_EDIT ON CACHE BOOL "Build whiteout_wem_edit" FORCE)

# Skip adding the bundled WhiteoutLib if the parent project has already
# provided the `whiteout_lib` target (e.g. the WhiteoutDex monorepo pins
# its own WhiteoutLib submodule and pulls it in before this subdir, so
# every plugin shares one copy). When standalone, pull in the bundled
# nested submodule as usual.
if(NOT TARGET whiteout_lib)
    add_subdirectory(externals/WhiteoutLib)
endif()

# Tracy — opt-in CPU + GPU profiler. When WDX_ENABLE_TRACY is ON, the
# Tracy::TracyClient target is built and TRACY_ENABLE is defined for
# everyone linking it; otherwise every TracyVk*/ZoneScoped macro expands
# to nothing and there's zero runtime cost. TRACY_ON_DEMAND keeps the
# client buffering minimal until Tracy.exe connects.
# World of Warcraft `.m2` and StarCraft II / Heroes `.m3`.
#
# Native builds can opt out of either adapter.
option(WDX_ENABLE_M2 "Enable World of Warcraft .m2 loading" ON)
option(WDX_ENABLE_M3 "Enable StarCraft II / Heroes .m3 loading" ON)

# Diablo III actors. Unlike the two above, nothing extra has to be enabled
# upstream: WhiteoutLib builds sno/d3/native and textures/tex into its core
# target unconditionally, so this option only gates our own sources.
option(WDX_ENABLE_D3 "Enable Diablo III actor loading" ON)

# Diablo II Resurrected, on the same terms: the reader and the `.texture`
# parser are WhiteoutLib's, so this gates our own sources alone.
option(WDX_ENABLE_D2R "Enable Diablo II Resurrected loading" ON)

# Diablo IV, on the same terms: the SNO reader and the `.tex` parser are
# WhiteoutLib's (sno/d4, textures/tex), so this gates our own sources alone.
option(WDX_ENABLE_D4 "Enable Diablo IV loading" ON)

# Overwatch, on the same terms: the model, animation and `.txtr` readers are
# WhiteoutLib's (models/ow, textures/txtr), so this gates our own sources alone.
option(WDX_ENABLE_OVERWATCH "Enable Overwatch loading" ON)

# Rigid-body physics, driven by Snowball — the re-implementation of Blizzard's
# Domino engine, vendored under src/renderer/physics/snowball. Both games that
# ship Domino data are covered: WoW's `.m2` cloth and tassels (`.phys`/PFDC) and
# StarCraft II's `.m3` rigid bodies and death ragdolls (PHRB/PHYJ). Needs at
# least one of WDX_ENABLE_M2 / WDX_ENABLE_M3, since physics reaches us only
# through a model format.
option(WDX_ENABLE_PHYSICS "Enable rigid-body simulation (needs Snowball)" ON)

option(WDX_ENABLE_TRACY "Enable Tracy profiler (CPU + Vulkan GPU)" ON)
if(WDX_ENABLE_TRACY AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/externals/tracy/CMakeLists.txt")
    set(TRACY_ENABLE    ON  CACHE BOOL "" FORCE)
    set(TRACY_ON_DEMAND ON  CACHE BOOL "" FORCE)
    set(TRACY_NO_FRAME_IMAGE ON CACHE BOOL "" FORCE)
    add_subdirectory(externals/tracy)
    set(WDX_TRACY_LIB Tracy::TracyClient)
    message(STATUS "Tracy: enabled (TRACY_ENABLE + TRACY_ON_DEMAND)")
else()
    set(WDX_TRACY_LIB "")
    if(WDX_ENABLE_TRACY)
        message(WARNING "WDX_ENABLE_TRACY=ON but externals/tracy is missing. "
                        "Run: git submodule update --init externals/tracy")
    endif()
endif()

# cornflakes is folded directly into WhiteoutFlakesLib as a renderer module
# the cornflakes determinism + warnings INTERFACE targets the upstream project
# defines are replaced by inline compile flags on WhiteoutFlakesLib.
set(CORNFLAKES_MODULE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src/renderer/corn_effects/cornflakes")
set(CORNFLAKES_SOURCES
    "${CORNFLAKES_MODULE_DIR}/internal/cornflakes/core/arena.cpp"
    "${CORNFLAKES_MODULE_DIR}/internal/cornflakes/diagnostics/issue.cpp"
    "${CORNFLAKES_MODULE_DIR}/internal/cornflakes/asset/asset_reader.cpp"
    "${CORNFLAKES_MODULE_DIR}/internal/cornflakes/asset/pkb_reader.cpp"
    "${CORNFLAKES_MODULE_DIR}/internal/cornflakes/asset/pkmm_reader.cpp"
    "${CORNFLAKES_MODULE_DIR}/internal/cornflakes/asset/pkvf_reader.cpp"
    "${CORNFLAKES_MODULE_DIR}/internal/cornflakes/asset/file_mesh_provider.cpp"
    "${CORNFLAKES_MODULE_DIR}/internal/cornflakes/asset/text_pkfx_reader.cpp"
    "${CORNFLAKES_MODULE_DIR}/internal/cornflakes/asset/war3_compatibility_validator.cpp"
    "${CORNFLAKES_MODULE_DIR}/internal/cornflakes/asset/object_accessors.cpp"
    "${CORNFLAKES_MODULE_DIR}/internal/cornflakes/asset/field_defs_generated.cpp"
    "${CORNFLAKES_MODULE_DIR}/internal/cornflakes/binding/effect_binder.cpp"
    "${CORNFLAKES_MODULE_DIR}/internal/cornflakes/binding/program_binder.cpp"
    "${CORNFLAKES_MODULE_DIR}/internal/cornflakes/binding/renderer_binder.cpp"
    "${CORNFLAKES_MODULE_DIR}/internal/cornflakes/binding/sampler_binder.cpp"
    "${CORNFLAKES_MODULE_DIR}/internal/cornflakes/binding/external_binding.cpp"
    "${CORNFLAKES_MODULE_DIR}/internal/cornflakes/binding/ir_to_cbem_lowerer.cpp"
    "${CORNFLAKES_MODULE_DIR}/internal/cornflakes/binding/sampler_resource.cpp"
    "${CORNFLAKES_MODULE_DIR}/internal/cornflakes/binding/spatial_layer_resource.cpp"
    "${CORNFLAKES_MODULE_DIR}/internal/cornflakes/vm/bytecode_trace.cpp"
    "${CORNFLAKES_MODULE_DIR}/internal/cornflakes/vm/cbem/cbem_interpreter.cpp"
    "${CORNFLAKES_MODULE_DIR}/internal/cornflakes/vm/cbem/cbem_ir_ops.cpp"
    "${CORNFLAKES_MODULE_DIR}/internal/cornflakes/vm/cbem/cbem_dispatchers.cpp"
    "${CORNFLAKES_MODULE_DIR}/internal/cornflakes/vm/math_functions.cpp"
    "${CORNFLAKES_MODULE_DIR}/internal/cornflakes/vm/bytecode_decoder.cpp"
    "${CORNFLAKES_MODULE_DIR}/internal/cornflakes/sampler/mesh.cpp"
    "${CORNFLAKES_MODULE_DIR}/internal/cornflakes/sampler/shape_geometry.cpp"
    "${CORNFLAKES_MODULE_DIR}/internal/cornflakes/sampler/shape.cpp"
    "${CORNFLAKES_MODULE_DIR}/internal/cornflakes/sampler/curve.cpp"
    "${CORNFLAKES_MODULE_DIR}/internal/cornflakes/sampler/curve_cdf.cpp"
    "${CORNFLAKES_MODULE_DIR}/internal/cornflakes/sampler/texture.cpp"
    "${CORNFLAKES_MODULE_DIR}/internal/cornflakes/sampler/turbulence.cpp"
    "${CORNFLAKES_MODULE_DIR}/internal/cornflakes/sampler/vector_field.cpp"
    "${CORNFLAKES_MODULE_DIR}/internal/cornflakes/sim/particle_pool.cpp"
    "${CORNFLAKES_MODULE_DIR}/internal/cornflakes/sim/layer_scripts.cpp"
    "${CORNFLAKES_MODULE_DIR}/internal/cornflakes/sim/effect_runtime.cpp"
    "${CORNFLAKES_MODULE_DIR}/internal/cornflakes/sim/state_digest.cpp"
    "${CORNFLAKES_MODULE_DIR}/internal/cornflakes/sim/lod.cpp"
    "${CORNFLAKES_MODULE_DIR}/internal/cornflakes/simt/scratch_validator.cpp"
    "${CORNFLAKES_MODULE_DIR}/internal/cornflakes/simt/packet_register_file.cpp"
    "${CORNFLAKES_MODULE_DIR}/internal/cornflakes/simt/simt_interpreter.cpp"
    "${CORNFLAKES_MODULE_DIR}/internal/cornflakes/render/semantic_slot_reader.cpp"
    "${CORNFLAKES_MODULE_DIR}/internal/cornflakes/render/pool_extractor.cpp"
    "${CORNFLAKES_MODULE_DIR}/internal/cornflakes/render/ribbon_geometry.cpp"
    "${CORNFLAKES_MODULE_DIR}/internal/cornflakes/render/shader_perm.cpp"
)

# ============================================================================
# Slang shader compilation (compile-time: .slang → DXBC → embedded C++ header)
# ============================================================================

set(SHADER_SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src/renderer/shaders")
set(SHADER_OUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/shaders")
file(MAKE_DIRECTORY "${SHADER_OUT_DIR}")

find_program(SLANGC slangc
    HINTS "${SLANG_DIR}/bin" "$ENV{SLANG_DIR}/bin"
    DOC   "Path to Slang compiler (slangc)")

if(NOT SLANGC)
    message(FATAL_ERROR
        "slangc not found. Install the Slang SDK from https://github.com/shader-slang/slang/releases "
        "and set -DSLANG_DIR=<path-to-slang-sdk> or add slangc to PATH.")
endif()
message(STATUS "Using slangc (default): ${SLANGC}")

# Optional override for the Vulkan-target slangc. Some upstream slang
# bugs (e.g. `Conditional<>` + SPIR-V specialise emit) are fixed in
# tip-of-tree slang but not in the Vulkan SDK build, while the SDK
# slangc still emits cleaner DXIL than tip — pass
# -DSLANGC_VULKAN=<path-to-newer-slangc.exe> to use the newer build
# for SPIR-V only, and keep the SDK slangc for d3d11 / d3d12.
if(NOT DEFINED SLANGC_VULKAN OR SLANGC_VULKAN STREQUAL "")
    set(SLANGC_VULKAN "${SLANGC}"
        CACHE FILEPATH "slangc used for the Vulkan (SPIR-V) target. Defaults to SLANGC.")
endif()
message(STATUS "Using slangc (vulkan): ${SLANGC_VULKAN}")

# Common Slang flags: column-major matrices (matches C++ transpose-before-upload convention)
# Use DXC as the downstream compiler instead of FXC for DXBC output
set(SLANG_COMMON_FLAGS -matrix-layout-column-major -I "${SHADER_SRC_DIR}"
    -default-downstream-compiler hlsl dxc)

# Shader entry points: <slang_file>  <entry>  <stage>  <output_name>
# Only line.slang (debug wires), blit.slang and framebuffer_capture.slang
# remain as Slang sources; every MDX-material draw goes through BLS, and the
# tonemap pass uses the engine's sprite.bls VS directly.
set(SHADER_ENTRIES
    "line.slang|vsLine|vertex|kLineVS"
    "line.slang|psLine|fragment|kLinePS"
    "blit.slang|vsBlit|vertex|kBlitVS"
    "blit.slang|psBlit|fragment|kBlitPS"
    "framebuffer_capture.slang|csCapture|compute|kCaptureCS"
    # UnlitShading — position-only, flat white. An IShadingModel of its own
    # (not a BLS program), so it lives here rather than in a .bls bundle.
    "unlit.slang|vsUnlit|vertex|kUnlitVS"
    "unlit.slang|psUnlit|fragment|kUnlitPS"
    # Lit permutations: POSITION+NORMAL, selected by the profile's
    # UnlitLighting(). They exist to make a MeshBuffer's layout description
    # checkable — flat white cannot tell a right normal from a missing one.
    "unlit.slang|vsUnlitLit|vertex|kUnlitLitVS"
    "unlit.slang|psUnlitLambert|fragment|kUnlitLambertPS"
    "unlit.slang|psUnlitBlinnPhong|fragment|kUnlitBlinnPhongPS"
    # Skinned permutations. Same pixel shaders; the vertex side poses the
    # geometry from a bone palette, reading BLENDWEIGHT/BLENDINDICES out of the
    # same interleaved buffer that carries position — which is how `.m3` ships
    # them, so nothing is decoded or duplicated to get here.
    "unlit.slang|vsUnlitSkinned|vertex|kUnlitSkinnedVS"
    "unlit.slang|vsUnlitSkinnedLit|vertex|kUnlitSkinnedLitVS"
    # GTAO ambient-occlusion pass — read by GtaoService. The same
    # vsGtao fullscreen-triangle VS feeds both the main pass (writes
    # the AO buffer) and the apply pass (modulates the HDR scene
    # colour in place via loadOp=Load + DST*SRC blend).
    "gtao.slang|vsGtao|vertex|kGtaoVS"
    "gtao.slang|gtao_main_low_ps|fragment|kGtaoMainLowPS"
    "gtao.slang|gtao_main_ps|fragment|kGtaoMainPS"
    "gtao.slang|gtao_main_high_ps|fragment|kGtaoMainHighPS"
    "gtao.slang|gtao_denoise_ps|fragment|kGtaoDenoisePS"
    "gtao.slang|gtao_temporal_ps|fragment|kGtaoTemporalPS"
    "gtao.slang|gtao_depth_copy_ps|fragment|kGtaoDepthCopyPS"
    "gtao.slang|gtao_ibl_boost_ps|fragment|kGtaoIblBoostPS"
    "gtao.slang|gtao_apply_ps|fragment|kGtaoApplyPS"
    # Bloom Gaussian blur (post-process). PostProcessService runs this
    # twice per frame (horizontal, then vertical) between BloomExtract
    # and BloomCombine. Renderer-internal — Wc3Shaders doesn't author a
    # blur source, so we ship our own embedded copy rather than relying
    # on the engine's shipped gaussianblur.bls being staged.
    "gaussian_blur.slang|vsBlur|vertex|kGaussianBlurVS"
    "gaussian_blur.slang|psBlur|fragment|kGaussianBlurPS"
    # ImGui colour-space-converting image draws. The retail imgui.bls permute
    # set is fixed (differentially tested against the shipped game), so the
    # mismatched-texture half of the colour-space matrix — a UNORM thumbnail
    # on an sRGB RTV, an sRGB texture on a UNORM RTV — ships as engine
    # entries that ImGuiRenderer swaps to per draw.
    "imgui_convert.slang|vsImGuiConvert|vertex|kImGuiConvertVS"
    "imgui_convert.slang|psImGuiToLinear|fragment|kImGuiToLinearPS"
    "imgui_convert.slang|psImGuiToDisplay|fragment|kImGuiToDisplayPS"
    # A layout that stays on the card, drawn inside an ImGui draw list
    # (renderer/imgui/flat_layer.h): the UV window's.
    "flat_layer.slang|vsFlatLayer|vertex|kFlatLayerVS"
    "flat_layer.slang|psFlatLayer|fragment|kFlatLayerPS"
    # A host's picture on a quad in the scene (scene_overlay.h's images): a
    # reference sheet to model over, with the grid drawn on it.
    "overlay_image.slang|vsOverlayImage|vertex|kOverlayImageVS"
    "overlay_image.slang|psOverlayImage|fragment|kOverlayImagePS"
    # WoW refraction particles (RefractionService). Two passes: the emitters'
    # quads into a scalar distortion mask, then a full-screen pass that bends
    # the finished scene through it. Transcribed from the retail `refraction`
    # and `refractionapply` shaders — see M2_REFRACTION_DESIGN.md.
    "refraction_mask.slang|vsRefractParticle|vertex|kRefractParticleVS"
    "refraction_mask.slang|psRefractParticle|fragment|kRefractParticlePS"
    "refraction_apply.slang|vsRefractApply|vertex|kRefractApplyVS"
    "refraction_apply.slang|psRefractApply|fragment|kRefractApplyPS"
    # Diablo III screen-space distortion (DistortionService). Only the RESOLVE
    # is a shader of its own — the buffer is written by the ordinary D3 programs
    # into a different target. Transcribed from the shipped `v14 PostFX
    # Distortion` orphan; see D3_MATERIAL_DESIGN.md.
    "d3_distortion_apply.slang|vsD3DistortionApply|vertex|kD3DistortionApplyVS"
    "d3_distortion_apply.slang|psD3DistortionApply|fragment|kD3DistortionApplyPS"
    # Diablo III's alpha-masked bloom (PostProcessService::RunD3Bloom),
    # transcribed from the shipped PostFX Bloom Shrink / Blur / SoftFocus.
    "d3_postfx.slang|vsD3PostFx|vertex|kD3PostFxVS"
    "d3_postfx.slang|psD3BloomShrink|fragment|kD3BloomShrinkPS"
    "d3_postfx.slang|psD3BloomBlurH|fragment|kD3BloomBlurHPS"
    "d3_postfx.slang|psD3BloomBlurV|fragment|kD3BloomBlurVPS"
    "d3_postfx.slang|psD3SoftFocus|fragment|kD3SoftFocusPS"
    # Diablo III's projected layer onto the ground (D3ProjectedLayer).
    "d3_projected.slang|vsD3ProjectedLayer|vertex|kD3ProjectedLayerVS"
    "d3_projected.slang|psD3ProjectedLayer|fragment|kD3ProjectedLayerPS"
    # WoW multi-texture particles (MultiTexParticleService). Three textures
    # through three UV sets, drawn in the transparent pass like any other
    # particle. Transcribed from the retail `particle_3colortex_3alphatex`
    # shader — see M2_MULTITEX_DESIGN.md.
    "particle_multitex.slang|vsMultiTexParticle|vertex|kMultiTexParticleVS"
    "particle_multitex.slang|psMultiTexParticle|fragment|kMultiTexParticlePS"
    # WoW 12.1's `gpuribbon` (WowRibbonService).
    "wow_ribbon.slang|vsWowRibbon|vertex|kWowRibbonVS"
    "wow_ribbon.slang|psWowRibbon|fragment|kWowRibbonPS"
    # WoW's scene depth copy (the WowDepthEffects pass): linear view depth for
    # soft particles, soft-edged geometry and M2 decals. M2_FLAGS_RE.md §5.2.
    "depth_copy.slang|vsDepthCopy|vertex|kDepthCopyVS"
    "depth_copy.slang|psDepthCopy|fragment|kDepthCopyPS"
    "depth_copy.slang|vsGroundMark|vertex|kGroundMarkVS"
    "depth_copy.slang|psGroundMark|fragment|kGroundMarkPS"
    "wow_light_buffer.slang|vsLightBuffer|vertex|kWowLightBufferVS"
    "wow_light_buffer.slang|psLightBuffer|fragment|kWowLightBufferPS"
    "wow_shadow_mask.slang|vsShadowMask|vertex|kWowShadowMaskVS"
    "wow_shadow_mask.slang|psShadowMask|fragment|kWowShadowMaskPS"
    "wow_sun_count.slang|csWowSunCount|compute|kWowSunCountCS"
    "assao.slang|vsAssao|vertex|kAssaoVS"
    "assao.slang|psSsaoNormals|fragment|kSsaoNormalsPS"
    "assao.slang|psAssaoPrepareDepths|fragment|kAssaoPrepareDepthsPS"
    "assao.slang|psAssaoPrepareDepthsHalf|fragment|kAssaoPrepareDepthsHalfPS"
    "assao.slang|psAssaoPrepareDepthMip|fragment|kAssaoPrepareDepthMipPS"
    "assao.slang|psAssaoPrepareDepthMipWeighted|fragment|kAssaoPrepareDepthMipWeightedPS"
    "assao.slang|psAssaoGenerateQ0|fragment|kAssaoGenerateQ0PS"
    "assao.slang|psAssaoGenerateQ1|fragment|kAssaoGenerateQ1PS"
    "assao.slang|psAssaoGenerateQ3Base|fragment|kAssaoGenerateQ3BasePS"
    "assao.slang|psAssaoGenerateQ3|fragment|kAssaoGenerateQ3PS"
    "assao.slang|psAssaoSmartBlur|fragment|kAssaoSmartBlurPS"
    "assao.slang|psAssaoNonSmartBlur|fragment|kAssaoNonSmartBlurPS"
    "assao.slang|psAssaoApply|fragment|kAssaoApplyPS"
    "assao.slang|psAssaoNonSmartApply|fragment|kAssaoNonSmartApplyPS"
    "assao.slang|psAssaoNonSmartHalfApply|fragment|kAssaoNonSmartHalfApplyPS"
    "assao.slang|psAssaoGenerateImportanceMap|fragment|kAssaoImportanceMapPS"
    "assao.slang|psAssaoPostprocessImportanceMapA|fragment|kAssaoImportanceMapAPS"
    "assao.slang|psAssaoPostprocessImportanceMapB|fragment|kAssaoImportanceMapBPS"
    "assao.slang|psAssaoLoadCounter|fragment|kAssaoLoadCounterPS"
    "m2_decal.slang|vsM2Decal|vertex|kM2DecalVS"
    "m2_decal.slang|psM2Decal|fragment|kM2DecalPS"
    "m2_projected.slang|vsM2Projected|vertex|kM2ProjectedVS"
    "m2_projected.slang|psM2Projected|fragment|kM2ProjectedPS"
    # M2CombinerShading — WoW `.m2`. 16 vertex + 36 pixel entry points, indexed
    # directly by M2GetVertexShaderID / M2GetPixelShaderID (m2_shader_select.h).
    # Any VS pairs with any PS, so all 52 share one interstage signature.
    # Names keep Blizzard's underscores: Mod_AddAlpha and Mod_Add_Alpha are
    # two different combiners that collide the moment you camel-case them.
    "m2_combiners.slang|vsM2Diffuse_T1|vertex|kM2Vs_Diffuse_T1"
    "m2_combiners.slang|vsM2Diffuse_Env|vertex|kM2Vs_Diffuse_Env"
    "m2_combiners.slang|vsM2Diffuse_T1_T2|vertex|kM2Vs_Diffuse_T1_T2"
    "m2_combiners.slang|vsM2Diffuse_T1_Env|vertex|kM2Vs_Diffuse_T1_Env"
    "m2_combiners.slang|vsM2Diffuse_Env_T1|vertex|kM2Vs_Diffuse_Env_T1"
    "m2_combiners.slang|vsM2Diffuse_Env_Env|vertex|kM2Vs_Diffuse_Env_Env"
    "m2_combiners.slang|vsM2Diffuse_T1_Env_T1|vertex|kM2Vs_Diffuse_T1_Env_T1"
    "m2_combiners.slang|vsM2Diffuse_T1_T1|vertex|kM2Vs_Diffuse_T1_T1"
    "m2_combiners.slang|vsM2Diffuse_T1_T1_T1|vertex|kM2Vs_Diffuse_T1_T1_T1"
    "m2_combiners.slang|vsM2Diffuse_EdgeFade_T1|vertex|kM2Vs_Diffuse_EdgeFade_T1"
    "m2_combiners.slang|vsM2Diffuse_T2|vertex|kM2Vs_Diffuse_T2"
    "m2_combiners.slang|vsM2Diffuse_T1_Env_T2|vertex|kM2Vs_Diffuse_T1_Env_T2"
    "m2_combiners.slang|vsM2Diffuse_EdgeFade_T1_T2|vertex|kM2Vs_Diffuse_EdgeFade_T1_T2"
    "m2_combiners.slang|vsM2Diffuse_T1_T1_T1_T2|vertex|kM2Vs_Diffuse_T1_T1_T1_T2"
    "m2_combiners.slang|vsM2Diffuse_EdgeFade_Env|vertex|kM2Vs_Diffuse_EdgeFade_Env"
    "m2_combiners.slang|vsM2Diffuse_T1_T2_T1|vertex|kM2Vs_Diffuse_T1_T2_T1"
    "m2_combiners.slang|vsM2Diffuse_T1_T2_T3|vertex|kM2Vs_Diffuse_T1_T2_T3"
    "m2_combiners.slang|psM2Combiners_Opaque|fragment|kM2Ps_Combiners_Opaque"
    "m2_combiners.slang|psM2Combiners_Mod|fragment|kM2Ps_Combiners_Mod"
    "m2_combiners.slang|psM2Combiners_Opaque_Mod|fragment|kM2Ps_Combiners_Opaque_Mod"
    "m2_combiners.slang|psM2Combiners_Opaque_Mod2x|fragment|kM2Ps_Combiners_Opaque_Mod2x"
    "m2_combiners.slang|psM2Combiners_Opaque_Mod2xNA|fragment|kM2Ps_Combiners_Opaque_Mod2xNA"
    "m2_combiners.slang|psM2Combiners_Opaque_Opaque|fragment|kM2Ps_Combiners_Opaque_Opaque"
    "m2_combiners.slang|psM2Combiners_Mod_Mod|fragment|kM2Ps_Combiners_Mod_Mod"
    "m2_combiners.slang|psM2Combiners_Mod_Mod2x|fragment|kM2Ps_Combiners_Mod_Mod2x"
    "m2_combiners.slang|psM2Combiners_Mod_Add|fragment|kM2Ps_Combiners_Mod_Add"
    "m2_combiners.slang|psM2Combiners_Mod_Mod2xNA|fragment|kM2Ps_Combiners_Mod_Mod2xNA"
    "m2_combiners.slang|psM2Combiners_Mod_AddNA|fragment|kM2Ps_Combiners_Mod_AddNA"
    "m2_combiners.slang|psM2Combiners_Mod_Opaque|fragment|kM2Ps_Combiners_Mod_Opaque"
    "m2_combiners.slang|psM2Combiners_Opaque_Mod2xNA_Alpha|fragment|kM2Ps_Combiners_Opaque_Mod2xNA_Alpha"
    "m2_combiners.slang|psM2Combiners_Opaque_AddAlpha|fragment|kM2Ps_Combiners_Opaque_AddAlpha"
    "m2_combiners.slang|psM2Combiners_Opaque_AddAlpha_Alpha|fragment|kM2Ps_Combiners_Opaque_AddAlpha_Alpha"
    "m2_combiners.slang|psM2Combiners_Opaque_Mod2xNA_Alpha_Add|fragment|kM2Ps_Combiners_Opaque_Mod2xNA_Alpha_Add"
    "m2_combiners.slang|psM2Combiners_Mod_AddAlpha|fragment|kM2Ps_Combiners_Mod_AddAlpha"
    "m2_combiners.slang|psM2Combiners_Mod_AddAlpha_Alpha|fragment|kM2Ps_Combiners_Mod_AddAlpha_Alpha"
    "m2_combiners.slang|psM2Combiners_Opaque_Alpha_Alpha|fragment|kM2Ps_Combiners_Opaque_Alpha_Alpha"
    "m2_combiners.slang|psM2Combiners_Opaque_Mod2xNA_Alpha_3s|fragment|kM2Ps_Combiners_Opaque_Mod2xNA_Alpha_3s"
    "m2_combiners.slang|psM2Combiners_Opaque_AddAlpha_Wgt|fragment|kM2Ps_Combiners_Opaque_AddAlpha_Wgt"
    "m2_combiners.slang|psM2Combiners_Mod_Add_Alpha|fragment|kM2Ps_Combiners_Mod_Add_Alpha"
    "m2_combiners.slang|psM2Combiners_Opaque_ModNA_Alpha|fragment|kM2Ps_Combiners_Opaque_ModNA_Alpha"
    "m2_combiners.slang|psM2Combiners_Mod_AddAlpha_Wgt|fragment|kM2Ps_Combiners_Mod_AddAlpha_Wgt"
    "m2_combiners.slang|psM2Combiners_Opaque_Mod_Add_Wgt|fragment|kM2Ps_Combiners_Opaque_Mod_Add_Wgt"
    "m2_combiners.slang|psM2Combiners_Opaque_Mod2xNA_Alpha_UnshAlpha|fragment|kM2Ps_Combiners_Opaque_Mod2xNA_Alpha_UnshAlpha"
    "m2_combiners.slang|psM2Combiners_Mod_Dual_Crossfade|fragment|kM2Ps_Combiners_Mod_Dual_Crossfade"
    "m2_combiners.slang|psM2Combiners_Opaque_Mod2xNA_Alpha_Alpha|fragment|kM2Ps_Combiners_Opaque_Mod2xNA_Alpha_Alpha"
    "m2_combiners.slang|psM2Combiners_Mod_Masked_Dual_Crossfade|fragment|kM2Ps_Combiners_Mod_Masked_Dual_Crossfade"
    "m2_combiners.slang|psM2Combiners_Opaque_Alpha|fragment|kM2Ps_Combiners_Opaque_Alpha"
    "m2_combiners.slang|psM2Guild|fragment|kM2Ps_Guild"
    "m2_combiners.slang|psM2Guild_NoBorder|fragment|kM2Ps_Guild_NoBorder"
    "m2_combiners.slang|psM2Guild_Opaque|fragment|kM2Ps_Guild_Opaque"
    "m2_combiners.slang|psM2Combiners_Mod_Depth|fragment|kM2Ps_Combiners_Mod_Depth"
    "m2_combiners.slang|psM2Combiners_Mod_Mod_Depth|fragment|kM2Ps_Combiners_Mod_Mod_Depth"
    "m2_combiners.slang|psM2Illum|fragment|kM2Ps_Illum"
    "m2_combiners.slang|psM2Combiners_Mod_Mod_Mod_Const|fragment|kM2Ps_Combiners_Mod_Mod_Mod_Const"
    # Debug views: every combiner, by pixel-shader id, at fixed light.
    "m2_combiners.slang|psM2Debug|fragment|kM2Ps_Debug"
    "m2_combiners.slang|psM2Normal|fragment|kM2Ps_Normal"
    "m2_combiners.slang|psM2PrepassOpaque|fragment|kM2Ps_PrepassOpaque"
    "m2_combiners.slang|vsM2Shadow|vertex|kM2Vs_Shadow"
    "m2_combiners.slang|psM2Shadow|fragment|kM2Ps_Shadow"
    # WMO batches: 12.1's `uber` program and its prepasses.
    "wmo_uber.slang|vsWmo|vertex|kWmoVs"
    "wmo_uber.slang|psWmo|fragment|kWmoPs"
    "wmo_uber.slang|psWmoPrepass|fragment|kWmoPsPrepass"
    "wmo_uber.slang|psWmoPrepassOpaque|fragment|kWmoPsPrepassOpaque"
    "wmo_uber.slang|psWmoDebug|fragment|kWmoPsDebug"
    "wmo_uber.slang|vsWmoShadow|vertex|kWmoShadowVs"
    "wmo_uber.slang|psWmoShadow|fragment|kWmoShadowPs"
    "wow_liquid.slang|vsLiquidWater|vertex|kLiquidWaterVs|wmo"
    "wow_liquid.slang|psLiquidWater|fragment|kLiquidWaterPs|wmo"
    "wow_liquid.slang|vsLiquidMagma|vertex|kLiquidMagmaVs|wmo"
    "wow_liquid.slang|psLiquidMagma|fragment|kLiquidMagmaPs|wmo"
    "wow_liquid.slang|vsLiquidProcWater|vertex|kLiquidProcWaterVs|wmo"
    "wow_liquid.slang|psLiquidMediumWater|fragment|kLiquidMediumWaterPs|wmo"
    "wow_detail_doodad.slang|vsDetailDoodad|vertex|kDetailDoodadVs|wmo"
    "wow_detail_doodad.slang|psDetailDoodad|fragment|kDetailDoodadPs|wmo"
    # M3 simple material (M3_SIMPLE_MATERIAL_DESIGN.md): forward and MRT pixel
    # entries share one shading function; the split exists because Vulkan
    # rejects a PS declaring outputs the pass never binds.
    "m3_standard.slang|vsM3Standard|vertex|kM3StandardVS"
    "m3_standard.slang|vsM3StandardSkinned|vertex|kM3StandardSkinnedVS"
    "m3_standard.slang|psM3Standard|fragment|kM3StandardPS"
    "m3_standard.slang|psM3StandardMrt|fragment|kM3StandardMrtPS"
    # Debug views: ShadeM3's terms through debug_view.slang. The MRT twin writes
    # the overridden albedo so the deferred lights agree in the lighting views.
    "m3_standard.slang|psM3StandardDebug|fragment|kM3StandardDebugPS"
    "m3_standard.slang|psM3StandardDebugMrt|fragment|kM3StandardDebugMrtPS"
    # The world-vertex VS: SC2 ribbon strips and particle quads, built on the
    # CPU in world space (sc2::M3WorldVertex), into the shared full material PS
    # (psM3Standard).
    "m3_standard.slang|vsM3World|vertex|kM3WorldVS"
    # The SC2 prepass (linear depth + normal ahead of the scene pass, for the AO
    # and the shadow mask) and the key light's shadow casters.
    "m3_standard.slang|psM3Prepass|fragment|kM3PrepassPS"
    "m3_standard.slang|psM3Caster|fragment|kM3CasterPS"
    # A DIS_ (heat haze): its screen offset into the distortion buffer.
    "m3_standard.slang|psM3DisplaceOffset|fragment|kM3DisplaceOffsetPS"
    # A VOL_: its thickness, then its fog.
    "m3_standard.slang|psM3VolumeThickness|fragment|kM3VolumeThicknessPS"
    "m3_standard.slang|psM3VolumeFog|fragment|kM3VolumeFogPS"
    # A VON_: its far side's depth, then its march through the noise.
    "m3_standard.slang|psM3VolumeNoiseBack|fragment|kM3VolumeNoiseBackPS"
    "m3_standard.slang|psM3VolumeNoise|fragment|kM3VolumeNoisePS"
    # A REF_: the mirror its frame rendered, added over the floor; and that
    # mirror's depth-scaled blur, one axis a pass.
    "m3_standard.slang|psM3Reflection|fragment|kM3ReflectionPS"
    "sc2_reflection_blur.slang|vsSc2ReflectionBlur|vertex|kSc2ReflectionBlurVS"
    "sc2_reflection_blur.slang|psSc2ReflectionBlur|fragment|kSc2ReflectionBlurPS"
    # D3 standard material (Diablo III actors). One PS: the frame is gamma-LDR
    # with no G-buffer, so there is no MRT twin to split off.
    "d3_standard.slang|vsD3Standard|vertex|kD3StandardVS"
    "d3_standard.slang|vsD3StandardSkinned|vertex|kD3StandardSkinnedVS"
    "d3_standard.slang|psD3Standard|fragment|kD3StandardPS"
    # Debug views: both material shapes' terms through debug_view.slang.
    "d3_standard.slang|psD3StandardDebug|fragment|kD3StandardDebugPS"
    # Diablo II Resurrected's plain PBR over the game's maps (milestone 1), with
    # the G-buffer twin an opaque draw writes under the HD-shaped frame.
    "d2r_standard.slang|vsD2rStandard|vertex|kD2rStandardVS|stages"
    "d2r_standard.slang|vsD2rStandardSkinned|vertex|kD2rStandardSkinnedVS|stages"
    "d2r_standard.slang|psD2rStandard|fragment|kD2rStandardPS|stages"
    "d2r_standard.slang|psD2rStandardMrt|fragment|kD2rStandardMrtPS|stages"
    # Its hair program, lit through the material's table (ps_hair_p).
    "d2r_standard.slang|psD2rHair|fragment|kD2rHairPS|stages"
    "d2r_standard.slang|psD2rHairMrt|fragment|kD2rHairMrtPS|stages"
    # Its key-light shadow casters, cut where the colour pass cuts.
    "d2r_standard.slang|psD2rShadowCaster|fragment|kD2rShadowCasterPS|stages"
    # An object effect drawing its model with the effect's material (ModelInstanceTracking).
    "d2r_standard.slang|psD2rFxMesh|fragment|kD2rFxMeshPS|stages"
    # And its vertices pushed by the material's VertexDisplacement.
    "d2r_standard.slang|vsD2rFxTracked|vertex|kD2rFxTrackedVS|stages"
    "d2r_standard.slang|vsD2rFxTrackedSkinned|vertex|kD2rFxTrackedSkinnedVS|stages"
    # Warcraft III's HDR scene onto the back buffer, with no curve.
    "wc3_present.slang|vsWc3Present|vertex|kWc3PresentVS"
    "wc3_present.slang|psWc3Present|fragment|kWc3PresentPS"
    # Diablo II Resurrected's effect material (Diablo_Uber), over cornflakes'
    # quads and a side stream of each particle's material inputs.
    "d2r_fx.slang|vsD2rFx|vertex|kD2rFxVS"
    "d2r_fx.slang|psD2rFx|fragment|kD2rFxPS"
    # And a Mesh renderer's `.model` at each particle, through the same PS.
    "d2r_fx.slang|vsD2rFxMesh|vertex|kD2rFxMeshVS"
    "d2r_fx.slang|vsD2rFxMeshSkinned|vertex|kD2rFxMeshSkinnedVS"
    # And a Decal renderer's box, onto what is drawn or the ground it was laid on.
    "d2r_fx.slang|vsD2rFxDecal|vertex|kD2rFxDecalVS"
    "d2r_fx.slang|psD2rFxDecal|fragment|kD2rFxDecalPS"
    # And a Liquid renderer (Diablo_Liquid): blood, lit, on quads or meshes.
    "d2r_fx.slang|psD2rFxLiquid|fragment|kD2rFxLiquidPS"
    # Diablo IV's opaque standard family over the game's maps (route A), with
    # the G-buffer twin an opaque draw writes for GTAO.
    "d4_standard.slang|vsD4Standard|vertex|kD4StandardVS"
    "d4_standard.slang|vsD4StandardSkinned|vertex|kD4StandardSkinnedVS"
    "d4_standard.slang|psD4Standard|fragment|kD4StandardPS"
    "d4_standard.slang|psD4StandardMrt|fragment|kD4StandardMrtPS"
    "d4_standard.slang|psD4ShadowCaster|fragment|kD4ShadowCasterPS"
    # Its layered family, over d4_standard's vertex stage and lighting.
    "d4_layered.slang|psD4Layered|fragment|kD4LayeredPS|d4"
    "d4_layered.slang|psD4LayeredMrt|fragment|kD4LayeredMrtPS|d4"
    # Its VFX family on meshes, unlit and blended by its pass.
    "d4_vfx.slang|vsD4Vfx|vertex|kD4VfxVS|d4"
    "d4_vfx.slang|vsD4VfxSkinned|vertex|kD4VfxSkinnedVS|d4"
    "d4_vfx.slang|psD4Vfx|fragment|kD4VfxPS|d4"
    # Its particles, through their own program over the VFX family's maps.
    "d4_vfx_particle.slang|vsD4Particle|vertex|kD4ParticleVS|d4"
    "d4_vfx_particle.slang|psD4Particle|fragment|kD4ParticlePS|d4"
    # Its trails and ropes, off the particle stream.
    "d4_vfx_particle.slang|vsD4Trail|vertex|kD4TrailVS|d4"
    "d4_vfx_particle.slang|psD4Trail|fragment|kD4TrailPS|d4"
    # D3 particles. `Billboard.fx` / `ps_legacy` is a four-stage fixed-function
    # chain with a UV transform per stage; the SD program has one texture and no
    # chain at all. See D3_PARTICLE_DESIGN.md §8.
    "d3_particle.slang|vsD3Particle|vertex|kD3ParticleVS"
    "d3_particle.slang|psD3Particle|fragment|kD3ParticlePS"
    "m3_deferred_light.slang|vsM3DeferredLight|vertex|kM3DeferredLightVS"
    "m3_deferred_light.slang|psM3DeferredLight|fragment|kM3DeferredLightPS"
    # StarCraft II's tonemap (hdr.fx + pstonemap.fx), the Sc2Heroes frame's.
    "sc2_tonemap.slang|vsSc2Tonemap|vertex|kSc2TonemapVS"
    "sc2_tonemap.slang|psSc2Tonemap|fragment|kSc2TonemapPS"
    # Its bloom's bright pass; gaussian_blur.slang and blit.slang do the rest.
    "sc2_bloom.slang|vsSc2Bloom|vertex|kSc2BloomVS"
    "sc2_bloom.slang|psSc2BloomDownscale|fragment|kSc2BloomDownscalePS"
    # Its ambient occlusion, the Extreme preset's (psssao.fx), and its blur.
    "sc2_ssao.slang|vsSc2Ssao|vertex|kSc2SsaoVS"
    "sc2_ssao.slang|psSc2Ssao|fragment|kSc2SsaoPS"
    "sc2_ssao.slang|psSc2SsaoBlur|fragment|kSc2SsaoBlurPS"
    # Its anti-aliasing, over the graded picture.
    "sc2_fxaa.slang|vsSc2Fxaa|vertex|kSc2FxaaVS"
    "sc2_fxaa.slang|psSc2Fxaa|fragment|kSc2FxaaPS"
    # Its depth of field (psdof.fx), a model camera's.
    "sc2_dof.slang|vsSc2Dof|vertex|kSc2DofVS"
    "sc2_dof.slang|psSc2DofScene|fragment|kSc2DofScenePS"
    "sc2_dof.slang|psSc2DofCoc|fragment|kSc2DofCocPS"
    "sc2_dof.slang|psSc2DofDepth|fragment|kSc2DofDepthPS"
    "sc2_dof.slang|psSc2DofCocBlur|fragment|kSc2DofCocBlurPS"
    "sc2_dof.slang|psSc2DofDepthBlur|fragment|kSc2DofDepthBlurPS"
    "sc2_dof.slang|psSc2DofMedium|fragment|kSc2DofMediumPS"
    "sc2_dof.slang|psSc2DofLarge|fragment|kSc2DofLargePS"
    "sc2_dof.slang|psSc2Dof|fragment|kSc2DofPS"
    "sc2_dof.slang|psSc2DofCopy|fragment|kSc2DofCopyPS"
    # Diablo II Resurrected's display transform (its SDR table), the Diablo2r frame's.
    "d2r_tonemap.slang|vsD2rTonemap|vertex|kD2rTonemapVS"
    "d2r_tonemap.slang|psD2rTonemap|fragment|kD2rTonemapPS"
    # Diablo IV's display transform (its SDR table), the Diablo4 frame's.
    "d4_tonemap.slang|vsD4Tonemap|vertex|kD4TonemapVS"
    "d4_tonemap.slang|psD4Tonemap|fragment|kD4TonemapPS"
    # Its route B's G-buffer in the debug views (D4_ROUTE_B_PLAN.md P12).
    "d4_game_view.slang|vsD4GameView|vertex|kD4GameViewVS"
    "d4_game_view.slang|psD4GameView|fragment|kD4GameViewPS"
    "d4_game_lights.slang|vsD4GameScreen|vertex|kD4GameScreenVS"
    "d4_game_lights.slang|psD4GameMark|fragment|kD4GameMarkPS"
    "d4_game_lights.slang|psD4GameDepthCopy|fragment|kD4GameDepthCopyPS"
    "d4_game_lights.slang|psD4GameAmbient|fragment|kD4GameAmbientPS"
    "d4_game_lights.slang|psD4GameComposite|fragment|kD4GameCompositePS"
    "d4_game_lights.slang|psD4GameCompositeMrt|fragment|kD4GameCompositeMrtPS"
    "d4_game_lights.slang|psD4GameRefractionCopy|fragment|kD4GameRefractionCopyPS"
    "d4_game_lights.slang|psD4GameCompositeGround|fragment|kD4GameCompositeGroundPS"
    "d4_game_lights.slang|psD4GameSkyTurn|fragment|kD4GameSkyTurnPS"
    "d4_game_decals.slang|vsD4DecalBox|vertex|kD4DecalBoxVS"
    "d4_game_decals.slang|psD4DecalGround|fragment|kD4DecalGroundPS"
    "d4_game_decals.slang|psD4DecalAlbedo|fragment|kD4DecalAlbedoPS"
    "d4_game_display.slang|vsD4GameDisplay|vertex|kD4GameDisplayVS"
    "d4_game_display.slang|psD4GameDisplay|fragment|kD4GameDisplayPS"
    # Its temporal anti-aliasing, on the scene before the distortion.
    "d4_taa.slang|vsD4Taa|vertex|kD4TaaVS"
    "d4_taa.slang|psD4TaaWeightTransparent|fragment|kD4TaaWeightTransparentPS"
    "d4_taa.slang|psD4TaaWeightNone|fragment|kD4TaaWeightNonePS"
    "d4_taa.slang|psD4TaaResolve|fragment|kD4TaaResolvePS"
    "d4_taa.slang|psD4TaaCopy|fragment|kD4TaaCopyPS"
    # Diablo II Resurrected's SMAA (the Anti Aliasing setting), on the scene before bloom.
    "d2r_smaa.slang|vsD2rSmaa|vertex|kD2rSmaaVS"
    "d2r_smaa.slang|psD2rSmaaVelocity|fragment|kD2rSmaaVelocityPS"
    "d2r_smaa.slang|psD2rSmaaEdges|fragment|kD2rSmaaEdgesPS"
    "d2r_smaa.slang|psD2rSmaaBlend|fragment|kD2rSmaaBlendPS"
    "d2r_smaa.slang|psD2rSmaaResolve|fragment|kD2rSmaaResolvePS"
    "d2r_smaa.slang|psD2rSmaaCopy|fragment|kD2rSmaaCopyPS"
    # StarCraft II's screen mask: the key's filtered shadow and the AO.
    "sc2_screen_mask.slang|vsSc2ScreenMask|vertex|kSc2ScreenMaskVS"
    "sc2_screen_mask.slang|psSc2ScreenMask|fragment|kSc2ScreenMaskPS"
    # The ground a StarCraft II model stands on: its shadow, AO and local lights.
    "sc2_ground.slang|vsSc2Ground|vertex|kSc2GroundVS"
    "sc2_ground.slang|psSc2GroundPrepass|fragment|kSc2GroundPrepassPS"
    "sc2_ground.slang|psSc2Ground|fragment|kSc2GroundPS"
    # StarCraft II's lens flares: CPU-built sprites, after the transparents.
    "sc2_lens_flare.slang|vsSc2LensFlare|vertex|kSc2LensFlareVS"
    "sc2_lens_flare.slang|psSc2LensFlare|fragment|kSc2LensFlarePS"
    # StarCraft II's screen-space particles (PAR_ bits 29/30): a run's
    # off-screen target, cut at its threshold, over the scene.
    "sc2_screen_particles.slang|vsSc2ScreenParticles|vertex|kSc2ScreenParticlesVS"
    "sc2_screen_particles.slang|psSc2ScreenParticles|fragment|kSc2ScreenParticlesPS"
    # Debug views (DEBUG_VIEW_DESIGN.md). The WC3 programs pair with the retail
    # HD / SD vertex permutations and import Wc3Shaders for every decode, so they
    # take the `wc3` flag set: its include path and the DX constant-buffer layout
    # the BLS build compiles the programs they stand in for with. The lighting
    # variants exist per shadow map a frame may or may not have bound.
    "wc3_debug.slang|psWc3HdDebug|fragment|kWc3HdDebugPS|wc3"
    "wc3_debug.slang|psWc3HdDebugCsm|fragment|kWc3HdDebugCsmPS|wc3"
    "wc3_debug.slang|psWc3HdDebugCube|fragment|kWc3HdDebugCubePS|wc3"
    "wc3_debug.slang|psWc3HdDebugCsmCube|fragment|kWc3HdDebugCsmCubePS|wc3"
    "wc3_debug.slang|psWc3SdDebug|fragment|kWc3SdDebugPS|wc3"
    "wc3_debug.slang|vsWc3SdDebug|vertex|kWc3SdDebugVS|wc3"
    "wc3_debug.slang|vsWc3SdDebugSkinned|vertex|kWc3SdDebugSkinnedVS|wc3"
    "wc3_debug.slang|psWc3SdDebugNormal|fragment|kWc3SdDebugNormalPS|wc3"
    # Mesh overlay (DEBUG_VIEW_DESIGN.md §9): one pixel entry, and per product a
    # vertex entry per skinning path that imports the product's own vertex code.
    # The `overlay` set silences the constant-buffer overlap the entries take on
    # purpose (the debug view's b3) and tracks the imported product files.
    "mesh_overlay.slang|psMeshOverlay|fragment|kMeshOverlayPS|overlay"
    "m2_overlay.slang|vsM2Overlay|vertex|kM2OverlayVS|overlay"
    "m3_overlay.slang|vsM3Overlay|vertex|kM3OverlayVS|overlay"
    "m3_overlay.slang|vsM3OverlaySkinned|vertex|kM3OverlaySkinnedVS|overlay"
    "d3_overlay.slang|vsD3Overlay|vertex|kD3OverlayVS|overlay"
    "d3_overlay.slang|vsD3OverlaySkinned|vertex|kD3OverlaySkinnedVS|overlay"
    "ow_overlay.slang|vsOwOverlay|vertex|kOwOverlayVS|overlay"
    "ow_overlay.slang|vsOwOverlaySkinned|vertex|kOwOverlaySkinnedVS|overlay"
    "unlit_overlay.slang|vsUnlitOverlay|vertex|kUnlitOverlayVS|overlay"
    "unlit_overlay.slang|vsUnlitOverlaySkinned|vertex|kUnlitOverlaySkinnedVS|overlay"
    "wmo_overlay.slang|vsWmoOverlay|vertex|kWmoOverlayVS|overlay"
    "wc3_overlay.slang|vsWc3HdOverlay|vertex|kWc3HdOverlayVS|wc3"
    "wc3_overlay.slang|vsWc3HdOverlayPalette|vertex|kWc3HdOverlayPaletteVS|wc3"
    "wc3_overlay.slang|vsWc3HdOverlayBoneBuffer|vertex|kWc3HdOverlayBoneBufferVS|wc3"
    "wc3_overlay.slang|vsWc3SdOverlay|vertex|kWc3SdOverlayVS|wc3"
    "wc3_overlay.slang|vsWc3SdOverlaySkinned|vertex|kWc3SdOverlaySkinnedVS|wc3"
    # NOTE: depth of field has no custom shader entry — DofService runs the
    # shipped WC3 depthoffield.bls (GxShaderID DepthOfField) through the BLS
    # shader cache, and reuses the embedded blit (kBlit*) for the round-trip.
)

# The WC3 debug pixel programs that pair with a RETAIL vertex program. On D3D12
# that program is DXIL (shaders/d3d12/), and the runtime will not link SM 6
# with SM 5, so these also build as DXIL. Through the same slangc that builds
# the d3d12 bundles, so both stages spell their semantics the same way.
set(WC3_DXIL_ENTRIES kWc3HdDebugPS kWc3HdDebugCsmPS kWc3HdDebugCubePS kWc3HdDebugCsmCubePS
    kWc3SdDebugPS)

set(SHADER_DXBC_FILES "")
set(SHADER_DXIL_FILES "")
set(SHADER_SPV_FILES  "")
set(SHADER_WGSL_FILES "")
set(SHADER_MTL_FILES  "")

# Overwatch's shaders are built in the submodule and come as bundles
# (scripts/gen-ow-slots.py); its mesh overlay alone is ours, over their vertex code.
set(OW_SHADER_DIR "${CMAKE_CURRENT_SOURCE_DIR}/externals/Wc3Shaders/ow_shaders")
if(NOT EXISTS "${OW_SHADER_DIR}/ow_material.slang")
    message(FATAL_ERROR "externals/Wc3Shaders has no ow_shaders/. "
        "Update the submodule with: git submodule update --init externals/Wc3Shaders")
endif()
set(OW_SHADER_DEPS "")
foreach(module material inputs gear patterns team own_light point sky light nodes)
    list(APPEND OW_SHADER_DEPS "${OW_SHADER_DIR}/ow_${module}.slang")
endforeach()

foreach(entry IN LISTS SHADER_ENTRIES)
    string(REPLACE "|" ";" parts "${entry}")
    list(GET parts 0 src_file)
    list(GET parts 1 entry_name)
    list(GET parts 2 stage)
    list(GET parts 3 var_name)
    # Optional fifth column: a named flag set.
    set(entry_flags "")
    set(entry_spv_flags "")
    set(entry_deps "${SHADER_SRC_DIR}/common.slang" "${SHADER_SRC_DIR}/debug_view.slang"
        "${SHADER_SRC_DIR}/wow_light.slang")
    if(src_file MATCHES "^m3_|^sc2_")
        list(APPEND entry_deps "${SHADER_SRC_DIR}/m3_sidecar.slang" "${SHADER_SRC_DIR}/sc2_shadow_kernel.slang")
    endif()
    list(LENGTH parts part_count)
    if(part_count GREATER 4)
        list(GET parts 4 flag_set)
        if(flag_set STREQUAL "wc3")
            set(entry_flags -I "${CMAKE_CURRENT_SOURCE_DIR}/externals/Wc3Shaders/wc3_shaders"
                -warnings-disable 39001,15205,30056,41016)
            set(entry_spv_flags -fvk-use-dx-layout)
            list(APPEND entry_deps
                "${CMAKE_CURRENT_SOURCE_DIR}/externals/Wc3Shaders/wc3_shaders/wc3_shaders.slang"
                "${SHADER_SRC_DIR}/mesh_overlay.slang")
        elseif(flag_set STREQUAL "wmo")
            set(entry_flags -warnings-disable 39001)
            list(APPEND entry_deps "${SHADER_SRC_DIR}/wmo_uber.slang")
        elseif(flag_set STREQUAL "d4")
            # Diablo IV's families import d4_standard.slang; its particles d4_vfx.slang too.
            list(APPEND entry_deps "${SHADER_SRC_DIR}/d4_standard.slang" "${SHADER_SRC_DIR}/d4_vfx.slang")
        elseif(flag_set STREQUAL "stages")
            # A register number each stage holds its own resource at
            # (d2r_standard's vertex and pixel t11).
            set(entry_flags -warnings-disable 39001)
        elseif(flag_set STREQUAL "overlay")
            set(entry_flags -I "${OW_SHADER_DIR}" -warnings-disable 39001)
            list(APPEND entry_deps "${SHADER_SRC_DIR}/mesh_overlay.slang"
                "${SHADER_SRC_DIR}/m2_combiners.slang" "${SHADER_SRC_DIR}/m3_standard.slang"
                "${SHADER_SRC_DIR}/m3_sidecar.slang" "${SHADER_SRC_DIR}/sc2_shadow_kernel.slang"
                "${SHADER_SRC_DIR}/d3_standard.slang" "${SHADER_SRC_DIR}/unlit.slang"
                "${SHADER_SRC_DIR}/wmo_uber.slang" ${OW_SHADER_DEPS})
        endif()
    endif()

    set(dxbc_path "${SHADER_OUT_DIR}/${var_name}.dxbc")
    set(spv_path  "${SHADER_OUT_DIR}/${var_name}.spv")

    # DXBC is Windows-only: slangc's DXBC backend invokes fxc internally,
    # and fxc.exe ships with the Windows SDK / d3dcompiler — there's no
    # Linux/macOS equivalent. On non-Windows hosts we skip the DXBC step
    # entirely and let embed_shaders.cmake stub the DXBC C++ symbols so
    # the consumer call sites still compile (they're never reached at
    # runtime on platforms without D3D).
    if(WIN32)
        add_custom_command(
            OUTPUT  "${dxbc_path}"
            COMMAND "${SLANGC}" "${SHADER_SRC_DIR}/${src_file}"
                    ${SLANG_COMMON_FLAGS} ${entry_flags}
                    -entry ${entry_name} -stage ${stage}
                    -target dxbc -profile sm_5_0
                    -o "${dxbc_path}"
            DEPENDS "${SHADER_SRC_DIR}/${src_file}"
                    ${entry_deps}
            COMMENT "Slang: ${src_file} [${entry_name}] → ${var_name}.dxbc"
            VERBATIM
        )
        list(APPEND SHADER_DXBC_FILES "${dxbc_path}")

        if(var_name IN_LIST WC3_DXIL_ENTRIES)
            set(dxil_path "${SHADER_OUT_DIR}/${var_name}.dxil")
            add_custom_command(
                OUTPUT  "${dxil_path}"
                COMMAND "${SLANGC}" "${SHADER_SRC_DIR}/${src_file}"
                        ${SLANG_COMMON_FLAGS} ${entry_flags}
                        -entry ${entry_name} -stage ${stage}
                        -target dxil -profile sm_6_0
                        -o "${dxil_path}"
                DEPENDS "${SHADER_SRC_DIR}/${src_file}"
                        ${entry_deps}
                COMMENT "Slang: ${src_file} [${entry_name}] → ${var_name}.dxil"
                VERBATIM
            )
            list(APPEND SHADER_DXIL_FILES "${dxil_path}")
        endif()
    endif()

    # SPIR-V variant for the Vulkan backend. The embed script picks these
    # up alongside the .dxbc blobs and emits a parallel `<var>Spv[]` array
    # in compiled_shaders.h. Compiled here unconditionally — the resulting
    # bytes are unused (and harmless) when WDX_HAS_VULKAN is off.
    add_custom_command(
        OUTPUT  "${spv_path}"
        COMMAND "${SLANGC}" "${SHADER_SRC_DIR}/${src_file}"
                ${SLANG_COMMON_FLAGS} ${entry_flags} ${entry_spv_flags}
                -entry ${entry_name} -stage ${stage}
                -target spirv -profile glsl_450
                -o "${spv_path}"
        DEPENDS "${SHADER_SRC_DIR}/${src_file}"
                ${entry_deps}
        COMMENT "Slang: ${src_file} [${entry_name}] → ${var_name}.spv"
        VERBATIM
    )
    list(APPEND SHADER_SPV_FILES "${spv_path}")

    # WGSL variant for the WebGPU backend. Only emitted when WDX_ENABLE_WEBGPU
    # is on — otherwise the embed script's stub keeps the consumer code
    # type-checking without dragging the slangc invocation into every build.
    if(WDX_ENABLE_WEBGPU)
        set(wgsl_path "${SHADER_OUT_DIR}/${var_name}.wgsl")
        set(wgsl_post "")
        if(entry_spv_flags)
            # The wc3 set: slangc types comparison-sampled textures as colour.
            set(wgsl_post COMMAND "${CMAKE_COMMAND}" "-DWGSL=${wgsl_path}"
                          -P "${SHADER_SRC_DIR}/wgsl_depth_textures.cmake")
        endif()
        add_custom_command(
            OUTPUT  "${wgsl_path}"
            COMMAND "${SLANGC}" "${SHADER_SRC_DIR}/${src_file}"
                    ${SLANG_COMMON_FLAGS} ${entry_flags}
                    -DWGSL_TARGET=1
                    -entry ${entry_name} -stage ${stage}
                    -target wgsl
                    -o "${wgsl_path}"
            ${wgsl_post}
            DEPENDS "${SHADER_SRC_DIR}/${src_file}"
                    ${entry_deps}
            COMMENT "Slang: ${src_file} [${entry_name}] → ${var_name}.wgsl"
            VERBATIM
        )
        list(APPEND SHADER_WGSL_FILES "${wgsl_path}")
    endif()

    # Metal library bytecode for the Metal backend. macOS-only — needs
    # Apple's metal compiler (Xcode's Metal Toolchain). slangc only emits
    # the .metal source; we drive xcrun ourselves because slangc's own
    # metallib backend ignores -mmacosx-version-min and stamps the library
    # with the host toolchain's default OS, which older macOS refuses to
    # load. Pinned to the same 11.0 the Wc3Shaders pipeline uses (metallib
    # 1.2.5, see externals/Wc3Shaders/compile_all_slang.py).
    if(WDX_ENABLE_METAL AND APPLE)
        set(mtl_path "${SHADER_OUT_DIR}/${var_name}.metallib")
        set(mtl_src  "${SHADER_OUT_DIR}/${var_name}.metal")
        set(mtl_air  "${SHADER_OUT_DIR}/${var_name}.air")
        add_custom_command(
            OUTPUT  "${mtl_path}"
            COMMAND "${SLANGC}" "${SHADER_SRC_DIR}/${src_file}"
                    ${SLANG_COMMON_FLAGS} ${entry_flags}
                    -DMETAL_TARGET=1
                    -entry ${entry_name} -stage ${stage}
                    -target metal -profile sm_6_0
                    -o "${mtl_src}"
            COMMAND xcrun metal -c "-mmacosx-version-min=11.0"
                    "${mtl_src}" -o "${mtl_air}"
            COMMAND xcrun metallib "${mtl_air}" -o "${mtl_path}"
            COMMAND ${CMAKE_COMMAND} -E remove "${mtl_air}"
            DEPENDS "${SHADER_SRC_DIR}/${src_file}"
                    ${entry_deps}
            COMMENT "Slang: ${src_file} [${entry_name}] → ${var_name}.metallib"
            VERBATIM
        )
        list(APPEND SHADER_MTL_FILES "${mtl_path}")
    endif()
endforeach()

# Embed every blob: compiled_shaders.h declares them, and the bytes are in a few
# sources WhiteoutFlakesLib compiles once (see DATA_COUNT in the script).
set(COMPILED_SHADERS_H "${SHADER_OUT_DIR}/compiled_shaders.h")
set(COMPILED_SHADERS_DATA_COUNT 16)
set(COMPILED_SHADERS_DATA "")
math(EXPR _wf_last_data "${COMPILED_SHADERS_DATA_COUNT} - 1")
foreach(_i RANGE ${_wf_last_data})
    list(APPEND COMPILED_SHADERS_DATA "${SHADER_OUT_DIR}/compiled_shaders_${_i}.cpp")
endforeach()
# One section per array, so the linker still drops the ones nothing uses.
if(MSVC)
    set(_wf_data_sections /Gw)
else()
    set(_wf_data_sections -fdata-sections)
endif()
set_source_files_properties(${COMPILED_SHADERS_DATA} PROPERTIES
    GENERATED TRUE COMPILE_OPTIONS "${_wf_data_sections}")

# Emscripten has no Vulkan backend, and the SPIR-V twin of every shader is
# ~780 KB the browser can never reach — a quarter of the wasm. Stub the bytes
# there; the symbols still exist, so the per-backend selectors compile.
if(EMSCRIPTEN)
    set(_wf_embed_spv OFF)
else()
    set(_wf_embed_spv ON)
endif()

# The script leaves an unchanged file's time alone, so the stamp is what says it ran.
set(COMPILED_SHADERS_STAMP "${SHADER_OUT_DIR}/compiled_shaders.stamp")
add_custom_command(
    OUTPUT  "${COMPILED_SHADERS_STAMP}"
    BYPRODUCTS "${COMPILED_SHADERS_H}" ${COMPILED_SHADERS_DATA}
    COMMAND "${CMAKE_COMMAND}"
            "-DSHADER_DIR=${SHADER_OUT_DIR}"
            "-DOUTPUT=${COMPILED_SHADERS_H}"
            "-DEMBED_SPV=${_wf_embed_spv}"
            "-DDATA_COUNT=${COMPILED_SHADERS_DATA_COUNT}"
            -P "${SHADER_SRC_DIR}/embed_shaders.cmake"
    COMMAND "${CMAKE_COMMAND}" -E touch "${COMPILED_SHADERS_STAMP}"
    DEPENDS ${SHADER_DXBC_FILES} ${SHADER_DXIL_FILES} ${SHADER_SPV_FILES} ${SHADER_WGSL_FILES}
            ${SHADER_MTL_FILES}
            "${SHADER_SRC_DIR}/embed_shaders.cmake"
    COMMENT "Embedding compiled shaders into compiled_shaders.h"
    VERBATIM
)

add_custom_target(WhiteoutFlakesShaders DEPENDS "${COMPILED_SHADERS_STAMP}")

# ============================================================================
# Embedded resources (build-time: binary file → C++ header with byte array)
# ============================================================================

set(EMBED_OUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/embedded")
file(MAKE_DIRECTORY "${EMBED_OUT_DIR}")

set(TEAM_GLOW_TGA "${CMAKE_CURRENT_SOURCE_DIR}/resources/teamglow.tga")
set(TEAM_GLOW_H   "${EMBED_OUT_DIR}/team_glow_embedded.h")

add_custom_command(
    OUTPUT  "${TEAM_GLOW_H}"
    COMMAND "${CMAKE_COMMAND}"
            "-DINPUT=${TEAM_GLOW_TGA}"
            "-DOUTPUT=${TEAM_GLOW_H}"
            "-DVAR_NAME=kTeamGlowTGA"
            "-DNAMESPACE=whiteout::flakes::io"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/resources/embed_binary.cmake"
    DEPENDS "${TEAM_GLOW_TGA}"
            "${CMAKE_CURRENT_SOURCE_DIR}/resources/embed_binary.cmake"
    COMMENT "Embedding teamglow.tga into team_glow_embedded.h"
    VERBATIM
)

# Roboto-Medium for the ImGui host theme — hinted TTF (vs. ProggyClean bitmap)
# so DPI-scaled UIs stay crisp instead of bilinear-upscaled.
set(ROBOTO_TTF "${CMAKE_CURRENT_SOURCE_DIR}/externals/imgui/misc/fonts/Roboto-Medium.ttf")
set(ROBOTO_H   "${EMBED_OUT_DIR}/roboto_medium_embedded.h")

add_custom_command(
    OUTPUT  "${ROBOTO_H}"
    COMMAND "${CMAKE_COMMAND}"
            "-DINPUT=${ROBOTO_TTF}"
            "-DOUTPUT=${ROBOTO_H}"
            "-DVAR_NAME=kRobotoMediumTTF"
            "-DNAMESPACE=whiteout::flakes::ui"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/resources/embed_binary.cmake"
    DEPENDS "${ROBOTO_TTF}"
            "${CMAKE_CURRENT_SOURCE_DIR}/resources/embed_binary.cmake"
    COMMENT "Embedding Roboto-Medium.ttf into roboto_medium_embedded.h"
    VERBATIM
)

# The application's own icon, for the ribbon's application tile. Embedded
# rather than staged beside the exe because a host that is not the standalone
# viewer — the Max plugin ships as one .dlu — has no asset directory to look in.
set(FLAKES_ICON_PNG "${CMAKE_CURRENT_SOURCE_DIR}/resources/flakes_icon_linux.png")
set(FLAKES_ICON_H   "${EMBED_OUT_DIR}/flakes_icon_embedded.h")

add_custom_command(
    OUTPUT  "${FLAKES_ICON_H}"
    COMMAND "${CMAKE_COMMAND}"
            "-DINPUT=${FLAKES_ICON_PNG}"
            "-DOUTPUT=${FLAKES_ICON_H}"
            "-DVAR_NAME=kFlakesIconPNG"
            "-DNAMESPACE=whiteout::flakes::ui"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/resources/embed_binary.cmake"
    DEPENDS "${FLAKES_ICON_PNG}"
            "${CMAKE_CURRENT_SOURCE_DIR}/resources/embed_binary.cmake"
    COMMENT "Embedding flakes_icon_linux.png into flakes_icon_embedded.h"
    VERBATIM
)

add_custom_target(WhiteoutFlakesEmbedded DEPENDS "${TEAM_GLOW_H}" "${ROBOTO_H}" "${FLAKES_ICON_H}")

# ============================================================================
# Wc3Shaders — opt-in build of the externals/Wc3Shaders Slang reconstruction.
#
# When WDX_BUILD_WC3_SHADERS=ON, drives the submodule's two-step Python
# pipeline (compile_all_slang.py → DXBC + DXIL, then build_bls.py → .bls)
# and copies the resulting BLS bundles next to the standalone exe under
# Shaders/{ps,vs}/. Packing requires the shipped war3.w3mod/shaders/ tree
# (binding-metadata templates), supplied via -DWDX_SHADER_TEMPLATES=<path>.
# Both DXBC (sm 5.0, primary — what the BLS loader reads) and DXIL (sm 6.0,
# kept as raw .dxil under wc3_shaders/slang_out/ for future use) targets
# are produced.
# ============================================================================

option(WDX_BUILD_WC3_SHADERS
    "Compile the externals/Wc3Shaders Slang sources and pack BLS bundles"
    OFF)

# When ON (and WDX_BUILD_WC3_SHADERS is too), a second pass builds a
# parallel set of BLS bundles with full debug symbols (slangc -g2 -O0,
# +emit-spirv-directly) and stages them into standalone/debug_shaders/.
# The renderer loads those instead of standalone/shaders/ when graphics
# debug is on. Roughly doubles the Wc3Shaders compile time and the
# emitted bundles weigh ~865 MB — opt in only when actively debugging
# shaders. Not committed under prebuilt/ for the same size reason.
option(WDX_BUILD_WC3_DEBUG_SHADERS
    "Also build debug-symbol BLS bundles into debug_shaders/"
    OFF)

# Use the pre-baked .bls bundles committed under prebuilt/shaders/ instead of
# re-running slangc. Mutually exclusive with WDX_BUILD_WC3_SHADERS — the
# auto-detect at the bottom of this option block flips it on by default
# whenever the prebuilt dir exists *and* shader compilation is off, which
# covers both the GitHub CI case (slangc isn't installed) and a fresh clone
# without the Vulkan SDK.
option(WDX_USE_PREBUILT_SHADERS
    "Stage the prebuilt/shaders pack instead of running the Slang toolchain"
    OFF)
if(NOT WDX_USE_PREBUILT_SHADERS AND NOT WDX_BUILD_WC3_SHADERS
        AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/prebuilt/shaders")
    set(WDX_USE_PREBUILT_SHADERS ON CACHE BOOL
        "Stage the prebuilt/shaders pack instead of running the Slang toolchain"
        FORCE)
    message(STATUS "Wc3Shaders: WDX_USE_PREBUILT_SHADERS auto-enabled (prebuilt/shaders found)")
endif()
if(WDX_BUILD_WC3_SHADERS AND WDX_USE_PREBUILT_SHADERS)
    message(FATAL_ERROR
        "WDX_BUILD_WC3_SHADERS and WDX_USE_PREBUILT_SHADERS are mutually exclusive — "
        "one runs slangc, the other copies pre-baked bundles. Pick one.")
endif()

# Where the viewer exe lands, spelled without naming the target (a generator
# expression on WhiteoutFlakesStandalone would make Wc3Shaders depend on the
# viewer, which depends on Wc3Shaders). The viewer pins Debug and Release to
# standalone/; multi-config generators put every other config one level below.
if(CMAKE_CONFIGURATION_TYPES)
    set(WDX_VIEWER_EXE_DIR
        "${CMAKE_BINARY_DIR}/standalone/$<$<NOT:$<CONFIG:Debug,Release>>:$<CONFIG>>")
else()
    set(WDX_VIEWER_EXE_DIR "${CMAKE_BINARY_DIR}/standalone")
endif()

# ---- The backends beside Direct3D (Windows) ----
# Here because the staging below asks which of them the build has.
# The Vulkan backend compiles in whenever the Vulkan SDK is installed
# (find_package(Vulkan) succeeds). It targets Vulkan 1.3 + dynamic
# rendering and pulls VMA from the SDK's bundled vk_mem_alloc.h.
find_package(Vulkan QUIET)

# WebGPU/Dawn backend — opt-in (Dawn is a multi-minute first build).
# See WebGPU.md for the design. When ON, fetch a pinned Dawn revision via
# FetchContent and compile in src/gfx/webgpu/*.cpp.
option(WDX_ENABLE_WEBGPU "Enable WebGPU/Dawn backend (fetches Dawn via FetchContent)" OFF)

# Native Metal backend — macOS only. Default ON on Apple platforms so a
# stock checkout on macOS gets a native gfx path without manual flags.
# Forced OFF elsewhere because Metal.framework only ships with Xcode.
if(APPLE)
    option(WDX_ENABLE_METAL "Enable native Metal backend (macOS only)" ON)
else()
    set(WDX_ENABLE_METAL OFF CACHE BOOL "Enable native Metal backend (macOS only)" FORCE)
endif()

# The web build has no viewer to stage beside; its package copies the bundles
# it ships itself (packages/whiteout-js-viewer/package-files.cmake).
if(WDX_USE_PREBUILT_SHADERS AND NOT EMSCRIPTEN)
    set(WDX_PREBUILT_SHADERS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/prebuilt/shaders"
        CACHE PATH "Pre-baked .bls staging tree (mirrors standalone/shaders/ layout)")
    if(NOT EXISTS "${WDX_PREBUILT_SHADERS_DIR}")
        message(FATAL_ERROR
            "WDX_USE_PREBUILT_SHADERS=ON but ${WDX_PREBUILT_SHADERS_DIR} is missing. "
            "Run cmake --build build --target update-prebuilt-shaders against a "
            "tree where WDX_BUILD_WC3_SHADERS=ON to populate it.")
    endif()
    # Stage prebuilt → standalone/shaders so the runtime exe-dir lookup
    # finds them with no extra path config (matches the WDX_BUILD_WC3_SHADERS
    # codegen layout exactly).
    set(_prebuilt_stage "${CMAKE_BINARY_DIR}/standalone/shaders")
    set(_prebuilt_stamp "${CMAKE_CURRENT_BINARY_DIR}/wc3_prebuilt.stamp")
    # Only the bundles of the backends this build has: every package (zip,
    # AppImage, DMG) is made from the stage. ps/ and vs/ are Direct3D 11's, and
    # Direct3D 12 reads them where d3d12/ has no bundle.
    set(_prebuilt_dirs "")
    if(WIN32)
        list(APPEND _prebuilt_dirs ps vs d3d12)
    endif()
    if(Vulkan_FOUND)
        list(APPEND _prebuilt_dirs vulkan)
    endif()
    if(WDX_ENABLE_METAL)
        list(APPEND _prebuilt_dirs metal)
    endif()
    if(WDX_ENABLE_WEBGPU)
        list(APPEND _prebuilt_dirs webgpu)
    endif()
    message(STATUS "Wc3Shaders[prebuilt]: staging ${_prebuilt_dirs}")
    # Every file too: a folder's time moves only with its own entries, so a
    # bundle added deeper (prebuilt/shaders/<api>/<stage>/d4/) would not re-stage.
    set(_prebuilt_files "")
    set(_prebuilt_copies "")
    foreach(_dir IN LISTS _prebuilt_dirs)
        file(GLOB_RECURSE _dir_files CONFIGURE_DEPENDS "${WDX_PREBUILT_SHADERS_DIR}/${_dir}/*")
        list(APPEND _prebuilt_files ${_dir_files})
        list(APPEND _prebuilt_copies
            COMMAND "${CMAKE_COMMAND}" -E copy_directory
                    "${WDX_PREBUILT_SHADERS_DIR}/${_dir}" "${_prebuilt_stage}/${_dir}")
    endforeach()
    add_custom_command(
        OUTPUT  "${_prebuilt_stamp}"
        COMMAND "${CMAKE_COMMAND}" -E rm -rf "${_prebuilt_stage}"
        ${_prebuilt_copies}
        COMMAND "${CMAKE_COMMAND}" -E touch "${_prebuilt_stamp}"
        # Re-stage when any prebuilt file changes (developer pulled new
        # prebuilt/ from git).
        DEPENDS "${WDX_PREBUILT_SHADERS_DIR}" ${_prebuilt_files}
        COMMENT "Wc3Shaders[prebuilt]: staging ${WDX_PREBUILT_SHADERS_DIR} -> ${_prebuilt_stage}"
        VERBATIM)
    # Beside the exe too, for the configs whose exe is not in standalone/
    # (the same reason as the compiled pack's exe stage below).
    set(_prebuilt_exe_stamp "${CMAKE_CURRENT_BINARY_DIR}/wc3_prebuilt_exe_$<CONFIG>.stamp")
    add_custom_command(
        OUTPUT  "${_prebuilt_exe_stamp}"
        COMMAND "${CMAKE_COMMAND}"
                "-DSRC=${_prebuilt_stage}"
                "-DDST=${WDX_VIEWER_EXE_DIR}/shaders"
                "-DSTAMP=${_prebuilt_exe_stamp}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/resources/copy_dir_unless_same.cmake"
        DEPENDS "${_prebuilt_stamp}" "${CMAKE_CURRENT_SOURCE_DIR}/resources/copy_dir_unless_same.cmake"
        COMMENT "Wc3Shaders[prebuilt]: staging the pack beside the viewer exe"
        VERBATIM)
    add_custom_target(Wc3Shaders ALL DEPENDS "${_prebuilt_exe_stamp}")

    # debug_shaders/ is intentionally not prebuilt — the .bls bundles
    # weigh ~865 MB and bloat the repo. Developers who need them flip
    # WDX_BUILD_WC3_SHADERS=ON locally (which also honors
    # WDX_BUILD_WC3_DEBUG_SHADERS=ON to produce standalone/debug_shaders/).
endif()

if(WDX_BUILD_WC3_SHADERS)
    set(WC3_SHADERS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/externals/Wc3Shaders")

    if(NOT EXISTS "${WC3_SHADERS_DIR}/compile_all_slang.py")
        message(FATAL_ERROR
            "WDX_BUILD_WC3_SHADERS=ON but externals/Wc3Shaders/ is empty. "
            "Initialize the submodule with: git submodule update --init externals/Wc3Shaders")
    endif()

    # Default to the locally-vendored war3.w3mod/shaders/ tree at the
    # project root (gitignored). Users can still override with
    # -DWDX_SHADER_TEMPLATES=<path> when their templates live elsewhere.
    if(NOT DEFINED WDX_SHADER_TEMPLATES OR WDX_SHADER_TEMPLATES STREQUAL "")
        set(WDX_SHADER_TEMPLATES "${CMAKE_CURRENT_SOURCE_DIR}/war3.w3mod/shaders"
            CACHE PATH "Path to extracted war3.w3mod/shaders/ BLS templates")
    endif()
    if(NOT EXISTS "${WDX_SHADER_TEMPLATES}")
        message(FATAL_ERROR
            "WDX_SHADER_TEMPLATES does not exist: ${WDX_SHADER_TEMPLATES}\n"
            "Point at an extracted war3.w3mod/shaders/ directory containing "
            "the shipped {ps,vs}/*.bls templates, or place the tree at "
            "${CMAKE_CURRENT_SOURCE_DIR}/war3.w3mod/shaders/ to use the default.")
    endif()

    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    message(STATUS "Wc3Shaders: Python = ${Python3_EXECUTABLE}")
    message(STATUS "Wc3Shaders: BLS templates = ${WDX_SHADER_TEMPLATES}")

    # The Python scripts hardcode their output under <repo>/slang_out and
    # <repo>/bls_out (both gitignored inside the submodule). We use a stamp
    # file pattern for dependency tracking — globs catch source / config
    # changes; the slangc the renderer's debug shaders found is forwarded
    # so we don't need to re-resolve.
    file(GLOB_RECURSE WC3_SLANG_SOURCES
        "${WC3_SHADERS_DIR}/wc3_shaders/*.slang"
        "${WC3_SHADERS_DIR}/custom_shaders/*.slang")
    set(WC3_BUILD_SCRIPTS
        "${WC3_SHADERS_DIR}/compile_all_slang.py"
        "${WC3_SHADERS_DIR}/build_bls.py"
        "${WC3_SHADERS_DIR}/shader_config.py"
        "${WC3_SHADERS_DIR}/wc3_shaders.json"
        "${WC3_SHADERS_DIR}/custom_shaders.json")

    # Optional cache var: semicolon-separated list of shader families to
    # compile. Defaults to empty → compile every family. The compile
    # script's --family flag accepts the same names; only the listed
    # families get re-slang'd, every other family reuses the previous
    # slang_out/<target>/<family>/ output (and BLS bundles).
    set(WDX_WC3_FAMILIES "" CACHE STRING "Wc3Shaders families to re-compile (empty = all)")
    set(WC3_FAMILY_ARGS "")
    if(WDX_WC3_FAMILIES)
        foreach(fam IN LISTS WDX_WC3_FAMILIES)
            list(APPEND WC3_FAMILY_ARGS --family "${fam}")
        endforeach()
        message(STATUS "Wc3Shaders: limiting compile to families: ${WDX_WC3_FAMILIES}")
    endif()

    # Build one variant of the Wc3Shaders pipeline end to end:
    #   compile Slang -> {DXBC, DXIL, SPIR-V}  (compile_all_slang.py)
    #   pack .bls bundles                      (build_bls.py)
    #   stage into the standalone exe's <stage_subdir>/ tree
    #
    # The release variant compiles optimised bytecode into slang_out/ and
    # packs it (with --strip) into shaders/. The debug variant passes
    # --debug to compile_all_slang.py (slangc -g2 -O0, +emit-spirv-directly;
    # output diverted to slang_out_debug/), then packs *without* --strip —
    # stripping would trim the input-signature/debug data we want kept —
    # into debug_shaders/. Both reuse the same .slang sources, the same
    # WC3_FAMILY_ARGS filter, and the same v1.8/v1.14 → flat layout
    # flattening so the renderer's BLS cache only knows two roots:
    # shaders/ and debug_shaders/.
    #
    # Sets ${out_stamp_var} in the caller's scope to the final stage stamp.
    function(wc3_shader_pipeline variant is_debug stage_subdir out_stamp_var)
        if(is_debug)
            set(_compile_extra --debug)
            set(_slang_out "${WC3_SHADERS_DIR}/slang_out_debug")
            set(_bls_out   "${WC3_SHADERS_DIR}/bls_out_debug")
            set(_bls_slang_out_arg --slang-out "${_slang_out}")
            set(_bls_strip_arg)            # debug: keep signatures/debug info
        else()
            set(_compile_extra)            # release: no extra flag
            set(_slang_out "${WC3_SHADERS_DIR}/slang_out")
            set(_bls_out   "${WC3_SHADERS_DIR}/bls_out")
            set(_bls_slang_out_arg)        # build_bls.py defaults to slang_out
            set(_bls_strip_arg --strip)
        endif()

        set(_dxbc  "${CMAKE_CURRENT_BINARY_DIR}/wc3_${variant}_dxbc.stamp")
        set(_dxil  "${CMAKE_CURRENT_BINARY_DIR}/wc3_${variant}_dxil.stamp")
        set(_spirv "${CMAKE_CURRENT_BINARY_DIR}/wc3_${variant}_spirv.stamp")
        set(_wgsl  "${CMAKE_CURRENT_BINARY_DIR}/wc3_${variant}_wgsl.stamp")
        set(_bls   "${CMAKE_CURRENT_BINARY_DIR}/wc3_${variant}_bls.stamp")
        set(_stage "${CMAKE_CURRENT_BINARY_DIR}/wc3_${variant}_stage.stamp")

        add_custom_command(
            OUTPUT  "${_dxbc}"
            COMMAND "${Python3_EXECUTABLE}" "${WC3_SHADERS_DIR}/compile_all_slang.py"
                    --target d3d11 --slangc "${SLANGC}" ${_compile_extra} ${WC3_FAMILY_ARGS}
            COMMAND "${CMAKE_COMMAND}" -E touch "${_dxbc}"
            WORKING_DIRECTORY "${WC3_SHADERS_DIR}"
            DEPENDS ${WC3_SLANG_SOURCES} ${WC3_BUILD_SCRIPTS}
            COMMENT "Wc3Shaders[${variant}]: compiling Slang -> DXBC (d3d11)"
            VERBATIM)

        add_custom_command(
            OUTPUT  "${_dxil}"
            COMMAND "${Python3_EXECUTABLE}" "${WC3_SHADERS_DIR}/compile_all_slang.py"
                    --target d3d12 --slangc "${SLANGC}" ${_compile_extra} ${WC3_FAMILY_ARGS}
            COMMAND "${CMAKE_COMMAND}" -E touch "${_dxil}"
            WORKING_DIRECTORY "${WC3_SHADERS_DIR}"
            DEPENDS ${WC3_SLANG_SOURCES} ${WC3_BUILD_SCRIPTS}
            COMMENT "Wc3Shaders[${variant}]: compiling Slang -> DXIL (d3d12)"
            VERBATIM)

        add_custom_command(
            OUTPUT  "${_spirv}"
            COMMAND "${Python3_EXECUTABLE}" "${WC3_SHADERS_DIR}/compile_all_slang.py"
                    --target vulkan --slangc "${SLANGC_VULKAN}" ${_compile_extra} ${WC3_FAMILY_ARGS}
            COMMAND "${CMAKE_COMMAND}" -E touch "${_spirv}"
            WORKING_DIRECTORY "${WC3_SHADERS_DIR}"
            DEPENDS ${WC3_SLANG_SOURCES} ${WC3_BUILD_SCRIPTS}
            COMMENT "Wc3Shaders[${variant}]: compiling Slang -> SPIR-V (vulkan)"
            VERBATIM)

        # WGSL for the WebGPU backend — only emitted when WDX_ENABLE_WEBGPU
        # is on (the consumer side). compile_all_slang.py writes
        # slang_out/webgpu/<family>/*.wgsl; build_bls.py picks them up
        # automatically and packs them into bls_out_1_14/shaders/{pixel,
        # vertex}/wgsl_1_0/.
        add_custom_command(
            OUTPUT  "${_wgsl}"
            COMMAND "${Python3_EXECUTABLE}" "${WC3_SHADERS_DIR}/compile_all_slang.py"
                    --target webgpu --slangc "${SLANGC_VULKAN}" ${_compile_extra} ${WC3_FAMILY_ARGS}
            COMMAND "${CMAKE_COMMAND}" -E touch "${_wgsl}"
            WORKING_DIRECTORY "${WC3_SHADERS_DIR}"
            DEPENDS ${WC3_SLANG_SOURCES} ${WC3_BUILD_SCRIPTS}
            COMMENT "Wc3Shaders[${variant}]: compiling Slang -> WGSL (webgpu)"
            VERBATIM)

        # Upstream build_bls.py writes two trees:
        #   <output>_1_8/{ps,vs,mtlfs,mtlvs}/*.bls            (Wc3 v1.8 layout)
        #   <output>_1_14/shaders/{pixel,vertex}/<api>/*.bls  (v1.14, WoW-style)
        # where <api> ∈ {dx_5_0, dx_6_0, spv_1_3, …}. The SPIR-V subdir name
        # encodes the slangc-emitted SPIR-V version (1.3 for glsl_450 →
        # Vulkan 1.3).
        set(_bls_out_18 "${_bls_out}_1_8")
        set(_bls_out_14 "${_bls_out}_1_14")
        add_custom_command(
            OUTPUT  "${_bls}"
            COMMAND "${Python3_EXECUTABLE}" "${WC3_SHADERS_DIR}/build_bls.py"
                    --templates "${WDX_SHADER_TEMPLATES}"
                    --output    "${_bls_out}"
                    ${_bls_slang_out_arg}
                    ${_bls_strip_arg}
            COMMAND "${CMAKE_COMMAND}" -E touch "${_bls}"
            WORKING_DIRECTORY "${WC3_SHADERS_DIR}"
            DEPENDS "${_dxbc}" "${_dxil}" "${_spirv}" "${_wgsl}" ${WC3_BUILD_SCRIPTS}
            COMMENT "Wc3Shaders[${variant}]: packing .bls (v1.8 DX + v1.14 DX/SPIR-V/WGSL)"
            VERBATIM)

        # Stage the freshly packed bundles into the standalone exe's output
        # directory the moment Wc3Shaders rebuilds — independently of
        # whether the exe relinks (POST_BUILD on the exe wouldn't fire on a
        # BLS-only change). The standalone exe lands at
        # ${CMAKE_BINARY_DIR}/standalone, so the path is known up front. We
        # flatten the upstream layout into the renderer's path scheme
        # (<root>/{ps,vs,d3d12/ps,d3d12/vs,vulkan/ps,vulkan/vs,metal/ps,metal/vs}/)
        # so the BLS cache only needs to know the two roots shaders/ and
        # debug_shaders/.
        set(_stage_dir "${CMAKE_BINARY_DIR}/standalone/${stage_subdir}")
        # Metal v1.8 bundles — only emitted on macOS where Apple's Metal
        # toolchain is available. compile_all_slang.py auto-adds the
        # metal target on darwin, so the dxbc command above also
        # populates slang_out/metal and build_bls.py packs
        # bls_out_1_8/{mtlfs,mtlvs} in the same run. bls_shader_cache
        # routes GfxApi::Metal → metal/{ps,vs}/.
        set(_extra_stage_cmds "")
        if(APPLE)
            list(APPEND _extra_stage_cmds
                COMMAND "${CMAKE_COMMAND}" -E copy_directory
                        "${_bls_out_18}/mtlfs" "${_stage_dir}/metal/ps"
                COMMAND "${CMAKE_COMMAND}" -E copy_directory
                        "${_bls_out_18}/mtlvs" "${_stage_dir}/metal/vs"
            )
        endif()
        # The Diablo III and IV engine-target bundles are not built here: they
        # come from prebuilt/, where scripts/gen-d{3,4}-retail-slots.py write
        # them together with the slot tables that index them.
        if(NOT is_debug)
            foreach(_d3_dir ps vs d3d12/ps d3d12/vs vulkan/ps vulkan/vs webgpu/ps webgpu/vs metal/ps metal/vs)
                foreach(_d3_game d3 d4)
                    set(_d3_src "${CMAKE_CURRENT_SOURCE_DIR}/prebuilt/shaders/${_d3_dir}/${_d3_game}")
                    if(EXISTS "${_d3_src}")
                        list(APPEND _extra_stage_cmds
                            COMMAND "${CMAKE_COMMAND}" -E copy_directory
                                    "${_d3_src}" "${_stage_dir}/${_d3_dir}/${_d3_game}")
                    endif()
                endforeach()
            endforeach()
        endif()
        add_custom_command(
            OUTPUT  "${_stage}"
            COMMAND "${CMAKE_COMMAND}" -E copy_directory
                    "${_bls_out_18}/ps"                       "${_stage_dir}/ps"
            COMMAND "${CMAKE_COMMAND}" -E copy_directory
                    "${_bls_out_18}/vs"                       "${_stage_dir}/vs"
            COMMAND "${CMAKE_COMMAND}" -E copy_directory
                    "${_bls_out_14}/shaders/pixel/dx_6_0"     "${_stage_dir}/d3d12/ps"
            COMMAND "${CMAKE_COMMAND}" -E copy_directory
                    "${_bls_out_14}/shaders/vertex/dx_6_0"    "${_stage_dir}/d3d12/vs"
            COMMAND "${CMAKE_COMMAND}" -E copy_directory
                    "${_bls_out_14}/shaders/pixel/spv_1_3"    "${_stage_dir}/vulkan/ps"
            COMMAND "${CMAKE_COMMAND}" -E copy_directory
                    "${_bls_out_14}/shaders/vertex/spv_1_3"   "${_stage_dir}/vulkan/vs"
            COMMAND "${CMAKE_COMMAND}" -E copy_directory
                    "${_bls_out_14}/shaders/pixel/wgsl_1_0"   "${_stage_dir}/webgpu/ps"
            COMMAND "${CMAKE_COMMAND}" -E copy_directory
                    "${_bls_out_14}/shaders/vertex/wgsl_1_0"  "${_stage_dir}/webgpu/vs"
            ${_extra_stage_cmds}
            COMMAND "${CMAKE_COMMAND}" -E touch "${_stage}"
            DEPENDS "${_bls}"
            COMMENT "Wc3Shaders[${variant}]: staging BLS bundles into ${_stage_dir}"
            VERBATIM)

        # `standalone/` is not the exe directory for every config: Visual
        # Studio puts RelWithDebInfo / MinSizeRel exes one level below it (see
        # the lang/fonts staging on the viewer target). The viewer reads
        # shaders/ beside its exe and falls back to the game's CASC, so a
        # missed copy renders with the RETAIL shaders instead of this pack.
        # Mirror the stage into the exe directory wherever the two differ.
        set(_exe_stage "${CMAKE_BINARY_DIR}/wc3_${variant}_exe_stage_$<CONFIG>.stamp")
        add_custom_command(
            OUTPUT  "${_exe_stage}"
            COMMAND "${CMAKE_COMMAND}"
                    "-DSRC=${_stage_dir}"
                    "-DDST=${WDX_VIEWER_EXE_DIR}/${stage_subdir}"
                    "-DSTAMP=${_exe_stage}"
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/resources/copy_dir_unless_same.cmake"
            DEPENDS "${_stage}" "${CMAKE_CURRENT_SOURCE_DIR}/resources/copy_dir_unless_same.cmake"
            COMMENT "Wc3Shaders[${variant}]: staging BLS bundles beside the viewer exe"
            VERBATIM)

        set(${out_stamp_var} "${_exe_stage}" PARENT_SCOPE)
    endfunction()

    wc3_shader_pipeline(release FALSE "shaders" WC3_RELEASE_STAGE_STAMP)
    set(WC3_ALL_STAGE_STAMPS "${WC3_RELEASE_STAGE_STAMP}")
    if(WDX_BUILD_WC3_DEBUG_SHADERS)
        wc3_shader_pipeline(debug TRUE "debug_shaders" WC3_DEBUG_STAGE_STAMP)
        list(APPEND WC3_ALL_STAGE_STAMPS "${WC3_DEBUG_STAGE_STAMP}")
    endif()

    add_custom_target(Wc3Shaders ALL DEPENDS ${WC3_ALL_STAGE_STAMPS})

    # `cmake --build build --target update-prebuilt-shaders` re-emits the
    # prebuilt/shaders pack from the freshly-built BLS bundles. Run
    # after touching .slang sources, then `git add prebuilt/` and commit
    # so CI / fresh clones can use WDX_USE_PREBUILT_SHADERS=ON without
    # invoking slangc themselves. debug_shaders/ is not mirrored — they
    # weigh ~865 MB and are local-only.
    set(_prebuilt_dir "${CMAKE_CURRENT_SOURCE_DIR}/prebuilt")
    add_custom_target(update-prebuilt-shaders
        COMMAND "${CMAKE_COMMAND}" -E rm -rf "${_prebuilt_dir}/shaders"
        COMMAND "${CMAKE_COMMAND}" -E copy_directory
                "${CMAKE_BINARY_DIR}/standalone/shaders" "${_prebuilt_dir}/shaders"
        COMMENT "Updating ${_prebuilt_dir}/shaders from latest Wc3Shaders build"
        DEPENDS Wc3Shaders
        VERBATIM)
endif()

# ============================================================================
# Dear ImGui — optional debug UI integration.
#
# When WDX_ENABLE_IMGUI=ON, builds the ImGui core sources as a static lib and
# adds the engine-side BLS-backed renderer adapter (src/renderer/imgui/...) to
# WhiteoutFlakesLib. The renderer uses the engine's imgui.bls shader pair
# (from externals/Wc3Shaders/wc3_shaders/imgui_{vs,ps}.slang) — we do NOT use
# ImGui's own d3d11 / d3d12 / vulkan backends, only its platform backend
# (imgui_impl_glfw) for input.
#
# Hosts that don't call ImGui::CreateContext() pay only the link-time cost of
# the static lib; the engine's per-frame draw hook is a no-op when there is no
# ImGui context. The Max plugin falls in this bucket.
# ============================================================================

option(WDX_ENABLE_IMGUI "Build with Dear ImGui debug UI integration" ON)

if(WDX_ENABLE_IMGUI)
    if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/externals/imgui/imgui.cpp")
        message(FATAL_ERROR
            "WDX_ENABLE_IMGUI=ON but externals/imgui/ is empty. "
            "Initialize the submodule with: git submodule update --init externals/imgui")
    endif()

    add_library(imgui STATIC
        externals/imgui/imgui.cpp
        externals/imgui/imgui_draw.cpp
        externals/imgui/imgui_tables.cpp
        externals/imgui/imgui_widgets.cpp
        externals/imgui/imgui_demo.cpp
    )
    target_include_directories(imgui PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/externals/imgui"
        "${CMAKE_CURRENT_SOURCE_DIR}/externals/imgui/backends"
    )
    set_target_properties(imgui PROPERTIES
        CXX_STANDARD          17
        CXX_STANDARD_REQUIRED ON
    )
    if(MSVC)
        # ImGui targets warning-clean upstream but the engine compiles at /W3
        # with /wd4244 etc. Keep the same suppressions for visual parity.
        target_compile_options(imgui PRIVATE /W3 /EHsc /wd4244 /wd4267)
    endif()

    # ImGui's GLFW platform backend is a separate translation unit so the
    # engine library (which links imgui core) doesn't drag in GLFW. Only
    # the editor compiles it via add_library below.
endif()

# ---- Static library: GFX Service (backend-agnostic abstraction) ----
set(WHITEOUTFLAKES_GFX_SOURCES
    src/gfx/gfx_factory.cpp
)
# D3D11/D3D12 are Windows-only.
if(WIN32)
    list(APPEND WHITEOUTFLAKES_GFX_SOURCES
        src/gfx/d3d11/d3d11_device.cpp
        src/gfx/d3d11/d3d11_command_list.cpp
        src/gfx/d3d12/d3d12_device.cpp
        src/gfx/d3d12/d3d12_command_list.cpp
        src/gfx/d3d12/d3d12_native.cpp
        src/gfx/d3d12/d3d12_resources.cpp
    )
endif()
if(Vulkan_FOUND)
    list(APPEND WHITEOUTFLAKES_GFX_SOURCES
        src/gfx/vulkan/vulkan_device.cpp
        src/gfx/vulkan/vulkan_init.cpp
        src/gfx/vulkan/vulkan_buffer.cpp
        src/gfx/vulkan/vulkan_texture.cpp
        src/gfx/vulkan/vulkan_pipeline.cpp
        src/gfx/vulkan/vulkan_command_list.cpp
        src/gfx/vulkan/vulkan_delete_queue.cpp
        src/gfx/vulkan/vulkan_swap_chain.cpp
        src/gfx/vulkan/vulkan_vma.cpp
    )
endif()
if(WDX_ENABLE_WEBGPU)
    list(APPEND WHITEOUTFLAKES_GFX_SOURCES
        src/gfx/webgpu/webgpu_device.cpp
        src/gfx/webgpu/webgpu_init.cpp
        src/gfx/webgpu/webgpu_buffer.cpp
        src/gfx/webgpu/webgpu_texture.cpp
        src/gfx/webgpu/webgpu_pipeline.cpp
        src/gfx/webgpu/webgpu_command_list.cpp
        src/gfx/webgpu/webgpu_delete_queue.cpp
        src/gfx/webgpu/webgpu_swap_chain.cpp
    )
    if(APPLE)
        # ObjC++ shim that hands Dawn a CAMetalLayer attached to GLFW's
        # NSWindow contentView (Dawn's SurfaceSourceMetalLayer can't be
        # populated from pure C++). Cocoa + QuartzCore are linked further
        # down where the WebGPU target wires up.
        list(APPEND WHITEOUTFLAKES_GFX_SOURCES
            src/gfx/webgpu/webgpu_surface_macos.mm
        )
    endif()
endif()

# Metal backend (Apple only). All Obj-C++ — pure C++ TUs see only the
# PIMPL'd MetalDevice. Framework linkage happens just below where the
# WhiteoutFlakesGfx target is finalized.
set(WHITEOUTFLAKES_GFX_METAL_MM_SOURCES)
if(WDX_ENABLE_METAL AND APPLE)
    set(WHITEOUTFLAKES_GFX_METAL_MM_SOURCES
        src/gfx/metal/metal_device.mm
        src/gfx/metal/metal_init.mm
        src/gfx/metal/metal_command_list.mm
        src/gfx/metal/metal_swap_chain.mm
        src/gfx/metal/metal_surface_macos.mm
        src/gfx/metal/metal_buffer.mm
        src/gfx/metal/metal_texture.mm
        src/gfx/metal/metal_pipeline.mm
        src/gfx/metal/metal_delete_queue.mm
    )
    list(APPEND WHITEOUTFLAKES_GFX_SOURCES
        ${WHITEOUTFLAKES_GFX_METAL_MM_SOURCES}
    )
endif()

add_library(WhiteoutFlakesGfx STATIC ${WHITEOUTFLAKES_GFX_SOURCES})

set_target_properties(WhiteoutFlakesGfx PROPERTIES
    CXX_STANDARD          20
    CXX_STANDARD_REQUIRED ON
)

target_include_directories(WhiteoutFlakesGfx PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_link_libraries(WhiteoutFlakesGfx PUBLIC whiteout_lib)
# D3D libs are Windows-only.
if(WIN32)
    target_link_libraries(WhiteoutFlakesGfx PRIVATE d3d11.lib d3d12.lib dxgi.lib)
endif()
# vulkan-1.dll comes with a graphics driver, and an old Windows has no
# d3d12.dll, nor the CreateDXGIFactory2 the D3D12 device calls in its dxgi.dll:
# loaded on first use, so that a program using this library starts without
# them. gfx::BackendAvailable asks before that first use. Not in a MinGW build,
# whose linker has no such option.
if(MSVC)
    target_link_libraries(WhiteoutFlakesGfx PRIVATE delayimp.lib)
    # 4199: a test that links the library and calls neither.
    target_link_options(WhiteoutFlakesGfx INTERFACE
        /DELAYLOAD:vulkan-1.dll /DELAYLOAD:d3d12.dll /DELAYLOAD:dxgi.dll /IGNORE:4199)
endif()

# Tracy lives on WhiteoutFlakesGfx PUBLIC so consumers of the gfx
# library (the renderer, tools) pick up TRACY_ENABLE transitively and
# their ZoneScoped / TracyVkZone macros expand the same way as ours.
if(WDX_TRACY_LIB)
    target_link_libraries(WhiteoutFlakesGfx PUBLIC ${WDX_TRACY_LIB})
endif()

if(Vulkan_FOUND)
    message(STATUS "WhiteoutFlakesGfx: Vulkan = ${Vulkan_LIBRARIES} "
                   "(SDK=${Vulkan_INCLUDE_DIRS})")
    target_link_libraries(WhiteoutFlakesGfx PRIVATE Vulkan::Vulkan)
    # PUBLIC, like WDX_HAS_WEBGPU / WDX_HAS_METAL below: the C ABI's
    # BackendCompiledIn shim reads it in an expression, not an #if, so it
    # has to be defined for consumers of the library and not just inside it.
    target_compile_definitions(WhiteoutFlakesGfx PUBLIC WDX_HAS_VULKAN=1)
    target_compile_definitions(WhiteoutFlakesGfx PRIVATE
        # vulkan.hpp config: no exceptions, default-dispatch (the dynamic
        # dispatcher would let us use the loader without linking
        # vulkan-1.lib, but we already link it). Result-based error
        # handling keeps with the codebase's no-throw style.
        VULKAN_HPP_NO_EXCEPTIONS
        VULKAN_HPP_NO_SMART_HANDLE
        # Removes the explicit constructors on vk::*CreateInfo / Desc
        # structs so they become aggregates — designated initializers
        # (`{ .field = value }`) become legal. sType is still default-
        # initialised correctly via the in-class initializer.
        VULKAN_HPP_NO_CONSTRUCTORS
        # No built-in DynamicLoader: it dlopens `libvulkan.so` before
        # `libvulkan.so.1`, so an AppImage's bundled loader and the host's dev
        # symlink can both land in one process. vk::raii::Context takes the
        # linked vkGetInstanceProcAddr instead.
        # https://github.com/KhronosGroup/Vulkan-Hpp/blob/main/docs/Configuration.md#vulkan_hpp_enable_dynamic_loader_tool
        VULKAN_HPP_ENABLE_DYNAMIC_LOADER_TOOL=0
    )
    # Platform-specific surface extensions: Win32 surface on Windows; on Linux
    # we drive the surface from GLFW (glfwCreateWindowSurface) which auto-
    # picks XCB/Xlib/Wayland — no platform define needed in the engine itself.
    if(WIN32)
        target_compile_definitions(WhiteoutFlakesGfx PRIVATE
            VK_USE_PLATFORM_WIN32_KHR=1
            NOMINMAX
            WIN32_LEAN_AND_MEAN
        )
    endif()
    # VMA ships under <Vulkan SDK>/Include/vma/vk_mem_alloc.h. The single
    # vulkan_vma.cpp TU defines VMA_IMPLEMENTATION before including it;
    # everywhere else we include without the implementation macro.
    target_include_directories(WhiteoutFlakesGfx PRIVATE
        "${Vulkan_INCLUDE_DIRS}/vma"
    )
else()
    message(STATUS "WhiteoutFlakesGfx: Vulkan SDK not found — Vulkan backend disabled")
    target_compile_definitions(WhiteoutFlakesGfx PUBLIC WDX_HAS_VULKAN=0)
endif()

# ---- WebGPU / Dawn backend ----
#
# Dawn is fetched through eliemichel/WebGPU-distribution rather than
# upstream dawn.googlesource.com. Upstream Dawn runs
# `tools/fetch_dawn_dependencies.py` at configure time, which reads
# Dawn's DEPS file and tries to clone everything — including Chromium
# tooling on chrome-internal.googlesource.com (Google-only). That repo
# triggers a Git Credential Manager prompt and ultimately fails for
# non-Googlers. WebGPU-distribution sidesteps the whole mess by
# downloading prebuilt Dawn binaries (DLLs + headers).
#
# Headers exposed (the prebuilt zip includes all of Dawn's public
# headers + eliemichel's wrapper):
#   <webgpu/webgpu.h>     — Dawn-flavored C API (full surface incl. extensions)
#   <webgpu/webgpu_cpp.h> — Dawn's PascalCase C++ wrapper (the one we use)
#   <webgpu/webgpu.hpp>   — eliemichel's camelCase wrapper (unused)
# We pick webgpu_cpp.h to keep parity with upstream Dawn samples and the
# original FetchContent-from-source attempt — see webgpu_init.cpp for
# the async RequestAdapter / RequestDevice pattern we use instead of
# Dawn's private (and unshipped) dawn::native sync helpers.
if(WDX_ENABLE_WEBGPU)
    if(EMSCRIPTEN)
        # Emscripten ships emdawnwebgpu — Dawn-flavoured WebGPU bindings
        # for the browser. Same <webgpu/webgpu_cpp.h> surface our backend
        # already targets, so the gfx sources compile unchanged modulo the
        # surface-creation and device-acquisition #ifdefs in webgpu_init.cpp
        # and webgpu_swap_chain.cpp. No GLFW link here — JS owns the canvas.
        target_compile_options(WhiteoutFlakesGfx PUBLIC "--use-port=emdawnwebgpu")
        target_link_options(WhiteoutFlakesGfx PUBLIC "--use-port=emdawnwebgpu")
        target_compile_definitions(WhiteoutFlakesGfx PUBLIC WDX_HAS_WEBGPU=1)
        message(STATUS "WhiteoutFlakesGfx: WebGPU enabled "
                       "(Emscripten emdawnwebgpu port)")
    else()
        include(FetchContent)
        # Pin to a specific commit — README warns against tracking branch tip.
        # Bump deliberately; see WebGPU.md §13.
        set(WDX_WEBGPU_DIST_TAG "main" CACHE STRING
            "WebGPU-distribution revision (commit or tag)")
        FetchContent_Declare(webgpu
            GIT_REPOSITORY https://github.com/eliemichel/WebGPU-distribution
            GIT_TAG        ${WDX_WEBGPU_DIST_TAG}
            GIT_SHALLOW    TRUE
        )
        # DAWN backend, prebuilt — no fetch script, no compile.
        set(WEBGPU_BACKEND          DAWN CACHE STRING "" FORCE)
        set(WEBGPU_BUILD_FROM_SOURCE OFF  CACHE BOOL   "" FORCE)
        # WebGPU-distribution selects its prebuilt Dawn slice from
        # CMAKE_SYSTEM_PROCESSOR (its detect_system_architecture()), which
        # ignores CMAKE_OSX_ARCHITECTURES. On a single-arch Apple cross-build
        # — e.g. arm64 on an Intel CI host — that fetches the host's x86_64
        # Dawn and the link fails against the arm64 objects ("found
        # architecture 'x86_64', required architecture 'arm64'"). Point the
        # processor at the requested arch for the fetch, then restore it.
        # Universal (x86_64;arm64) has no single prebuilt: the host's slice
        # is fetched here and the other one is merged in below.
        set(_wdx_saved_proc "${CMAKE_SYSTEM_PROCESSOR}")
        if(APPLE AND CMAKE_OSX_ARCHITECTURES AND NOT CMAKE_OSX_ARCHITECTURES MATCHES ";")
            set(CMAKE_SYSTEM_PROCESSOR "${CMAKE_OSX_ARCHITECTURES}")
        endif()
        FetchContent_MakeAvailable(webgpu)
        set(CMAKE_SYSTEM_PROCESSOR "${_wdx_saved_proc}")

        # Universal build: fetch the slice the distribution did not and lipo
        # it into the fetched dylib in place. In place because the imported
        # dawn::webgpu_dawn target is scoped to the distribution's directory,
        # so its location cannot be repointed from here.
        if(APPLE AND CMAKE_OSX_ARCHITECTURES MATCHES ";")
            execute_process(COMMAND lipo -archs "${WEBGPU_RUNTIME_LIB}"
                OUTPUT_VARIABLE _wdx_dawn_have OUTPUT_STRIP_TRAILING_WHITESPACE)
            if(NOT _wdx_dawn_have MATCHES " ")
                if(_wdx_dawn_have STREQUAL "arm64")
                    set(_wdx_dawn_other "x64")
                else()
                    set(_wdx_dawn_other "aarch64")
                endif()
                FetchContent_Declare(wdx_dawn_other
                    URL "${DAWN_BINARY_MIRROR}/releases/download/chromium%2F${DAWN_VERSION}/Dawn-${DAWN_VERSION}-macos-${_wdx_dawn_other}-Release.zip")
                FetchContent_MakeAvailable(wdx_dawn_other)
                execute_process(
                    COMMAND lipo -create "${WEBGPU_RUNTIME_LIB}"
                            "${wdx_dawn_other_SOURCE_DIR}/lib/libwebgpu_dawn.dylib"
                            -output "${WEBGPU_RUNTIME_LIB}.universal"
                    RESULT_VARIABLE _wdx_lipo_rc)
                if(NOT _wdx_lipo_rc EQUAL 0)
                    message(FATAL_ERROR "lipo could not merge the two Dawn slices")
                endif()
                file(RENAME "${WEBGPU_RUNTIME_LIB}.universal" "${WEBGPU_RUNTIME_LIB}")
            endif()
            message(STATUS "WhiteoutFlakesGfx: universal Dawn (arm64 + x86_64)")
        endif()

        message(STATUS "WhiteoutFlakesGfx: WebGPU enabled "
                       "(eliemichel/WebGPU-distribution ${WDX_WEBGPU_DIST_TAG}, prebuilt Dawn)")
        target_link_libraries(WhiteoutFlakesGfx PRIVATE
            webgpu
            # GLFW: the WebGPU swap-chain pulls native handles (Display/Window
            # pair on X11, wl_display/wl_surface on Wayland, NSWindow on
            # macOS) via glfw3native.h. The target is added later via
            # add_subdirectory; CMake defers symbol resolution to generate
            # time so the forward reference resolves cleanly.
            glfw
        )
        target_compile_definitions(WhiteoutFlakesGfx PUBLIC WDX_HAS_WEBGPU=1)
        if(WIN32)
            target_compile_definitions(WhiteoutFlakesGfx PRIVATE
                NOMINMAX
                WIN32_LEAN_AND_MEAN
            )
        elseif(APPLE)
            # SurfaceSourceMetalLayer needs the CAMetalLayer that the .mm
            # shim attaches to the NSWindow contentView — pull in Cocoa for
            # NSWindow/NSView and QuartzCore for CAMetalLayer.
            target_link_libraries(WhiteoutFlakesGfx PRIVATE
                "-framework Cocoa"
                "-framework QuartzCore"
            )
        endif()
    endif()
else()
    target_compile_definitions(WhiteoutFlakesGfx PUBLIC WDX_HAS_WEBGPU=0)
endif()

# ---- Metal backend wiring ----
# Frameworks: Metal (id<MTLDevice> + all rendering APIs), QuartzCore
# (CAMetalLayer for the swap chain), Foundation/Cocoa (NSWindow/NSView
# handed in by the host), MetalKit reserved for future MTKTextureLoader use.
# `-fobjc-arc` is scoped to the .mm files only via set_source_files_properties
# so the pure-C++ TUs (factory, etc.) don't see the flag.
if(WDX_ENABLE_METAL AND APPLE)
    target_link_libraries(WhiteoutFlakesGfx PRIVATE
        "-framework Metal"
        "-framework MetalKit"
        "-framework QuartzCore"
        "-framework Foundation"
        "-framework Cocoa"
    )
    target_compile_definitions(WhiteoutFlakesGfx PUBLIC WDX_HAS_METAL=1)
    if(WHITEOUTFLAKES_GFX_METAL_MM_SOURCES)
        set_source_files_properties(${WHITEOUTFLAKES_GFX_METAL_MM_SOURCES}
            PROPERTIES COMPILE_FLAGS "-fobjc-arc"
        )
    endif()
    message(STATUS "WhiteoutFlakesGfx: Metal backend enabled")
else()
    target_compile_definitions(WhiteoutFlakesGfx PUBLIC WDX_HAS_METAL=0)
endif()

if(MSVC)
    target_compile_options(WhiteoutFlakesGfx PRIVATE
        /W3 /EHsc
        /wd4100 /wd4127 /wd4244 /wd4267
    )
endif()

# ---- Renderer-native coordinate system (compile-time knob) ----
set(WDX_DEFAULT_COORD_SPACE "Blizzard" CACHE STRING
    "Renderer-native coordinate system. Valid values: Blizzard, Max.")
set_property(CACHE WDX_DEFAULT_COORD_SPACE PROPERTY STRINGS "Blizzard" "Max")

# ---- Static library: standalone renderer + MDX adapter ----
add_library(WhiteoutFlakesLib STATIC
    src/renderer/animation/actor_eval.cpp
    src/renderer/animation/animation_driver.cpp
    src/renderer/animation/clip_playlist.cpp
    # A host's face written into the sampled bones (FACE_PLAYER_DESIGN.md §3).
    src/renderer/animation/face_pose_step.cpp
    src/renderer/frame_ticker.cpp
    src/renderer/model/model_loader.cpp
    src/renderer/model/restyle.cpp
    src/renderer/model/model_template.cpp
    src/renderer/model/model_template_manager.cpp
    src/renderer/model/render_model.cpp
    src/renderer/render_pipeline.cpp
    src/renderer/frame_capture.cpp
    src/renderer/render_service.cpp
    src/renderer/core/render_detail.cpp
    src/renderer/core/render_profile.cpp
    src/renderer/profiles/wc3/wc3_classify.cpp
    src/renderer/profiles/wc3/wc3_lighting_frame.cpp
    src/renderer/profiles/wc3/wc3_post_config.cpp
    src/renderer/profiles/wc3/wc3_fog_service.cpp
    src/renderer/profiles/wc3/wc3_debug_programs.cpp
    src/renderer/core/mesh_overlay.cpp
    src/renderer/core/d4_display.cpp
    src/renderer/core/sc2_display.cpp
    src/renderer/core/weight_slots.cpp
    src/renderer/animation/live_skin.cpp
    src/renderer/mesh_overlay/mesh_overlay_renderer.cpp
    src/renderer/shading/surface_pass.cpp
    src/renderer/shading/unlit_shading.cpp
    src/renderer/render_target.cpp
    src/renderer/scene_manager.cpp
    src/renderer/coordinate_system.cpp
    src/renderer/assets/sampler_asset_manager.cpp
    src/renderer/assets/texture_asset_manager.cpp
    src/io/sc2/sc2_terrain_data.cpp
    src/renderer/assets/replaceable_texture_manager.cpp
    src/renderer/assets/asset_fetch.cpp
    src/renderer/assets/asset_manager.cpp
    src/renderer/assets/env_cube_texture.cpp
    src/renderer/debug/debug_renderer.cpp
    src/renderer/debug/overlay_image_pass.cpp
    src/renderer/debug/draw_trace.cpp
    src/renderer/debug/draw_trace_hooks.cpp
    src/renderer/effects/event_emitter_pool.cpp
    src/renderer/ribbon/ribbon_emitter.cpp
    src/renderer/ribbon/ribbon_desc.cpp
    src/renderer/ribbon/ribbon_tick_sc2.cpp
    src/renderer/ribbon/ribbon_build.cpp
    src/renderer/ribbon/ribbon_forecast.cpp
    src/renderer/ribbon/ribbon_stages_sc2.cpp
    src/renderer/ribbon/ribbon_service.cpp
    src/renderer/ribbon/wow_ribbon_service.cpp
    src/renderer/sc2/sc2_element.cpp
    src/renderer/sc2/sc2_force_field.cpp
    src/renderer/sc2/sc2_rng.cpp
    src/renderer/sc2/sc2_projector_life.cpp
    src/renderer/sc2/sc2_splat.cpp
    src/renderer/sc2/sc2_lens_flare.cpp
    src/renderer/sc2/sc2_mirror.cpp
    src/renderer/sc2/sc2_screen_particles.cpp
    src/renderer/effects/spn_spawner.cpp
    src/renderer/effects/sc2_event_player.cpp
    src/renderer/corn_effects/corn_effects_emitter.cpp
    src/renderer/corn_effects/corn_render_inputs.cpp
    src/renderer/corn_effects/corn_effects_gfx_backend.cpp
    src/renderer/corn_effects/corn_effects_resource_providers.cpp
    src/renderer/corn_effects/corn_effects_service.cpp
    src/renderer/corn_effects/d2r_fx_draw.cpp
    src/renderer/corn_effects/d2r_fx_material.cpp
    # The D2R effects light as the D2R models do, D2R loading or not.
    src/renderer/profiles/diablo2r/d2r_light_rig.cpp
    ${CORNFLAKES_SOURCES}
    # The particle module, by folder: the shared base and its WC3/WoW dialect,
    # the SC2 dialect, the D3 emitter, the output side, and the service seam.
    src/renderer/particle/base/child_model_emitter.cpp
    src/renderer/particle/base/model_particle_emitter.cpp
    src/renderer/particle/base/particle2_emitter.cpp
    src/renderer/particle/base/particle_adapters_wc3_m2.cpp
    src/renderer/particle/base/particle_curve.cpp
    src/renderer/particle/base/particle_pool.cpp
    src/renderer/particle/base/particle_shape.cpp
    src/renderer/particle/base/trail_set.cpp
    src/renderer/particle/sc2/particle2_emitter_sc2.cpp
    src/renderer/particle/sc2/particle_adapters_sc2.cpp
    src/renderer/particle/sc2/particle_stages_sc2_model.cpp
    src/renderer/particle/sc2/sc2_compose.cpp
    src/renderer/particle/sc2/sc2_kernels_build.cpp
    src/renderer/particle/sc2/sc2_kernels_emit.cpp
    src/renderer/particle/sc2/sc2_kernels_move.cpp
    src/renderer/particle/sc2/sc2_kernels_spawn.cpp
    src/renderer/particle/sc2/sc2_model_particle_emitter.cpp
    src/renderer/particle/sc2/sc2_tick.cpp
    src/renderer/particle/d3/d3_birth.cpp
    src/renderer/particle/d3/d3_emit_shape.cpp
    src/renderer/particle/d3/d3_emitter.cpp
    src/renderer/particle/d3/d3_emitter_desc.cpp
    src/renderer/particle/d3/d3_motion.cpp
    src/renderer/particle/d3/d3_path.cpp
    src/renderer/particle/d3/d3_quad_build.cpp
    src/renderer/particle/d3/d3_uv_state.cpp
    src/renderer/particle/output/multitex_particle_service.cpp
    src/renderer/particle/output/particle_geometry.cpp
    src/renderer/particle/output/particle_trace.cpp
    src/renderer/particle/emitter_factory.cpp
    src/renderer/particle/particle_service.cpp
    src/renderer/effects/splat_service.cpp
    src/renderer/dnc/dnc_asset.cpp
    src/renderer/dnc/dnc_cache.cpp
    src/renderer/dnc/dnc_catalog.cpp
    src/renderer/dnc/dnc_service.cpp
    src/renderer/shadow/shadow_service.cpp
    src/renderer/shadow/key_shadow_frame.cpp
    src/renderer/shadow/shadow_pass.cpp
    src/renderer/gtao/gtao_service.cpp
    src/renderer/assao/assao_service.cpp
    src/renderer/dof/dof_service.cpp
    src/renderer/refraction/refraction_service.cpp
    src/renderer/depth_copy/depth_copy_service.cpp
    src/renderer/distortion/distortion_service.cpp
    src/renderer/post_process/post_process_service.cpp
    src/renderer/post_process/cmaa_service.cpp
    src/renderer/bls/bls_container.cpp
    src/renderer/bls/bls_shader_cache.cpp
    src/renderer/bls/bls_permuter.cpp
    src/renderer/bls/bls_program.cpp
    src/renderer/bls/bls_pso_builder.cpp
    src/renderer/bls/bls_pso_trace.cpp
    src/renderer/bls/bls_mat_params.cpp
    src/renderer/bls/layer_material.cpp
    src/renderer/bls/bls_frame.cpp
    src/renderer/bls/bls_draw_helpers.cpp
    src/renderer/ibl/split_sum.cpp
    src/renderer/ibl/env_probe.cpp
    src/io/mdx_animation.cpp
    src/io/mdx_model_adapter.cpp
    src/io/team_glow_data.cpp
    src/io/file_resolver.cpp
    src/io/file_content_provider.cpp
    src/io/install_ref.cpp
    # Per-game storage: what each product opens and how it spells a path.
    # The CASC / MPQ sources compile to nothing when their backend is off.
    src/io/worker_pool.cpp
    src/io/storage/storage_paths.cpp
    src/io/storage/install_locator.cpp
    # Diablo IV's storage names; the browser classifies by them whatever is enabled.
    src/io/d4/d4_paths.cpp
    src/io/storage/install_builds.cpp
    src/io/storage/casc_registry.cpp
    src/io/storage/casc_source.cpp
    src/io/storage/mpq_source.cpp
    src/io/storage/game_storage.cpp
    src/io/storage/game_rules.cpp
    src/io/fetch_content_provider.cpp
    src/io/content_provider.cpp
    src/io/read_files.cpp
    src/io/progress.cpp
    src/io/load_task.cpp
    src/io/path_utf8.cpp
    src/io/replaceable_paths.cpp
    src/io/wc3/replaceable_resolver.cpp
    src/io/event_data.cpp
    src/io/sc2/sc2_event_data.cpp
    src/io/sc2/sc2_event_options.cpp
    src/io/sc2/sc2_sound_data.cpp
    src/io/slk.cpp
    src/io/texture_image_usage.cpp
    # WEM save/load. Unconditional, unlike the three formats below: the module
    # is in whiteout_lib whatever this build enables, the profiles a `.wem` can
    # be opened as are exactly what WDX_ENABLE_M2 / _M3 / _D3 leave reachable,
    # and wem_profiles.cpp is what states that. See WEM_INTEGRATION_DESIGN.md.
    src/io/wem/wem_profiles.cpp
    src/io/wem/wem_replaceables.cpp
    src/io/wem/wem_import.cpp
    src/io/wem/wem_export.cpp
    src/io/wem/interchange_import.cpp
    src/io/wem/reference_paths.cpp
    src/io/wem/adapter_wem_export.cpp
    src/io/wem/uv_raster.cpp
    src/public_api/renderer_api.cpp
)

# `.m2`, opt-in. The sources are added rather than compiled-out with an #if so
# that turning the option on is the only thing that ever builds them — a
# half-implemented format should not cost compile time in a release viewer.
if(WDX_ENABLE_M2)
    target_sources(WhiteoutFlakesLib PRIVATE
        src/io/m2/m2_animation.cpp
        src/io/m2/m2_model_adapter.cpp
        src/io/m2/m2_wem_export.cpp
        src/io/wow/animation_data_table.cpp
        src/io/wow/bone_wind_table.cpp
        src/io/wow/character_appearance.cpp
        src/io/wow/character_equipment.cpp
        src/io/wow/character_geosets.cpp
        src/io/wow/chr_customization_table.cpp
        src/io/wow/character_roster.cpp
        src/io/wow/client_table.cpp
        src/io/wow/creature_skin_table.cpp
        src/io/wow/helmet_anim_scaling_table.cpp
        src/io/wow/item_appearance_table.cpp
        src/io/wow/item_catalogue.cpp
        src/io/wow/light_tables.cpp
        src/io/wow/old_body.cpp
        src/io/wow/particle_color_table.cpp
        src/io/wow/place_names.cpp
        src/io/wow/wind_settings_table.cpp
        src/io/wow/wmo_model_adapter.cpp
        src/renderer/profiles/wow/m2_lighting.cpp
        src/renderer/profiles/wow/m2_lod.cpp
        src/renderer/profiles/wow/m2_material.cpp
        src/renderer/profiles/wow/m2_shader_select.cpp
        src/renderer/profiles/wow/m2_shading.cpp
        src/renderer/profiles/wow/m2_decal.cpp
        src/renderer/profiles/wow/m2_sort.cpp
        src/renderer/profiles/wow/m2_surface_table.cpp
        src/renderer/profiles/wow/wmo_camera.cpp
        src/renderer/profiles/wow/wmo_lights.cpp
        src/renderer/profiles/wow/wmo_liquid.cpp
        src/renderer/profiles/wow/wmo_detail_doodads.cpp
        src/renderer/profiles/wow/wmo_cull.cpp
        src/renderer/profiles/wow/wmo_doodads.cpp
        src/renderer/profiles/wow/wmo_material.cpp
        src/renderer/profiles/wow/wmo_shading.cpp
        src/renderer/profiles/wow/wmo_surface_table.cpp
        src/renderer/profiles/wow/wow_character_appearance.cpp
        src/renderer/model/wow_restyle.cpp
        src/renderer/profiles/wow/wow_replaceable_textures.cpp
        src/renderer/profiles/wow/wow_vegetation.cpp
        src/renderer/profiles/wow/wow_ground_align.cpp
        src/renderer/profiles/wow/wow_wind.cpp
        src/renderer/profiles/wow/wow_light_buffer.cpp
        src/renderer/profiles/wow/wow_shadow.cpp
        src/renderer/profiles/wow/wow_shadow_service.cpp
        src/renderer/profiles/wow/wow_shadow_mask.cpp
        src/renderer/profiles/wow/wow_assao.cpp
        src/renderer/profiles/wow/wow_sun_query.cpp
        src/renderer/profiles/wow/wow_zone_light.cpp
    )
    # Only the `.m2` path reads client databases, so the dependency is scoped
    # to the option that turns that path on.
    if(TARGET whiteout_database)
        target_link_libraries(WhiteoutFlakesLib PUBLIC whiteout_database)
    else()
        message(FATAL_ERROR "WDX_ENABLE_M2=ON needs WHITEOUT_ENABLE_DATABASE=ON.")
    endif()

    target_compile_definitions(WhiteoutFlakesLib PUBLIC WDX_ENABLE_M2=1)
    message(STATUS "WhiteoutFlakes: .m2 loading ENABLED (materials + combiners + animation)")
endif()

# `.m3`, opt-in on the same terms.
if(WDX_ENABLE_M3)
    target_sources(WhiteoutFlakesLib PRIVATE
        src/io/m3/m3_model_adapter.cpp
        src/io/m3/m3_effect_bounds.cpp
        src/io/m3/m3_animation.cpp
        src/io/m3/m3_billboard.cpp
        src/io/m3/m3_pose_solvers.cpp
        src/io/sc2/sc2_light_data.cpp
        src/renderer/profiles/sc2_heroes/m3_noise_volume.cpp
        src/renderer/profiles/sc2_heroes/m3_standard_shading.cpp
        src/renderer/profiles/sc2_heroes/m3_surface_table.cpp
        src/renderer/profiles/sc2_heroes/sc2_light_rig.cpp
        src/renderer/profiles/sc2_heroes/sc2_local_lights.cpp
        src/renderer/profiles/sc2_heroes/sc2_model_catalog.cpp
        src/renderer/profiles/sc2_heroes/sc2_shadow.cpp
        src/renderer/profiles/sc2_heroes/sc2_ground.cpp
        src/renderer/sc2/m3_deferred_light_service.cpp
        src/renderer/sc2/sc2_dof_service.cpp
        src/renderer/sc2/sc2_fxaa_service.cpp
        src/renderer/sc2/sc2_ssao_service.cpp
    )
    target_compile_definitions(WhiteoutFlakesLib PUBLIC WDX_ENABLE_M3=1)
    message(STATUS "WhiteoutFlakes: .m3 loading ENABLED")
endif()

# Diablo III actors, opt-in on the same terms.
if(WDX_ENABLE_D3)
    target_sources(WhiteoutFlakesLib PRIVATE
        src/io/d3/d3_asset_provider.cpp
        src/io/d3/d3_model_adapter.cpp
        src/io/d3/d3_effect_resolver.cpp
        src/io/d3/d3_item_registry.cpp
        src/io/d3/d3_cosmetics.cpp
        src/io/d3/d3_plain_looks.cpp
        src/io/d3/d3_weapon_class.cpp
        src/io/d3/d3_wem_export.cpp
        src/io/d3/d3_particle_adapter.cpp
        src/io/d3/d3_program_key.cpp
        src/io/d3/d3_sno_cache.cpp
        src/renderer/effects/d3_attachment_pool.cpp
        src/renderer/profiles/diablo3/d3_character_appearance.cpp
        # Collision primitives as DATA — no solver, so it is not behind
        # WDX_ENABLE_PHYSICS. It is also the cheapest test of the shape decode.
        src/renderer/profiles/diablo3/d3_collision.cpp
        src/renderer/profiles/diablo3/d3_core_textures.cpp
        src/renderer/profiles/diablo3/d3_light_rig.cpp
        src/renderer/profiles/diablo3/d3_particle_shading.cpp
        src/renderer/profiles/diablo3/d3_projected_layer.cpp
        src/renderer/profiles/diablo3/d3_retail_programs.cpp
        src/renderer/profiles/diablo3/d3_standard_shading.cpp
        src/renderer/profiles/diablo3/d3_surface_table.cpp
    )
    target_compile_definitions(WhiteoutFlakesLib PUBLIC WDX_ENABLE_D3=1)
    message(STATUS "WhiteoutFlakes: Diablo III actor loading ENABLED")
endif()

# Diablo II Resurrected, opt-in on the same terms.
if(WDX_ENABLE_D2R)
    target_sources(WhiteoutFlakesLib PRIVATE
        src/io/d2r/d2r_animation.cpp
        src/io/d2r/d2r_asset_cache.cpp
        src/io/d2r/d2r_hair_table.cpp
        src/io/d2r/d2r_model_adapter.cpp
        src/io/d2r/d2r_paths.cpp
        src/io/d2r/d2r_unit_assembly.cpp
        src/io/d2r/d2r_wem_export.cpp
        src/renderer/model/d2r_restyle.cpp
        src/renderer/profiles/diablo2r/d2r_antialiasing.cpp
        src/renderer/profiles/diablo2r/d2r_standard_shading.cpp
        src/renderer/profiles/diablo2r/d2r_surface_table.cpp
        src/renderer/profiles/diablo2r/d2r_unit_appearance.cpp
    )
    target_compile_definitions(WhiteoutFlakesLib PUBLIC WDX_ENABLE_D2R=1)
    message(STATUS "WhiteoutFlakes: Diablo II Resurrected loading ENABLED")
endif()

# Overwatch, opt-in on the same terms.
if(WDX_ENABLE_OVERWATCH)
    target_sources(WhiteoutFlakesLib PRIVATE
        src/io/ow/ow_animation.cpp
        src/io/ow/ow_color_work.cpp
        src/io/ow/ow_assembly.cpp
        src/io/ow/ow_asset_cache.cpp
        src/io/ow/ow_catalog.cpp
        src/io/ow/ow_clip_roles.cpp
        src/io/ow/ow_environment.cpp
        src/io/ow/ow_files.cpp
        src/io/ow/ow_heroes.cpp
        src/io/ow/ow_families.cpp
        src/io/ow/ow_game_program.cpp
        src/io/ow/ow_graphs.cpp
        src/io/ow/ow_material.cpp
        src/io/ow/ow_model_adapter.cpp
        src/io/ow/ow_names.cpp
        src/io/ow/ow_paths.cpp
        src/io/ow/ow_placements.cpp
        src/io/ow/ow_skins.cpp
        src/io/ow/ow_texture.cpp
        src/io/ow/ow_wem_export.cpp
        src/io/ow/ow_wem_maps.cpp
        src/io/smart/ow/ow_listed.cpp
        src/renderer/profiles/overwatch/ow_game_constants.cpp
        src/renderer/profiles/overwatch/ow_game_gbuffer.cpp
        src/renderer/profiles/overwatch/ow_shaders.cpp
        src/renderer/profiles/overwatch/ow_gbuffer.cpp
        src/renderer/profiles/overwatch/ow_material_constants.cpp
        src/renderer/profiles/overwatch/ow_standard_shading.cpp
        src/renderer/profiles/overwatch/ow_surface_table.cpp
    )
    target_compile_definitions(WhiteoutFlakesLib PUBLIC WDX_ENABLE_OVERWATCH=1)
    message(STATUS "WhiteoutFlakes: Overwatch loading ENABLED")
endif()

# Diablo IV, opt-in on the same terms.
if(WDX_ENABLE_D4)
    target_sources(WhiteoutFlakesLib PRIVATE
        src/io/d4/d4_animation.cpp
        src/io/d4/d4_asset_cache.cpp
        src/io/d4/d4_effect_resolver.cpp
        src/io/d4/d4_model_adapter.cpp
        src/io/d4/d4_names.cpp
        src/io/d4/d4_particle_adapter.cpp
        src/io/d4/d4_player.cpp
        src/io/d4/d4_texture.cpp
        src/io/d4/d4_wem_body.cpp
        src/io/d4/d4_wem_export.cpp
        src/io/d4/d4_weather.cpp
        src/io/d4/d4_wem_maps.cpp
        src/renderer/model/d4_restyle.cpp
        src/renderer/effects/d4_actor_effects.cpp
        src/renderer/effects/d4_effect_light.cpp
        src/renderer/effects/d4_effect_player.cpp
        src/renderer/particle/d4/d4_chain.cpp
        src/renderer/particle/d4/d4_decal_build.cpp
        src/renderer/particle/d4/d4_emit_shape.cpp
        src/renderer/particle/d4/d4_emit_surface.cpp
        src/renderer/particle/d4/d4_emitter.cpp
        src/renderer/particle/d4/d4_facing.cpp
        src/renderer/particle/d4/d4_material_anim.cpp
        src/renderer/particle/d4/d4_motion.cpp
        src/renderer/particle/d4/d4_path.cpp
        src/renderer/particle/d4/d4_quad_build.cpp
        src/renderer/particle/d4/d4_rope.cpp
        src/renderer/particle/d4/d4_tex_anim.cpp
        src/renderer/particle/d4/d4_trail.cpp
        src/renderer/profiles/diablo4/d4_actor_appearance.cpp
        src/renderer/profiles/diablo4/d4_antialiasing.cpp
        src/renderer/profiles/diablo4/d4_persona.cpp
        src/renderer/profiles/diablo4/d4_game_constants.cpp
        src/renderer/profiles/diablo4/d4_game_display.cpp
        src/renderer/profiles/diablo4/d4_game_forward.cpp
        src/renderer/profiles/diablo4/d4_game_gbuffer.cpp
        src/renderer/profiles/diablo4/d4_game_decals.cpp
        src/renderer/profiles/diablo4/d4_game_lights.cpp
        src/renderer/profiles/diablo4/d4_game_programs.cpp
        src/renderer/profiles/diablo4/d4_game_ripples.cpp
        src/renderer/profiles/diablo4/d4_game_screen_vectors.cpp
        src/renderer/profiles/diablo4/d4_light_rig.cpp
        src/renderer/profiles/diablo4/d4_material_block.cpp
        src/renderer/profiles/diablo4/d4_particle_shading.cpp
        src/renderer/profiles/diablo4/d4_pose_history.cpp
        src/renderer/profiles/diablo4/d4_retail_programs.cpp
        src/renderer/profiles/diablo4/d4_sky_cube.cpp
        src/renderer/profiles/diablo4/d4_standard_shading.cpp
        src/renderer/profiles/diablo4/d4_surface_table.cpp
        src/renderer/profiles/diablo4/d4_tree_wind.cpp
    )
    target_compile_definitions(WhiteoutFlakesLib PUBLIC WDX_ENABLE_D4=1)
    message(STATUS "WhiteoutFlakes: Diablo IV loading ENABLED")
endif()

# ---- Snowball rigid-body physics -----------------------------------------
#
# Everything the option adds is behind WDX_HAS_PHYSICS, and the rigid-body path
# simply does not exist when it is off rather than compiling to a stub.
#
# One engine, four hosts, one profile source file each — WoW's `.phys`,
# StarCraft II's PHRB/PHYJ, Diablo III's and Diablo IV's per-bone collision
# shapes share Snowball and essentially nothing above it (see each file's
# header): four gravity constants and four step policies. Whichever formats are
# enabled bring their own glue; with none of them there is nothing to drive and
# Snowball is not built at all.
if(WDX_ENABLE_PHYSICS AND (WDX_ENABLE_M2 OR WDX_ENABLE_M3 OR WDX_ENABLE_D3 OR WDX_ENABLE_D4))
    add_subdirectory(src/renderer/physics/snowball EXCLUDE_FROM_ALL)
    target_sources(WhiteoutFlakesLib PRIVATE src/renderer/physics/rig_settle.cpp src/renderer/physics/force_fields.cpp)
    if(WDX_ENABLE_M2)
        target_sources(WhiteoutFlakesLib PRIVATE
            src/renderer/profiles/wow/wow_physics.cpp
        )
    endif()
    if(WDX_ENABLE_M3)
        target_sources(WhiteoutFlakesLib PRIVATE
            src/renderer/profiles/sc2_heroes/sc2_physics.cpp
            src/renderer/profiles/sc2_heroes/sc2_cloth.cpp
        )
    endif()
    if(WDX_ENABLE_D3)
        target_sources(WhiteoutFlakesLib PRIVATE
            src/renderer/profiles/diablo3/d3_physics.cpp
            # Cloth is NOT Snowball -- D3's is a game-side solver and the 2.6.2
            # image has no `dmCloth` anything. It sits under this option only
            # because "simulation" is the subsystem a user turns off, not
            # because it links against the engine.
            src/renderer/profiles/diablo3/d3_cloth.cpp
        )
    endif()
    if(WDX_ENABLE_D4)
        target_sources(WhiteoutFlakesLib PRIVATE
            src/renderer/profiles/diablo4/d4_physics.cpp
            src/renderer/profiles/diablo4/d4_cloth.cpp
        )
    endif()
    # Both games' cloth IS Snowball's: dmCloth, which snowball::Cloth reimplements.
    if(WDX_ENABLE_D4 OR WDX_ENABLE_OVERWATCH)
        target_sources(WhiteoutFlakesLib PRIVATE src/renderer/physics/cooked_cloth.cpp)
    endif()
    if(WDX_ENABLE_OVERWATCH)
        target_sources(WhiteoutFlakesLib PRIVATE
            src/renderer/profiles/overwatch/ow_cloth.cpp
            src/renderer/profiles/overwatch/ow_physics.cpp
        )
    endif()
    target_link_libraries(WhiteoutFlakesLib PRIVATE snowball)
    target_compile_definitions(WhiteoutFlakesLib PRIVATE WDX_HAS_PHYSICS=1)
endif()

# Storage browser walks CASC/MPQ/the local filesystem — none of which the
# web build has (WHITEOUT_ENABLE_CASC is forced OFF above).
if(NOT EMSCRIPTEN)
    target_sources(WhiteoutFlakesLib PRIVATE
        src/io/browse_type.cpp
        src/io/name_filter.cpp
        src/io/smart/d3_names.cpp
        src/io/smart/folder_levels.cpp
        src/io/smart/name_folders.cpp
        src/io/smart/name_pattern.cpp
        src/io/smart/read_files.cpp
        src/io/smart/sc2_families.cpp
        src/io/smart/smart_by_name.cpp
        src/io/smart/smart_d3.cpp
        src/io/smart/smart_d4.cpp
        src/io/smart/smart_diablo.cpp
        src/io/smart/smart_heroes.cpp
        src/io/smart/smart_of_game.cpp
        src/io/smart/smart_ow.cpp
        src/io/smart/smart_rows.cpp
        src/io/smart/smart_sc2.cpp
        src/io/smart/smart_text.cpp
        src/io/smart/smart_view_builder.cpp
        src/io/smart/smart_words.cpp
        src/io/smart/storm_names.cpp
        src/io/smart/world_words.cpp
        src/io/storage_browser.cpp
        src/io/storage_join.cpp
        src/io/storage_keep.cpp
        src/io/storage_list.cpp
        src/io/storage_loader.cpp
        src/io/storage_open.cpp
        src/io/storage_sieve.cpp
        src/public_api/storage_browser_api.cpp
    )
    # Diablo II's are sorted by the game's own tables.
    if(WDX_ENABLE_D2R)
        target_sources(WhiteoutFlakesLib PRIVATE
            src/io/smart/smart_d2r.cpp
            src/io/smart/d2r/d2r_name_rows.cpp
            src/io/smart/d2r/d2r_part.cpp
            src/io/smart/d2r/d2r_records.cpp
            src/io/smart/d2r/effects_owners.cpp
            src/io/smart/d2r/sort_effects.cpp
            src/io/smart/d2r/sort_items.cpp
            src/io/smart/d2r/sort_objects.cpp
            src/io/smart/d2r/sort_textures.cpp
            src/io/smart/d2r/sort_units.cpp
            src/io/smart/d2r/sort_world.cpp
            src/io/smart/d2r/units_names.cpp
            src/io/smart/d2r/world_names.cpp
        )
    endif()
    # Diablo IV's are made out of its definitions, read by the `.app` path.
    if(WDX_ENABLE_D4)
        target_sources(WhiteoutFlakesLib PRIVATE
            src/io/smart/d4/creatures_names.cpp
            src/io/smart/d4/d4_name_rows.cpp
            src/io/smart/d4/d4_part.cpp
            src/io/smart/d4/d4_records.cpp
            src/io/smart/d4/effects_cosmetics.cpp
            src/io/smart/d4/effects_models.cpp
            src/io/smart/d4/effects_rules.cpp
            src/io/smart/d4/effects_tables.cpp
            src/io/smart/d4/effects_words.cpp
            src/io/smart/d4/items_names.cpp
            src/io/smart/d4/items_shop.cpp
            src/io/smart/d4/merge_rows.cpp
            src/io/smart/d4/sort_creatures.cpp
            src/io/smart/d4/sort_effects.cpp
            src/io/smart/d4/sort_items.cpp
            src/io/smart/d4/sort_textures.cpp
            src/io/smart/d4/sort_world.cpp
            src/io/smart/d4/world_model.cpp
            src/io/smart/d4/world_names.cpp
            src/io/smart/d4/world_words.cpp
        )
    endif()
    if(WDX_ENABLE_OVERWATCH)
        target_sources(WhiteoutFlakesLib PRIVATE
            src/io/smart/ow/ow_facts.cpp
            src/io/smart/ow/ow_heroes.cpp
            src/io/smart/ow/ow_kinds.cpp
            src/io/smart/ow/ow_name_rows.cpp
            src/io/smart/ow/ow_part.cpp
            src/io/smart/ow/ow_textures.cpp
            src/io/smart/ow/ow_world.cpp
        )
    endif()
    # World of Warcraft's folders are made out of its client databases, which
    # only the `.m2` path reads.
    if(WDX_ENABLE_M2)
        target_sources(WhiteoutFlakesLib PRIVATE
            src/io/smart/smart_wow.cpp
            src/io/smart/wow/creatures_kinds.cpp
            src/io/smart/wow/creatures_titles.cpp
            src/io/smart/wow/creatures_words.cpp
            src/io/smart/wow/effects_name.cpp
            src/io/smart/wow/effects_places.cpp
            src/io/smart/wow/effects_scenes.cpp
            src/io/smart/wow/effects_spells.cpp
            src/io/smart/wow/effects_words.cpp
            src/io/smart/wow/sort_creatures.cpp
            src/io/smart/wow/sort_effects.cpp
            src/io/smart/wow/sort_items.cpp
            src/io/smart/wow/sort_world.cpp
            src/io/smart/wow/word_cutter.cpp
            src/io/smart/wow/world_places.cpp
            src/io/smart/wow/world_tables.cpp
            src/io/smart/wow/world_words.cpp
            src/io/smart/wow/wow_name_rows.cpp
            src/io/smart/wow/wow_names.cpp
            src/io/smart/wow/wow_part.cpp
        )
    endif()
endif()

if(WDX_ENABLE_IMGUI)
    target_sources(WhiteoutFlakesLib PRIVATE
        src/renderer/imgui/flat_layer.cpp
        src/renderer/imgui/imgui_renderer.cpp
    )
endif()

target_sources(WhiteoutFlakesLib PRIVATE ${COMPILED_SHADERS_DATA})
add_dependencies(WhiteoutFlakesLib WhiteoutFlakesShaders WhiteoutFlakesEmbedded)

set_target_properties(WhiteoutFlakesLib PROPERTIES
    CXX_STANDARD          20
    CXX_STANDARD_REQUIRED ON
)

target_include_directories(WhiteoutFlakesLib PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/renderer"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/io"
    "${SHADER_OUT_DIR}"
    "${EMBED_OUT_DIR}"
)
# cornflakes module include layout:
#   src/renderer/corn_effects          → so <cornflakes/interface/...> resolves
#                                    (public headers used by corn-fx host code).
#   cornflakes/internal           → so <cornflakes/...> resolves to the
#                                    private impl-side headers (e.g.
#                                    cornflakes/asset/field_defs.hpp lives at
#                                    cornflakes/internal/cornflakes/asset/...).
target_include_directories(WhiteoutFlakesLib PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src/renderer/corn_effects"
    "${CORNFLAKES_MODULE_DIR}/internal"
)

# cornflakes' core/determinism.hpp asserts CORNFLAKES_DETERMINISM_FLAGS_APPLIED
# is defined as 1 in every TU that includes it. Upstream's INTERFACE target
# also pins MSVC FP semantics to /fp:precise /fp:except- to keep corn-fx
# evaluation bit-deterministic. Since cornflakes is now part of WhiteoutFlakesLib,
# we apply the same flags to the whole library.
target_compile_definitions(WhiteoutFlakesLib PRIVATE
    CORNFLAKES_DETERMINISM_FLAGS_APPLIED=1
)
if(MSVC)
    target_compile_options(WhiteoutFlakesLib PRIVATE /fp:precise /fp:except-)
endif()

target_link_libraries(WhiteoutFlakesLib PUBLIC
    whiteout_lib
    WhiteoutFlakesGfx
)

if(WIN32)
    target_link_libraries(WhiteoutFlakesLib PUBLIC user32.lib gdi32.lib comdlg32.lib)
endif()

target_compile_definitions(WhiteoutFlakesLib PUBLIC
    WDX_DEFAULT_COORD_SPACE=${WDX_DEFAULT_COORD_SPACE}
)

if(WDX_ENABLE_IMGUI)
    target_link_libraries(WhiteoutFlakesLib PUBLIC imgui)
    target_compile_definitions(WhiteoutFlakesLib PUBLIC WDX_ENABLE_IMGUI=1)
else()
    target_compile_definitions(WhiteoutFlakesLib PUBLIC WDX_ENABLE_IMGUI=0)
endif()

if(TARGET whiteout_casc)
    target_link_libraries(WhiteoutFlakesLib PUBLIC whiteout_casc)
endif()

if(TARGET whiteout_mpq)
    target_link_libraries(WhiteoutFlakesLib PUBLIC whiteout_mpq)
endif()

if(MSVC)
    target_compile_options(WhiteoutFlakesLib PRIVATE
        /W3 /EHsc
        /wd4100 /wd4127 /wd4244 /wd4267
    )
endif()

# ---- Throwaway: dump a BLS permute's disassembly ----
# Windows-only: links d3d11.lib + d3dcompiler.lib + includes <d3d11.h>,
# none of which exist outside the Win32 SDK. Skipped under Emscripten and
# on non-Windows hosts so the macOS/Linux gfx build succeeds.
if(WIN32 AND NOT EMSCRIPTEN AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/renderer/bls/bls_reflect_tool.cpp")
  add_executable(BlsReflect
      src/renderer/bls/bls_reflect_tool.cpp
      src/renderer/bls/bls_container.cpp
  )
  set_target_properties(BlsReflect PROPERTIES
      CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON
      RUNTIME_OUTPUT_DIRECTORY         "${CMAKE_BINARY_DIR}/standalone"
      RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/standalone"
  )
  target_include_directories(BlsReflect PRIVATE
      "${CMAKE_CURRENT_SOURCE_DIR}/include"
      "${CMAKE_CURRENT_SOURCE_DIR}/src"
      "${CMAKE_CURRENT_SOURCE_DIR}/src/renderer")
  target_link_libraries(BlsReflect PRIVATE whiteout_lib d3d11.lib d3dcompiler.lib)
  if(MSVC)
    target_compile_options(BlsReflect PRIVATE /W3 /EHsc /wd4100 /wd4127 /wd4244 /wd4267)
  endif()
endif()

# ---- Throwaway: extract Diablo III's shader tree out of CASC ----
# Needs nothing but whiteout_casc, so it builds on any host that configured
# with CASC support. tools/d3_shader_atlas/atlas.py does the analysis on the
# folder it writes.
if(TARGET whiteout_casc AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tools/d3_shader_atlas/d3_shader_atlas.cpp")
  add_executable(D3ShaderAtlas tools/d3_shader_atlas/d3_shader_atlas.cpp)
  set_target_properties(D3ShaderAtlas PROPERTIES
      CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON
      RUNTIME_OUTPUT_DIRECTORY         "${CMAKE_BINARY_DIR}/standalone"
      RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/standalone"
  )
  target_link_libraries(D3ShaderAtlas PRIVATE whiteout_casc)
  if(MSVC)
    target_compile_options(D3ShaderAtlas PRIVATE /W3 /EHsc /wd4100 /wd4127 /wd4244 /wd4267)
  endif()
endif()

# ---- Throwaway: census Diablo IV's shader programs out of CASC ----
# tools/d4_shader_atlas/atlas.py groups the census.json it writes into roots
# (D4_EXACT_SHADERS_PLAN.md P16).
if(WDX_ENABLE_D4 AND TARGET whiteout_casc AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tools/d4_shader_atlas/d4_shader_atlas.cpp")
  add_executable(D4ShaderAtlas
      tools/d4_shader_atlas/d4_shader_atlas.cpp
      src/renderer/profiles/diablo4/d4_material_block.cpp
      src/io/d4/d4_paths.cpp)
  set_target_properties(D4ShaderAtlas PROPERTIES
      CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON
      RUNTIME_OUTPUT_DIRECTORY         "${CMAKE_BINARY_DIR}/standalone"
      RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/standalone"
  )
  target_include_directories(D4ShaderAtlas PRIVATE
      "${CMAKE_CURRENT_SOURCE_DIR}/include"
      "${CMAKE_CURRENT_SOURCE_DIR}/src"
      "${CMAKE_CURRENT_SOURCE_DIR}/src/renderer")
  target_link_libraries(D4ShaderAtlas PRIVATE whiteout_lib whiteout_casc)
  if(MSVC)
    target_compile_options(D4ShaderAtlas PRIVATE /W3 /EHsc /wd4100 /wd4127 /wd4244 /wd4267)
  endif()
endif()

# Faces (FACE_PLAYER_DESIGN.md): FrostFace, a prebuilt package, reads, writes
# and plays the games' face files, and fits a FaceFX actor to an edited model
# (FACEFX_WRITER_DESIGN.md §8). Linked into the viewer alone, through the small
# library below. Native builds may fall back without it. Web builds and the
# releases' Windows one require a compatible package when facial animation is
# enabled.
option(WDX_ENABLE_FACE "Facial animation in the viewer (desktop and web; links externals/FrostFaceLib)" ON)
set(WDX_HAVE_FACE OFF)
if(WDX_ENABLE_FACE)
    if(EMSCRIPTEN OR WDX_TARGET_WINDOWS7)
        set(_wdx_frostface_mode REQUIRED)
    else()
        set(_wdx_frostface_mode QUIET)
    endif()
    find_package(FrostFace CONFIG ${_wdx_frostface_mode}
        PATHS "${CMAKE_CURRENT_SOURCE_DIR}/externals/FrostFaceLib"
        NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
    if(FrostFace_FOUND)
        set(WDX_HAVE_FACE ON)
        add_library(WhiteoutFlakesFace STATIC
            tools/common/face/face_library.cpp
            tools/common/face/face_actor.cpp)
        if(NOT EMSCRIPTEN)
            target_sources(WhiteoutFlakesFace PRIVATE
                tools/common/face/face_fit.cpp
                tools/common/face/model_frames.cpp)
        endif()
        set_target_properties(WhiteoutFlakesFace PROPERTIES
            CXX_STANDARD          20
            CXX_STANDARD_REQUIRED ON)
        target_include_directories(WhiteoutFlakesFace PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/tools/common")
        target_link_libraries(WhiteoutFlakesFace PUBLIC WhiteoutFlakesLib PRIVATE FrostFace::frostface_lib)
        if(MSVC)
            target_compile_options(WhiteoutFlakesFace PRIVATE /W3 /EHsc /wd4100 /wd4127 /wd4244 /wd4267)
        endif()
    else()
        if(FrostFace_NOT_FOUND_MESSAGE)
            message(WARNING "Facial animation is off: ${FrostFace_NOT_FOUND_MESSAGE}")
        else()
            message(WARNING "Facial animation is off: externals/FrostFaceLib was not found")
        endif()
    endif()
endif()

# ---- Standalone executable: basic MDX viewer ----
#
# The viewer drives the engine through GLFW (window + input) and Dear ImGui
# (every toolbar / menu / settings widget that used to be a Win32 control).
# Both must be enabled — WDX_ENABLE_IMGUI=OFF would leave the viewer with no
# UI surface at all. The entire block is gated on `NOT EMSCRIPTEN` (no
# native windowing/audio/UI in the web build); the closing `endif()` sits
# just before the Linux AppImage section.
if(NOT EMSCRIPTEN)

if(NOT WDX_ENABLE_IMGUI)
    message(FATAL_ERROR
        "WhiteoutFlakesStandalone requires WDX_ENABLE_IMGUI=ON; the viewer's UI "
        "is entirely Dear ImGui. Disable the viewer (don't add it to the build) "
        "if you want WDX_ENABLE_IMGUI=OFF.")
endif()

# GLFW — windowing + input. Bundled docs / tests / examples are off so the
# library compiles in a few seconds and doesn't drop binaries into the
# build tree.
set(GLFW_BUILD_DOCS     OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS    OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(GLFW_INSTALL        OFF CACHE BOOL "" FORCE)
add_subdirectory(externals/glfw EXCLUDE_FROM_ALL)

# NFD — native file open / save dialogs. Linux builds want GTK/portal; on
# Windows it's IFileOpenDialog and has no extra deps.
add_subdirectory(externals/nativefiledialog-extended EXCLUDE_FROM_ALL)

# cubeb — cross-platform audio output (WASAPI / PulseAudio / AudioUnit).
# Drives CubebSoundEmitter, shared by the viewer and the Max plugin. The
# bundled tests / tools / sanitizer wiring are forced off so it builds as
# a lean static lib; the Rust backends stay off (the C++ WASAPI backend
# covers Windows). The `cubeb` target's bundled speex resampler is linked
# PRIVATE inside cubeb itself — CubebSoundEmitter does its own (linear)
# resampling so it doesn't reach into cubeb internals.
set(BUILD_TESTS     OFF CACHE BOOL "" FORCE)
set(BUILD_TOOLS     OFF CACHE BOOL "" FORCE)
set(BUILD_RUST_LIBS OFF CACHE BOOL "" FORCE)
set(USE_SANITIZERS  OFF CACHE BOOL "" FORCE)
add_subdirectory(externals/cubeb EXCLUDE_FROM_ALL)

# ---- Embeddable storage/model explorer library ----
# The model explorer factored into a reusable library: a CASC browser, a
# multi-scene thumbnail pool, and the StorageExplorer panel that hosts drive.
# It owns NO window / gfx device / ImGui context — a host (editor, the
# standalone explorer shell, …) supplies all three and a shared RenderService.
# See STORAGE_EXPLORER_DESIGN.md.
add_library(WhiteoutFlakesExplorerLib STATIC
    tools/model_explorer/thumbnail_pool.cpp
    # The pool's counterpart for images: a texture cell is one decode and one
    # upload, with none of the scene/target/per-frame-render machinery a model
    # cell needs. See texture_thumbnail_cache.h.
    tools/model_explorer/texture_thumbnail_cache.cpp
    tools/model_explorer/storage_explorer.cpp
    tools/model_explorer/explorer_bars.cpp
    tools/model_explorer/explorer_builds.cpp
    tools/model_explorer/explorer_draw.cpp
    tools/model_explorer/explorer_grid.cpp
    tools/model_explorer/explorer_outline.cpp
    tools/model_explorer/explorer_preview.cpp
    tools/model_explorer/explorer_text.cpp
    tools/model_explorer/explorer_tree.cpp
    # Camera framing for a loaded model / standalone effect — used by the
    # thumbnail pool AND the editor, so it lives in this shared lib (each
    # consumer links the lib instead of compiling its own copy).
    tools/common/thumbnail_framing.cpp
    # The load-progress modal. Here rather than in each executable because both
    # hosts that draw it link this lib already, and the Storage Explorer panel
    # itself needs it for its own async open.
    tools/common/progress_dialog.cpp
    # Minimize, Maximize and Close for the hosts' floating windows, and the
    # tray: here for the same reason, the panel being one of those windows.
    tools/common/imgui_window_chrome.cpp
    # The number fields every host's UI takes its values through.
    tools/common/number_fields.cpp
    # The sizes those windows and their panes are dragged to, kept with the
    # window layout.
    tools/common/imgui_saved_sizes.cpp
)
set_target_properties(WhiteoutFlakesExplorerLib PROPERTIES
    CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
# Public: the lib's own headers (storage_explorer.h / casc_browser.h /
# thumbnail_pool.h) for any external consumer.
target_include_directories(WhiteoutFlakesExplorerLib PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/tools/model_explorer"
    "${CMAKE_CURRENT_SOURCE_DIR}/tools/common"
)
target_link_libraries(WhiteoutFlakesExplorerLib PUBLIC WhiteoutFlakesLib imgui nfd)
if(MSVC)
    target_compile_options(WhiteoutFlakesExplorerLib PRIVATE
        /W3 /EHsc /wd4100 /wd4127 /wd4244 /wd4267)
endif()
if(WDX_BUILD_WC3_SHADERS OR WDX_USE_PREBUILT_SHADERS)
    add_dependencies(WhiteoutFlakesExplorerLib Wc3Shaders)
endif()

# ---- Effect recorders ----
# What an effect drew, frame by frame, recorded from cornflakes and from the
# StarCraft II runtime, and two recordings compared: the checks of the CORN →
# StarCraft II crossing (WC3_CORN_TO_SC2_PLAN.md §4). The converters and the
# tests link it; the Max plugin, the web viewer and the bindings never do.
add_library(WhiteoutFlakesRecord STATIC
    src/renderer/effect_record/recording.cpp
    src/renderer/effect_record/compare.cpp
    src/renderer/effect_record/corn_record.cpp
)
set_target_properties(WhiteoutFlakesRecord PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
target_include_directories(WhiteoutFlakesRecord PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src/renderer/corn_effects"
    "${CORNFLAKES_MODULE_DIR}/internal"
)
# The recorder includes cornflakes' headers, so it carries its determinism flags.
target_compile_definitions(WhiteoutFlakesRecord PRIVATE CORNFLAKES_DETERMINISM_FLAGS_APPLIED=1)
target_link_libraries(WhiteoutFlakesRecord PUBLIC WhiteoutFlakesLib)
# The StarCraft II recorder reads `.m3`, so it ships only where that adapter does.
if(WDX_ENABLE_M3)
    target_sources(WhiteoutFlakesRecord PRIVATE src/renderer/effect_record/sc2_record.cpp)
endif()
if(MSVC)
    target_compile_options(WhiteoutFlakesRecord PRIVATE /W3 /EHsc /fp:precise /fp:except- /wd4100 /wd4244 /wd4267)
endif()

# ---- Model conversion library ----
# The "Export to ..." converters and the texture work they share: device-free,
# so tests link it, and the viewer reaches it only through
# export/model_export_service. Built to move into src/ later: its one include
# directory of its own is export/, so a converter that reaches for another
# tools/ header fails to compile instead of slipping in.
add_library(WhiteoutFlakesConvert STATIC
    # What every converter shares: the subject and report core, the WEM hop,
    # texture reads and writes, and the texture containers.
    tools/editor/export/export_common.cpp
    tools/editor/export/texture_io.cpp
    tools/editor/export/texture_codec.cpp
    # A texture an agent brings in: checked for size, encoded for the profile.
    tools/editor/export/texture_import.cpp
    # The texture bakes more than one converter runs, and the effect-card unwrap.
    tools/editor/export/d3_surface_bake.cpp
    tools/editor/export/texture_bakes.cpp
    # A PBR material (Diablo IV's, Overwatch's, a .glb's) as the target game's own.
    tools/editor/export/pbr_encode.cpp
    tools/editor/export/pbr_surface.cpp
    tools/editor/export/reflection_cube.cpp
    tools/editor/export/source_game.cpp
    tools/editor/export/attachment_points.cpp
    tools/editor/export/card_atlas.cpp
    tools/editor/export/effect_card_bake.cpp
    tools/editor/export/smooth_flipbook.cpp
    tools/editor/export/slot_passes.cpp
    tools/editor/export/multitex_layers.cpp
    tools/editor/export/multitex_particle_bake.cpp
    # World of Warcraft's distortion particles, as the map PopcornFX bends the scene by.
    tools/editor/export/corn_bend_map.cpp
    tools/editor/export/refraction_particle_bake.cpp
    tools/editor/export/restated_particle_bake.cpp
    tools/editor/export/premultiplied_bake.cpp
    # World of Warcraft's added light and edge fades, as Reforged's linear light.
    tools/editor/export/linear_light.cpp
    tools/editor/export/particle_crowd.cpp
    tools/editor/export/ground_decal.cpp
    tools/editor/export/ribbon_bake.cpp
    # "Export to MDX": a foreign model converted THROUGH WEM into Warcraft III.
    tools/editor/export/mdx_export.cpp
    # "Export to M3": the same crossing pointed at StarCraft II.
    tools/editor/export/m3_export.cpp
    tools/editor/export/corn_flipbook_texture.cpp
    # A texture sequence as a video layer, and the Theora codec under it.
    tools/editor/export/sequence_video.cpp
    tools/editor/export/ogv_video.cpp
    # The clips an export dialog's Animations tab lists, named as each export names them.
    tools/editor/export/export_clips.cpp
    # The host physics a pose stage's bake steps (WEM_ANIMATION_RUNTIME_DESIGN.md
    # §5.2), which the editor's preview borrows.
    tools/editor/export/pose_stage_physics.cpp
    # The cloths beside them (EDIT_MODE_PHYSICS_CLOTH_DESIGN.md §9).
    tools/editor/export/cloth_host.cpp
    # Which textures those write: what the written model reads, less War3 (Mod)'s.
    tools/editor/export/export_texture_set.cpp
    # Commit: what an export wrote, published into a map, a mod or an MPQ.
    tools/editor/export/archive_commit.cpp
    # "Export to glTF": the crossing pointed out of the Blizzard family.
    tools/editor/export/gltf_export.cpp
    # The shared staging and texture half of glTF, FBX and OBJ (FBX_OBJ_DESIGN §6).
    tools/editor/export/interchange_export.cpp
    tools/editor/export/fbx_export.cpp
    tools/editor/export/obj_export.cpp
    # "Export ▸ 3D Print": the posed model as one closed solid, its stages over a draft
    # (PRINT_EXPORT_DESIGN.md §4).
    tools/editor/export/print/print_export.cpp
    tools/editor/export/print/print_gather.cpp
    tools/editor/export/print/print_pose.cpp
    tools/editor/export/print/print_size.cpp
    tools/editor/export/print/print_cut.cpp
    tools/editor/export/print/print_shells.cpp
    tools/editor/export/print/print_place.cpp
    tools/editor/export/print/print_check.cpp
    tools/editor/export/print/print_deliver.cpp
    tools/editor/export/print/print_write.cpp
    tools/editor/export/print/print_colour.cpp
    tools/editor/export/print/print_paint.cpp
    tools/editor/export/print/print_atlas.cpp
    tools/editor/export/print/print_thumbnail.cpp
    # The Warcraft III -> StarCraft II game conventions that ride that export.
    tools/editor/export/wc3_to_sc2_export.cpp
    tools/editor/export/wc3_attachment_names.cpp
    # The one crossing a slot rename cannot make: StarCraft II's
    # specular/gloss baked into a Reforged occlusion/roughness/metalness map.
    tools/editor/export/sc2_pbr_export.cpp
    tools/editor/export/sc2_loops.cpp
    tools/editor/export/sc2_passes.cpp
    # WoW particle emitters as PopcornFX effects (M2_CORN_EMITTER_DESIGN.md):
    # building the effects the crossing plans, with the CornSyrup library.
    tools/editor/export/corn_effect_build.cpp
    tools/editor/export/corn_effect_table.cpp
    tools/editor/export/corn_effect_pack.cpp
    tools/editor/export/cfx_tree.cpp
    tools/editor/export/cfx_text.cpp
    tools/editor/export/corn_lanes.cpp
    tools/editor/export/corn_root.cpp
    tools/editor/export/m2_corn_lanes.cpp
    tools/editor/export/m2_corn_writer.cpp
    tools/editor/export/m2_corn_emitters.cpp
    # Diablo III effects the same way (D3_CORN_EXPORT_DESIGN.md): the material
    # bake, the writer and the host's half.
    tools/editor/export/d3_corn_sheet.cpp
    tools/editor/export/d3_corn_writer.cpp
    tools/editor/export/d3_corn_build.cpp
    # And StarCraft II's particle systems and ribbons (SC2_CORN_EXPORT_DESIGN.md,
    # SC2_RIBBON_CORN_EXPORT_DESIGN.md): the lanes, the material bake, the
    # writers and the host's half.
    tools/editor/export/sc2_corn_lanes.cpp
    tools/editor/export/sc2_corn_gains.cpp
    tools/editor/export/sc2_corn_sheet.cpp
    tools/editor/export/sc2_sheet_layer.cpp
    tools/editor/export/sc2_corn_surface.cpp
    tools/editor/export/sc2_corn_fields.cpp
    tools/editor/export/sc2_corn_writer.cpp
    tools/editor/export/sc2_ribbon_writer.cpp
    tools/editor/export/sc2_corn_build.cpp
    # Warcraft III PopcornFX effects as StarCraft II particles
    # (WC3_CORN_TO_SC2_PLAN.md): the effect as CornSyrup Lib resolves it, and
    # its programs run as value graphs to read what each drawn stream is.
    tools/editor/export/corn_read.cpp
    tools/editor/export/corn_dag.cpp
    tools/editor/export/corn_dag/evaluator.cpp
    tools/editor/export/corn_dag/evaluator_calls.cpp
    tools/editor/export/corn_dag/births.cpp
    tools/editor/export/corn_dag/bake_read.cpp
    tools/editor/export/corn_dag/slot_read.cpp
    tools/editor/export/corn_dag/dag_fade.cpp
    tools/editor/export/corn_dag/classify_setup.cpp
    tools/editor/export/corn_dag/classify_window.cpp
    tools/editor/export/corn_dag/classify_tables.cpp
    tools/editor/export/corn_dag/classify_streams.cpp
    tools/editor/export/corn_dag/classify_motion.cpp
    tools/editor/export/corn_dag/classify_path.cpp
    tools/editor/export/corn_dag/classify_scene.cpp
    tools/editor/export/corn_dag/classify_axis.cpp
    tools/editor/export/corn_dag/classify_beam.cpp
    tools/editor/export/corn_dag/classify_birth.cpp
    tools/editor/export/corn_fit.cpp
    # Its parts (CORN_FIT_REDESIGN.md): the stages of the fit, the fitters, the
    # probes that run the effect's programs, the clip keys and the host's half.
    tools/editor/export/corn_fit/effect_plan.cpp
    tools/editor/export/corn_fit/fit_layer.cpp
    tools/editor/export/corn_fit/layer_role.cpp
    tools/editor/export/corn_fit/layer_renderers.cpp
    tools/editor/export/corn_fit/layer_parents.cpp
    tools/editor/export/corn_fit/layer_reading.cpp
    tools/editor/export/corn_fit/layer_births.cpp
    tools/editor/export/corn_fit/layer_life.cpp
    tools/editor/export/corn_fit/layer_frame.cpp
    tools/editor/export/corn_fit/layer_emitter.cpp
    tools/editor/export/corn_fit/layer_looks.cpp
    tools/editor/export/corn_fit/look_colour.cpp
    tools/editor/export/corn_fit/look_summed.cpp
    tools/editor/export/corn_fit/look_residual.cpp
    tools/editor/export/corn_fit/look_flipbook.cpp
    tools/editor/export/corn_fit/flipbook_fit.cpp
    tools/editor/export/corn_fit/look_size.cpp
    tools/editor/export/corn_fit/look_trail.cpp
    tools/editor/export/corn_fit/look_texture.cpp
    tools/editor/export/corn_fit/look_material.cpp
    tools/editor/export/corn_fit/look_records.cpp
    tools/editor/export/corn_fit/effect_heads.cpp
    tools/editor/export/corn_fit/effect_lives.cpp
    tools/editor/export/corn_fit/effect_trails.cpp
    tools/editor/export/corn_fit/effect_finish.cpp
    tools/editor/export/corn_fit/fit_stats.cpp
    tools/editor/export/corn_fit/keys3.cpp
    tools/editor/export/corn_fit/shape_fit.cpp
    tools/editor/export/corn_fit/velocity_fit.cpp
    tools/editor/export/corn_fit/mass_fit.cpp
    tools/editor/export/corn_fit/noise_fit.cpp
    tools/editor/export/corn_fit/euler_step.cpp
    tools/editor/export/corn_fit/orient.cpp
    tools/editor/export/corn_fit/own_length.cpp
    tools/editor/export/corn_fit/beam.cpp
    tools/editor/export/corn_fit/team_colour.cpp
    tools/editor/export/corn_fit/distortion.cpp
    tools/editor/export/corn_fit/ribbon.cpp
    tools/editor/export/corn_fit/stream_use.cpp
    tools/editor/export/corn_fit/spawn_read.cpp
    tools/editor/export/corn_fit/head_read.cpp
    tools/editor/export/corn_fit/bake.cpp
    tools/editor/export/corn_fit/bake_lives.cpp
    tools/editor/export/corn_fit/bake_rates.cpp
    tools/editor/export/corn_fit/head_slots.cpp
    tools/editor/export/corn_fit/head_cycle.cpp
    tools/editor/export/corn_fit/ride_lives.cpp
    tools/editor/export/corn_fit/fade_read.cpp
    tools/editor/export/corn_fit/clip_keys.cpp
    tools/editor/export/corn_fit/game_data.cpp
    tools/editor/export/corn_fit/cross_corn.cpp
    tools/editor/export/corn_fit/host_nodes.cpp
    tools/editor/export/corn_fit/host_clips.cpp
    tools/editor/export/corn_fit/host_cross.cpp
    tools/editor/export/corn_fit/host_flipbooks.cpp
    tools/editor/export/corn_fit/losses.cpp
    # The `.mdx` export's generated levels of detail: the simplifier the
    # ladder policy in `io::ConvertWemToMdx` is handed.
    tools/editor/export/lod_simplify.cpp
    # Charting a mesh into pieces that flatten: the one step of the UV
    # workspace the geometry kernel has no answer for.
    tools/editor/export/uv_charts.cpp
    # The retopology's exact quantizer: the one step of `Retopologize` that
    # calls libSatsuma.
    tools/editor/export/retopo_quantize.cpp
)
# "Save As" for a model that IS `.m3`: written back through m3::Writer with no
# WEM hop. Needs the `.m3` adapter, so it ships only where that adapter does.
if(WDX_ENABLE_M3)
    target_sources(WhiteoutFlakesConvert PRIVATE tools/editor/export/m3_save.cpp)
    # "Export to M3A": plays the model's clips through that adapter to solve
    # them for another skeleton.
    target_sources(WhiteoutFlakesConvert PRIVATE tools/editor/export/m3a_export.cpp)
    # A StarCraft II surface solved for Reforged: reads the light that adapter
    # draws it in.
    target_sources(WhiteoutFlakesConvert PRIVATE tools/editor/export/sc2_reforged_look.cpp)
endif()
# The `wow` CFX library the WoW particle crossing's effects import
# (M2_CORN_EMITTER_DESIGN.md §2): real files, so they open in Mill and build
# with cornsyrup.exe alone, embedded so the export can write them beside the
# bundles it builds. Its own target, so only the converters rebuild when one
# changes.
set(WOW_CFX_LIBRARY root emitter birth motion look)
# And the `d3` one the Diablo III effects import, and StarCraft II's `sc2`.
set(D3_CFX_LIBRARY root path space frame)
set(SC2_CFX_LIBRARY root space emitter birth motion force look ribbon noise)
set(WOW_CFX_HEADERS)
foreach(lib IN ITEMS wow d3 sc2)
    if(lib STREQUAL "wow")
        set(cfx_files ${WOW_CFX_LIBRARY})
        set(cfx_prefix Wow)
    elseif(lib STREQUAL "d3")
        set(cfx_files ${D3_CFX_LIBRARY})
        set(cfx_prefix D3)
    else()
        set(cfx_files ${SC2_CFX_LIBRARY})
        set(cfx_prefix Sc2)
    endif()
    foreach(cfx IN LISTS cfx_files)
        set(cfx_src "${CMAKE_CURRENT_SOURCE_DIR}/tools/editor/export/cfxlib/${lib}/${cfx}.cfx")
        set(cfx_h   "${EMBED_OUT_DIR}/${lib}_${cfx}_cfx.h")
        add_custom_command(
            OUTPUT  "${cfx_h}"
            COMMAND "${CMAKE_COMMAND}"
                    "-DINPUT=${cfx_src}"
                    "-DOUTPUT=${cfx_h}"
                    "-DVAR_NAME=k${cfx_prefix}_${cfx}_Cfx"
                    "-DNAMESPACE=whiteout::flakes::cfxlib"
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/resources/embed_binary.cmake"
            DEPENDS "${cfx_src}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/resources/embed_binary.cmake"
            COMMENT "Embedding cfxlib/${lib}/${cfx}.cfx"
            VERBATIM
        )
        list(APPEND WOW_CFX_HEADERS "${cfx_h}")
    endforeach()
endforeach()
add_custom_target(WhiteoutFlakesCfxLib DEPENDS ${WOW_CFX_HEADERS})
add_dependencies(WhiteoutFlakesConvert WhiteoutFlakesCfxLib)
target_include_directories(WhiteoutFlakesConvert PRIVATE "${EMBED_OUT_DIR}")
# CornSyrup builds those effects: its C library, prebuilt per platform in the
# CornsyrupLib submodule, and its `cfxlib`, which every build reads from beside
# the library or the exe. Only corn_effect_build.cpp calls it, so it links to
# WhiteoutFlakesConvert alone; a program that links that library ships both
# (the viewer's staging below, the tests'). The package refuses a universal
# macOS build, one build per architecture, so that build names one slice to
# pass the check and links the two lipo'd into one.
set(WDX_CORNSYRUP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/externals/CornsyrupLib")
set(_wdx_cornsyrup_universal FALSE)
if(APPLE AND CMAKE_OSX_ARCHITECTURES MATCHES ";")
    set(_wdx_cornsyrup_universal TRUE)
    set(CORNSYRUP_PLATFORM macos-arm64)
endif()
add_subdirectory("${WDX_CORNSYRUP_DIR}" cornsyrup)
unset(CORNSYRUP_PLATFORM)
if(_wdx_cornsyrup_universal)
    set(cornsyrup_LIBRARY "${CMAKE_CURRENT_BINARY_DIR}/cornsyrup/libcornsyrup.dylib")
    file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/cornsyrup")
    execute_process(
        COMMAND lipo -create
            "${WDX_CORNSYRUP_DIR}/lib/macos-arm64/libcornsyrup.dylib"
            "${WDX_CORNSYRUP_DIR}/lib/macos-x86_64/libcornsyrup.dylib"
            -output "${cornsyrup_LIBRARY}"
        RESULT_VARIABLE _wdx_cornsyrup_lipo)
    if(NOT _wdx_cornsyrup_lipo EQUAL 0)
        message(FATAL_ERROR "lipo could not make a universal libcornsyrup.dylib")
    endif()
    set_target_properties(cornsyrup::cornsyrup PROPERTIES IMPORTED_LOCATION "${cornsyrup_LIBRARY}")
endif()
target_link_libraries(WhiteoutFlakesConvert PRIVATE cornsyrup::cornsyrup)
message(STATUS "WhiteoutFlakesConvert: PopcornFX effects built with CornSyrup ${cornsyrup_VERSION}")

set_target_properties(WhiteoutFlakesConvert PROPERTIES
    CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
# Consumers spell the folder: `#include "export/m3_export.h"`.
target_include_directories(WhiteoutFlakesConvert
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/tools/editor/export"
    INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/tools/editor")
# The PopcornFX crossing samples a turbulence field with cornflakes' own
# sampler (`corn_dag`), which WhiteoutFlakesLib compiles.
target_include_directories(WhiteoutFlakesConvert PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src/renderer/corn_effects"
    "${CORNFLAKES_MODULE_DIR}/internal")
target_link_libraries(WhiteoutFlakesConvert PUBLIC WhiteoutFlakesLib)
# A ragdoll stage bakes through Snowball when the physics build has it.
if(TARGET snowball)
    target_link_libraries(WhiteoutFlakesConvert PRIVATE snowball)
    target_compile_definitions(WhiteoutFlakesConvert PRIVATE WDX_HAS_SNOWBALL=1)
endif()
if(MSVC)
    target_compile_options(WhiteoutFlakesConvert PRIVATE
        /W3 /EHsc /wd4100 /wd4127 /wd4244 /wd4267)
endif()
# meshoptimizer makes the `.mdx` export's generated levels of detail
# (EDIT_MODE_MODELLING_DESIGN.md §8.3). Only the simplifier's body calls it, so
# it links to WhiteoutFlakesConvert alone and reaches the viewer and the tests
# through that library -- never WhiteoutFlakesLib, WhiteoutLib or the renderer.
# Its own options keep it static and its install() rules off, so it needs no
# install() override beside libwebp's (a second one would recurse). Off, the
# export writes LOD 0 alone and the UI says why (`LodSimplifierAvailable`).
option(WDX_ENABLE_MESHOPT
    "Generate levels of detail at .mdx export (fetches meshoptimizer)" ON)
if(WDX_ENABLE_MESHOPT)
    include(FetchContent)
    set(MESHOPT_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
    set(MESHOPT_INSTALL           OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(meshoptimizer
        GIT_REPOSITORY https://github.com/zeux/meshoptimizer.git
        GIT_TAG        v1.2
        GIT_SHALLOW    TRUE
    )
    FetchContent_MakeAvailable(meshoptimizer)
    target_link_libraries(WhiteoutFlakesConvert PRIVATE meshoptimizer)
    target_compile_definitions(WhiteoutFlakesConvert PRIVATE WDX_HAVE_MESHOPT=1)
    message(STATUS "WhiteoutFlakesConvert: generated levels of detail (meshoptimizer v1.2)")
endif()

# xatlas charts a mesh into pieces that flatten (EDIT_MODE_UV_DESIGN.md §9.2).
# Only `export/uv_charts.cpp` calls it, so -- like meshoptimizer above -- it
# links to WhiteoutFlakesConvert alone and reaches the viewer and the tests
# through that library, never WhiteoutFlakesLib, WhiteoutLib or the renderer.
# Upstream builds with premake and ships no CMake at all, so the content is
# populated and its one translation unit is compiled here. Off, "Charts by
# shape" says why and every other seam tool still works.
option(WDX_ENABLE_XATLAS
    "Chart meshes for UV unwrapping (fetches xatlas)" ON)
if(WDX_ENABLE_XATLAS)
    include(FetchContent)
    FetchContent_Declare(xatlas
        GIT_REPOSITORY https://github.com/jpcy/xatlas.git
        GIT_TAG        f700c7790aaa030e794b52ba7791a05c085faf0c
    )
    # There is no CMakeLists.txt in the content, so this populates and adds
    # nothing; the library below is ours.
    FetchContent_MakeAvailable(xatlas)
    add_library(xatlas_lib STATIC "${xatlas_SOURCE_DIR}/source/xatlas/xatlas.cpp")
    target_include_directories(xatlas_lib PUBLIC "${xatlas_SOURCE_DIR}/source/xatlas")
    set_target_properties(xatlas_lib PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
    if(MSVC)
        # Third-party: its warnings are not ours to fix, and one translation
        # unit this size needs the wide object format.
        target_compile_options(xatlas_lib PRIVATE /W0 /EHsc /bigobj)
    else()
        target_compile_options(xatlas_lib PRIVATE -w)
    endif()
    target_link_libraries(WhiteoutFlakesConvert PRIVATE xatlas_lib)
    target_compile_definitions(WhiteoutFlakesConvert PRIVATE WDX_HAVE_XATLAS=1)
    message(STATUS "WhiteoutFlakesConvert: UV charting by shape (xatlas f700c779)")
endif()

# libSatsuma quantizes a retopology's layout exactly
# (EDIT_MODE_RETOPOLOGY_DESIGN.md §1.7): a min-deviation flow on a bidirected
# graph, over LEMON's graphs and matchings, timed by libTimekeeper's headers.
# Only `export/retopo_quantize.cpp` calls it, so -- like xatlas above -- it
# links to WhiteoutFlakesConvert alone; WhiteoutLib states the problem and takes
# the solver as a callback. All three are compiled here from their sources, so
# none of their CMake runs and none of their install() rules reach ours, and
# with exceptions on: LEMON's headers throw, and that is theirs (the user's
# U2). Off, the library's own double-cover solve answers instead, coarser.
option(WDX_ENABLE_SATSUMA
    "Quantize retopology layouts exactly (fetches libSatsuma, LEMON, libTimekeeper)" ON)
if(WDX_ENABLE_SATSUMA)
    include(FetchContent)
    include(GenerateExportHeader)
    # SOURCE_SUBDIR names nothing: populate the sources, add none of their CMake.
    FetchContent_Declare(satsuma
        GIT_REPOSITORY https://github.com/cgg-bern/libsatsuma.git
        GIT_TAG        4e96979ecb11bbfe8d9c05e8f8be1ecb992ca5fd
        SOURCE_SUBDIR  wdx-sources-only
    )
    FetchContent_Declare(satsuma_lemon
        GIT_REPOSITORY https://github.com/cgg-bern/lemon.git
        GIT_TAG        3c6aa54c62a9b524bb9502872fa172776c1f8244
        SOURCE_SUBDIR  wdx-sources-only
    )
    FetchContent_Declare(satsuma_timekeeper
        GIT_REPOSITORY https://github.com/cgg-bern/libTimekeeper.git
        GIT_TAG        f4f486648faac7c740535678b45b387078e26918
        SOURCE_SUBDIR  wdx-sources-only
    )
    FetchContent_MakeAvailable(satsuma satsuma_lemon satsuma_timekeeper)
    set(_wdx_solver_gen "${CMAKE_CURRENT_BINARY_DIR}/retopo_solver")

    # LEMON: its compiled half, and the two headers its CMake would generate.
    set(PROJECT_VERSION 1.3.1)
    set(LEMON_HAVE_LONG_LONG 1)
    set(LEMON_CXX11 1)
    if(WIN32)
        set(LEMON_WIN32 1)
    endif()
    configure_file("${satsuma_lemon_SOURCE_DIR}/lemon/config.h.in" "${_wdx_solver_gen}/lemon/config.h")
    unset(PROJECT_VERSION)
    add_library(wdx_lemon STATIC
        "${satsuma_lemon_SOURCE_DIR}/lemon/arg_parser.cc"
        "${satsuma_lemon_SOURCE_DIR}/lemon/base.cc"
        "${satsuma_lemon_SOURCE_DIR}/lemon/color.cc"
        "${satsuma_lemon_SOURCE_DIR}/lemon/lp_base.cc"
        "${satsuma_lemon_SOURCE_DIR}/lemon/lp_skeleton.cc"
        "${satsuma_lemon_SOURCE_DIR}/lemon/random.cc"
        "${satsuma_lemon_SOURCE_DIR}/lemon/bits/windows.cc")
    generate_export_header(wdx_lemon BASE_NAME LEMON EXPORT_FILE_NAME "${_wdx_solver_gen}/lemon/export.h")
    target_include_directories(wdx_lemon SYSTEM PUBLIC "${satsuma_lemon_SOURCE_DIR}" "${_wdx_solver_gen}")
    target_compile_definitions(wdx_lemon PUBLIC LEMON_STATIC_DEFINE)

    # libSatsuma, with no Gurobi and no Blossom V.
    set(SATSUMA_VERSION 0.0.2)
    set(SATSUMA_VERSION_MAJOR 0)
    set(SATSUMA_VERSION_MINOR 0)
    set(SATSUMA_VERSION_PATCH 2)
    set(HAVE_GUROBI 0)
    set(HAVE_BLOSSOM5 0)
    set(_wdx_satsuma "${satsuma_SOURCE_DIR}/src/libsatsuma")
    configure_file("${_wdx_satsuma}/Config/Version.hh.in" "${_wdx_solver_gen}/libsatsuma/Config/Version.hh")
    configure_file("${_wdx_satsuma}/Config/Gurobi.hh.in" "${_wdx_solver_gen}/libsatsuma/Config/Gurobi.hh")
    configure_file("${_wdx_satsuma}/Config/Blossom5.hh.in" "${_wdx_solver_gen}/libsatsuma/Config/Blossom5.hh")
    set(TIMEKEEPER_VERSION 0.0.1)
    set(TIMEKEEPER_VERSION_MAJOR 0)
    set(TIMEKEEPER_VERSION_MINOR 0)
    set(TIMEKEEPER_VERSION_PATCH 1)
    configure_file("${satsuma_timekeeper_SOURCE_DIR}/src/libTimekeeper/Config/Version.hh.in"
                   "${_wdx_solver_gen}/libTimekeeper/Config/Version.hh")
    add_library(wdx_satsuma STATIC
        "${_wdx_satsuma}/Extra/Highlevel.cc"
        "${_wdx_satsuma}/Problems/BMatching.cc"
        "${_wdx_satsuma}/Problems/MCF.cc"
        "${_wdx_satsuma}/Problems/CostFunction.cc"
        "${_wdx_satsuma}/Problems/BiFlowGraph.cc"
        "${_wdx_satsuma}/Problems/Matching.cc"
        "${_wdx_satsuma}/Problems/BiMCF.cc"
        "${_wdx_satsuma}/Problems/BiMDF.cc"
        "${_wdx_satsuma}/Reductions/BiMCF_to_MCF.cc"
        "${_wdx_satsuma}/Reductions/BiMCF_to_BMatching.cc"
        "${_wdx_satsuma}/Reductions/BMatching_to_Matching.cc"
        "${_wdx_satsuma}/Reductions/BiMDF_to_BiMCF.cc"
        "${_wdx_satsuma}/Reductions/BiMDF_Simplification.cc"
        "${_wdx_satsuma}/Reductions/OrientableBiMCF_to_MCF.cc"
        "${_wdx_satsuma}/Solvers/BiMDFDoubleCover.cc"
        "${_wdx_satsuma}/Solvers/BiMDFGuess.cc"
        "${_wdx_satsuma}/Solvers/BiMDFRefinement.cc"
        "${_wdx_satsuma}/Solvers/EvenBiMDF.cc"
        "${_wdx_satsuma}/Solvers/Matching.cc"
        "${_wdx_satsuma}/Solvers/MCF.cc"
        "${_wdx_satsuma}/Solvers/TJoinMST.cc"
        "${_wdx_satsuma}/Solvers/OrientBinet.cc"
        "${_wdx_satsuma}/IO/read_bimdf.cc"
        "${_wdx_satsuma}/IO/write_bimdf.cc")
    generate_export_header(wdx_satsuma BASE_NAME SATSUMA
        EXPORT_FILE_NAME "${_wdx_solver_gen}/libsatsuma/Config/Export.hh")
    target_include_directories(wdx_satsuma SYSTEM PUBLIC
        "${satsuma_SOURCE_DIR}/src" "${satsuma_timekeeper_SOURCE_DIR}/src" "${_wdx_solver_gen}")
    target_compile_definitions(wdx_satsuma PUBLIC SATSUMA_STATIC_DEFINE)
    target_link_libraries(wdx_satsuma PUBLIC wdx_lemon)
    set_target_properties(wdx_lemon wdx_satsuma PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
    if(MSVC)
        # Third-party: their warnings are not ours to fix. Exceptions on.
        target_compile_options(wdx_lemon PRIVATE /W0 /EHsc)
        target_compile_options(wdx_satsuma PRIVATE /W0 /EHsc /bigobj)
    else()
        target_compile_options(wdx_lemon PRIVATE -w -fexceptions)
        target_compile_options(wdx_satsuma PRIVATE -w -fexceptions)
    endif()
    target_link_libraries(WhiteoutFlakesConvert PRIVATE wdx_satsuma)
    target_compile_definitions(WhiteoutFlakesConvert PRIVATE WDX_HAVE_SATSUMA=1)
    message(STATUS "WhiteoutFlakesConvert: exact retopology quantization (libSatsuma 4e96979)")
endif()

# libtheora, over libogg, writes and reads the Theora video a StarCraft II
# layer plays (`.ogv`, LAYR flag 0x200): the `.m3` export carries a Warcraft
# III texture sequence as one, as Blizzard's War3 (Mod) does, and the viewer
# plays one. Only `export/ogv_video.cpp` calls them, so -- like xatlas above --
# they link to WhiteoutFlakesConvert alone; the renderer reaches the decoder
# through the hook the viewer sets (`model::SetVideoDecoder`). Both are built
# here from their C sources, without assembly, so none of their build runs.
option(WDX_ENABLE_THEORA
    "Write and play Theora video layers (fetches libogg, libtheora)" ON)
if(WDX_ENABLE_THEORA)
    include(FetchContent)
    enable_language(C)
    FetchContent_Declare(wdx_ogg
        GIT_REPOSITORY https://github.com/xiph/ogg.git
        GIT_TAG        be05b13e98b048f0b5a0f5fa8ce514d56db5f822 # v1.3.6
        SOURCE_SUBDIR  wdx-sources-only
    )
    FetchContent_Declare(wdx_theora
        GIT_REPOSITORY https://github.com/xiph/theora.git
        GIT_TAG        8e4808736e9c181b971306cc3f05df9e61354004 # v1.2.0
        SOURCE_SUBDIR  wdx-sources-only
    )
    FetchContent_MakeAvailable(wdx_ogg wdx_theora)
    # The one header libogg's configure would write: fixed-width types.
    set(_wdx_ogg_gen "${CMAKE_CURRENT_BINARY_DIR}/ogg_config")
    set(INCLUDE_INTTYPES_H 0)
    set(INCLUDE_STDINT_H 1)
    set(INCLUDE_SYS_TYPES_H 0)
    set(SIZE16 int16_t)
    set(USIZE16 uint16_t)
    set(SIZE32 int32_t)
    set(USIZE32 uint32_t)
    set(SIZE64 int64_t)
    set(USIZE64 uint64_t)
    configure_file("${wdx_ogg_SOURCE_DIR}/include/ogg/config_types.h.in" "${_wdx_ogg_gen}/ogg/config_types.h" @ONLY)
    add_library(wdx_ogg STATIC
        "${wdx_ogg_SOURCE_DIR}/src/bitwise.c"
        "${wdx_ogg_SOURCE_DIR}/src/framing.c")
    target_include_directories(wdx_ogg SYSTEM PUBLIC "${wdx_ogg_SOURCE_DIR}/include" "${_wdx_ogg_gen}")
    # libtheora whole: the decoder's sources and the encoder's own.
    set(WDX_THEORA_SOURCES apiwrapper bitpack decapiwrapper decinfo decode dequant fragment huffdec idct info
                           internal quant state analyze fdct encfrag encapiwrapper encinfo encode enquant huffenc
                           mathops mcenc rate tokenize)
    list(TRANSFORM WDX_THEORA_SOURCES PREPEND "${wdx_theora_SOURCE_DIR}/lib/")
    list(TRANSFORM WDX_THEORA_SOURCES APPEND ".c")
    add_library(wdx_theora STATIC ${WDX_THEORA_SOURCES})
    target_include_directories(wdx_theora SYSTEM PUBLIC "${wdx_theora_SOURCE_DIR}/include")
    target_include_directories(wdx_theora PRIVATE "${wdx_theora_SOURCE_DIR}/lib")
    target_link_libraries(wdx_theora PUBLIC wdx_ogg)
    if(MSVC)
        # Third-party: their warnings are not ours to fix.
        target_compile_options(wdx_ogg PRIVATE /W0)
        target_compile_options(wdx_theora PRIVATE /W0)
    else()
        target_compile_options(wdx_ogg PRIVATE -w)
        target_compile_options(wdx_theora PRIVATE -w)
    endif()
    target_link_libraries(WhiteoutFlakesConvert PRIVATE wdx_theora)
    target_compile_definitions(WhiteoutFlakesConvert PRIVATE WDX_HAVE_THEORA=1)
    message(STATUS "WhiteoutFlakesConvert: Theora video layers (libtheora 1.2.0, libogg 1.3.6)")
endif()

set(WHITEOUTFLAKES_VIEWER_SOURCES
    # The entry point: parse, settle the platform, dispatch on the run mode.
    tools/editor/main.cpp
    tools/editor/platform/platform_paths.cpp
    # Help ▸ Check for Updates: GitHub's releases read, and on Windows the newest
    # downloaded, unpacked beside the exe and installed as the viewer closes.
    tools/editor/platform/update_release.cpp
    tools/editor/platform/update_package.cpp
    tools/editor/platform/app_update.cpp
    # A model the shell opens while this exe's viewer is up goes to that viewer.
    tools/editor/platform/viewer_instance.cpp
    # The command line as a table of options, and the work each mode runs on the app.
    tools/editor/cli/cli_options.cpp
    tools/editor/cli/cli_commands.cpp
    # The gate harnesses render-diff.ps1, particle-diff.ps1 and friends drive:
    # device + offscreen target, no window, no ViewerApp.
    tools/editor/harness/harness_common.cpp
    tools/editor/harness/smoke_test.cpp
    tools/editor/harness/multiscene_test.cpp
    tools/editor/harness/childmodel_check.cpp
    tools/editor/harness/live_skin_check.cpp
    tools/editor/harness/live_geometry_check.cpp
    tools/editor/harness/particle_diff.cpp
    tools/editor/harness/draw_trace.cpp
    tools/editor/harness/draw_trace_scenario.cpp
    # The app: the composition root and frame loop, the window and camera input,
    # and the embedded Storage Explorer.
    tools/editor/app/viewer_app.cpp
    tools/editor/app/frame_pace.cpp
    tools/editor/app/reference_images.cpp
    tools/editor/app/platform_window.cpp
    tools/editor/app/orbit_camera_input.cpp
    tools/editor/app/storage_explorer_host.cpp
    # Open documents (tabs), how they load, and playback of the active one.
    tools/editor/documents/document.cpp
    tools/editor/documents/document_manager.cpp
    tools/editor/documents/document_loader.cpp
    tools/editor/documents/playback_controller.cpp
    # The game storages and the settings profile.
    tools/editor/session/game_catalogs.cpp
    tools/editor/session/storage_session.cpp
    # Per-game features on a loaded model. Each implementation is listed under
    # its format's flag below; game_features.cpp makes the absent ones null.
    tools/editor/features/face_files.cpp
    tools/editor/features/game_features.cpp
    # The conversion front door: what the active document can be written as,
    # the writes, and Save As for a model that stays in its own format.
    tools/editor/export/model_export_service.cpp
    tools/editor/export/mdx_save.cpp
    tools/editor/export/profile_crossing.cpp
    # Edit Mode (EDIT_MODE_DESIGN.md): the scope gate, the edit buffer and its
    # journal, the one edit they make, and when the actor catches up with them.
    # The first three are device-free, which is where the gates aim.
    tools/editor/edit/edit_scope.cpp
    tools/editor/edit/conform.cpp
    # Sizes stated in Warcraft III units, in the document's own
    # (EDIT_MODE_SC2_PROFILE_PLAN.md S3.7).
    tools/editor/edit/edit_units.cpp
    tools/editor/edit/node_edits.cpp
    tools/editor/edit/field_spread.cpp
    tools/editor/edit/node_spread.cpp
    tools/editor/edit/material_spread.cpp
    # Copy and Paste in Nodes, into this model or another.
    tools/editor/edit/node_clipboard.cpp
    tools/editor/edit/corn_guide.cpp
    tools/editor/edit/node_commands.cpp
    tools/editor/edit/node_group_edits.cpp
    tools/editor/edit/wheel_commands.cpp
    tools/editor/edit/anim_trail.cpp
    tools/editor/edit/auto_ik.cpp
    tools/editor/edit/anim_pose.cpp
    # The timeline's play range, and Tween (EDIT_MODE_ANIMATION_NEXT_PLAN.md T1, P1).
    tools/editor/edit/timeline_range.cpp
    tools/editor/edit/anim_tween.cpp
    # IK goals fitted to animations, baked back, and held in place (K3, K4).
    tools/editor/edit/ik_control_rests.cpp
    tools/editor/edit/ik_curve.cpp
    tools/editor/edit/ik_end_turn.cpp
    tools/editor/edit/ik_goals.cpp
    tools/editor/edit/ik_handles.cpp
    tools/editor/edit/ik_hold.cpp
    # StarCraft II's Max IK limbs reconnected and given goals (EDIT_MODE_SC2_RIG_REBUILD_PLAN.md).
    tools/editor/edit/ik_rebuild.cpp
    tools/editor/edit/sc2_entry.cpp
    # Twist bones' shares and the foot's roll pivots (K5, K6).
    tools/editor/edit/twist_shares.cpp
    tools/editor/edit/foot_pivots.cpp
    # Ghost poses drawn as the mesh's outline (P5), and the pose library (P3).
    tools/editor/edit/ghost_outline.cpp
    tools/editor/edit/pose_library.cpp
    # The dope sheet's rows (T3).
    tools/editor/edit/dope_rows.cpp
    tools/editor/edit/node_create.cpp
    # File ▸ New: what a model made from nothing holds (EDIT_MODE_DESIGN.md §1.3).
    tools/editor/edit/model_create.cpp
    tools/editor/edit/node_emphasis.cpp
    tools/editor/edit/node_pick.cpp
    tools/editor/edit/node_shapes.cpp
    # A body's own geometry, which its drawing and its size handles share.
    tools/editor/edit/node_body.cpp
    # The handles a node's body is sized by (EDIT_MODE_RIGGING_DESIGN.md §10).
    tools/editor/edit/shape_handles.cpp
    tools/editor/edit/node_filter.cpp
    tools/editor/edit/event_objects.cpp
    tools/editor/edit/sc2_events.cpp
    tools/editor/edit/edit_session.cpp
    tools/editor/edit/edit_session_state.cpp
    tools/editor/edit/edit_session_live.cpp
    tools/editor/edit/edit_journal.cpp
    tools/editor/edit/held_memory.cpp
    tools/editor/edit/skin_state.cpp
    tools/editor/edit/edit_step.cpp
    tools/editor/edit/handle_table.cpp
    tools/editor/edit/index_follower.cpp
    tools/editor/edit/commands/anim_commands.cpp
    tools/editor/edit/commands/curve_commands.cpp
    tools/editor/edit/commands/check_commands.cpp
    tools/editor/edit/commands/normals_commands.cpp
    tools/editor/edit/commands/tvanim_commands.cpp
    tools/editor/edit/commands/command_args.cpp
    tools/editor/edit/commands/command_registry.cpp
    tools/editor/edit/commands/element_offer.cpp
    tools/editor/edit/commands/material_commands.cpp
    tools/editor/edit/commands/mesh_commands.cpp
    tools/editor/edit/commands/pose_commands.cpp
    tools/editor/edit/commands/rig_commands.cpp
    tools/editor/edit/commands/skin_commands.cpp
    tools/editor/edit/commands/node_commands.cpp
    tools/editor/edit/commands/group_commands.cpp
    tools/editor/edit/commands/selection_commands.cpp
    tools/editor/edit/commands/selection_query.cpp
    tools/editor/edit/commands/uv_commands.cpp
    tools/editor/edit/commands/effect_commands.cpp
    tools/editor/edit/commands/physics_commands.cpp
    tools/editor/edit/commands/physics_command_frame.cpp
    tools/editor/edit/commands/physics_commands_body.cpp
    tools/editor/edit/commands/physics_commands_joint.cpp
    tools/editor/edit/commands/physics_commands_rig.cpp
    tools/editor/edit/commands/physics_commands_cloth.cpp
    tools/editor/edit/commands/physics_commands_force.cpp
    tools/editor/edit/commands/physics_commands_sim.cpp
    tools/editor/edit/commands/physics_commands_query.cpp
    tools/editor/edit/commands/record_commands.cpp
    tools/editor/edit/commands/reflect_json.cpp
    tools/editor/edit/commands/scene_commands.cpp
    tools/editor/edit/commands/pose_stage_commands.cpp
    tools/editor/edit/commands/profile_commands.cpp
    tools/editor/edit/commands/scene_edit_commands.cpp
    tools/editor/edit/commands/soft_commands.cpp
    tools/editor/edit/rig_edits.cpp
    tools/editor/edit/bone_display.cpp
    tools/editor/edit/tpose_edits.cpp
    tools/editor/edit/repose_edits.cpp
    tools/editor/edit/geometry_edits.cpp
    tools/editor/edit/live_symmetry.cpp
    tools/editor/edit/symmetry_tool.cpp
    tools/editor/edit/material_edits.cpp
    tools/editor/edit/layer_clipboard.cpp
    tools/editor/edit/material_sc2.cpp
    tools/editor/edit/texture_sets.cpp
    tools/editor/edit/boolean_edits.cpp
    tools/editor/edit/mesh_edits.cpp
    tools/editor/edit/drag_region.cpp
    tools/editor/edit/mesh_pick.cpp
    tools/editor/edit/mesh_pose.cpp
    # The Mesh workspace's element levels (EDIT_MODE_MODELLING_DESIGN.md §4):
    # the prepared views, their pick and their selections.
    tools/editor/edit/element_edits.cpp
    tools/editor/edit/element_answers.cpp
    tools/editor/edit/element_extrude.cpp
    tools/editor/edit/element_topology.cpp
    tools/editor/edit/soft_selection.cpp
    tools/editor/edit/element_parts.cpp
    tools/editor/edit/element_construction.cpp
    tools/editor/edit/element_create.cpp
    tools/editor/edit/element_pick.cpp
    tools/editor/edit/element_selection.cpp
    tools/editor/edit/element_refresh.cpp
    tools/editor/edit/element_view.cpp
    tools/editor/edit/hidden_faces.cpp
    tools/editor/edit/mesh_stats.cpp
    tools/editor/edit/rig_templates.cpp
    tools/editor/edit/pose_sheet.cpp
    tools/editor/edit/anim_cycle.cpp
    tools/editor/edit/material_preview.cpp
    # The Effects workspace (EDIT_MODE_EFFECTS_DESIGN.md): its stage document
    # and its clock.
    tools/editor/edit/effect_stage_doc.cpp
    tools/editor/edit/effect_clock.cpp
    tools/editor/edit/effect_edits.cpp
    tools/editor/edit/create_commit.cpp
    # The names StarCraft II and Heroes compile into their executables
    # (EDIT_MODE_SC2_PROFILE_PLAN.md S6.0), served from edit/names/*.inc.
    tools/editor/edit/game_names.cpp
    tools/editor/edit/effect_field_edit.cpp
    tools/editor/edit/effect_gizmo_math.cpp
    tools/editor/edit/effect_mesh_source.cpp
    tools/editor/edit/effect_spawn_preview.cpp
    tools/editor/edit/effect_look.cpp
    tools/editor/edit/effect_life.cpp
    tools/editor/edit/effect_inspect.cpp
    tools/editor/edit/ribbon_forecast_view.cpp
    # StarCraft II effects' form rules (EDIT_MODE_SC2_EFFECTS_PLAN.md X0).
    tools/editor/edit/sc2_effect_fields.cpp
    # Retopologize (EDIT_MODE_RETOPOLOGY_DESIGN.md §3): the job a task runs.
    tools/editor/edit/retopo_edits.cpp
    tools/editor/edit/shape_circle.cpp
    tools/editor/edit/shape_tools.cpp
    tools/editor/edit/transform_pivot.cpp
    # The Skin workspace (EDIT_MODE_SKIN_DESIGN.md): the posed cast over the
    # point table, what the panel and the Problems view show, and the journal
    # entries the commands make.
    tools/editor/edit/skin_edits.cpp
    tools/editor/edit/envelope_preview.cpp
    tools/editor/edit/skin_test_poses.cpp
    tools/editor/edit/skin_setup_edit.cpp
    tools/editor/edit/uv_edit.cpp
    tools/editor/edit/uv_sets.cpp
    tools/editor/edit/normal_edits.cpp
    tools/editor/edit/normals_wheel_commands.cpp
    tools/editor/edit/uv_edits.cpp
    tools/editor/edit/uv_edits_solve.cpp
    tools/editor/edit/uv_edits_seams.cpp
    tools/editor/edit/uv_edits_unwrap.cpp
    tools/editor/edit/uv_edits_arrange.cpp
    tools/editor/edit/uv_edits_check.cpp
    tools/editor/edit/uv_edits_quick.cpp
    tools/editor/edit/uv_edits_selection.cpp
    tools/editor/edit/uv_projector.cpp
    tools/editor/edit/uv_pick.cpp
    tools/editor/edit/uv_wheel_commands.cpp
    tools/editor/edit/uv_transfer.cpp
    tools/editor/edit/skin_path.cpp
    tools/editor/edit/skin_pick.cpp
    tools/editor/edit/skin_motion.cpp
    tools/editor/edit/skin_brush.cpp
    tools/editor/edit/anim_layers.cpp
    tools/editor/edit/anim_mirror.cpp
    tools/editor/edit/anim_mix.cpp
    tools/editor/edit/pose_feed.cpp
    tools/editor/edit/skin_pose.cpp
    # The drawn file (EDIT_MODE_SC2_PROFILE_PLAN.md S2), with its .mdx arm.
    tools/editor/edit/drawn_file.cpp
    tools/editor/edit/pose_stage_edits.cpp
    tools/editor/edit/physics_edits.cpp
    tools/editor/edit/physics_cloth.cpp
    tools/editor/edit/physics_fit.cpp
    tools/editor/edit/physics_select.cpp
    tools/editor/edit/physics_tune.cpp
    tools/editor/edit/physics_list.cpp
    tools/editor/edit/physics_click.cpp
    tools/editor/edit/physics_handles.cpp
    tools/editor/edit/physics_modes.cpp
    tools/editor/edit/physics_create.cpp
    tools/editor/edit/physics_death.cpp
    tools/editor/edit/physics_game_line.cpp
    tools/editor/edit/physics_forces.cpp
    # Workshop ▸ Fracture (EDIT_MODE_FRACTURE_DESIGN.md).
    tools/editor/edit/fracture_edits.cpp
    tools/editor/edit/soft_edits.cpp
    tools/editor/edit/soft_drip_edits.cpp
    tools/editor/edit/soft_problems.cpp
    tools/editor/edit/soft_preview.cpp
    tools/editor/edit/fracture_draft.cpp
    tools/editor/edit/fracture_steps.cpp
    tools/editor/edit/physics_ragdoll.cpp
    tools/editor/edit/physics_problems.cpp
    # Physics ▸ Simulate: the clip's switches and its recording (EDIT_MODE_PHYSICS_BAKE_DESIGN.md).
    tools/editor/edit/physics_simulate.cpp
    tools/editor/edit/physics_test.cpp
    tools/editor/edit/physics_wire.cpp
    tools/editor/edit/physics_wheel_commands.cpp
    tools/editor/edit/skin_view.cpp
    # The bone palette as rows, and where the arrow keys walk
    # (EDIT_MODE_SKIN_UX_DESIGN.md §6).
    tools/editor/edit/skin_bone_tree.cpp
    # The Skin wheel's rings, device-free (EDIT_MODE_SKIN_UX_DESIGN.md §4).
    tools/editor/edit/skin_wheel_commands.cpp
    # The Mesh wheel's, one ring per level (EDIT_MODE_MODELLING_DESIGN.md §5.7).
    tools/editor/edit/mesh_wheel_commands.cpp
    # What each tool's controls ARE, device-free: one description, drawn by the
    # caddy and by the panel alike (EDIT_MODE_MODELLING_UX_DESIGN.md §3, §8).
    tools/editor/edit/tool_fields.cpp
    # What each tool ASKS FOR, step by step, the way Create asks for a node.
    tools/editor/edit/mesh_steps.cpp
    # And what each of Create's steps MEASURES: a shape placed, sized and raised.
    tools/editor/edit/mesh_primitive.cpp
    # The Animations workspace (EDIT_MODE_ANIMATIONS_DESIGN.md): a model's
    # clips and the keys in them.
    tools/editor/edit/anim_clip_read.cpp
    tools/editor/edit/anim_entries.cpp
    tools/editor/edit/anim_clips.cpp
    tools/editor/edit/anim_key_write.cpp
    tools/editor/edit/anim_key_ops.cpp
    tools/editor/edit/key_clipboard.cpp
    tools/editor/edit/anim_curve_keys.cpp
    tools/editor/edit/anim_events.cpp
    tools/editor/edit/tvanim.cpp
    tools/editor/edit/tvanim_sc2.cpp
    tools/editor/edit/tvanim_wc3.cpp
    tools/editor/edit/anim_transfer.cpp
    tools/editor/edit/track_set_edits.cpp
    tools/editor/edit/workshop_donor.cpp
    tools/editor/edit/bone_reduce_tool.cpp
    tools/editor/edit/key_reduce_tool.cpp
    tools/editor/edit/tool_scope.cpp
    tools/editor/edit/curve_fit_tool.cpp
    tools/editor/edit/portrait.cpp
    tools/editor/edit/scene_edits.cpp
    tools/editor/edit/merge_plan.cpp
    tools/editor/edit/checkpoint_restore.cpp
    tools/editor/edit/pose_metrics.cpp
    tools/editor/edit/anim_curves.cpp
    tools/editor/edit/anim_sample.cpp
    tools/editor/edit/anim_channels.cpp
    # Animations' Auto Animate Camera: a move of the view keyed onto the camera.
    tools/editor/edit/camera_animate.cpp
    # Recompute Extents, which every export of the buffer runs first, and the
    # Workshop tool that shows them.
    tools/editor/edit/extent_edits.cpp
    tools/editor/edit/extents_tool.cpp
    # The FaceFX actor against the edited model, and regenerated to fit it.
    tools/editor/edit/facefx_edit.cpp
    # The Profiles workspace: add, delete and activate a profile's material set.
    tools/editor/edit/profile_edits.cpp
    tools/editor/edit/profile_mask.cpp
    tools/editor/edit/host/edit_document.cpp
    tools/editor/edit/host/choices_host.cpp
    tools/editor/edit/host/feed_host.cpp
    tools/editor/edit/host/off_frame_host.cpp
    tools/editor/edit/host/physics_host.cpp
    tools/editor/edit/host/timeline_host.cpp
    tools/editor/edit/host/workshop_host.cpp
    tools/editor/edit/host/soft_host.cpp
    tools/editor/edit/host/fracture_host.cpp
    tools/editor/edit/host/anim_transfer_host.cpp
    tools/editor/edit/host/curve_fit_host.cpp
    tools/editor/edit/host/profiles_host.cpp
    tools/editor/edit/host/reposing_host.cpp
    # What each workspace asks of EditService (edit/host/workspace_host.h).
    tools/editor/edit/host/hosts/workspace_hosts.cpp
    tools/editor/edit/host/hosts/plain_workspaces.cpp
    tools/editor/edit/host/hosts/nodes_workspace.cpp
    tools/editor/edit/host/hosts/animations_workspace.cpp
    tools/editor/edit/host/hosts/mesh_workspace.cpp
    tools/editor/edit/host/hosts/skin_workspace.cpp
    tools/editor/edit/host/hosts/physics_workspace.cpp
    tools/editor/edit/host/hosts/workshop_workspace.cpp
    # The options a new tab opens with, kept in the ini's [Edit] section.
    tools/editor/edit/edit_defaults.cpp
    tools/editor/edit/viewport_profile.cpp
    tools/editor/edit/reference_planes.cpp
    tools/editor/edit/reference_edit.cpp
    # The UI: the frame and its panels, and the widgets they share.
    tools/editor/ui/viewer_ui.cpp
    tools/editor/ui/viewer_frame.cpp
    # The keys of each workspace, as ViewerUI::HandleShortcuts calls them.
    tools/editor/ui/workspaces/effects/effect_keys.cpp
    tools/editor/ui/workspaces/materials/material_keys.cpp
    tools/editor/ui/services/node_keys.cpp
    tools/editor/ui/services/node_groups.cpp
    tools/editor/ui/workspaces/nodes/nodes_workspace.cpp
    tools/editor/ui/workspaces/nodes/node_ribbon.cpp
    tools/editor/ui/workspaces/animations/animation_keys.cpp
    tools/editor/ui/workspaces/physics/physics_keys.cpp
    tools/editor/ui/workspaces/workshop/workshop_keys.cpp
    tools/editor/ui/workspaces/mesh/mesh_keys.cpp
    tools/editor/ui/workspaces/uv/uv_keys.cpp
    tools/editor/ui/workspaces/normals/normals_keys.cpp
    tools/editor/ui/workspaces/skin/skin_keys.cpp
    tools/editor/ui/menu_bar.cpp
    tools/editor/ui/language_packs.cpp
    # The command keys, and Preferences ▸ Hotkeys that rebinds them.
    tools/editor/ui/hotkeys.cpp
    tools/editor/ui/hotkeys_window.cpp
    # Preferences ▸ Mouse: what each button does, and the window it is picked in.
    tools/editor/ui/mouse_setup.cpp
    tools/editor/ui/mouse_window.cpp
    tools/editor/ui/reference_planes_window.cpp
    # The tool bar and the level bar the mouse's side buttons open.
    tools/editor/ui/switch_bar.cpp
    # Preferences ▸ Interface: the layout, put back as it started.
    tools/editor/ui/interface_window.cpp
    # Preferences ▸ Themes: the colour themes, and the window they are picked in.
    tools/editor/ui/color_theme.cpp
    tools/editor/ui/theme_cards.cpp
    tools/editor/ui/themes_window.cpp
    # The first launch's wizard, and Help ▸ Welcome (WELCOME_WIZARD_DESIGN.md).
    tools/editor/ui/welcome_window.cpp
    # Help ▸ What's New: the release notes, read from resources/changelog.md.
    tools/editor/changelog.cpp
    tools/editor/ui/whats_new_window.cpp
    # Help ▸ About: the version, the licence and the third-party components.
    tools/editor/ui/about_window.cpp
    tools/editor/ui/backend_notice.cpp
    tools/editor/ui/update_window.cpp
    # Help ▸ Guide: the staged guide's page for what the window shows.
    tools/editor/ui/help_guide.cpp
    tools/editor/ui/viewport_menu.cpp
    # Frame All, Reset View, the orbit's pivot and the strip under the cube.
    tools/editor/ui/view_navigation.cpp
    tools/editor/ui/workspaces/animations/auto_camera.cpp
    tools/editor/ui/ribbon.cpp
    tools/editor/ui/ribbon_kit.cpp
    tools/editor/ui/workspaces/preview/d2r_parts_popup.cpp
    tools/editor/ui/workspaces/preview/ow_parts_popup.cpp
    tools/editor/ui/workspaces/preview/wardrobe_kit.cpp
    tools/editor/ui/workspaces/preview/inventory_panel.cpp
    tools/editor/ui/workspaces/preview/body_panel.cpp
    tools/editor/ui/workspaces/preview/d4_body_panel.cpp
    tools/editor/ui/workspaces/preview/wow_body_panel.cpp
    tools/editor/ui/workspaces/preview/sets_panel.cpp
    tools/editor/ui/workspaces/preview/preview_workspace.cpp
    tools/editor/ui/workspaces/preview/preview_ribbon.cpp
    tools/editor/ui/tab_bar.cpp
    tools/editor/ui/anim_track_strip.cpp
    tools/editor/ui/face_lines_window.cpp
    tools/editor/ui/settings_window.cpp
    tools/editor/ui/settings_general_pages.cpp
    tools/editor/ui/settings_io_page.cpp
    tools/editor/ui/export_dialogs.cpp
    tools/editor/ui/print_dialog.cpp
    tools/editor/ui/open_dialog.cpp
    tools/editor/ui/new_model_dialog.cpp
    tools/editor/ui/widgets.cpp
    tools/editor/ui/mixed_fields.cpp
    # Wrapped text, right-to-left lines broken in reading order (LANGUAGE_PACKS_DESIGN.md D20).
    tools/editor/ui/text_layout.cpp
    tools/editor/ui/setting_rows.cpp
    # What lights the view, for a game's Settings page and the viewport bar both.
    tools/editor/ui/lighting_rows.cpp
    tools/editor/ui/wc3_tileset.cpp
    # Where the chrome is, and therefore where the 3D view is.
    tools/editor/ui/ui_layout.cpp
    # How the user arranged it: the panels' widths, which float, the rail's order.
    tools/editor/ui/workspace_layout.cpp
    # A grid of pictures to pick from, and the pictures on the device.
    tools/editor/ui/icon_grid.cpp
    tools/editor/ui/icon_cache.cpp
    # The Nodes workspace: the markers and picking over the viewport, Create's
    # clicks in it, the right-edge inspector, and Select from List.
    tools/editor/ui/services/node_overlay.cpp
    tools/editor/ui/services/node_create_tool.cpp
    tools/editor/ui/services/node_panel.cpp
    tools/editor/ui/services/node_payload_forms.cpp
    tools/editor/ui/services/node_fields.cpp
    tools/editor/ui/services/node_facefx_form.cpp
    tools/editor/ui/services/node_event_form.cpp
    tools/editor/ui/services/node_visibility_guide.cpp
    tools/editor/ui/services/node_constraints.cpp
    tools/editor/ui/services/node_group_tab.cpp
    # The IK section, which the Animations panel and the Nodes Edit tab share.
    tools/editor/ui/services/ik_section.cpp
    # A Spline IK stage's curve, drawn through its controls.
    tools/editor/ui/services/ik_curve_overlay.cpp
    # The Nodes view's size handles, beside the transform gizmo.
    tools/editor/ui/services/shape_handles_tool.cpp
    tools/editor/ui/workspaces/materials/material_panel.cpp
    tools/editor/ui/workspaces/materials/material_panel_rebake.cpp
    tools/editor/ui/workspaces/materials/material_forms.cpp
    tools/editor/ui/workspaces/materials/material_forms_layer.cpp
    tools/editor/ui/workspaces/materials/material_forms_sets.cpp
    tools/editor/ui/workspaces/materials/material_forms_texture.cpp
    tools/editor/ui/workspaces/materials/material_forms_sc2.cpp
    tools/editor/ui/workspaces/materials/material_forms_sc2_kinds.cpp
    tools/editor/ui/workspaces/materials/material_forms_sc2_layer.cpp
    tools/editor/ui/workspaces/materials/materials_workspace.cpp
    tools/editor/ui/workspaces/materials/material_ribbon.cpp
    tools/editor/ui/texture_view.cpp
    # The Effects workspace (EDIT_MODE_EFFECTS_DESIGN.md): the stage, its panel,
    # its ribbon groups and its playback strip.
    tools/editor/ui/workspaces/effects/effect_stage.cpp
    tools/editor/ui/workspaces/effects/effect_backdrop.cpp
    tools/editor/ui/workspaces/effects/effect_overlay.cpp
    tools/editor/ui/workspaces/effects/effect_overlay_corn.cpp
    tools/editor/ui/workspaces/effects/effect_overlay_sc2.cpp
    tools/editor/ui/workspaces/effects/effect_overlay_ribbon_sc2.cpp
    tools/editor/ui/workspaces/effects/effect_overlay_spline_sc2.cpp
    tools/editor/ui/workspaces/effects/effect_overlay_mesh_sc2.cpp
    tools/editor/ui/workspaces/effects/effect_overlay_look_sc2.cpp
    tools/editor/ui/services/effect_wave_popover.cpp
    tools/editor/ui/game_names_ui.cpp
    tools/editor/ui/workspaces/effects/effect_aids.cpp
    tools/editor/ui/workspaces/effects/effect_aids_sc2.cpp
    tools/editor/ui/workspaces/effects/effect_life_panel.cpp
    tools/editor/ui/sc2_forces_form.cpp
    tools/editor/ui/force_channels.cpp
    tools/editor/ui/workspaces/effects/effect_lenses.cpp
    tools/editor/ui/workspaces/effects/effect_panel.cpp
    tools/editor/ui/workspaces/effects/effect_ribbon.cpp
    tools/editor/ui/workspaces/effects/effect_strip.cpp
    tools/editor/ui/workspaces/effects/effects_workspace.cpp
    tools/editor/ui/services/material_preview_pool.cpp
    tools/editor/ui/node_glyphs.cpp
    tools/editor/ui/services/node_list_window.cpp
    tools/editor/ui/node_filter_bar.cpp
    tools/editor/ui/node_rows.cpp
    tools/editor/ui/pick_lists.cpp
    tools/editor/ui/row_names.cpp
    # The node wheel (EDIT_MODE_WHEEL_PLAN.md): the quick right click, its two
    # rings, and the commands they run.
    tools/editor/ui/services/node_wheel.cpp
    # Paste in Nodes: what it asks about another model's materials first.
    tools/editor/ui/services/node_paste_dialog.cpp
    # The Mesh wheel: the same click over the Mesh workspace, holding the level's
    # own tools (EDIT_MODE_MODELLING_DESIGN.md §5.7).
    tools/editor/ui/workspaces/mesh/mesh_wheel.cpp
    # The popup both wheels open in: the quick right click, the clamp, the
    # second ring, Esc and the dismissing clicks (EDIT_MODE_SKIN_UX_DESIGN.md §4.5).
    tools/editor/ui/wheel_popup.cpp
    # The caddy: a tool's controls at the tool, and the rows the Mesh panel
    # draws with them (EDIT_MODE_MODELLING_UX_DESIGN.md §3).
    tools/editor/ui/services/boolean_tool.cpp
    tools/editor/ui/tool_caddy.cpp
    # The Animations workspace: the timeline under the view, its (empty)
    # right-edge panel, and Sequences.
    tools/editor/ui/workspaces/animations/animation_timeline.cpp
    tools/editor/ui/workspaces/animations/animation_dope_sheet.cpp
    tools/editor/ui/workspaces/animations/animation_dope_names.cpp
    tools/editor/ui/services/key_properties.cpp
    tools/editor/ui/track_controls.cpp
    tools/editor/ui/services/curve_editor.cpp
    tools/editor/ui/services/curve_tree.cpp
    tools/editor/ui/services/curve_window.cpp
    tools/editor/ui/services/curve_window_sample.cpp
    tools/editor/ui/services/curve_window_gestures.cpp
    tools/editor/ui/services/curve_window_bars.cpp
    tools/editor/ui/workspaces/animations/animation_panel.cpp
    tools/editor/ui/services/animation_manager.cpp
    # The Mesh workspace: picking and the view's hidden set, its right-edge
    # panel, and the tint a colour drag shows before it rebuilds.
    tools/editor/ui/services/mesh_overlay.cpp
    # ... and its element levels' view half.
    tools/editor/ui/drag_select.cpp
    tools/editor/ui/select_glyphs.cpp
    tools/editor/ui/services/element_overlay.cpp
    tools/editor/ui/services/element_shaping.cpp
    tools/editor/ui/services/element_transform.cpp
    tools/editor/ui/services/mesh_wire.cpp
    tools/editor/ui/services/soft_selection_preview.cpp
    tools/editor/ui/workspaces/mesh/mesh_panel.cpp
    tools/editor/ui/workspaces/mesh/mesh_level_sections.cpp
    tools/editor/ui/workspaces/mesh/mesh_tools.cpp
    tools/editor/ui/workspaces/mesh/mesh_soft_section.cpp
    tools/editor/ui/workspaces/mesh/mesh_transform_section.cpp
    tools/editor/ui/workspaces/mesh/mesh_workspace.cpp
    tools/editor/ui/workspaces/mesh/mesh_ribbon.cpp
    tools/editor/ui/workspaces/mesh/mesh_level_ribbon.cpp
    tools/editor/ui/workspaces/skin/skin_panel.cpp
    tools/editor/ui/workspaces/skin/skin_panel_checks.cpp
    tools/editor/ui/workspaces/skin/skin_overlay.cpp
    tools/editor/ui/workspaces/skin/skin_overlay_envelopes.cpp
    tools/editor/ui/workspaces/skin/bone_picker.cpp
    tools/editor/ui/workspaces/skin/skin_wheel.cpp
    tools/editor/ui/workspaces/skin/pose_strip.cpp
    tools/editor/ui/workspaces/skin/skin_workspace.cpp
    tools/editor/ui/workspaces/skin/skin_ribbon.cpp
    tools/editor/ui/services/transform_bar.cpp
    tools/editor/ui/services/transform_rows.cpp
    tools/editor/ui/workspaces/profiles/profile_panel.cpp
    tools/editor/ui/workspaces/profiles/profiles_workspace.cpp
    tools/editor/ui/workspaces/profiles/profile_ribbon.cpp
    tools/editor/ui/workspaces/workshop/workshop_panel.cpp
    tools/editor/ui/workspaces/workshop/workshop_workspace.cpp
    tools/editor/ui/workspaces/workshop/workshop_ribbon.cpp
    tools/editor/ui/workspaces/workshop/pose_stages/pose_stage_editor.cpp
    tools/editor/ui/workspaces/workshop/track_sets/track_set_editor.cpp
    tools/editor/ui/workspaces/workshop/anim_layers/anim_layers_editor.cpp
    tools/editor/ui/workspaces/workshop/reduce_bones/bone_reduce_editor.cpp
    tools/editor/ui/workspaces/workshop/reduce_keys/key_reduce_editor.cpp
    tools/editor/ui/workspaces/workshop/playing_clip.cpp
    tools/editor/ui/workspaces/workshop/tool_foot.cpp
    tools/editor/ui/workspaces/workshop/tool_run.cpp
    tools/editor/ui/workspaces/workshop/tool_scope_form.cpp
    tools/editor/ui/workspaces/workshop/fit_curves/curve_fit_editor.cpp
    tools/editor/ui/workspaces/workshop/scene_rescale/scene_rescale_editor.cpp
    tools/editor/ui/workspaces/workshop/extents/extents_editor.cpp
    tools/editor/ui/workspaces/workshop/extents/extents_overlay.cpp
    tools/editor/ui/workspaces/workshop/pose_stages/game_stage_preview_overlay.cpp
    tools/editor/ui/workspaces/workshop/portrait/portrait_editor.cpp
    tools/editor/ui/workspaces/workshop/portrait/portrait_overlay.cpp
    tools/editor/ui/workspaces/workshop/fracture/fracture_editor.cpp
    tools/editor/ui/workspaces/workshop/fracture/fracture_editor_filling.cpp
    tools/editor/ui/workspaces/workshop/fracture/fracture_overlay.cpp
    tools/editor/ui/workspaces/workshop/fracture/fracture_overlay_blast.cpp
    tools/editor/ui/workspaces/workshop/soft_body/soft_editor.cpp
    tools/editor/ui/workspaces/workshop/soft_body/soft_editor_effects.cpp
    tools/editor/ui/workspaces/workshop/soft_body/soft_effect_forms.cpp
    tools/editor/ui/workspaces/workshop/soft_body/soft_overlay.cpp
    tools/editor/ui/workspaces/workshop/soft_body/soft_overlay_choose.cpp
    tools/editor/ui/workspaces/workshop/soft_body/soft_strip.cpp
    tools/editor/ui/workspaces/workshop/scene_merge/scene_merge_editor.cpp
    tools/editor/ui/workspaces/workshop/scene_merge/scene_merge_overlay.cpp
    # The Merge Options window (EDIT_MODE_SCENE_MERGER_DESIGN.md): its shell,
    # its three tabs, what they share, and its preview cell.
    tools/editor/ui/workspaces/workshop/scene_merge/scene_merge_window.cpp
    tools/editor/ui/workspaces/workshop/scene_merge/merge_objects_tab.cpp
    tools/editor/ui/workspaces/workshop/scene_merge/merge_animations_tab.cpp
    tools/editor/ui/workspaces/workshop/scene_merge/merge_visibility_tab.cpp
    tools/editor/ui/workspaces/workshop/merge_window_common.cpp
    tools/editor/ui/workspaces/workshop/scene_merge/merge_preview.cpp
    tools/editor/ui/workspaces/workshop/anim_layers/layer_strip.cpp
    # The UV workspace: its 3D view, its window, its panel and its wheel.
    tools/editor/ui/workspaces/normals/normals_overlay.cpp
    tools/editor/ui/workspaces/normals/normals_panel.cpp
    tools/editor/ui/workspaces/normals/normals_ribbon.cpp
    tools/editor/ui/workspaces/normals/normals_wheel.cpp
    tools/editor/ui/workspaces/normals/normals_workspace.cpp
    tools/editor/ui/workspaces/uv/uv_overlay.cpp
    tools/editor/ui/workspaces/uv/uv_overlay_adjust.cpp
    tools/editor/ui/workspaces/uv/uv_projector_tool.cpp
    tools/editor/ui/workspaces/uv/uv_layout_view.cpp
    tools/editor/ui/workspaces/uv/uv_window.cpp
    tools/editor/ui/workspaces/uv/uv_window_gizmo.cpp
    tools/editor/ui/uv_canvas.cpp
    # The Animations workspace's TVAnim Editor, and the view following its drags.
    tools/editor/ui/workspaces/animations/tvanim_window.cpp
    tools/editor/ui/workspaces/animations/animations_workspace.cpp
    tools/editor/ui/live_layer_uv.cpp
    tools/editor/ui/uv_gizmo.cpp
    tools/editor/ui/uv_gizmo_draw.cpp
    tools/editor/ui/workspaces/uv/uv_panel.cpp
    tools/editor/ui/workspaces/uv/uv_wheel.cpp
    tools/editor/ui/workspaces/uv/uv_ribbon.cpp
    tools/editor/ui/workspaces/uv/uv_workspace.cpp
    tools/editor/ui/workspaces/physics/physics_workspace.cpp
    tools/editor/ui/workspaces/physics/physics_cloth_panel.cpp
    tools/editor/ui/services/physics_cloth_tool.cpp
    tools/editor/ui/workspaces/physics/physics_create_tool.cpp
    tools/editor/ui/workspaces/physics/physics_list_window.cpp
    tools/editor/ui/workspaces/physics/physics_inspector.cpp
    tools/editor/ui/workspaces/physics/physics_inspector_body.cpp
    tools/editor/ui/workspaces/physics/physics_inspector_joint.cpp
    tools/editor/ui/workspaces/physics/physics_inspector_force.cpp
    tools/editor/ui/workspaces/physics/physics_inspector_cloth.cpp
    tools/editor/ui/workspaces/physics/physics_inspector_game.cpp
    tools/editor/ui/workspaces/physics/physics_overlay.cpp
    tools/editor/ui/workspaces/physics/physics_overlay_cloth.cpp
    tools/editor/ui/workspaces/physics/physics_panel.cpp
    tools/editor/ui/workspaces/physics/physics_ribbon.cpp
    tools/editor/ui/workspaces/physics/physics_rig_panel.cpp
    tools/editor/ui/workspaces/physics/physics_test_panel.cpp
    tools/editor/ui/workspaces/physics/physics_test_row.cpp
    tools/editor/ui/workspaces/physics/physics_widgets.cpp
    tools/editor/ui/workspaces/physics/physics_timeline.cpp
    tools/editor/ui/workspaces/physics/physics_wheel.cpp
    tools/editor/ui/live_tint.cpp
    # The scalar settings as descriptors: ini key, read rule, page row, reset.
    tools/editor/settings/setting_descriptors.cpp
    # The animation exporter: the device-free recipe/schedule and its ini, the
    # output sinks, the capture loop, and the dialog.
    tools/editor/capture/export_recipe.cpp
    tools/editor/capture/export_ini.cpp
    tools/editor/capture/capture_sinks.cpp
    tools/editor/capture/export_runner.cpp
    tools/editor/capture/export_window.cpp
    tools/editor/capture/capture_controller.cpp
    tools/editor/settings_ini.cpp
    tools/editor/settings_io.cpp
    tools/editor/storage_explorer_ini.cpp
    tools/editor/localization.cpp
    tools/editor/catalog_rules.cpp
    tools/editor/text_shaping.cpp
    # `--ui-shot`: the UI captured to a PNG with no visible window.
    tools/editor/harness/ui_shot.cpp
    # Its scenarios, members of ViewerUI, a file a workspace (MAINTAINABILITY_REDESIGN_PLAN.md §4.2).
    tools/editor/harness/shots/shot_table.cpp
    tools/editor/harness/shots/shots_common.cpp
    tools/editor/harness/shots/shots_shell.cpp
    tools/editor/harness/shots/shots_animations.cpp
    tools/editor/harness/shots/shots_animations_ik.cpp
    tools/editor/harness/shots/shots_effects.cpp
    tools/editor/harness/shots/shots_materials.cpp
    tools/editor/harness/shots/shots_mesh.cpp
    tools/editor/harness/shots/shots_mesh_tools.cpp
    tools/editor/harness/shots/shots_nodes.cpp
    tools/editor/harness/shots/shots_normals.cpp
    tools/editor/harness/shots/shots_physics.cpp
    tools/editor/harness/shots/shots_preview.cpp
    tools/editor/harness/shots/shots_profiles.cpp
    tools/editor/harness/shots/shots_skin.cpp
    tools/editor/harness/shots/shots_uv.cpp
    tools/editor/harness/shots/shots_workshop.cpp
    tools/editor/harness/shots/shots_workshop_soft.cpp
    tools/editor/harness/shots/shots_fit_curves.cpp
    # `--key-map`, `--workspace-tour`, `--settings-round-trip`: the refactor's
    # gates (MAINTAINABILITY_REDESIGN_PLAN.md §3.3).
    tools/editor/harness/key_map_check.cpp
    tools/editor/harness/workspace_tour_check.cpp
    tools/editor/harness/settings_round_trip.cpp
    # `--bench`: one clip's frame cost, timed in a hidden window.
    tools/editor/harness/frame_bench.cpp
    # `--material-preview-check`: the Materials preview rendered and checked (G14).
    tools/editor/harness/material_preview_check.cpp
    tools/editor/harness/effect_stage_check.cpp
    # Every extension the viewer opens and what it is: the dialogs, the loader
    # and the game follow read this one table.
    tools/editor/documents/model_formats.cpp
    tools/editor/ui/file_dialogs.cpp
    tools/editor/ui/services/create_key_dialog.cpp
    # Shared host utilities live in tools/common (used by the Max plugin too).
    tools/common/cubeb_sound_emitter.cpp
    tools/common/audio_decode.cpp
    tools/common/imgui_theme.cpp
    # The ribbon widget: generic ImGui, no viewer types, so a second host can
    # take it without taking the viewer with it.
    tools/common/imgui_ribbon.cpp
    tools/common/ribbon_tile_art.cpp
    # Its icons: what they are drawn in, the pen, and a file a family
    # (icons/drawings.h).
    tools/common/icon_paint.cpp
    tools/common/icons/bodies.cpp
    tools/common/icons/brush.cpp
    tools/common/icons/document.cpp
    tools/common/icons/draw_icon.cpp
    tools/common/icons/edges.cpp
    tools/common/icons/forces.cpp
    tools/common/icons/joints.cpp
    tools/common/icons/keys.cpp
    tools/common/icons/modelling.cpp
    tools/common/icons/pen.cpp
    tools/common/icons/playback.cpp
    tools/common/icons/select.cpp
    tools/common/icons/states.cpp
    tools/common/icons/transform.cpp
    tools/common/icons/uv.cpp
    tools/common/icons/view.cpp
    tools/common/icons/weights.cpp
    tools/common/icons/workspaces.cpp
    # The same for the move / rotate gizmos, beside the view cube, and for the
    # timeline's slider and track bar.
    tools/common/imgui_gizmo.cpp
    # The node wheel's ring, a marking menu under the pointer.
    tools/common/imgui_wheel.cpp
    tools/common/imgui_timeline.cpp
    tools/common/imgui_curves.cpp
    tools/common/imgui_clip_bars.cpp
    tools/common/imgui_app_icon.cpp
    tools/common/log_console.cpp
    # thumbnail_framing now ships in WhiteoutFlakesExplorerLib (linked below),
    # which the viewer also uses for its own camera framing + the embedded
    # Storage Explorer panel.
    # ImGui's GLFW platform backend lives with the viewer rather than the
    # imgui core lib because it pulls in <GLFW/glfw3.h> — the engine library
    # itself only links the renderer-agnostic ImGui core.
    tools/common/imgui_glfw_backend.cpp
    # InputText over std::string, for the path rows and the item filters.
    externals/imgui/misc/cpp/imgui_stdlib.cpp
)
if(WDX_ENABLE_M3)
    list(APPEND WHITEOUTFLAKES_VIEWER_SOURCES tools/editor/features/sc2_animation_files.cpp)
endif()
if(WDX_ENABLE_M2)
    list(APPEND WHITEOUTFLAKES_VIEWER_SOURCES
        tools/editor/features/wow_appearance.cpp
        tools/editor/features/wow_wardrobe.cpp
        tools/editor/features/wow_wardrobe_catalog.cpp
        tools/editor/features/wow_rows.cpp
        tools/editor/features/wow_outfit.cpp
        tools/editor/features/wow_icons.cpp)
endif()
if(WDX_ENABLE_D3)
    list(APPEND WHITEOUTFLAKES_VIEWER_SOURCES
        tools/editor/features/d3_wardrobe.cpp
        tools/editor/features/d3_wardrobe_catalog.cpp
        tools/editor/features/d3_outfit.cpp
        tools/editor/features/d3_icons.cpp
        tools/editor/features/d3_outfit_presets.cpp)
endif()
if(WDX_ENABLE_D2R)
    list(APPEND WHITEOUTFLAKES_VIEWER_SOURCES
        tools/editor/features/d2r_parts.cpp
        tools/editor/features/d2r_wardrobe.cpp
        tools/editor/features/d2r_wardrobe_catalog.cpp
        tools/editor/features/d2r_outfit.cpp
        tools/editor/features/d2r_names.cpp
        tools/editor/features/d2r_icon_colours.cpp
        tools/editor/features/d2r_icons.cpp)
endif()
if(WDX_ENABLE_OVERWATCH)
    list(APPEND WHITEOUTFLAKES_VIEWER_SOURCES tools/editor/features/ow_parts.cpp)
endif()
# What the games' wardrobes share: icons, cut off the interface's thread, saved
# outfits, and the words of their lists.
if(WDX_ENABLE_M2 OR WDX_ENABLE_D2R OR WDX_ENABLE_D3 OR WDX_ENABLE_D4)
    list(APPEND WHITEOUTFLAKES_VIEWER_SOURCES
        tools/editor/features/icon_reader.cpp
        tools/editor/features/outfit_presets.cpp
        tools/editor/features/pose_bounds.cpp
        tools/editor/features/wardrobe_text.cpp)
endif()
if(WDX_ENABLE_D4)
    list(APPEND WHITEOUTFLAKES_VIEWER_SOURCES
        tools/editor/features/d4_actor.cpp
        tools/editor/features/d4_wardrobe.cpp
        tools/editor/features/d4_wardrobe_catalog.cpp
        tools/editor/features/d4_wardrobe_lists.cpp
        tools/editor/features/d4_icons.cpp
        tools/editor/features/d4_outfit_presets.cpp)
endif()
if(WDX_HAVE_FACE)
    list(APPEND WHITEOUTFLAKES_VIEWER_SOURCES tools/editor/features/face_preview.cpp)
endif()
# The editor's MCP server (MCP_SERVER_PLAN.md): cpp-httplib is fetched further
# down and linked into the viewer alone.
option(WDX_ENABLE_MCP "MCP server in the editor (viewer only; fetches cpp-httplib)" ON)
option(WDX_ENABLE_LUA "Lua 5.4 for the MCP server's script_run (viewer only; fetches lua)" ON)
if(WDX_ENABLE_MCP)
    list(APPEND WHITEOUTFLAKES_VIEWER_SOURCES
        tools/editor/mcp/agent_render.cpp
    tools/editor/mcp/agent_scene.cpp
        tools/editor/mcp/base64.cpp
        tools/editor/mcp/command_batch.cpp
        tools/editor/mcp/http_guard.cpp
        tools/editor/mcp/http_transport.cpp
        tools/editor/mcp/json_rpc.cpp
        tools/editor/mcp/mcp_host.cpp
        tools/editor/mcp/mcp_queue.cpp
        tools/editor/mcp/mcp_server.cpp
        tools/editor/mcp/mcp_token.cpp
        tools/editor/mcp/schema_check.cpp
        tools/editor/mcp/stdio_fds.cpp
        tools/editor/mcp/stdio_transport.cpp
        tools/editor/mcp/tool_defs.cpp
        tools/editor/mcp/tool_defs_edit.cpp
        tools/editor/mcp/tools_assets.cpp
        tools/editor/mcp/tools_curves.cpp
        tools/editor/mcp/tools_edit.cpp
        tools/editor/mcp/tools_read.cpp
        tools/editor/mcp/tools_wardrobe.cpp
        tools/editor/mcp/uv_layout.cpp
        tools/editor/ui/mcp_approval.cpp
        tools/editor/ui/mcp_log_window.cpp)
    if(WDX_ENABLE_LUA)
        list(APPEND WHITEOUTFLAKES_VIEWER_SOURCES
            tools/editor/mcp/lua_runner.cpp
            tools/editor/mcp/tools_script.cpp)
    endif()
endif()
# Win32 .rc — embeds resources/flakes_icon.ico as IDI_WHITEOUT_ICON so the
# viewer can hand it to the GLFW HWND via WM_SETICON. On Linux we instead
# load the same icon via glfwSetWindowIcon at runtime (see PlatformWindow::Open).
if(WIN32)
    list(APPEND WHITEOUTFLAKES_VIEWER_SOURCES tools/editor/resource.rc)
endif()
# Merged into the manifest the linker writes: the Windows versions it knows.
if(MSVC)
    list(APPEND WHITEOUTFLAKES_VIEWER_SOURCES tools/editor/app.manifest)
endif()
# macOS: ObjC++ shim that creates the CAMetalLayer + Vulkan surface in
# the order MoltenVK expects (wantsLayer=YES before setLayer:). Replaces
# glfwCreateWindowSurface, which trips VK_ERROR_INITIALIZATION_FAILED on
# macOS 13+ / MoltenVK 1.4. cocoa_window_macos.mm tints the NSWindow's
# title bar to match the ImGui MenuBarBg — Cocoa parity for the Windows
# DwmSetWindowAttribute path in app/platform_window.cpp.
if(APPLE)
    list(APPEND WHITEOUTFLAKES_VIEWER_SOURCES
        tools/editor/vulkan_surface_macos.mm
        tools/editor/cocoa_window_macos.mm
        tools/editor/app/mac_app.mm
    )
endif()
# ---- The edit layer, compiled once (COMPILE_TIME_PLAN.md P3) ----
# Everything under edit/ but edit/host/ is device-free -- no ImGui context, no
# window, no app -- and is this library; edit/host/ is EditService, which drives
# the device, and is the viewer's. (node_pick and node_create name ImGui's
# ImVec2 and call nothing of it.) The viewer links this, and so does every test
# that drives the editor, where each used to compile its own copy. Its commands
# register by an explicit call (command_registry.h), so a static library drops
# none; a registration by static initialiser would be.
set(WHITEOUTFLAKES_EDIT_CORE_SOURCES ${WHITEOUTFLAKES_VIEWER_SOURCES})
list(FILTER WHITEOUTFLAKES_EDIT_CORE_SOURCES INCLUDE REGEX "^tools/editor/edit/")
list(FILTER WHITEOUTFLAKES_EDIT_CORE_SOURCES EXCLUDE REGEX "^tools/editor/edit/host/")
list(REMOVE_ITEM WHITEOUTFLAKES_VIEWER_SOURCES ${WHITEOUTFLAKES_EDIT_CORE_SOURCES})
add_library(WhiteoutFlakesEditCore STATIC ${WHITEOUTFLAKES_EDIT_CORE_SOURCES})
set_target_properties(WhiteoutFlakesEditCore PROPERTIES
    CXX_STANDARD          20
    CXX_STANDARD_REQUIRED ON
)
# tools/common is public: an edit header names a glyph (common/icon.h).
target_include_directories(WhiteoutFlakesEditCore
    PUBLIC  "${CMAKE_CURRENT_SOURCE_DIR}/tools/editor"
            "${CMAKE_CURRENT_SOURCE_DIR}/tools/common")
target_link_libraries(WhiteoutFlakesEditCore PUBLIC WhiteoutFlakesLib)
if(MSVC)
    target_compile_options(WhiteoutFlakesEditCore PRIVATE
        /W3 /EHsc /wd4100 /wd4127 /wd4244 /wd4267)
endif()

add_executable(WhiteoutFlakesStandalone ${WHITEOUTFLAKES_VIEWER_SOURCES})

set_target_properties(WhiteoutFlakesStandalone PROPERTIES
    CXX_STANDARD          20
    CXX_STANDARD_REQUIRED ON
    OUTPUT_NAME           "WhiteoutFlakes"
    RUNTIME_OUTPUT_DIRECTORY         "${CMAKE_BINARY_DIR}/standalone"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG   "${CMAKE_BINARY_DIR}/standalone"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/standalone"
)

# Ship as a GUI-subsystem app in non-Debug configs so no console window pops up
# for end users — the in-app Log Console (Debug menu) surfaces stdout/stderr on
# demand. Debug keeps the default console subsystem so developers still get a
# terminal automatically. /ENTRY:mainCRTStartup preserves the standard int
# main() under /SUBSYSTEM:WINDOWS (which would otherwise want WinMain).
if(MSVC)
    target_link_options(WhiteoutFlakesStandalone PRIVATE
        $<$<NOT:$<CONFIG:Debug>>:/SUBSYSTEM:WINDOWS>
        $<$<NOT:$<CONFIG:Debug>>:/ENTRY:mainCRTStartup>
    )
endif()

target_include_directories(WhiteoutFlakesStandalone PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/tools/editor"
    "${CMAKE_CURRENT_SOURCE_DIR}/tools/common"
    "${CMAKE_CURRENT_SOURCE_DIR}/externals/dr_libs"
    "${CMAKE_CURRENT_SOURCE_DIR}/externals/stb_vorbis"
    "${CMAKE_CURRENT_SOURCE_DIR}/externals/imgui/misc/cpp"
)

target_link_libraries(WhiteoutFlakesStandalone PRIVATE
    WhiteoutFlakesExplorerLib # embedded Storage Explorer + shared thumbnail_framing
    WhiteoutFlakesEditCore    # the edit layer; before the converters it calls
    WhiteoutFlakesConvert     # the model converters behind export/model_export_service
    WhiteoutFlakesLib
    glfw
    nfd
    imgui
    cubeb
)
# The updater's download and its digest check (platform/app_update.cpp): the
# system's own HTTPS and SHA-256.
if(WIN32)
    target_link_libraries(WhiteoutFlakesStandalone PRIVATE winhttp bcrypt)
endif()
if(WDX_HAVE_FACE)
    target_link_libraries(WhiteoutFlakesStandalone PRIVATE WhiteoutFlakesFace)
    target_compile_definitions(WhiteoutFlakesStandalone PRIVATE WDX_HAVE_FACE=1)
endif()

# ---- Precompiled header (COMPILE_TIME_PLAN.md P2) ----
# The standard headers most of these files include, and Dear ImGui for the
# viewer: a third of a file's compile was reading and instantiating them. Never
# a project or WhiteoutLib header -- an edit there would rebuild the PCH and,
# with it, every file. On for MSVC, where it was measured; the other compilers
# build without it, which also stops a missing #include hiding behind it.
if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    option(WDX_VIEWER_PCH "Precompile the STL and Dear ImGui for the viewer" ON)
else()
    option(WDX_VIEWER_PCH "Precompile the STL and Dear ImGui for the viewer" OFF)
endif()
if(WDX_VIEWER_PCH)
    set(WDX_PCH_STD_HEADERS
        <algorithm> <array> <atomic> <cmath> <compare> <cstddef> <cstdint> <cstring>
        <filesystem> <functional> <limits> <map> <memory> <mutex> <optional> <set>
        <span> <stdexcept> <string> <string_view> <thread> <type_traits>
        <unordered_map> <utility> <variant> <vector>)
    target_precompile_headers(WhiteoutFlakesEditCore PRIVATE ${WDX_PCH_STD_HEADERS})
    target_precompile_headers(WhiteoutFlakesStandalone PRIVATE ${WDX_PCH_STD_HEADERS} <imgui.h>)
    # Third-party code keeps the include order its authors wrote.
    set_source_files_properties(
        tools/common/imgui_glfw_backend.cpp
        externals/imgui/misc/cpp/imgui_stdlib.cpp
        tools/common/audio_decode.cpp
        PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
endif()

# ---- Animated WebP export (viewer only) ----
# libwebp is fetched and built at configure time, and linked into the viewer
# alone — no other WhiteoutFlakes target (engine, gfx, lib) depends on it. Only
# libwebp's encoder + mux libraries are built; its command-line tools are
# disabled, so it needs no libpng/libjpeg/libtiff. The viewer's WebP code is
# gated on WDX_HAVE_WEBP and falls back to a clear error when this is OFF.
option(WDX_ENABLE_WEBP
    "Enable animated WebP export in the viewer (fetches libwebp)" ON)
if(WDX_ENABLE_WEBP)
    include(FetchContent)
    set(WEBP_BUILD_ANIM_UTILS OFF CACHE BOOL "" FORCE)
    set(WEBP_BUILD_CWEBP      OFF CACHE BOOL "" FORCE)
    set(WEBP_BUILD_DWEBP      OFF CACHE BOOL "" FORCE)
    set(WEBP_BUILD_GIF2WEBP   OFF CACHE BOOL "" FORCE)
    set(WEBP_BUILD_IMG2WEBP   OFF CACHE BOOL "" FORCE)
    set(WEBP_BUILD_VWEBP      OFF CACHE BOOL "" FORCE)
    set(WEBP_BUILD_WEBPINFO   OFF CACHE BOOL "" FORCE)
    set(WEBP_BUILD_WEBPMUX    OFF CACHE BOOL "" FORCE)
    set(WEBP_BUILD_EXTRAS     OFF CACHE BOOL "" FORCE)
    set(WEBP_BUILD_FUZZTEST   OFF CACHE BOOL "" FORCE)
    set(WEBP_BUILD_LIBWEBPMUX ON  CACHE BOOL "" FORCE) # WebPAnimEncoder lives here
    FetchContent_Declare(libwebp
        GIT_REPOSITORY https://github.com/webmproject/libwebp.git
        GIT_TAG        v1.5.0
        GIT_SHALLOW    TRUE
    )
    # Build libwebp as STATIC libraries regardless of the project-wide
    # BUILD_SHARED_LIBS, so the viewer embeds the encoder/mux directly and
    # ships no libwebp.dll. BUILD_SHARED_LIBS is shadowed as a normal variable
    # for libwebp's add_subdirectory scope, then restored.
    set(_wdx_prev_bsl_set FALSE)
    if(DEFINED BUILD_SHARED_LIBS)
        set(_wdx_prev_bsl_set TRUE)
        set(_wdx_prev_bsl "${BUILD_SHARED_LIBS}")
    endif()
    set(BUILD_SHARED_LIBS OFF)

    # libwebp registers install() rules for every one of its targets with no
    # opt-out. FetchContent leaves the ones we don't link (webpdecoder,
    # webpdemux) out of the build, so `cmake --install` would then fail trying
    # to stage artefacts that were never built. We link libwebp statically
    # into the viewer alone and never want it in WhiteoutFlakes' install tree,
    # so neutralise install() for the duration of libwebp's add_subdirectory.
    # Single override → _install is reliably the builtin; a flag re-enables it
    # afterwards so WhiteoutFlakes' own install rules still run.
    set(_wdx_suppress_install TRUE)
    function(install)
        if(NOT _wdx_suppress_install)
            _install(${ARGV})
        endif()
    endfunction()

    # Universal build: libwebp probes SIMD by compiling for both slices at
    # once, so every probe fails and it passes -mno-sse2 — without which the
    # x86_64 slice cannot even parse the SDK's <math.h> (_Float16). Re-enable
    # the baseline for that slice only; both slices then build scalar.
    get_directory_property(_wdx_prev_copts COMPILE_OPTIONS)
    if(APPLE AND CMAKE_OSX_ARCHITECTURES MATCHES ";")
        add_compile_options("SHELL:-Xarch_x86_64 -msse2")
    endif()

    FetchContent_MakeAvailable(libwebp)

    set_property(DIRECTORY PROPERTY COMPILE_OPTIONS "${_wdx_prev_copts}")
    set(_wdx_suppress_install FALSE)
    if(_wdx_prev_bsl_set)
        set(BUILD_SHARED_LIBS "${_wdx_prev_bsl}")
    else()
        unset(BUILD_SHARED_LIBS)
    endif()
    target_link_libraries(WhiteoutFlakesStandalone PRIVATE webp libwebpmux)
    target_include_directories(WhiteoutFlakesStandalone SYSTEM PRIVATE
        "${libwebp_SOURCE_DIR}/src")
    target_compile_definitions(WhiteoutFlakesStandalone PRIVATE WDX_HAVE_WEBP=1)
    message(STATUS
        "WhiteoutFlakesStandalone: animated WebP export enabled (libwebp v1.5.0)")
endif()

# ---- metal_smoke ----
# Tiny diagnostic tool that opens a GLFW window, asks gfx for a Metal
# device + swap chain, and runs a magenta clear loop. Bypasses the
# renderer entirely so it can run before the BLS / pipeline / asset
# wiring is finished. Used to verify the Metal backend's swap-chain +
# render-pass + Present path during bring-up.
if(WDX_ENABLE_METAL AND APPLE)
    # Compile the bundled triangle shader to a .metallib next to the
    # smoke binary at build time. xcrun metal needs `-mmacosx-version-min`
    # — we pin it to the same 11.0 the Wc3Shaders pipeline uses (metallib
    # 1.2.5, see externals/Wc3Shaders/compile_all_slang.py).
    set(_metal_smoke_metal "${CMAKE_CURRENT_SOURCE_DIR}/tools/metal_smoke/triangle.metal")
    set(_metal_smoke_air   "${CMAKE_BINARY_DIR}/standalone/triangle.air")
    set(_metal_smoke_lib   "${CMAKE_BINARY_DIR}/standalone/triangle.metallib")
    add_custom_command(
        OUTPUT  "${_metal_smoke_lib}"
        DEPENDS "${_metal_smoke_metal}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/standalone"
        COMMAND xcrun metal -c "-mmacosx-version-min=11.0"
                            "${_metal_smoke_metal}"
                            -o "${_metal_smoke_air}"
        COMMAND xcrun metallib "${_metal_smoke_air}" -o "${_metal_smoke_lib}"
        COMMAND ${CMAKE_COMMAND} -E remove "${_metal_smoke_air}"
        VERBATIM
        COMMENT "metal_smoke: compiling triangle.metal -> triangle.metallib"
    )
    add_custom_target(metal_smoke_shader DEPENDS "${_metal_smoke_lib}")

    add_executable(metal_smoke tools/metal_smoke/metal_smoke.cpp)
    add_dependencies(metal_smoke metal_smoke_shader)
    set_target_properties(metal_smoke PROPERTIES
        CXX_STANDARD          20
        CXX_STANDARD_REQUIRED ON
        RUNTIME_OUTPUT_DIRECTORY         "${CMAKE_BINARY_DIR}/standalone"
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/standalone"
    )
    target_link_libraries(metal_smoke PRIVATE WhiteoutFlakesGfx glfw)
endif()

# Viewer includes <vulkan/vulkan.h> unconditionally (for the Linux surface
# path via glfwCreateWindowSurface). On Windows the include compiles but
# the Vulkan-using code is gated behind `#if !defined(_WIN32)`; we still
# need the headers + import lib on PATH so the TU compiles.
if(Vulkan_FOUND)
    target_link_libraries(WhiteoutFlakesStandalone PRIVATE Vulkan::Vulkan)
elseif(UNIX AND NOT APPLE)
    message(FATAL_ERROR
        "WhiteoutFlakesStandalone requires the Vulkan SDK on Linux (it's the "
        "only swap-chain backend on this platform). Install vulkan-sdk or "
        "libvulkan-dev + headers and re-run CMake.")
endif()

# WebGPU-distribution ships prebuilt Dawn as a DLL — copy it next to the
# exe so the loader finds it at runtime. The helper is a no-op when the
# backend is built statically; see WebGPU.md §10.
if(WDX_ENABLE_WEBGPU)
    target_copy_webgpu_binaries(WhiteoutFlakesStandalone)
endif()

if(MSVC)
    target_compile_options(WhiteoutFlakesStandalone PRIVATE
        /W3 /EHsc
        /wd4100 /wd4127 /wd4244 /wd4267
    )
endif()

# The AppImage meets distros whose libstdc++ is older than the GCC that built
# it (GLIBCXX_3.4.32 needs GCC 13), and linuxdeploy never bundles libstdc++.
if(UNIX AND NOT APPLE AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    target_link_options(WhiteoutFlakesStandalone PRIVATE -static-libstdc++ -static-libgcc)
endif()

if(WDX_BUILD_WC3_SHADERS OR WDX_USE_PREBUILT_SHADERS)
    add_dependencies(WhiteoutFlakesStandalone Wc3Shaders)
endif()

# imgui_theme.cpp is compiled directly into the viewer and pulls in the
# embedded Roboto header generated by WhiteoutFlakesEmbedded.
add_dependencies(WhiteoutFlakesStandalone WhiteoutFlakesEmbedded)

# The viewer's version: Help ▸ About and the macOS bundle read this number.
# About adds the commit to it until a tag at or past it is in reach, and is
# `git describe` from then on (resources/version_header.cmake). Stamped on
# every build rather than at configure, where it would be a commit behind
# after the next commit.
set(WDX_VIEWER_VERSION "3.2.0")
find_package(Git QUIET)
set(WDX_VERSION_H "${EMBED_OUT_DIR}/wdx_version.h")
add_custom_target(WhiteoutFlakesVersion
    COMMAND "${CMAKE_COMMAND}"
            "-DGIT=${GIT_EXECUTABLE}"
            "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}"
            "-DBASE=${WDX_VIEWER_VERSION}"
            "-DOUTPUT=${WDX_VERSION_H}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/resources/version_header.cmake"
    BYPRODUCTS "${WDX_VERSION_H}"
    COMMENT "Stamping wdx_version.h"
    VERBATIM
)
add_dependencies(WhiteoutFlakesStandalone WhiteoutFlakesVersion)

# Localization catalogs (lang/*.ini) and the bundled Noto CJK fonts (fonts/*.ttf)
# are runtime assets. Stage them into standalone/ (the RUNTIME_OUTPUT_DIRECTORY),
# mirroring how the prebuilt shaders are staged — NOT into $<TARGET_FILE_DIR>,
# which on macOS is the bundle's Contents/MacOS/ where codesign rejects non-code
# files. On Windows/Linux standalone/ IS the exe dir, so the viewer finds them
# next to itself; on macOS they sit beside the .app and the install() rules below
# copy them into Contents/Resources/ (where AssetDir() resolves them at runtime).
# Uses copy_directory (not copy_directory_if_different) — the latter needs CMake
# 3.26, but our floor is 3.20 and CI runners ship as old as 3.22, matching the
# copy_directory the shader-staging rules above already use.
#
# Stage beside the exe, which is what AssetDir() reads. `standalone/` is NOT
# always that directory: this target pins RUNTIME_OUTPUT_DIRECTORY_DEBUG and
# _RELEASE to `standalone/`, so Visual Studio puts those two configs there —
# but every other config (RelWithDebInfo) still lands in a per-config
# subdirectory below it. A fixed CMAKE_CFG_INTDIR gets that backwards for
# BOTH: it staged Release into `standalone/Release/lang` while the exe sat in
# `standalone/` reading a catalog nothing had written since the last time the
# paths happened to agree, so every string added after that point rendered as
# its raw key. TARGET_FILE_DIR is the exe's directory in every config.
#
# Apple keeps the `standalone/` form: TARGET_FILE_DIR inside a bundle is
# Contents/MacOS/, where codesign rejects non-code files, so the catalogs sit
# beside the .app and the install() rules below place them in
# Contents/Resources/ (where AssetDir() resolves them at runtime).
if(APPLE)
    set(WDX_ASSET_STAGE_DIR "${CMAKE_BINARY_DIR}/standalone/${CMAKE_CFG_INTDIR}")
else()
    set(WDX_ASSET_STAGE_DIR "$<TARGET_FILE_DIR:WhiteoutFlakesStandalone>")
endif()
add_custom_command(TARGET WhiteoutFlakesStandalone POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/lang"
        "${WDX_ASSET_STAGE_DIR}/lang"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/fonts"
        "${WDX_ASSET_STAGE_DIR}/fonts"
    # The guide Help ▸ Guide opens: pages built by scripts/guide.py and
    # committed, as the prebuilt shaders are.
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/guide"
        "${WDX_ASSET_STAGE_DIR}/guide"
    # The models the guide's tutorials open, and the templates.
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/samples"
        "${WDX_ASSET_STAGE_DIR}/samples"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/templates"
        "${WDX_ASSET_STAGE_DIR}/templates"
    # The release notes Help ▸ What's New shows.
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/changelog.md"
        "${WDX_ASSET_STAGE_DIR}/changelog.md"
    VERBATIM)
# The names of Overwatch's files (io/ow/ow_names.h), which the game has none for,
# and in a release World of Warcraft's (scripts/fetch-wow-listfile.sh).
if(WDX_ENABLE_OVERWATCH OR WDX_ENABLE_M2)
    add_custom_command(TARGET WhiteoutFlakesStandalone POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/resources/listfiles"
            "${WDX_ASSET_STAGE_DIR}/listfiles"
        VERBATIM)
endif()

# CornSyrup's library beside the exe, and its `cfxlib` where the library looks
# for it: beside the exe, or in a bundle's Contents/Resources (code alone in
# Contents/MacOS), both of which the bundle's install copies as they are.
if(APPLE)
    add_custom_command(TARGET WhiteoutFlakesStandalone POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${cornsyrup_LIBRARY}"
            "$<TARGET_FILE_DIR:WhiteoutFlakesStandalone>/libcornsyrup.dylib"
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${cornsyrup_CFXLIB_DIR}"
            "$<TARGET_BUNDLE_CONTENT_DIR:WhiteoutFlakesStandalone>/Resources/cfxlib"
        VERBATIM)
else()
    cornsyrup_copy_runtime(WhiteoutFlakesStandalone)
endif()

# ---- MCP server (viewer only) ----
# cpp-httplib is header-only: SOURCE_SUBDIR=no-such-dir keeps its own CMake,
# and with it the OpenSSL / zlib / brotli probes, from ever running (the same
# trick casc_server uses for asio). No exceptions, as everywhere else here.
if(WDX_ENABLE_MCP)
    include(FetchContent)
    FetchContent_Declare(httplib
        GIT_REPOSITORY https://github.com/yhirose/cpp-httplib.git
        GIT_TAG        v0.59.0
        GIT_SHALLOW    TRUE
        SOURCE_SUBDIR  no-such-dir
    )
    FetchContent_MakeAvailable(httplib)
    target_include_directories(WhiteoutFlakesStandalone SYSTEM PRIVATE "${httplib_SOURCE_DIR}")
    target_compile_definitions(WhiteoutFlakesStandalone PRIVATE WDX_HAVE_MCP=1 CPPHTTPLIB_NO_EXCEPTIONS)
    if(WIN32)
        target_link_libraries(WhiteoutFlakesStandalone PRIVATE ws2_32)
    endif()
    # The server's instructions and manual pages, read at runtime beside the exe.
    add_custom_command(TARGET WhiteoutFlakesStandalone POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/resources/mcp"
            "${WDX_ASSET_STAGE_DIR}/mcp"
        VERBATIM)
    message(STATUS "WhiteoutFlakesStandalone: MCP server enabled (cpp-httplib v0.59.0)")
    # Lua for script_run (MCP_SERVER_PLAN.md N8), fetched as httplib is: the
    # core with the base, string, table, math and utf8 libraries, and nothing
    # else, so io, os, debug, package and coroutine cannot be opened.
    if(WDX_ENABLE_LUA)
        enable_language(C)
        FetchContent_Declare(lua
            GIT_REPOSITORY https://github.com/lua/lua.git
            GIT_TAG        v5.4.7
            GIT_SHALLOW    TRUE
            SOURCE_SUBDIR  no-such-dir
        )
        FetchContent_MakeAvailable(lua)
        set(WDX_LUA_SOURCES lapi lcode lctype ldebug ldo ldump lfunc lgc llex lmem lobject lopcodes lparser lstate
                            lstring ltable ltm lundump lvm lzio lauxlib lbaselib lstrlib ltablib lmathlib lutf8lib)
        list(TRANSFORM WDX_LUA_SOURCES PREPEND "${lua_SOURCE_DIR}/")
        list(TRANSFORM WDX_LUA_SOURCES APPEND ".c")
        add_library(wdx_lua STATIC ${WDX_LUA_SOURCES})
        target_include_directories(wdx_lua SYSTEM PUBLIC "${lua_SOURCE_DIR}")
        # Errors as setjmp/longjmp whatever the compiler, and a pinned string
        # seed, so one script takes one path.
        target_compile_definitions(wdx_lua PUBLIC LUA_USE_LONGJMP)
        set(WDX_LUA_CONF "${CMAKE_CURRENT_SOURCE_DIR}/tools/editor/mcp/wf_luaconf.h")
        if(MSVC)
            target_compile_options(wdx_lua PRIVATE /W0 "/FI${WDX_LUA_CONF}")
        else()
            target_compile_options(wdx_lua PRIVATE -w -include "${WDX_LUA_CONF}")
        endif()
        target_link_libraries(WhiteoutFlakesStandalone PRIVATE wdx_lua)
        target_compile_definitions(WhiteoutFlakesStandalone PRIVATE WDX_HAVE_LUA=1)
        message(STATUS "WhiteoutFlakesStandalone: script_run enabled (Lua v5.4.7)")
    endif()
endif()

# ---- Text shaping (viewer only) ----
# HarfBuzz shapes the Thai, Devanagari, Arabic and Hebrew of the UI catalogs
# as they load (LANGUAGE_PACKS_DESIGN.md D13, D15). Only `tools/editor/text_shaping.cpp`
# calls it, so it links to the viewer and the shaping tests, never to
# WhiteoutFlakesLib, the Max plugin or the web viewer. Its one unity file is
# compiled here; SOURCE_SUBDIR keeps its own CMake from running.
include(FetchContent)
FetchContent_Declare(wdx_harfbuzz_src
    GIT_REPOSITORY https://github.com/harfbuzz/harfbuzz.git
    GIT_TAG        15.2.0 # ed51d202cfd0c29372d3ee056eb0dc715688a410
    GIT_SHALLOW    TRUE
    SOURCE_SUBDIR  wdx-sources-only
)
FetchContent_MakeAvailable(wdx_harfbuzz_src)
add_library(wdx_harfbuzz STATIC "${wdx_harfbuzz_src_SOURCE_DIR}/src/harfbuzz.cc")
target_include_directories(wdx_harfbuzz SYSTEM PUBLIC "${wdx_harfbuzz_src_SOURCE_DIR}/src")
if(MSVC)
    # Third-party: its warnings are not ours to fix, and one translation unit
    # this size needs the wide object format.
    target_compile_options(wdx_harfbuzz PRIVATE /W0 /bigobj)
else()
    target_compile_options(wdx_harfbuzz PRIVATE -w)
endif()
# SheenBidi orders the right-to-left catalogs (D17-D19): the Unicode
# Bidirectional Algorithm and its mirror table. It is C, built from its unity
# file as HarfBuzz is, and linked the same way.
enable_language(C)
FetchContent_Declare(wdx_sheenbidi_src
    GIT_REPOSITORY https://github.com/Tehreer/SheenBidi.git
    GIT_TAG        v3.1.0 # ad1e91b4fc0f70480bd817931c05699837b1b7fb
    GIT_SHALLOW    TRUE
    SOURCE_SUBDIR  wdx-sources-only
)
FetchContent_MakeAvailable(wdx_sheenbidi_src)
add_library(wdx_sheenbidi STATIC "${wdx_sheenbidi_src_SOURCE_DIR}/Source/SheenBidi.c")
target_compile_definitions(wdx_sheenbidi PRIVATE SB_CONFIG_UNITY)
target_include_directories(wdx_sheenbidi SYSTEM PUBLIC "${wdx_sheenbidi_src_SOURCE_DIR}/Headers")
target_include_directories(wdx_sheenbidi PRIVATE "${wdx_sheenbidi_src_SOURCE_DIR}/Source")
if(MSVC)
    target_compile_options(wdx_sheenbidi PRIVATE /W0)
else()
    target_compile_options(wdx_sheenbidi PRIVATE -w)
endif()
target_link_libraries(WhiteoutFlakesStandalone PRIVATE wdx_harfbuzz wdx_sheenbidi)
message(STATUS "WhiteoutFlakesStandalone: UI text shaping (HarfBuzz 15.2.0, SheenBidi 3.1.0)")

# ---- ModelExplorer ----
# A CASC browser that renders a grid of live model/effect thumbnails, each in
# its own scene+viewport (exercises the multi-scene renderer). Mirrors the
# standalone viewer's window/device/ImGui boilerplate and shares tools/common.
# The browser / pool / panel / framing now live in WhiteoutFlakesExplorerLib;
# this target keeps only the standalone shell (window + device + ImGui context)
# and the entry point + headless self-tests.
set(WHITEOUTFLAKES_EXPLORER_SOURCES
    tools/model_explorer/explorer_main.cpp
    tools/model_explorer/explorer_app.cpp
    tools/common/cubeb_sound_emitter.cpp
    tools/common/audio_decode.cpp
    tools/common/imgui_theme.cpp
    tools/common/imgui_glfw_backend.cpp
)
if(APPLE)
    list(APPEND WHITEOUTFLAKES_EXPLORER_SOURCES
        tools/editor/vulkan_surface_macos.mm
        tools/editor/cocoa_window_macos.mm
    )
endif()
add_executable(WhiteoutFlakesExplorer ${WHITEOUTFLAKES_EXPLORER_SOURCES})
set_target_properties(WhiteoutFlakesExplorer PROPERTIES
    CXX_STANDARD          20
    CXX_STANDARD_REQUIRED ON
    OUTPUT_NAME           "ModelExplorer"
    RUNTIME_OUTPUT_DIRECTORY         "${CMAKE_BINARY_DIR}/standalone"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG   "${CMAKE_BINARY_DIR}/standalone"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/standalone"
)
target_include_directories(WhiteoutFlakesExplorer PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/tools/model_explorer"
    "${CMAKE_CURRENT_SOURCE_DIR}/tools/common"
    "${CMAKE_CURRENT_SOURCE_DIR}/externals/dr_libs"
    "${CMAKE_CURRENT_SOURCE_DIR}/externals/stb_vorbis"
)
target_link_libraries(WhiteoutFlakesExplorer PRIVATE
    WhiteoutFlakesExplorerLib
    WhiteoutFlakesLib
    glfw
    nfd
    imgui
    cubeb
)
if(Vulkan_FOUND)
    target_link_libraries(WhiteoutFlakesExplorer PRIVATE Vulkan::Vulkan)
elseif(UNIX AND NOT APPLE)
    message(FATAL_ERROR "WhiteoutFlakesExplorer requires the Vulkan SDK on Linux.")
endif()
if(WDX_ENABLE_WEBGPU)
    target_copy_webgpu_binaries(WhiteoutFlakesExplorer)
endif()
if(MSVC)
    target_compile_options(WhiteoutFlakesExplorer PRIVATE
        /W3 /EHsc /wd4100 /wd4127 /wd4244 /wd4267)
endif()
if(WDX_BUILD_WC3_SHADERS OR WDX_USE_PREBUILT_SHADERS)
    add_dependencies(WhiteoutFlakesExplorer Wc3Shaders)
endif()
add_dependencies(WhiteoutFlakesExplorer WhiteoutFlakesEmbedded)

# ---- Optional: 3ds Max plugin (.dlx) ----
option(WDX_BUILD_MAX_PLUGIN
    "Build the WhiteoutFlakes 3ds Max plugin (requires Max SDK + -DMAX_VERSION)"
    OFF)

if(WDX_BUILD_MAX_PLUGIN)
    if(NOT WIN32)
        message(FATAL_ERROR "WDX_BUILD_MAX_PLUGIN=ON requires Windows (3ds Max SDK is Windows-only).")
    endif()
    if(WDX_TARGET_WINDOWS7)
        message(FATAL_ERROR "WDX_BUILD_MAX_PLUGIN needs the C runtime 3ds Max shares, and WDX_TARGET_WINDOWS7 links one in.")
    endif()
    add_subdirectory(tools/max_plugin)
endif()

# ---- Optional: C ABI shared library (language bindings) ------------------
# Flat-C surface over the public renderer headers, generated by
# `python -m tools.bindings.codegen flakes`. Consumed today by the Rust
# crate in bindings/rust/; see BINDINGS.md.
option(WDX_BUILD_C_BINDINGS
    "Build whiteoutflakes_native, the C ABI shared library for language bindings"
    OFF)
option(WDX_BUILD_C_STATIC
    "Also build whiteoutflakes_native_static (requires WDX_BUILD_C_BINDINGS)"
    OFF)
if(WDX_BUILD_C_BINDINGS)
    add_subdirectory(bindings/c)
endif()

# ---- CASC dev server -----------------------------------------------------
# Opt-in Crow HTTP server that fronts WhiteoutLib's CASC reader, used to
# feed real WC3 assets to the WASM viewer over a local origin (imitates
# Hiveworkshop's CASC-backed asset delivery). The Crow dep is fetched
# inside the subdirectory so it's scoped to this target only.
option(WDX_BUILD_CASC_SERVER
    "Build the wf_casc_server tool (Crow HTTP server + WhiteoutLib CASC)"
    OFF)
if(WDX_BUILD_CASC_SERVER)
    if(NOT WHITEOUT_ENABLE_CASC)
        message(FATAL_ERROR
            "WDX_BUILD_CASC_SERVER=ON requires WHITEOUT_ENABLE_CASC=ON.")
    endif()
    # Lives under tools/web_viewer/ since it exists to feed the web viewer
    # — CASC-backed loose-file delivery imitating Hiveworkshop's service.
    add_subdirectory(tools/web_viewer/casc_server)
endif()

endif()  # NOT EMSCRIPTEN — standalone viewer block

# The targets with enough files for one compiler to be the bottleneck.
# whiteout_lib is an interface over WhiteoutLib's modules; they compile.
wdx_parallel_compile(
    whiteout_core whiteout_textures whiteout_models whiteout_wem whiteout_wem_convert whiteout_wem_edit
    whiteout_casc whiteout_mpq
    WhiteoutFlakesGfx WhiteoutFlakesLib WhiteoutFlakesConvert WhiteoutFlakesEditCore
    WhiteoutFlakesExplorerLib WhiteoutFlakesExplorer WhiteoutFlakesStandalone)

# ============================================================================
# Unit tests — Catch2 v3 (opt-in)
#
# `cmake -S . -B build -DWDX_BUILD_TESTS=ON` then `ctest --test-dir build`
# (or `cmake --build build --target check`). Off by default because it fetches
# Catch2 at configure time, which an offline / air-gapped configure can't do.
# Covers the headless parts of the engine only — see tests/CMakeLists.txt.
# ============================================================================
option(WDX_BUILD_TESTS "Build the Catch2 unit tests (fetches Catch2)" OFF)
if(WDX_BUILD_TESTS AND NOT EMSCRIPTEN)
    enable_testing()
    add_subdirectory(tests)
endif()

# ---- Web viewer: WASM module + JS facade (Emscripten only) ----
# The package defines wf_web (wf-core.{js,wasm} + JS staging); the demo
# layers index.html + sw.js on top, so the order matters.
if(EMSCRIPTEN)
    add_subdirectory(packages/whiteout-js-viewer)
    add_subdirectory(tools/web_viewer)
endif()

# The licence, its AI notice and the third-party notices: every package of the
# viewer carries them. The install rules below place them in the AppImage and
# the .app; the Windows zip takes them in windows.yml's Package step.
set(WDX_LICENSE_FILES
    "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE"
    "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE-AI.md"
    "${CMAKE_CURRENT_SOURCE_DIR}/THIRD-PARTY.md")

# ============================================================================
# Linux AppImage staging
#
# `cmake --install build --prefix AppDir/usr` populates the AppDir layout
# linuxdeploy expects. The AppImage runs the binary from AppDir/usr/bin and
# the engine's exe-dir search root picks up the staged BLS files next to it
# (no special XDG lookup needed). The .desktop file + icon get installed to
# AppDir/usr/share/{applications,icons/hicolor/256x256/apps}.
# ============================================================================
if(UNIX AND NOT APPLE AND NOT EMSCRIPTEN)
    include(GNUInstallDirs)

    install(TARGETS WhiteoutFlakesStandalone
            RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

    # BLS shader bundles staged by the Wc3Shaders custom target sit at
    # ${CMAKE_BINARY_DIR}/standalone/shaders (and optionally debug_shaders).
    # Install them next to the binary so FileContentProvider's exe-dir
    # search root resolves them with no path config. Both WDX_BUILD_WC3_SHADERS
    # and WDX_USE_PREBUILT_SHADERS produce the same staging layout, so this
    # install fires for either source.
    if(WDX_BUILD_WC3_SHADERS OR WDX_USE_PREBUILT_SHADERS)
        install(DIRECTORY "${CMAKE_BINARY_DIR}/standalone/shaders/"
                DESTINATION ${CMAKE_INSTALL_BINDIR}/shaders
                OPTIONAL)
        if(WDX_BUILD_WC3_DEBUG_SHADERS)
            install(DIRECTORY "${CMAKE_BINARY_DIR}/standalone/debug_shaders/"
                    DESTINATION ${CMAKE_INSTALL_BINDIR}/debug_shaders
                    OPTIONAL)
        endif()
    endif()

    # AppImage / XDG installs need the icon basename to match the .desktop's
    # `Icon=WhiteoutFlakes` directive, so we rename the source file
    # (flakes_icon_linux.png is the right size for this slot) at install time.
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/resources/flakes_icon_linux.png"
            DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/256x256/apps
            RENAME WhiteoutFlakes.png)

    # Pre-baked PSO replay trace: seeds the Vulkan pipeline cache on first
    # launch so the user doesn't pay the cold-build hitch. Lives next to the
    # binary inside the AppImage; platform_paths.cpp copies it into $XDG_CACHE_HOME/
    # WhiteoutFlakes/ if no per-user trace exists yet (subsequent runs save
    # their own additions there).
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/prebuilt/pso_trace.bin")
        install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/prebuilt/pso_trace.bin"
                DESTINATION ${CMAKE_INSTALL_BINDIR})
    endif()

    # Localization catalogs + bundled Noto fonts, next to the binary where
    # AssetDir() (== the exe dir on Linux) resolves them inside the AppImage.
    install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/resources/lang/"
            DESTINATION ${CMAKE_INSTALL_BINDIR}/lang)
    install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/resources/fonts/"
            DESTINATION ${CMAKE_INSTALL_BINDIR}/fonts)
    install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/resources/guide/"
            DESTINATION ${CMAKE_INSTALL_BINDIR}/guide)
    install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/resources/samples/"
            DESTINATION ${CMAKE_INSTALL_BINDIR}/samples)
    install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/resources/templates/"
            DESTINATION ${CMAKE_INSTALL_BINDIR}/templates)
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/resources/changelog.md"
            DESTINATION ${CMAKE_INSTALL_BINDIR})
    if(WDX_ENABLE_OVERWATCH OR WDX_ENABLE_M2)
        install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/resources/listfiles/"
                DESTINATION ${CMAKE_INSTALL_BINDIR}/listfiles)
    endif()
    if(WDX_ENABLE_MCP)
        install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/resources/mcp/"
                DESTINATION ${CMAKE_INSTALL_BINDIR}/mcp)
    endif()
    # CornSyrup's library and its cfxlib, beside the binary, whose rpath is
    # $ORIGIN (cornsyrup_copy_runtime).
    cornsyrup_install_runtime(DESTINATION ${CMAKE_INSTALL_BINDIR})

    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/packaging/linux/WhiteoutFlakes.desktop"
            DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)

    install(FILES ${WDX_LICENSE_FILES}
            DESTINATION ${CMAKE_INSTALL_DATADIR}/doc/WhiteoutFlakes)
endif()

# ============================================================================
# macOS .app bundle staging
#
# `cmake --install build --prefix <stagedir>` produces
# <stagedir>/WhiteoutFlakes.app/ with the standard layout:
#   Contents/MacOS/WhiteoutFlakes        ← executable
#   Contents/Resources/WhiteoutFlakes.icns
#   Contents/Resources/shaders/...        ← prebuilt BLS bundle
#   Contents/Resources/pso_trace.bin
#   Contents/Resources/samples/, templates/
#   Contents/Frameworks/                  ← MoltenVK + libvulkan + ICD
#   Contents/Info.plist
# Dylib + ICD bundling lives in the GitHub Actions YAML (dylibbundler /
# install_name_tool / hand-copy from the LunarG SDK) since it depends on
# the runner's SDK install path. The CMake side just builds the skeleton.
# ============================================================================
if(APPLE)
    # Mark the executable as a macOS bundle. CMake then arranges the build
    # output as `WhiteoutFlakes.app/Contents/MacOS/WhiteoutFlakes` directly
    # (no manual mkdir / mv needed).
    set_target_properties(WhiteoutFlakesStandalone PROPERTIES
        MACOSX_BUNDLE                          TRUE
        MACOSX_BUNDLE_BUNDLE_NAME              "WhiteoutFlakes+"
        MACOSX_BUNDLE_GUI_IDENTIFIER           "com.whiteoutflakes.viewer"
        MACOSX_BUNDLE_BUNDLE_VERSION           "${WDX_VIEWER_VERSION}"
        MACOSX_BUNDLE_SHORT_VERSION_STRING     "${WDX_VIEWER_VERSION}"
        MACOSX_BUNDLE_ICON_FILE                "WhiteoutFlakes.icns"
        MACOSX_BUNDLE_INFO_PLIST
            "${CMAKE_CURRENT_SOURCE_DIR}/packaging/macos/Info.plist.in"
        # Bundled dylibs live next to the executable in
        # Contents/Frameworks; @executable_path is the bundle's MacOS dir
        # at runtime, so ../Frameworks resolves correctly. The plain
        # @executable_path entry covers libwebgpu_dawn.dylib, which Dawn's
        # WebGPU-distribution helper drops as a sibling of the exe via
        # target_copy_webgpu_binaries rather than moving it to Frameworks/.
        INSTALL_RPATH                          "@executable_path;@executable_path/../Frameworks"
        BUILD_WITH_INSTALL_RPATH               TRUE
    )

    # Generate WhiteoutFlakes.icns from the iconset committed under
    # resources/FlakesMacOS.iconset/. Apple's iconutil only exists on
    # macOS hosts; we use it as a build-time codegen step.
    set(_iconset_src "${CMAKE_CURRENT_SOURCE_DIR}/resources/FlakesMacOS.iconset")
    set(_icns_out    "${CMAKE_CURRENT_BINARY_DIR}/WhiteoutFlakes.icns")
    add_custom_command(
        OUTPUT  "${_icns_out}"
        COMMAND iconutil -c icns -o "${_icns_out}" "${_iconset_src}"
        DEPENDS "${_iconset_src}"
        COMMENT "macOS: iconutil ${_iconset_src} -> WhiteoutFlakes.icns"
        VERBATIM)
    add_custom_target(WhiteoutFlakesIcns ALL DEPENDS "${_icns_out}")
    add_dependencies(WhiteoutFlakesStandalone WhiteoutFlakesIcns)

    # ---- Install rules -------------------------------------------------
    # Bundle goes at the install root (`WhiteoutFlakes.app/`). Everything
    # except the executable itself lives under Contents/Resources/ —
    # macOS treats anything in Contents/MacOS/ as code and `codesign
    # --force` fails on non-Mach-O files (`.bls` etc.) shipped there.
    # The engine's DiscoverExecutableDirectory() has a .app-aware path:
    # when the exe sits at Contents/MacOS/X, the search root resolves
    # to Contents/Resources/ instead.
    install(TARGETS WhiteoutFlakesStandalone
            BUNDLE  DESTINATION .)

    install(FILES "${_icns_out}"
            DESTINATION WhiteoutFlakes.app/Contents/Resources)

    if(WDX_BUILD_WC3_SHADERS OR WDX_USE_PREBUILT_SHADERS)
        install(DIRECTORY "${CMAKE_BINARY_DIR}/standalone/shaders/"
                DESTINATION WhiteoutFlakes.app/Contents/Resources/shaders
                OPTIONAL)
    endif()

    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/prebuilt/pso_trace.bin")
        install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/prebuilt/pso_trace.bin"
                DESTINATION WhiteoutFlakes.app/Contents/Resources)
    endif()

    # Localization catalogs + bundled Noto fonts — into Contents/Resources/
    # (NOT Contents/MacOS/, where codesign rejects non-code files). AssetDir()
    # resolves these from Contents/Resources/ on macOS.
    install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/resources/lang/"
            DESTINATION WhiteoutFlakes.app/Contents/Resources/lang)
    install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/resources/fonts/"
            DESTINATION WhiteoutFlakes.app/Contents/Resources/fonts)
    install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/resources/guide/"
            DESTINATION WhiteoutFlakes.app/Contents/Resources/guide)
    install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/resources/samples/"
            DESTINATION WhiteoutFlakes.app/Contents/Resources/samples)
    install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/resources/templates/"
            DESTINATION WhiteoutFlakes.app/Contents/Resources/templates)
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/resources/changelog.md"
            DESTINATION WhiteoutFlakes.app/Contents/Resources)
    if(WDX_ENABLE_OVERWATCH OR WDX_ENABLE_M2)
        install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/resources/listfiles/"
                DESTINATION WhiteoutFlakes.app/Contents/Resources/listfiles)
    endif()
    if(WDX_ENABLE_MCP)
        install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/resources/mcp/"
                DESTINATION WhiteoutFlakes.app/Contents/Resources/mcp)
    endif()
    install(FILES ${WDX_LICENSE_FILES}
            DESTINATION WhiteoutFlakes.app/Contents/Resources)

    # Self-contained bundle: stage the Vulkan loader + MoltenVK driver and
    # rewrite the ICD JSON's library_path to bundle-relative. platform_paths.cpp
    # sets VK_ICD_FILENAMES to <bundle>/Contents/Resources/vulkan/icd.d/
    # MoltenVK_icd.json at startup, so the loader finds MoltenVK without
    # any system Vulkan SDK on the user's machine — the .app is launchable
    # via Finder/double-click with no env-var prep.
    #
    # Python is needed by packaging/macos/rewrite_icd.py — find it lazily
    # here since WDX_BUILD_WC3_SHADERS already pulled it in earlier if on,
    # but we want this path to work in the common WDX_USE_PREBUILT_SHADERS
    # case too.
    if(NOT Python3_EXECUTABLE)
        find_package(Python3 QUIET COMPONENTS Interpreter)
    endif()
    #
    # Source paths: Vulkan_LIBRARY points at libvulkan.dylib (a symlink to
    # libvulkan.1.dylib on every modern SDK). libMoltenVK + its ICD JSON
    # live next to the loader, but the exact layout differs between LunarG
    # SDK (Frameworks/lib + share/) and Homebrew (split across opt/
    # vulkan-loader and opt/molten-vk). Glob both layouts so a local dev
    # build with brew, and the CI runner with the LunarG SDK installer,
    # both produce the same staged bundle.
    if(Vulkan_FOUND)
        # libvulkan: resolve symlinks so we install the real dylib, not
        # the version-suffixed symlink Homebrew ships at lib/libvulkan.dylib.
        get_filename_component(_wdx_vk_loader_real "${Vulkan_LIBRARY}" REALPATH)
        # libMoltenVK + ICD JSON: walk candidate layouts.
        set(_wdx_mvk_lib "")
        set(_wdx_mvk_icd "")
        foreach(_root
                "/opt/homebrew/opt/molten-vk"                       # brew arm64
                "/usr/local/opt/molten-vk"                          # brew x86_64
                "$ENV{VULKAN_SDK}"                                  # LunarG SDK
                "${Vulkan_INCLUDE_DIR}/.."                          # SDK-style
                "/opt/homebrew/opt/vulkan-loader/.."                # brew sibling
            )
            if(_root AND EXISTS "${_root}")
                if(NOT _wdx_mvk_lib AND EXISTS "${_root}/lib/libMoltenVK.dylib")
                    set(_wdx_mvk_lib "${_root}/lib/libMoltenVK.dylib")
                endif()
                if(NOT _wdx_mvk_icd AND EXISTS "${_root}/share/vulkan/icd.d/MoltenVK_icd.json")
                    set(_wdx_mvk_icd "${_root}/share/vulkan/icd.d/MoltenVK_icd.json")
                endif()
                if(NOT _wdx_mvk_icd AND EXISTS "${_root}/etc/vulkan/icd.d/MoltenVK_icd.json")
                    set(_wdx_mvk_icd "${_root}/etc/vulkan/icd.d/MoltenVK_icd.json")
                endif()
            endif()
        endforeach()
        if(_wdx_mvk_lib AND _wdx_mvk_icd)
            # Order matters: every file the .app should ship must land
            # *before* the bundle-wrapper codesign at the end of this block.
            # If we sign the wrapper and then drop a file inside (e.g. the
            # ICD JSON), the sealed CodeResources manifest no longer matches
            # the on-disk contents and `codesign --verify` reports
            # "a sealed resource is missing or invalid".
            install(CODE "
                # ---- Stage Vulkan loader + MoltenVK ----
                # Force the loader filename to libvulkan.1.dylib so the
                # @rpath/libvulkan.1.dylib load command resolves regardless
                # of whether the source path was a versioned symlink or the
                # canonical Cellar realpath.
                file(INSTALL \"${_wdx_vk_loader_real}\"
                     DESTINATION \"\${CMAKE_INSTALL_PREFIX}/WhiteoutFlakes.app/Contents/Frameworks\"
                     RENAME \"libvulkan.1.dylib\")
                file(INSTALL \"${_wdx_mvk_lib}\"
                     DESTINATION \"\${CMAKE_INSTALL_PREFIX}/WhiteoutFlakes.app/Contents/Frameworks\")
                execute_process(COMMAND install_name_tool -id @rpath/libvulkan.1.dylib
                    \"\${CMAKE_INSTALL_PREFIX}/WhiteoutFlakes.app/Contents/Frameworks/libvulkan.1.dylib\")
                execute_process(COMMAND install_name_tool -id @rpath/libMoltenVK.dylib
                    \"\${CMAKE_INSTALL_PREFIX}/WhiteoutFlakes.app/Contents/Frameworks/libMoltenVK.dylib\")

                # ---- Rewrite the exe's libvulkan load command ----
                # The linker bakes the dylib's LC_ID_DYLIB install_name into
                # the load command, which may be neither Vulkan_LIBRARY nor
                # its realpath — brew's libvulkan ships with install_name =
                # /opt/homebrew/opt/vulkan-loader/lib/libvulkan.1.dylib, the
                # LunarG SDK ships @rpath/... already. Read the actual load
                # command with otool and rewrite whatever's there to @rpath.
                execute_process(
                    COMMAND otool -L
                        \"\${CMAKE_INSTALL_PREFIX}/WhiteoutFlakes.app/Contents/MacOS/WhiteoutFlakes\"
                    OUTPUT_VARIABLE _wdx_otool_out OUTPUT_STRIP_TRAILING_WHITESPACE)
                string(REGEX MATCH \"[^ \\t\\r\\n]+libvulkan\\\\.1\\\\.dylib\"
                    _wdx_exe_libvk \"\${_wdx_otool_out}\")
                message(STATUS \"macOS bundle: exe libvulkan load path = '\${_wdx_exe_libvk}'\")
                if(_wdx_exe_libvk AND NOT _wdx_exe_libvk MATCHES \"^@rpath\")
                    execute_process(COMMAND install_name_tool -change
                        \"\${_wdx_exe_libvk}\" @rpath/libvulkan.1.dylib
                        \"\${CMAKE_INSTALL_PREFIX}/WhiteoutFlakes.app/Contents/MacOS/WhiteoutFlakes\")
                endif()

                # ---- Rewrite the MoltenVK ICD JSON's library_path ----
                # MUST happen before the wrapper codesign so the JSON is
                # part of the sealed bundle manifest.
                file(MAKE_DIRECTORY
                    \"\${CMAKE_INSTALL_PREFIX}/WhiteoutFlakes.app/Contents/Resources/vulkan/icd.d\")
                execute_process(COMMAND \"${Python3_EXECUTABLE}\"
                    \"${CMAKE_CURRENT_SOURCE_DIR}/packaging/macos/rewrite_icd.py\"
                    \"${_wdx_mvk_icd}\"
                    \"\${CMAKE_INSTALL_PREFIX}/WhiteoutFlakes.app/Contents/Resources/vulkan/icd.d/MoltenVK_icd.json\"
                    RESULT_VARIABLE _icd_rc)
                if(NOT _icd_rc EQUAL 0)
                    message(FATAL_ERROR \"rewrite_icd.py failed (rc=\${_icd_rc})\")
                endif()

                # ---- Ad-hoc codesign ----
                # Nested binaries first (signature freezes), then the exe,
                # then the bundle wrapper. macOS 14+ rejects code-signed
                # dylibs whose load commands have been edited post-sign, so
                # the install_name_tool steps above must precede this.
                execute_process(COMMAND codesign --force --sign -
                    \"\${CMAKE_INSTALL_PREFIX}/WhiteoutFlakes.app/Contents/Frameworks/libvulkan.1.dylib\")
                execute_process(COMMAND codesign --force --sign -
                    \"\${CMAKE_INSTALL_PREFIX}/WhiteoutFlakes.app/Contents/Frameworks/libMoltenVK.dylib\")
                # Dawn's x86_64 prebuilt ships unsigned, and an unsigned
                # slice next to the exe fails the exe's own signing.
                if(EXISTS \"\${CMAKE_INSTALL_PREFIX}/WhiteoutFlakes.app/Contents/MacOS/libwebgpu_dawn.dylib\")
                    execute_process(COMMAND codesign --force --sign -
                        \"\${CMAKE_INSTALL_PREFIX}/WhiteoutFlakes.app/Contents/MacOS/libwebgpu_dawn.dylib\")
                endif()
                # CornSyrup's, lipo'd from two slices built apart, likewise.
                execute_process(COMMAND codesign --force --sign -
                    \"\${CMAKE_INSTALL_PREFIX}/WhiteoutFlakes.app/Contents/MacOS/libcornsyrup.dylib\")
                execute_process(COMMAND codesign --force --sign -
                    \"\${CMAKE_INSTALL_PREFIX}/WhiteoutFlakes.app/Contents/MacOS/WhiteoutFlakes\")
                execute_process(COMMAND codesign --force --sign -
                    \"\${CMAKE_INSTALL_PREFIX}/WhiteoutFlakes.app\")
            ")
            message(STATUS "macOS bundle: bundling MoltenVK from ${_wdx_mvk_lib}")
        else()
            message(STATUS
                "macOS bundle: MoltenVK not found in standard layouts; "
                "user will need a system Vulkan install at runtime "
                "(checked: brew molten-vk, VULKAN_SDK, brew vulkan-loader sibling)")
        endif()
    endif()
endif()

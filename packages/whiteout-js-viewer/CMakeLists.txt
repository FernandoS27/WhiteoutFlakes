# whiteout-js-viewer — npm-publishable package whose JS modules wrap the
# wf-core Emscripten runtime. This CMakeLists builds wf-core.{js,wasm}
# from the C++ sources under native/ and stages the publish layout into
# ${CMAKE_BINARY_DIR}/web/whiteout-js-viewer/:
#
#   whiteout-js-viewer/
#     package.json, README.md
#     index.js, hive-app.js, wf-*.js, web-audio.js   (copied from this dir)
#     wf-core.js, wf-core.wasm                       (built by wf_web)
#
# The directory above is what gets `npm publish`'d. The web_viewer demo
# (tools/web_viewer/) copies index.html + sw.js next to it for the dev
# server, but no build step there is required to ship the package.
#
# Only entered when EMSCRIPTEN is the configured toolchain — the package
# has no meaning on native builds.

if(NOT EMSCRIPTEN)
    message(FATAL_ERROR
        "packages/whiteout-js-viewer/CMakeLists.txt added with a non-Emscripten toolchain. "
        "Guard the add_subdirectory() with if(EMSCRIPTEN).")
endif()

set(_wf_pkg_dir "${CMAKE_BINARY_DIR}/web/whiteout-js-viewer")

add_executable(wf_web
    native/wf_web_api.cpp     # lifecycle + provider + last_error + camera-animator
    native/wf_settings.cpp    # background / render mode / lighting / grid / shadows
    native/wf_camera.cpp      # orbital + preset camera
    native/wf_actor.cpp       # spawn / clear + ActorView wrappers
    native/wf_assets.cpp      # AssetManager bridge (needs queue + apply)
    native/web_audio_emitter.cpp
)

set_target_properties(wf_web PROPERTIES
    CXX_STANDARD          20
    CXX_STANDARD_REQUIRED ON
    OUTPUT_NAME           "wf-core"
    SUFFIX                ".js"  # Emscripten produces wf-core.js + wf-core.wasm
    RUNTIME_OUTPUT_DIRECTORY "${_wf_pkg_dir}"
)

target_link_libraries(wf_web PRIVATE WhiteoutFlakesLib)
if(WDX_HAVE_FACE)
    target_sources(wf_web PRIVATE native/wf_face.cpp)
    target_link_libraries(wf_web PRIVATE WhiteoutFlakesFace FrostFace::frostface_lib)
    target_compile_definitions(wf_web PRIVATE WDX_HAVE_FACE)
    configure_file("${FrostFace_INCLUDE_DIR}/../LICENSE" "${_wf_pkg_dir}/LICENSE.FrostFace" COPYONLY)
else()
    file(REMOVE "${_wf_pkg_dir}/LICENSE.FrostFace")
endif()

# Emscripten link — emdawnwebgpu matches the Dawn webgpu.h the gfx
# backend already targets.
target_link_options(wf_web PRIVATE
    --use-port=emdawnwebgpu
    --pre-js "${CMAKE_CURRENT_SOURCE_DIR}/native/pre.js"
    -sWASM=1
    -sMODULARIZE=1
    -sEXPORT_ES6=1
    -sENVIRONMENT=web
    -sALLOW_MEMORY_GROWTH=1
    # Facade uses wf_last_error() instead of getExceptionMessage.
    -sEXPORTED_RUNTIME_METHODS=['cwrap','ccall','HEAPU8','HEAPF32','stringToUTF8','UTF8ToString','lengthBytesUTF8']
    "-sEXPORTED_FUNCTIONS=@${CMAKE_CURRENT_SOURCE_DIR}/native/exports.txt"
    -fno-exceptions
    -Oz   # link-time wasm-opt size pass; TUs compile at -O2.
    -g1   # name section, no DWARF blow-up.
)
target_compile_options(wf_web PRIVATE -fno-exceptions -O2 -g1)

# The core reports the package's version (wf_version), and wf-viewer.js
# refuses a core of another: a host that caches one module longer than the
# rest otherwise pairs a facade with a core it does not match.
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/package.json" _wf_pkg_json)
string(JSON _wf_version GET "${_wf_pkg_json}" version)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/wf-viewer.js" _wf_facade)
string(FIND "${_wf_facade}" "const FACADE_VERSION = '${_wf_version}';" _wf_at)
if(_wf_at EQUAL -1)
    message(FATAL_ERROR "wf-viewer.js: set FACADE_VERSION to package.json's version, '${_wf_version}'.")
endif()
target_compile_definitions(wf_web PRIVATE WF_PACKAGE_VERSION="${_wf_version}")

# Stage the package's JS + manifest next to wf-core.{js,wasm} so the
# directory at ${_wf_pkg_dir} is publish-ready.
foreach(_f
    package.json
    README.md
    check-release.mjs
    index.js
    hive-app.js
    hive-resolve.js
    load-table.js
    web-audio.js
    wf-asset-pump.js
    wf-instance.js
    wf-math.js
    wf-prefetch.js
    wf-viewer.js)
    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/${_f}"
                   "${_wf_pkg_dir}/${_f}" COPYONLY)
endforeach()

# Stage the top-level LICENSE into the package — npm publish reads it
# from the publish-tarball root to populate the package's listing page.
configure_file("${CMAKE_SOURCE_DIR}/LICENSE"
               "${_wf_pkg_dir}/LICENSE" COPYONLY)

# Expose the publish-ready dir to parent scope so the demo CMakeLists
# can reference it without re-deriving the path.
set(WF_WEB_PACKAGE_DIR "${_wf_pkg_dir}" PARENT_SCOPE)

# Stage the WGSL .bls bundles shader-bundles.txt names into
# ./shaders/webgpu/ of the package, and write wf-build.js, which lists them
# by family with their hashes. A bundle not in the list is not shipped.
set(_wf_manifest "${CMAKE_CURRENT_SOURCE_DIR}/shader-bundles.txt")
set(_wf_package_files "${CMAKE_CURRENT_SOURCE_DIR}/package-files.cmake")
add_custom_command(TARGET wf_web POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DPKG_DIR=${_wf_pkg_dir}
            -DBUNDLE_DIR=${CMAKE_SOURCE_DIR}/prebuilt/shaders/webgpu
            -DMANIFEST=${_wf_manifest}
            -DPACKAGE_VERSION=${_wf_version}
            -P "${_wf_package_files}"
    COMMENT "Staging the shader bundles and writing whiteout-js-viewer/wf-build.js"
)
# A change to the list redoes the staging, which runs only after a link.
set_property(TARGET wf_web APPEND PROPERTY LINK_DEPENDS
    "${_wf_manifest}" "${_wf_package_files}" "${CMAKE_CURRENT_SOURCE_DIR}/native/exports.txt")

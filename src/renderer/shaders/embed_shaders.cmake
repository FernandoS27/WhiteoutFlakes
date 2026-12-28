# ============================================================================
# embed_shaders.cmake — Convert compiled DXBC blobs into a C++ header
#
# Inputs (set via -D on the cmake command line):
#   SHADER_DIR — directory containing the .dxbc files
#   OUTPUT     — path to the output .h file
#   EMBED_SPV  — ON (default) to embed the SPIR-V bytes, OFF to stub them.
#                A build with no Vulkan backend still needs the `*Spv` symbols
#                to exist for the per-backend selectors, but not their ~780 KB
#                of payload: the WebGPU-only wasm carried a quarter of its size
#                in blobs nothing could reach.
#   DATA_COUNT — 0 (default) writes the bytes into OUTPUT itself, one header
#                that stands alone (what scripts/vendor-rust.ps1 ships). N > 0
#                leaves only declarations there and puts the bytes in N sources
#                beside it, <OUTPUT without .h>_<i>.cpp: cl needs about 4 GB to
#                parse them all, and some forty files include the header.
# Variable names are derived from filenames (e.g. kLineVS.dxbc → kLineVS).
# ============================================================================
cmake_minimum_required(VERSION 3.16)

file(GLOB dxbc_files "${SHADER_DIR}/*.dxbc")
file(GLOB spv_files  "${SHADER_DIR}/*.spv")
file(GLOB wgsl_files "${SHADER_DIR}/*.wgsl")
file(GLOB mtl_files  "${SHADER_DIR}/*.metallib")
list(SORT dxbc_files)
list(SORT spv_files)
list(SORT wgsl_files)
list(SORT mtl_files)

list(LENGTH dxbc_files dxbc_count)
list(LENGTH spv_files  spv_count)
list(LENGTH wgsl_files wgsl_count)
list(LENGTH mtl_files  mtl_count)
# DXBC compilation is Windows-only (slangc -target dxbc needs fxc.exe). On
# Linux/macOS the dxbc list is empty; the consumer code's `vk ? *Spv : *`
# expressions still need the DXBC symbols to exist, so we emit 1-byte stubs
# below. SPV is mandatory on every platform — bail if even those are missing.
if(spv_count EQUAL 0)
    message(FATAL_ERROR "No .spv files found in ${SHADER_DIR}")
endif()

# The .spv list stays the master enumeration of shader names either way — the
# DXBC and WGSL stub passes below key off it — so SPIR-V is always compiled and
# only its bytes are optional.
if(NOT DEFINED EMBED_SPV)
    set(EMBED_SPV ON)
endif()

if(NOT DEFINED DATA_COUNT)
    set(DATA_COUNT 0)
endif()

# Adds one array to the header, or its declaration there and its bytes to a
# source. `body` is the initializer as written between the braces. The source is
# picked by the shader's name, so an edited shader rewrites only its own.
macro(add_array varname symbol size note body)
    string(APPEND header "// ${symbol} — ${note}\n")
    if(DATA_COUNT EQUAL 0)
        string(APPEND header "inline constexpr uint8_t ${symbol}[] = {${body}};\n\n")
    else()
        string(APPEND header "extern const uint8_t ${symbol}[${size}];\n\n")
        string(MD5 _hash "${varname}")
        string(SUBSTRING "${_hash}" 0 6 _hash)
        math(EXPR _slot "0x${_hash} % ${DATA_COUNT}")
        string(APPEND data_${_slot} "const uint8_t ${symbol}[] = {${body}};\n\n")
    endif()
endmacro()

# Writes only what changed: the header's includers recompile by its time stamp,
# and with the bytes elsewhere most shader edits leave it as it was.
function(write_if_different path content)
    if(EXISTS "${path}")
        file(READ "${path}" old)
        if("${old}" STREQUAL "${content}")
            return()
        endif()
    endif()
    file(WRITE "${path}" "${content}")
endfunction()

# Header preamble
set(header [=[#pragma once
// ============================================================================
// Auto-generated from Slang shader compilation — do not edit.
// Re-run CMake and rebuild to regenerate.
// ============================================================================
#include <cstdint>

namespace whiteout::flakes::Shaders {

]=])

# DXBC blobs (consumed by D3D11 / D3D12 backends): emitted as `<varname>`.
# Track which symbols got real DXBC bytes so the SPV pass below can stub the
# rest (Linux/macOS: no DXBC at all, so every name is stubbed).
set(real_dxbc_names "")
foreach(binpath IN LISTS dxbc_files)
    get_filename_component(varname "${binpath}" NAME_WE)
    list(APPEND real_dxbc_names "${varname}")

    file(READ "${binpath}" hex HEX)
    file(SIZE "${binpath}" bytesize)

    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1, " hex "${hex}")
    string(REGEX REPLACE ", $" "" hex "${hex}")

    add_array(${varname} ${varname} ${bytesize} "${bytesize} bytes (DXBC sm_5_0)" "\n    ${hex}\n")
endforeach()

# SPIR-V blobs (consumed by the Vulkan backend): emitted as `<varname>Spv`.
# Vulkan callers pick the `*Spv` variant; the existing D3D call sites
# stay unchanged. While iterating, emit a 1-byte DXBC stub for any varname
# that didn't get a real DXBC blob above (Linux/macOS path) so the consumer
# code's `vk ? *Spv : <varname>` expression still type-checks.
foreach(binpath IN LISTS spv_files)
    get_filename_component(varname "${binpath}" NAME_WE)

    if(EMBED_SPV)
        file(READ "${binpath}" hex HEX)
        file(SIZE "${binpath}" bytesize)

        string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1, " hex "${hex}")
        string(REGEX REPLACE ", $" "" hex "${hex}")

        add_array(${varname} ${varname}Spv ${bytesize} "${bytesize} bytes (SPIR-V)" "\n    ${hex}\n")
    else()
        add_array(${varname} ${varname}Spv 1 "stub (no Vulkan path on this build)" " 0x00 ")
    endif()

    list(FIND real_dxbc_names "${varname}" found_idx)
    if(found_idx EQUAL -1)
        add_array(${varname} ${varname} 1 "DXBC stub (no D3D path on this build)" " 0x00 ")
    endif()
endforeach()

# WGSL blobs (consumed by the WebGPU backend): emitted as `<varname>Wgsl`.
# WGSL is UTF-8 text — we emit it as a byte array (matching the SPV / DXBC
# pattern) with a NUL terminator so the WebGPU backend can treat the buffer
# as a C string when populating ShaderModuleWGSLDescriptor::code. The
# consumer chooses `*Wgsl` for WebGPU and stubs for every other backend so
# existing call sites stay valid even when WGSL emission is off.
#
# Slangc emits the entry function under its source name (vsLine, psLine,
# vsViewCube, …). The WebGPU backend always asks for "main", so we
# rewrite each .wgsl in place to rename the @vertex / @fragment / @compute
# function to `main`. The regex is idempotent (already-renamed files are
# no-ops on re-embed), and applies only to the function immediately
# following an entry-stage attribute, so helper functions emitted by
# slangc are left alone.
set(real_wgsl_names "")
foreach(srcpath IN LISTS wgsl_files)
    get_filename_component(varname "${srcpath}" NAME_WE)
    list(APPEND real_wgsl_names "${varname}")

    file(READ "${srcpath}" wgsl_text)
    string(REGEX REPLACE
        "(@(vertex|fragment|compute)[ \t\r\n]+fn[ \t]+)[A-Za-z_][A-Za-z0-9_]*"
        "\\1main"
        wgsl_text "${wgsl_text}")
    file(WRITE "${srcpath}" "${wgsl_text}")

    file(READ "${srcpath}" hex HEX)
    file(SIZE "${srcpath}" bytesize)

    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1, " hex "${hex}")
    # Trailing NUL so the WGSL string is null-terminated when CreateShader
    # treats `bytecode` as a UTF-8 source pointer.
    string(APPEND hex "0x00")
    math(EXPR bytesize_plus1 "${bytesize} + 1")

    add_array(${varname} ${varname}Wgsl ${bytesize_plus1} "${bytesize_plus1} bytes (WGSL UTF-8 + NUL)" "\n    ${hex}\n")
endforeach()

# Stub any WGSL symbol that wasn't produced, so the per-backend selector
# `case WebGPU: bytes = kFooWgsl` still type-checks on platforms where
# WGSL emission is skipped.
set(stub_names "")
foreach(name IN LISTS real_dxbc_names)
    list(APPEND stub_names "${name}")
endforeach()
foreach(srcpath IN LISTS spv_files)
    get_filename_component(varname "${srcpath}" NAME_WE)
    list(APPEND stub_names "${varname}")
endforeach()
list(REMOVE_DUPLICATES stub_names)
foreach(name IN LISTS stub_names)
    list(FIND real_wgsl_names "${name}" found_idx)
    if(found_idx EQUAL -1)
        add_array(${name} ${name}Wgsl 1 "stub (no WebGPU path on this build)" " 0x00 ")
    endif()
endforeach()

# Metal library blobs (consumed by the native Metal backend): emitted as
# `<varname>Mtl`. The Metal CreateShader path wraps these bytes in a
# dispatch_data + newLibraryWithData; the entry-point name is resolved
# at runtime by querying [lib functionNames] for the matching stage, so
# the embedded blob doesn't need any name rewriting. macOS-only.
set(real_mtl_names "")
foreach(binpath IN LISTS mtl_files)
    get_filename_component(varname "${binpath}" NAME_WE)
    list(APPEND real_mtl_names "${varname}")

    file(READ "${binpath}" hex HEX)
    file(SIZE "${binpath}" bytesize)

    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1, " hex "${hex}")
    string(REGEX REPLACE ", $" "" hex "${hex}")

    add_array(${varname} ${varname}Mtl ${bytesize} "${bytesize} bytes (Metal library binary)" "\n    ${hex}\n")
endforeach()

# Stub any Mtl symbol that wasn't produced — same pattern as WGSL stubs
# above so non-macOS builds still type-check the
# `case Metal: bytes = kFooMtl` consumer arm.
foreach(name IN LISTS stub_names)
    list(FIND real_mtl_names "${name}" found_idx)
    if(found_idx EQUAL -1)
        add_array(${name} ${name}Mtl 1 "stub (no Metal path on this build)" " 0x00 ")
    endif()
endforeach()

# DXIL blobs (D3D12, SM 6.0): emitted as `<varname>Dxil`. Only the few programs
# that must link against a retail DXIL stage have one (WC3_DXIL_ENTRIES in
# CMakeLists.txt); every other name gets a one-byte stub, which a consumer
# tells apart by its size.
file(GLOB dxil_files "${SHADER_DIR}/*.dxil")
list(SORT dxil_files)
set(real_dxil_names "")
foreach(binpath IN LISTS dxil_files)
    get_filename_component(varname "${binpath}" NAME_WE)
    list(APPEND real_dxil_names "${varname}")

    file(READ "${binpath}" hex HEX)
    file(SIZE "${binpath}" bytesize)

    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1, " hex "${hex}")
    string(REGEX REPLACE ", $" "" hex "${hex}")

    add_array(${varname} ${varname}Dxil ${bytesize} "${bytesize} bytes (DXIL sm_6_0)" "\n    ${hex}\n")
endforeach()
foreach(name IN LISTS stub_names)
    list(FIND real_dxil_names "${name}" found_idx)
    if(found_idx EQUAL -1)
        add_array(${name} ${name}Dxil 1 "stub (no DXIL twin)" " 0x00 ")
    endif()
endforeach()

string(APPEND header "} // namespace whiteout::flakes::Shaders\n")

write_if_different("${OUTPUT}" "${header}")
if(DATA_COUNT GREATER 0)
    get_filename_component(header_name "${OUTPUT}" NAME)
    string(REGEX REPLACE "\\.h$" "" data_stem "${OUTPUT}")
    math(EXPR last "${DATA_COUNT} - 1")
    foreach(i RANGE ${last})
        # The header's `extern` is what gives these const arrays outside linkage.
        write_if_different("${data_stem}_${i}.cpp"
            "// Auto-generated by embed_shaders.cmake — do not edit.\n#include \"${header_name}\"\n\nnamespace whiteout::flakes::Shaders {\n\n${data_${i}}} // namespace whiteout::flakes::Shaders\n")
    endforeach()
endif()
if(EMBED_SPV)
    set(spv_note "${spv_count} spv")
else()
    set(spv_note "${spv_count} spv STUBBED")
endif()
message(STATUS
    "Generated compiled_shaders.h "
    "(${dxbc_count} dxbc + ${spv_note} + ${wgsl_count} wgsl + ${mtl_count} metallib)")

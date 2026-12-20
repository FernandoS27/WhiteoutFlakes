# Runs after each link of wf_web. Copies the shader bundles shader-bundles.txt
# names, and only those, into the staged package, then writes wf-build.js: a
# short SHA-256 and the size of the core, its glue and every bundle, and the
# bundles by family, each with a literal URL a bundler can see.
#   cmake -DPKG_DIR=<staged package> -DBUNDLE_DIR=<prebuilt/shaders/webgpu>
#         -DMANIFEST=<shader-bundles.txt> -DPACKAGE_VERSION=<version> -P package-files.cmake
# (Not named stage-*: the repository ignores that prefix.)
cmake_minimum_required(VERSION 3.20)

file(STRINGS "${MANIFEST}" _lines)
set(_bundles "")
set(_families "")
foreach(_line IN LISTS _lines)
    if(_line MATCHES "^[ \t]*(#.*)?$")
        continue()
    endif()
    if(NOT _line MATCHES "^([a-z]+)[ \t]+([a-z0-9_/]+)[ \t]*$")
        message(FATAL_ERROR "${MANIFEST}: cannot read '${_line}'")
    endif()
    set(_family "${CMAKE_MATCH_1}")
    set(_bundle "${CMAKE_MATCH_2}")
    if(NOT EXISTS "${BUNDLE_DIR}/${_bundle}.bls")
        message(FATAL_ERROR "${MANIFEST}: ${BUNDLE_DIR}/${_bundle}.bls does not exist")
    endif()
    list(APPEND _bundles "${_bundle}")
    if(NOT _family IN_LIST _families)
        list(APPEND _families "${_family}")
    endif()
    list(APPEND _family_${_family} "${_bundle}")
endforeach()

file(REMOVE_RECURSE "${PKG_DIR}/shaders")
foreach(_bundle IN LISTS _bundles)
    get_filename_component(_dir "${PKG_DIR}/shaders/webgpu/${_bundle}" DIRECTORY)
    file(COPY "${BUNDLE_DIR}/${_bundle}.bls" DESTINATION "${_dir}")
endforeach()

set(_entries "")
set(_all "")
set(_files wf-core.wasm wf-core.js)
foreach(_bundle IN LISTS _bundles)
    list(APPEND _files "shaders/webgpu/${_bundle}.bls")
endforeach()
foreach(_rel IN LISTS _files)
    file(SHA256 "${PKG_DIR}/${_rel}" _hash)
    string(SUBSTRING "${_hash}" 0 12 _hash)
    file(SIZE "${PKG_DIR}/${_rel}" _size)
    string(APPEND _entries "    '${_rel}': { hash: '${_hash}', size: ${_size} },\n")
    string(APPEND _all "${_hash}")
endforeach()
string(SHA256 _id "${_all}")
string(SUBSTRING "${_id}" 0 12 _id)

set(_shaders "")
foreach(_family IN LISTS _families)
    string(APPEND _shaders "    ${_family}: [\n")
    foreach(_bundle IN LISTS _family_${_family})
        set(_rel "shaders/webgpu/${_bundle}.bls")
        string(APPEND _shaders "        ['${_rel}', new URL('./${_rel}', import.meta.url)],\n")
    endforeach()
    string(APPEND _shaders "    ],\n")
endforeach()

file(WRITE "${PKG_DIR}/wf-build.js"
"// Generated after each link by package-files.cmake; do not edit.\n\
export const BUILD_ID = '${_id}';\n\
export const PACKAGE_VERSION = '${PACKAGE_VERSION}';\n\
export const FILES = {\n${_entries}};\n\
// shader-bundles.txt: per family, each bundle's path and URL.\n\
export const SHADER_FAMILIES = {\n${_shaders}};\n")

# Translates the engine shader entries in ENTRIES (comma-separated
# `file|entry|stage|var[|set]`) for Metal, as the macOS metallib rule in
# CMakeLists.txt compiles them. slangc checks a target's capabilities before it
# emits, so an intrinsic Metal lacks (ddx_coarse) fails here on any host.
string(REPLACE "," ";" ENTRIES "${ENTRIES}")
string(REPLACE "," ";" FLAGS "${FLAGS}")
file(MAKE_DIRECTORY "${OUT_DIR}")
set(failed 0)
foreach(entry IN LISTS ENTRIES)
    string(REPLACE "|" ";" parts "${entry}")
    list(GET parts 0 src)
    list(GET parts 1 name)
    list(GET parts 2 stage)
    list(GET parts 3 var)
    set(include "")
    list(LENGTH parts count)
    if(count GREATER 4)
        list(GET parts 4 flag_set)
        if(flag_set STREQUAL "wc3")
            set(include -I "${WC3_DIR}")
        elseif(flag_set STREQUAL "overlay")
            set(include -I "${OW_DIR}")
        endif()
    endif()
    execute_process(
        COMMAND "${SLANGC}" "${SHADER_DIR}/${src}" ${FLAGS} ${include} -DMETAL_TARGET=1
                -entry ${name} -stage ${stage} -target metal -o "${OUT_DIR}/${var}.metal"
        RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE out)
    if(NOT rc EQUAL 0)
        message("${src} [${name}]:\n${out}")
        math(EXPR failed "${failed} + 1")
    endif()
endforeach()
if(failed)
    message(FATAL_ERROR "${failed} shader entries do not translate for Metal")
endif()

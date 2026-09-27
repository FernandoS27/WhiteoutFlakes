# Snowball is the re-implementation; Domino is the shipped engine it reproduces. The two names
# are kept apart deliberately — see Domino's DOMINO_RE_PLAN.md section 4.1.
#
# Vendored: this is a copy of the Snowball sources, not a checkout of the sibling repository.
# It stays self-contained — nothing here may reach outside this directory, so the module can be
# resynced by replacing include/ and src/ wholesale.

# Listed explicitly, never globbed: a .cpp that is not named here simply does not build, which
# is the same rule (and the same trap) as the parent project's CMakeLists.
set(SNOWBALL_SOURCES
    src/aabb_tree.cpp
    src/alloc.cpp
    src/broadphase.cpp
    src/capsule.cpp
    src/cloth.cpp
    src/cloth_cook.cpp
    src/contact.cpp
    src/distance.cpp
    src/forces.cpp
    src/heightfield.cpp
    src/hull.cpp
    src/joint.cpp
    src/manifold.cpp
    src/math.cpp
    src/mesh_contact.cpp
    src/partial_polytope.cpp
    src/polytope.cpp
    src/raycast.cpp
    src/scene.cpp
    src/shape.cpp
    src/shape_cast.cpp
    src/solver.cpp
    src/sphere.cpp
    src/toi.cpp
    src/transform.cpp
    src/tree_mesh.cpp
)

add_library(snowball STATIC ${SNOWBALL_SOURCES})
target_include_directories(snowball PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)

# C++20, matching WhiteoutFlakes, so the public headers can be included by it directly.
target_compile_features(snowball PUBLIC cxx_std_20)

# Domino is built on SSE approximate-reciprocal instructions and their results are part of
# the contract (DOMINO_SPEC.md section 4.1). Fast-math would let the compiler rewrite
# rcpps+Newton-Raphson into a true division — which is precisely the behaviour being
# reproduced and must not be optimised away.
# A function that can fall off its end without returning is an error, not a warning.
if(MSVC)
    target_compile_options(snowball PRIVATE /W4 /fp:precise /we4715)
else()
    target_compile_options(snowball PRIVATE -Wall -Wextra -ffp-contract=off -Werror=return-type)
endif()

# Snowball never throws (DOMINO_SPEC.md 1.8): unwinding is compiled out and a try/catch is a
# build error. The host's /EHsc sits in CMAKE_CXX_FLAGS, which is directory-scoped, so it is
# dropped here rather than overridden (D9025). _HAS_EXCEPTIONS=0 builds MSVC's standard library
# without its own `try`; Snowball's containers are its own instantiations (snowball/alloc.h).
if(MSVC)
    string(REGEX REPLACE "/EH[a-z]*" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
    target_compile_options(snowball PRIVATE /EHs-c- /we4530)
    target_compile_definitions(snowball PRIVATE _HAS_EXCEPTIONS=0)
else()
    target_compile_options(snowball PRIVATE -fno-exceptions)
endif()

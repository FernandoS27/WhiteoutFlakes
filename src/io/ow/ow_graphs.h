#pragma once

// The programs Overwatch's artists put together, one for an effect, a window or a
// screen, that have a shader of ours: src/renderer/shaders/ow_graphs/, whose bundles
// and table scripts/build-ow-graphs.py writes. What a material hands one is its
// OwGraphDesc (ow_material.h).

#include "whiteout/flakes/types.h"

#include <whiteout/models/ow/guid.h>

#include <span>

namespace whiteout::models::ow {
struct ShaderGroup;
struct ShaderProgram;
}

namespace whiteout::flakes::io {

struct OwGraphBundle {
    const char* name; ///< BlsShaderCache::Acquire's.
    u16 graphs;       ///< How many it holds.
};

struct OwGraph {
    static constexpr u8 kLit = 1;   ///< It is lit; else its colour is its light.
    static constexpr u8 kDepth = 2; ///< It asks how far behind it the scene is.
    static constexpr u8 kCuts = 4;  ///< It has holes.

    models::ow::Guid program; ///< The game's.
    u16 bundle;               ///< Of OwGraphBundles, and
    u16 index;                ///< its place there.
    u8 flags;
    u8 maps; ///< See OwGraphMaps.

    bool lit() const {
        return (flags & kLit) != 0;
    }
    bool readsDepth() const {
        return (flags & kDepth) != 0;
    }
    bool cuts() const {
        return (flags & kCuts) != 0;
    }
};

std::span<const OwGraphBundle> OwGraphBundles();

/// @brief What draws @p program, a pixel program; null where nothing of ours does.
const OwGraph* OwGraphOf(models::ow::Guid program);

/// @brief The pixel program @p group's surface is drawn by; null where it has none. A lit
///        one comes twice, with the lamps one by one and from lists. Both say the same of
///        the surface, and a graph names only one of them: that one, where there is one.
const models::ow::ShaderProgram* OwSurfaceProgram(const models::ow::ShaderGroup& group);

/// @brief Which of the program's maps stand at the graph's places, in order; empty where
///        each stands at its own. For programs that name more maps than there are places:
///        the rest are the same picture again, or change nothing in their materials.
std::span<const u8> OwGraphMaps(const OwGraph& graph);

/// @brief Whether a value the game changes as it plays (models::ow::RuntimeValue) is 1
///        on a thing nothing happens to; the others are 0.
bool OwRestsAtOne(models::ow::Guid value);

} // namespace whiteout::flakes::io

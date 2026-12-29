#pragma once

// OwShaders — our shaders for Overwatch, out of the bundles externals/Wc3Shaders builds
// (its README-Overwatch.md) and scripts/gen-ow-slots.py stages: the families' and the
// frame's by name, and a graph's (io/ow/ow_graphs.h) by its place. A bundle is opened,
// and a shader made, when something first asks for it.

#include "gfx/gfx.h"
#include "whiteout/flakes/types.h"

#include <map>
#include <string_view>
#include <utility>
#include <vector>

namespace whiteout::flakes::io {
struct OwGraph;
}
namespace whiteout::flakes::renderer::bls {
struct BlsShader;
class BlsShaderCache;
}

namespace whiteout::flakes::renderer::profiles::overwatch {

/// A shader that is no graph's, and where the bundles have it.
struct OwProgram {
    gfx::ShaderStage stage;
    const char* bundle; ///< BlsShaderCache::Acquire's.
    u16 slot;
    u16 slots; ///< How many the bundle holds.
};
#include "renderer/profiles/overwatch/ow_programs.inc"

class OwShaders {
public:
    /// The permutations of a graph, in the bundles' order.
    enum class Entry : u8 {
        Fill,   ///< Into the G-buffer: of a solid one.
        Draw,   ///< Into the scene.
        Debug,  ///< A channel of it.
        Caster, ///< Depth alone: of a solid one with holes.
    };
    static constexpr usize kEntries = 4;

    void Release();
    /// @brief @p graph's shader out of @p cache; Invalid where the backend has none.
    gfx::ShaderHandle Get(bls::BlsShaderCache* cache, const io::OwGraph& graph, Entry entry);
    gfx::ShaderHandle Get(bls::BlsShaderCache* cache, const OwProgram& program);

private:
    struct Bundle {
        bool tried = false;
        bls::BlsShader* shader = nullptr;
    };
    /// @brief Open @p bundle; it stays empty where it has not @p slots, which would be
    ///        others than are asked for.
    gfx::ShaderHandle Get(bls::BlsShaderCache* cache, Bundle& bundle, const OwProgram& program);

    bls::BlsShaderCache* cache_ = nullptr; ///< That the bundles are of.
    std::vector<Bundle> graphs_; ///< By OwGraph::bundle.
    std::map<std::pair<gfx::ShaderStage, std::string_view>, Bundle> others_;
};

} // namespace whiteout::flakes::renderer::profiles::overwatch

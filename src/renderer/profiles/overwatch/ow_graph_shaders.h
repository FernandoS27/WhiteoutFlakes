#pragma once

// OwGraphShaders — our shaders for the programs Overwatch's artists put together
// (io/ow/ow_graphs.h), out of the bundles scripts/build-ow-graphs.py packs. A bundle
// is opened, and a shader made, when something first draws with it.

#include "gfx/gfx.h"
#include "whiteout/flakes/types.h"

#include <vector>

namespace whiteout::flakes::io {
struct OwGraph;
}
namespace whiteout::flakes::renderer::bls {
struct BlsShader;
class BlsShaderCache;
}

namespace whiteout::flakes::renderer::profiles::overwatch {

class OwGraphShaders {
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

private:
    struct Bundle {
        bool tried = false;
        bls::BlsShader* shader = nullptr;
    };
    bls::BlsShaderCache* cache_ = nullptr; ///< That the bundles are of.
    std::vector<Bundle> bundles_; ///< By OwGraph::bundle.
};

} // namespace whiteout::flakes::renderer::profiles::overwatch

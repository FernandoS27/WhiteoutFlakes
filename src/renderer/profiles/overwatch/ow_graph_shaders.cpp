#include "renderer/profiles/overwatch/ow_graph_shaders.h"

#include "io/ow/ow_graphs.h"
#include "renderer/bls/bls_shader_cache.h"

#include <cstdio>

namespace whiteout::flakes::renderer::profiles::overwatch {

void OwGraphShaders::Release() {
    if (cache_)
        for (const Bundle& bundle : bundles_)
            if (bundle.shader)
                cache_->Release(bundle.shader);
    bundles_.clear();
    cache_ = nullptr;
}

gfx::ShaderHandle OwGraphShaders::Get(bls::BlsShaderCache* cache, const io::OwGraph& graph, Entry entry) {
    if (!cache)
        return gfx::ShaderHandle::Invalid;
    cache_ = cache;
    const auto known = io::OwGraphBundles();
    bundles_.resize(known.size());
    Bundle& bundle = bundles_[graph.bundle];
    if (!bundle.tried) {
        bundle.tried = true;
        const io::OwGraphBundle& of = known[graph.bundle];
        bundle.shader = cache_->Acquire(gfx::ShaderStage::Pixel, of.name);
        // A shader is found by its place: a bundle of other graphs would draw the wrong ones.
        if (bundle.shader && bundle.shader->PermuteCount() != of.graphs * kEntries) {
            std::fprintf(stderr, "[ow] %s.bls is not of this program's graphs\n", of.name);
            cache_->Release(bundle.shader);
            bundle.shader = nullptr;
        }
    }
    return bundle.shader ? bundle.shader->Handle(graph.index * kEntries + static_cast<usize>(entry))
                         : gfx::ShaderHandle::Invalid;
}

} // namespace whiteout::flakes::renderer::profiles::overwatch

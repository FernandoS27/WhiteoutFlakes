#include "renderer/profiles/overwatch/ow_shaders.h"

#include "io/ow/ow_graphs.h"
#include "renderer/bls/bls_shader_cache.h"

#include <cstdio>

namespace whiteout::flakes::renderer::profiles::overwatch {

void OwShaders::Release() {
    const auto release = [this](const Bundle& bundle) {
        if (bundle.shader)
            cache_->Release(bundle.shader);
    };
    for (const Bundle& bundle : graphs_)
        release(bundle);
    for (const auto& [key, bundle] : others_)
        release(bundle);
    graphs_.clear();
    others_.clear();
    cache_ = nullptr;
}

gfx::ShaderHandle OwShaders::Get(bls::BlsShaderCache* cache, const io::OwGraph& graph, Entry entry) {
    const auto known = io::OwGraphBundles();
    const io::OwGraphBundle& of = known[graph.bundle];
    graphs_.resize(known.size());
    return Get(cache, graphs_[graph.bundle],
               {gfx::ShaderStage::Pixel, of.name, static_cast<u16>(graph.index * kEntries + static_cast<usize>(entry)),
                static_cast<u16>(of.graphs * kEntries)});
}

gfx::ShaderHandle OwShaders::Get(bls::BlsShaderCache* cache, const OwProgram& program) {
    return Get(cache, others_[{program.stage, program.bundle}], program);
}

gfx::ShaderHandle OwShaders::Get(bls::BlsShaderCache* cache, Bundle& bundle, const OwProgram& program) {
    if (!cache)
        return gfx::ShaderHandle::Invalid;
    cache_ = cache;
    if (!bundle.tried) {
        bundle.tried = true;
        bundle.shader = cache_->Acquire(program.stage, program.bundle);
        // A shader is found by its place: a bundle of others would draw the wrong ones.
        if (bundle.shader && bundle.shader->PermuteCount() != program.slots) {
            std::fprintf(stderr, "[ow] %s.bls is not of this program's shaders\n", program.bundle);
            cache_->Release(bundle.shader);
            bundle.shader = nullptr;
        }
    }
    return bundle.shader ? bundle.shader->Handle(program.slot) : gfx::ShaderHandle::Invalid;
}

} // namespace whiteout::flakes::renderer::profiles::overwatch

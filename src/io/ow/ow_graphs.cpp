#include "io/ow/ow_graphs.h"

#include <whiteout/models/ow/shader.h>

#include <algorithm>
#include <array>

namespace whiteout::flakes::io {

namespace {

struct Maps {
    u8 count;
    u8 places[13];
};

constexpr u8 kLit = OwGraph::kLit, kDepth = OwGraph::kDepth, kCuts = OwGraph::kCuts;

#include "io/ow/ow_graphs.inc"

static_assert(std::ranges::is_sorted(kGraphs, {}, &OwGraph::program));

/// What a running effect starts at 1 and takes to 0: how much is there, which the
/// colour or the alpha is multiplied with. The rest start a sweep, a dissolve or a
/// glow, and rest at 0. No file says which is which: each was drawn both ways, and
/// at the other end these leave the surface black (the plan's §9, M6).
constexpr std::array kRestAtOne = std::to_array<u32>({
    0x06C, 0x125, 0x14C, 0x14E, 0x156, 0x3C5, 0x401, 0x402,
    0x403, 0x58C, 0x58F, 0x663, 0x681, 0x6DC, 0x7A3, 0x7C8,
    0x84E, 0x8AA, 0x9F3, 0xAA3, 0xABF, 0xAD9, 0xAE8, 0xC4A,
    0xC53, 0xCBF, 0xD15, 0xD5A, 0xD6C, 0xD76,
});
static_assert(std::ranges::is_sorted(kRestAtOne));

} // namespace

std::span<const OwGraphBundle> OwGraphBundles() {
    return kBundles;
}

const OwGraph* OwGraphOf(models::ow::Guid program) {
    const auto at = std::ranges::lower_bound(kGraphs, program, {}, &OwGraph::program);
    return at != std::end(kGraphs) && at->program == program ? &*at : nullptr;
}

const models::ow::ShaderProgram* OwSurfaceProgram(const models::ow::ShaderGroup& group) {
    using models::ow::ShaderProgram;
    const ShaderProgram* main = group.main();
    if (!main || OwGraphOf(main->shader))
        return main;
    const auto twin = std::ranges::find_if(group.programs, [&](const ShaderProgram& p) {
        return p.pixel && p.permutation == main->permutation &&
               p.pass == (main->pass | ShaderProgram::kLit) && OwGraphOf(p.shader);
    });
    return twin == group.programs.end() ? main : &*twin;
}

std::span<const u8> OwGraphMaps(const OwGraph& graph) {
    return {kMaps[graph.maps].places, kMaps[graph.maps].count};
}

bool OwRestsAtOne(models::ow::Guid value) {
    return std::ranges::binary_search(kRestAtOne, static_cast<u32>(value));
}

} // namespace whiteout::flakes::io

#include "edit/profile_mask.h"

#include "edit/edit_scope.h"

namespace whiteout::flakes::edit {

namespace {

wem::ProfileMask Applied(wem::ProfileMask mask, wem::ProfileMask bits, bool on) {
    return on ? (mask | bits) : (mask & ~bits);
}

} // namespace

wem::ProfileMask ProfileMaskBits(const wem::Document& document, wem::ProfileId profile) {
    wem::ProfileMask bits = wem::ProfileBit(profile);
    const wem::ProfileId drawn = DrawnProfile(profile);
    if (drawn != profile && !document.carries(drawn))
        bits |= wem::ProfileBit(drawn);
    return bits;
}

ProfileMaskEdit SetNodeProfiles(wem::Document& document, u32 model, std::span<const u32> nodes,
                                wem::ProfileMask bits, bool on) {
    ProfileMaskEdit edit;
    if (model >= document.models.size())
        return edit;
    wem::NodeTree& tree = document.models[model].nodes;
    for (const u32 node : nodes) {
        if (node >= tree.size())
            continue;
        wem::ProfileMask& mask = tree.nodes[node].profiles;
        const wem::ProfileMask after = Applied(mask, bits, on);
        if (after == mask)
            continue;
        edit.nodes.push_back({node, mask, after});
        mask = after;
    }
    return edit;
}

ProfileMaskEdit SetMeshProfiles(wem::Document& document, u32 model, std::span<const u32> meshes,
                                wem::ProfileMask bits, bool on) {
    ProfileMaskEdit edit;
    if (model >= document.models.size())
        return edit;
    std::vector<wem::Mesh>& all = document.models[model].meshes;
    for (const u32 mesh : meshes) {
        if (mesh >= all.size())
            continue;
        std::vector<wem::MeshSection>& sections = all[mesh].sections;
        for (u32 s = 0; s < sections.size(); ++s) {
            wem::ProfileMask& mask = sections[s].profiles;
            const wem::ProfileMask after = Applied(mask, bits, on);
            if (after == mask)
                continue;
            edit.sections.push_back({mesh, s, mask, after});
            mask = after;
        }
    }
    return edit;
}

MaskShare ShareOf(std::span<const wem::ProfileMask> masks, wem::ProfileMask bits) {
    usize held = 0;
    for (const wem::ProfileMask mask : masks)
        held += (mask & bits) == bits ? 1u : 0u;
    if (held == 0)
        return MaskShare::None;
    return held == masks.size() ? MaskShare::All : MaskShare::Some;
}

} // namespace whiteout::flakes::edit

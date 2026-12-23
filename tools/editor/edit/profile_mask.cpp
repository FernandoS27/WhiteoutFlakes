#include "edit/profile_mask.h"

#include "edit/edit_scope.h"

#include <algorithm>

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

LeftOutOfProfile LeftOutOf(const wem::Document& document, u32 model, wem::ProfileId profile) {
    LeftOutOfProfile out;
    if (model >= document.models.size())
        return out;
    const wem::Model& owner = document.models[model];
    const wem::ProfileMask bits = ProfileMaskBits(document, profile);
    const auto left = [bits](wem::ProfileMask mask) { return (mask & bits) != bits; };
    for (u32 m = 0; m < owner.meshes.size(); ++m)
        if (std::any_of(owner.meshes[m].sections.begin(), owner.meshes[m].sections.end(),
                        [&](const wem::MeshSection& section) { return left(section.profiles); }))
            out.meshes.push_back(m);
    const std::vector<wem::NodePresence> presence = wem::NodePresenceIn(owner.nodes, profile);
    for (u32 n = 0; n < owner.nodes.size(); ++n) {
        const wem::Node& node = owner.nodes.nodes[n];
        if (!node.removed && !wem::IsAuthoringNode(node) && left(node.profiles))
            out.nodes.push_back({n, presence[n] == wem::NodePresence::Placement});
    }
    return out;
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

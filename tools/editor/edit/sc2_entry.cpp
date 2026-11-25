#include "edit/sc2_entry.h"

#include "edit/node_edits.h"
#include "settings_ini.h"

#include <whiteout/models/wem/anim/key_exact.h>
#include <whiteout/models/wem/anim/key_reduce.h>
#include <whiteout/models/wem/nodes/references.h>
#include <whiteout/models/wem/rigging/engine_names.h>
#include <whiteout/models/wem/rigging/ik_joints.h>

#include <algorithm>

namespace whiteout::flakes::edit {

std::vector<u32> DeadHelperNodes(const wem::Document& document, u32 model) {
    std::vector<u32> out;
    if (model >= document.models.size())
        return out;
    const wem::Model& owner = document.models[model];
    const wem::NodeTree& tree = owner.nodes;
    const u32 n = tree.size();
    // Named by anything but its own animation and its own links.
    std::vector<u8> named(n, 0);
    const auto mark = [&](wem::NodeReference kind, const auto& node, u32 by, u32) {
        const u32 index = static_cast<u32>(node);
        if (kind == wem::NodeReference::Channel || index >= n)
            return;
        if (kind == wem::NodeReference::NodeLink && by == index)
            return;
        named[index] = 1;
    };
    wem::ForEachNodeReference(tree, std::span<const wem::Mesh>(owner.meshes), &owner.animChannels, &owner.poseStages,
                              &owner.physics, std::span<const wem::Clip>(), mark);
    for (u32 c = 0; c < document.clips.size(); ++c)
        if (document.clips[c].model == model)
            wem::ForEachClipNodeReference(document.clips[c], c, mark);
    std::vector<u32> children(n, 0);
    for (u32 i = 0; i < n; ++i)
        if (const u32 parent = tree.nodes[i].parent; parent < n && parent != i)
            ++children[parent];
    std::vector<u8> dead(n, 0);
    for (bool found = true; found;) {
        found = false;
        for (u32 i = 0; i < n; ++i) {
            const wem::Node& node = tree.nodes[i];
            if (dead[i] || children[i] != 0 || named[i] ||
                (node.kind != wem::NodeKind::Bone && node.kind != wem::NodeKind::Helper) ||
                !node.sc2Billboards.empty() || node.sc2ShadowBox.has_value() ||
                wem::IsStarCraftEngineBoneName(node.name))
                continue;
            dead[i] = 1;
            found = true;
            if (const u32 parent = node.parent; parent < n && parent != i)
                --children[parent];
        }
    }
    for (u32 i = 0; i < n; ++i)
        if (dead[i])
            out.push_back(i);
    return out;
}

Sc2EntryReport PrepareSc2Entry(wem::Document& document, u32 model, const Sc2EntryChoices& choices) {
    Sc2EntryReport report;
    if (model >= document.models.size())
        return report;
    report.keysBefore = wem::CountKeys(document, model);
    if (choices.dropHelpers) {
        const std::vector<u32> dead = DeadHelperNodes(document, model);
        if (!dead.empty() && !RemoveNodes(document, model, dead).empty())
            report.helpersDropped = static_cast<u32>(dead.size());
    }
    if (choices.exactKeys)
        wem::ReduceKeysExactly(document, model);
    // Before the limbs: a goal's keys are fitted to what the clips then show,
    // and the tolerance pass does not read the stages that play them.
    if (choices.reduceKeys) {
        wem::KeyReduceOptions options;
        options.heightShare = 0.001f;
        wem::ReduceKeys(document, model, options);
    }
    if (choices.rebuildLimbs) {
        std::vector<wem::IkJoint> joints = OfferedIkJoints(document, model);
        std::erase_if(joints, [](const wem::IkJoint& joint) { return !joint.chain; });
        // Reconnected and named, no goals: on entry they reached too few
        // models to be worth the wait.
        if (!joints.empty()) {
            IkRebuildOptions options;
            options.fitGoals = false;
            report.limbs = RebuildIkLimbs(document, model, joints, options);
        }
    }
    report.keysAfter = wem::CountKeys(document, model);
    return report;
}

} // namespace whiteout::flakes::edit

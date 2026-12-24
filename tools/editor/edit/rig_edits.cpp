#include "edit/rig_edits.h"

#include "edit/anim_sample.h"

#include <whiteout/models/wem/nodes/remove.h>
#include <whiteout/models/wem/rigging/detect.h>

namespace whiteout::flakes::edit {

namespace {

void Apply(wem::NodeTree& tree, const std::vector<std::pair<u32, wem::NodeRig>>& records) {
    for (const auto& [node, rig] : records)
        if (node < tree.size())
            tree.nodes[node].rig = rig;
}

} // namespace

void Undo(wem::NodeTree& tree, const RigEdit& edit) {
    Apply(tree, edit.before);
}

void Redo(wem::NodeTree& tree, const RigEdit& edit) {
    Apply(tree, edit.after);
}

void Undo(wem::Document& document, const RigEdit& edit, u32 model) {
    if (model < document.models.size())
        Undo(document.models[model].nodes, edit);
}

void Redo(wem::Document& document, const RigEdit& edit, u32 model) {
    if (model < document.models.size())
        Redo(document.models[model].nodes, edit);
}

RigEdit SetRig(wem::Model& model, std::span<const u32> nodes, RigField field, u32 value) {
    RigEdit edit;
    wem::NodeTree& tree = model.nodes;
    for (const u32 node : nodes) {
        if (node >= tree.size())
            continue;
        wem::NodeRig rig = tree.nodes[node].rig;
        switch (field) {
        case RigField::Role:
            rig.role = static_cast<wem::RigRole>(value);
            rig.source = wem::RigSource::You;
            break;
        case RigField::Side:
            rig.side = static_cast<wem::RigSide>(value);
            rig.source = wem::RigSource::You;
            break;
        case RigField::Limb:
            rig.limb = static_cast<wem::RigLimb>(value);
            rig.source = wem::RigSource::You;
            break;
        case RigField::Plant:
            rig.plant = static_cast<wem::RigPlant>(value);
            break;
        case RigField::RidesWith:
            if (value < tree.size() && wem::RidesOn(tree, value, node))
                continue;
            rig.ridesWith = value < tree.size() ? value : wem::kInvalidNode;
            rig.ridesSource = wem::RigSource::You;
            break;
        }
        if (rig == tree.nodes[node].rig)
            continue;
        edit.before.emplace_back(node, tree.nodes[node].rig);
        edit.after.emplace_back(node, rig);
        tree.nodes[node].rig = rig;
    }
    return edit;
}

RigEdit SetTwistShare(wem::Model& model, std::span<const u32> nodes, f32 share) {
    RigEdit edit;
    wem::NodeTree& tree = model.nodes;
    for (const u32 node : nodes) {
        if (node >= tree.size() || tree.nodes[node].rig.role != wem::RigRole::Twist ||
            tree.nodes[node].rig.twistShare == share)
            continue;
        wem::NodeRig rig = tree.nodes[node].rig;
        rig.twistShare = share;
        edit.before.emplace_back(node, tree.nodes[node].rig);
        edit.after.emplace_back(node, rig);
        tree.nodes[node].rig = rig;
    }
    return edit;
}

RigEdit DetectAgain(wem::Document& document, u32 model) {
    RigEdit edit;
    if (model >= document.models.size())
        return edit;
    wem::NodeTree& tree = document.models[model].nodes;
    std::vector<wem::NodeRig> before;
    before.reserve(tree.size());
    for (const wem::Node& node : tree.nodes)
        before.push_back(node.rig);
    wem::RigDetectOptions options;
    options.poses = RigPosesOf(document, model);
    wem::DetectRig(document.models[model], options);
    for (u32 n = 0; n < tree.size(); ++n) {
        if (tree.nodes[n].rig == before[n])
            continue;
        edit.before.emplace_back(n, before[n]);
        edit.after.emplace_back(n, tree.nodes[n].rig);
    }
    return edit;
}

} // namespace whiteout::flakes::edit

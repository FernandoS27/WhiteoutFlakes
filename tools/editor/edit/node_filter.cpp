#include "edit/node_filter.h"

#include <algorithm>
#include <cctype>

namespace whiteout::flakes::edit {

namespace {

wem::NodeKind KindAt(const wem::NodeTree& tree, const NodeFilterInput& input, u32 node) {
    return node < input.kinds.size() ? input.kinds[node] : tree.nodes[node].kind;
}

bool Listed(const NodeFilterInput& input, u32 node) {
    return input.listed.empty() || (node < input.listed.size() && input.listed[node] != 0);
}

} // namespace

NodeFamily FamilyOf(wem::NodeKind kind) {
    switch (kind) {
    case wem::NodeKind::Bone:
        return NodeFamily::Bone;
    case wem::NodeKind::Helper:
        return NodeFamily::Helper;
    case wem::NodeKind::Attachment:
        return NodeFamily::Attachment;
    case wem::NodeKind::Light:
        return NodeFamily::Light;
    case wem::NodeKind::Camera:
        return NodeFamily::Camera;
    case wem::NodeKind::Event:
    case wem::NodeKind::Wc3FaceFx: // shown and hidden with them (`GroupOf`)
        return NodeFamily::Events;
    case wem::NodeKind::CollisionShape:
        return NodeFamily::Collision;
    case wem::NodeKind::ForceField:
    case wem::NodeKind::VertexWarp:
    case wem::NodeKind::Projector:
        return NodeFamily::Fields;
    default:
        break;
    }
    return wem::IsRibbonEmitterKind(kind) ? NodeFamily::Ribbons : NodeFamily::Particles;
}

const char* NodeFamilyKey(NodeFamily family) {
    switch (family) {
    case NodeFamily::Bone:
        return "edit.nodefilter.family.bones";
    case NodeFamily::Helper:
        return "edit.nodefilter.family.helpers";
    case NodeFamily::Attachment:
        return "edit.nodefilter.family.attachments";
    case NodeFamily::Light:
        return "edit.nodefilter.family.lights";
    case NodeFamily::Camera:
        return "edit.nodefilter.family.cameras";
    case NodeFamily::Particles:
        return "edit.nodefilter.family.particles";
    case NodeFamily::Ribbons:
        return "edit.nodefilter.family.ribbons";
    case NodeFamily::Events:
        return "edit.nodefilter.family.events";
    case NodeFamily::Collision:
        return "edit.nodefilter.family.collision";
    case NodeFamily::Fields:
        return "edit.nodefilter.family.fields";
    case NodeFamily::Count:
        break;
    }
    return "";
}

wem::NodeKind FamilyIconKind(NodeFamily family) {
    switch (family) {
    case NodeFamily::Bone:
        return wem::NodeKind::Bone;
    case NodeFamily::Helper:
        return wem::NodeKind::Helper;
    case NodeFamily::Attachment:
        return wem::NodeKind::Attachment;
    case NodeFamily::Light:
        return wem::NodeKind::Light;
    case NodeFamily::Camera:
        return wem::NodeKind::Camera;
    case NodeFamily::Particles:
        return wem::NodeKind::ParticleEmitter;
    case NodeFamily::Ribbons:
        return wem::NodeKind::RibbonEmitter;
    case NodeFamily::Events:
        return wem::NodeKind::Event;
    case NodeFamily::Collision:
        return wem::NodeKind::CollisionShape;
    case NodeFamily::Fields:
        return wem::NodeKind::ForceField;
    case NodeFamily::Count:
        break;
    }
    return wem::NodeKind::Helper;
}

usize FindName(std::string_view text, std::string_view needle) {
    if (needle.empty())
        return 0;
    const auto lower = [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); };
    const auto at = std::search(text.begin(), text.end(), needle.begin(), needle.end(),
                                [&](char a, char b) { return lower(a) == lower(b); });
    return at == text.end() ? std::string_view::npos : static_cast<usize>(at - text.begin());
}

std::string_view RowName(const wem::Node& node) {
    return node.name.empty() ? std::string_view(wem::ToString(node.kind)) : std::string_view(node.name);
}

std::vector<FilterRow> FilterNodeTree(const wem::NodeTree& tree, const NodeFilter& filter,
                                      const NodeFilterInput& input) {
    const u32 count = tree.size();
    std::vector<FilterRow> rows(count, FilterRow::Hidden);
    for (u32 n = 0; n < count; ++n) {
        if (!Listed(input, n) || !filter.Takes(FamilyOf(KindAt(tree, input, n))))
            continue;
        const bool named = FindName(RowName(tree.nodes[n]), filter.text) != std::string_view::npos ||
                           (n < input.alsoNamed.size() && input.alsoNamed[n] != 0);
        if (!named)
            continue;
        rows[n] = FilterRow::Match;
        // Up to the first ancestor already listed, past the ones the tree
        // does not list at all; bounded, so a cycle cannot hold the walk.
        u32 parent = tree.nodes[n].parent;
        for (u32 steps = 0; parent < count && steps < count; ++steps) {
            if (rows[parent] != FilterRow::Hidden)
                break;
            if (Listed(input, parent))
                rows[parent] = FilterRow::Context;
            parent = tree.nodes[parent].parent;
        }
    }
    return rows;
}

std::array<u32, static_cast<usize>(NodeFamily::Count)> FamilyCounts(const wem::NodeTree& tree,
                                                                     const NodeFilterInput& input) {
    std::array<u32, static_cast<usize>(NodeFamily::Count)> counts{};
    for (u32 n = 0; n < tree.size(); ++n)
        if (Listed(input, n))
            ++counts[static_cast<usize>(FamilyOf(KindAt(tree, input, n)))];
    return counts;
}

} // namespace whiteout::flakes::edit

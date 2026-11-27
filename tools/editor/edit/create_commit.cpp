#include "edit/create_commit.h"

#include "edit/edit_session.h"
#include "edit/material_edits.h"
#include "edit/node_edits.h"

#include <algorithm>
#include <string>
#include <utility>
#include <variant>

namespace whiteout::flakes::edit {

bool CreatesCompanions(CreateTool tool) {
    return tool == CreateTool::Sc2Particle || tool == CreateTool::Sc2Ribbon || tool == CreateTool::Sc2SplineRibbon ||
           tool == CreateTool::Projector;
}

u32 CommitCreated(EditSession& session, NodeDraft draft, std::string label) {
    wem::NodeTree* tree = session.Nodes();
    if (!tree)
        return wem::kInvalidNode;
    if (!CreatesCompanions(draft.tool)) {
        NodeAddEdit add = AddNode(*tree, std::move(draft.node));
        const u32 made = add.node;
        if (add.empty() || !session.Commit(std::move(add)))
            return wem::kInvalidNode;
        return made;
    }
    // Groups never nest: a command run by MCP is inside its own already.
    const bool own = !session.GroupOpen();
    if (own)
        session.BeginGroup(std::move(label));

    // The export writes an emitter's or a projector's slot as its material
    // index, so neither leaves without one: a colour layer until a texture is
    // picked, which a projector casts as a plain square.
    MaterialAddEdit material =
        AddMaterial(session.Document(), session.ModelIndex(), wem::kInvalidIndex, MaterialUse::Particles);
    const u32 slot = material.slot;
    const bool hasMaterial = !material.empty() && session.Commit(std::move(material));
    tree = session.Nodes();
    if (auto* particle = std::get_if<wem::Sc2ParticleEmitterPayload>(&draft.node.payload); particle && hasMaterial)
        particle->materialSlot = slot;
    auto* ribbon = std::get_if<wem::Sc2RibbonEmitterPayload>(&draft.node.payload);
    if (ribbon && hasMaterial)
        ribbon->materialSlot = slot;
    if (auto* projector = std::get_if<wem::ProjectorPayload>(&draft.node.payload); projector && hasMaterial)
        projector->materialSlot = slot;

    if (ribbon && !ribbon->splinePoints.empty()) {
        // Its end point, beside it: where the ribbon goes, not what it follows.
        wem::Node end;
        end.kind = wem::NodeKind::Helper;
        end.payload = wem::HelperPayload{};
        end.parent = draft.node.parent;
        // Named for its ribbon, as the Art Tools name theirs (and shipped files
        // keep it): "<ribbon>.EndPoint".
        end.name = (draft.node.name.empty() ? std::string("Spline Ribbon") : draft.node.name) + ".EndPoint";
        const bool taken = std::any_of(tree->nodes.begin(), tree->nodes.end(),
                                       [&](const wem::Node& n) { return !n.removed && n.name == end.name; });
        if (taken || end.name.size() > 79)
            end.name = UniqueNodeName(*tree, end.name);
        const wem::Transform parentWorld =
            end.parent < tree->size() ? tree->worldBind(end.parent) : wem::Transform::identity();
        wem::Transform world;
        world.translation = draft.end;
        end.local = wem::Compose(wem::Inverse(parentWorld), world);
        NodeAddEdit endAdd = AddNode(*tree, std::move(end));
        const u32 endNode = endAdd.node;
        if (!endAdd.empty() && session.Commit(std::move(endAdd)))
            ribbon->splinePoints.front().node = endNode;
        tree = session.Nodes();
    }

    NodeAddEdit add = AddNode(*tree, std::move(draft.node));
    const u32 made = add.node;
    const bool committed = !add.empty() && session.Commit(std::move(add));
    if (own) {
        if (committed)
            session.EndGroup();
        else
            session.AbortGroup();
    }
    return committed ? made : wem::kInvalidNode;
}

} // namespace whiteout::flakes::edit

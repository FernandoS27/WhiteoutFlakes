#include "edit/physics_death.h"

#include "edit/anim_edits.h"
#include "edit/create_commit.h"
#include "edit/edit_session.h"
#include "edit/node_create.h"
#include "edit/node_edits.h"
#include "edit/sc2_events.h"

#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/physics/crossing.h>
#include <whiteout/models/wem/physics/switches.h>

#include <string_view>
#include <variant>

namespace whiteout::flakes::edit {

namespace {

constexpr std::string_view kSimulate = "Evt_Simulate";

/// The model's `Evt_Simulate` event node, or `kInvalidNode`.
u32 SimulateNode(const wem::NodeTree& tree) {
    for (u32 n = 0; n < tree.size(); ++n) {
        const wem::Node& node = tree.nodes[n];
        if (const auto* event = std::get_if<wem::EventPayload>(&node.payload);
            !node.removed && event != nullptr && event->sc2Event == kSimulate)
            return n;
    }
    return wem::kInvalidNode;
}

} // namespace

DeathSimulate DeathSimulateOf(const wem::Document& document, u32 model) {
    DeathSimulate out;
    if (model >= document.models.size())
        return out;
    out.deathModel = wem::IsDeathModel(document, model);
    for (u32 c = 0; c < document.clips.size(); ++c) {
        const wem::Clip& clip = document.clips[c];
        if (clip.model != model || !wem::IsDeathClipName(clip.name))
            continue;
        const f32 at = wem::SimulateKeyTime(clip);
        if (at < 0.0f) {
            out.missing.push_back(c);
            continue;
        }
        out.keyed.push_back(c);
        if (out.at < 0.0f || at < out.at)
            out.at = at;
    }
    return out;
}

u32 AddDeathSimulate(EditSession& session) {
    wem::Document& document = session.Document();
    const u32 m = session.ModelIndex();
    const DeathSimulate now = DeathSimulateOf(document, m);
    if (now.missing.empty() || now.deathModel || session.Nodes() == nullptr)
        return 0;
    const bool own = !session.GroupOpen();
    if (own)
        session.BeginGroup("Add Evt_Simulate to Death");
    u32 node = SimulateNode(*session.Nodes());
    if (node == wem::kInvalidNode) {
        const wem::NodeTree& tree = *session.Nodes();
        NodeDraft draft = BeginDraft(CreateTool::Event, tree, wem::kInvalidNode,
                                     Sc2EventNodeName(tree, kSimulate), session.Profile());
        node = CommitCreated(session, std::move(draft), "Add Evt_Simulate");
        if (node != wem::kInvalidNode) {
            wem::NodeTree& made = *session.Nodes();
            session.Commit(SetNodeProps(made, node, WithSc2Event(made, node, std::string(kSimulate), "")));
        }
    }
    u32 added = 0;
    if (node != wem::kInvalidNode)
        for (const u32 clip : now.missing)
            added += session.Commit(AddEvent(session.Document(), m, clip, node, kDeathSimulateMs)) ? 1 : 0;
    if (own)
        session.EndGroup();
    return added;
}

std::vector<u32> ClipsKeyingBody(const wem::Document& document, u32 model, u32 body) {
    std::vector<u32> clips;
    if (model >= document.models.size())
        return clips;
    const u32 channel = wem::FindPhysicsChannel(document.models[model], body, wem::Channel::PhysicsDynamic);
    if (channel == wem::kInvalidIndex)
        return clips;
    for (u32 c = 0; c < document.clips.size(); ++c)
        if (document.clips[c].model == model)
            if (const wem::SubTrack* track = wem::FindSubTrack(document.clips[c], channel);
                track != nullptr && !track->times.empty())
                clips.push_back(c);
    return clips;
}

} // namespace whiteout::flakes::edit

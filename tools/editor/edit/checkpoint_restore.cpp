#include "edit/checkpoint_restore.h"

#include "edit/anim_entries.h"
#include "edit/edit_session.h"
#include "edit/handle_table.h"
#include "edit/node_edits.h"

#include <whiteout/models/wem/reflect_bytes.h>

#include <algorithm>

namespace whiteout::flakes::edit {

CheckpointData TakeCheckpoint(const EditSession& session, bool wholeDocument) {
    CheckpointData data;
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const HandleTable& handles = session.Handles();
    for (u32 c = 0; c < document.clips.size(); ++c)
        if (document.clips[c].model == model)
            data.clips.push_back({handles.HandleOf(HandleKind::Clip, c), document.clips[c]});
    if (const wem::NodeTree* tree = session.Nodes()) {
        std::vector<u32> all(tree->size());
        for (u32 n = 0; n < all.size(); ++n)
            all[n] = n;
        const std::vector<NodeRestState> rests = CaptureNodeRests(*tree, all);
        for (u32 n = 0; n < tree->size() && n < rests.size(); ++n)
            data.nodes.push_back({handles.HandleOf(HandleKind::Node, n), rests[n], CaptureNodeProps(*tree, n)});
        data.nodeHandles = handles.Of(HandleKind::Node);
    }
    data.numbering = session.Numbering();
    data.clipNumbering = session.ClipNumbering();
    if (wholeDocument)
        data.document = std::make_shared<const wem::Document>(document);
    return data;
}

namespace {

template <class T>
const T* Named(const std::vector<T>& list, const std::string& handle) {
    const auto it = std::find_if(list.begin(), list.end(), [&](const T& s) { return s.handle == handle; });
    return it == list.end() ? nullptr : &*it;
}

} // namespace

RestoreReport RestoreCheckpoint(EditSession& session, const CheckpointData& data, const std::vector<std::string>& clips,
                                const std::vector<std::string>& nodes) {
    RestoreReport report;
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const HandleTable& handles = session.Handles();

    // Every name checked first: a restore is all of it or none.
    struct ClipJob {
        u32 index;
        wem::Clip clip;
    };
    std::vector<ClipJob> clipJobs;
    for (const std::string& handle : clips) {
        const HandleTable::Lookup now = handles.Resolve(HandleKind::Clip, handle);
        const CheckpointData::ClipState* then = Named(data.clips, handle);
        if (!now.Found() || !then) {
            report.error = "clip '" + handle + "' " + (now.Found() ? "did not exist at the checkpoint" : now.error);
            return report;
        }
        wem::Clip restored = then->clip;
        restored.name = document.clips[now.index].name;
        restored.model = model;
        // The keys of channels removed since go: nothing could play them.
        const wem::AnimChannelTable& table = document.models[model].animChannels;
        u32 dropped = 0;
        for (wem::SubTrackContainer& container : restored.containers) {
            const usize before = container.subTracks.size();
            std::erase_if(container.subTracks, [&](const wem::SubTrack& t) { return table.find(t.channel) == nullptr; });
            dropped += static_cast<u32>(before - container.subTracks.size());
        }
        if (dropped)
            report.notes.push_back(std::to_string(dropped) + " track(s) of '" + handle +
                                   "' animated what is gone, and stay gone");
        for (wem::ClipEvent& event : restored.events) {
            const std::string fired = event.node < data.nodeHandles.size() ? data.nodeHandles[event.node] : "";
            const HandleTable::Lookup at = handles.Resolve(HandleKind::Node, fired);
            if (!at.Found()) {
                report.error = "clip '" + handle + "' fires an event at '" + fired + "', which is gone";
                return report;
            }
            event.node = at.index;
        }
        clipJobs.push_back({now.index, std::move(restored)});
    }
    std::vector<std::pair<u32, const CheckpointData::NodeState*>> nodeJobs;
    for (const std::string& handle : nodes) {
        const HandleTable::Lookup now = handles.Resolve(HandleKind::Node, handle);
        const CheckpointData::NodeState* then = Named(data.nodes, handle);
        if (!now.Found() || !then) {
            report.error = "node '" + handle + "' " + (now.Found() ? "did not exist at the checkpoint" : now.error);
            return report;
        }
        nodeJobs.emplace_back(now.index, then);
    }

    for (ClipJob& job : clipJobs) {
        if (wem::SameReflected(document.clips[job.index], job.clip))
            continue;
        const AnimCapture capture = CaptureClips(document, model, {job.index});
        document.clips[job.index] = std::move(job.clip);
        report.clips += session.Commit(DiffClips(document, model, capture)) ? 1u : 0u;
    }
    if (!nodeJobs.empty()) {
        wem::NodeTree& tree = *session.Nodes();
        std::vector<u32> moved;
        std::vector<wem::Transform> locals;
        for (const auto& [node, then] : nodeJobs)
            if (!wem::SameReflected(tree.nodes[node].local, then->rest.local)) {
                moved.push_back(node);
                locals.push_back(then->rest.local);
            }
        if (!moved.empty() && session.Commit(SetNodeLocals(tree, moved, locals)))
            report.nodes += static_cast<u32>(moved.size());
        for (const auto& [node, then] : nodeJobs) {
            // Written, and taken back when the node reads the same: an entry
            // that changes nothing is never journalled.
            const std::vector<u8> was = wem::ReflectBytes(tree.nodes[node]);
            NodePropsEdit props = SetNodeProps(tree, node, then->props);
            if (wem::ReflectBytes(tree.nodes[node]) == was) {
                Undo(tree, props);
                continue;
            }
            if (session.Commit(std::move(props)) && std::find(moved.begin(), moved.end(), node) == moved.end())
                ++report.nodes;
        }
    }
    return report;
}

} // namespace whiteout::flakes::edit

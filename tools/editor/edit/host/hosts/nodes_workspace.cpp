// Nodes: at rest with its constraints on, and while Reposing is armed the pending repose.

#include "documents/repose_state.h"
#include "edit/drawn_file.h"
#include "edit/edit_session.h"
#include "edit/host/host_shared.h"
#include "edit/host/hosts/host_deps.h"
#include "edit/repose_edits.h"
#include "edit/skin_edits.h"

#include <whiteout/models/wem/document.h>

#include <memory>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

class Nodes final : public WorkspaceHost {
public:
    explicit Nodes(const HostDeps& deps) : WorkspaceHost(Workspace::Nodes), repose_(deps.repose) {}

    /// Its constraints are posed at rest through the pose feed, which names
    /// renderer nodes through the drawn file's map.
    void Enter(HostFrame& frame) override {
        StampNodeMap(frame.state);
    }

    ActorWants Wants(const HostFrame& frame) const override {
        ActorWants wants = WorkspaceHost::Wants(frame);
        wants.nodes = true;
        return wants;
    }

    /// Armed, the pending repose: a test pose, so the sampler that shows the
    /// Skin workspace's shows this one. Otherwise, and held for a look at the
    /// rest, the rest with its constraints on: a constrained node stands where
    /// they put it, as the markers draw it.
    bool Feed(HostFrame& frame, PoseFeed& feed) override {
        if (!feed.posable)
            return true;
        const wem::Document& document = frame.session->Document();
        const u32 model = frame.session->ModelIndex();
        const ReposeState& repose = *frame.state.repose;
        const std::vector<edit::NodeDelta> deltas =
            repose.open && !repose.comparing
                ? edit::TestPoseDeltas(document.models[model], edit::ReposeSlotOf(document.models[model]))
                : std::vector<edit::NodeDelta>{};
        if (!deltas.empty() || edit::Constrained(document, model)) {
            // At rest, as `PoseRepose` reads it: no global loop plays.
            edit::PoseTime rest;
            rest.globals = false;
            rest.bind = true;
            feed.pose = edit::PoseNodes(document, model, rest, deltas);
        }
        return true;
    }

    void AfterFeed(HostFrame& frame) override {
        if (frame.state.repose->open)
            repose_.Refresh();
    }

private:
    ReposeDrive& repose_;
};

} // namespace

std::unique_ptr<WorkspaceHost> MakeNodesWorkspace(const HostDeps& deps) {
    return std::make_unique<Nodes>(deps);
}

} // namespace whiteout::flakes

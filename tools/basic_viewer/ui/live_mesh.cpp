#include "ui/live_mesh.h"

#include "app/viewer_app.h"
#include "documents/playback_controller.h"
#include "edit/edit_document.h"
#include "edit/skin_motion.h"
#include "edit/edit_session.h"
#include "edit/edit_space.h"
#include "io/mdx_model_adapter.h"
#include "renderer/model/model_instance.h"

#include <whiteout/models/wem/converters.h>

#include <algorithm>

namespace whiteout::flakes {

namespace model = renderer::model;
namespace wem = ::whiteout::models::wem;

void LiveMesh::Begin(ViewerApp& app, const edit::EditSession& session, std::span<const u32> nodes) {
    nodes_.assign(nodes.begin(), nodes.end());
    targets_.assign(nodes_.size(), -1);
    dragging_ = true;
    const model::Actor* actor = app.Playback().FocusActor();
    const auto* adapter =
        actor ? dynamic_cast<const io::MdxModelAdapter*>(actor->animation.Source().get()) : nullptr;
    if (!adapter)
        return;
    // Which renderer node each is: the numbering `toMdx` writes, resolved on
    // the actor's own hierarchy. Safe for a drag's length: nothing the
    // Animations workspace does adds, removes or reorders nodes.
    const wem::MdxExportMap map = wem::MdxExportMapOf(session.Document(), session.ModelIndex(), session.DrawnProfile());
    for (usize i = 0; i < nodes_.size(); ++i)
        if (nodes_[i] < map.nodeObjectId.size())
            targets_[i] = adapter->Hierarchy().ObjectIdToNodeIndex(static_cast<i32>(map.nodeObjectId[nodes_[i]]));
}

void LiveMesh::Write(ViewerApp& app, const edit::EditSession& session, const edit::NodePose& pose) {
    model::Actor* actor = app.Playback().FocusActor();
    if (!actor)
        return;
    // The space half of `DocumentToRender`, without the actor's world, which
    // the request adds.
    const Matrix44f space = edit::DocumentToRender(Matrix44f::identity(), 1.0f, session.Document().space);
    const Matrix44f back = Matrix44f::inverse(space);
    // Only this drag's own entries go, because the Skin workspace writes its
    // hand-posed bones into the same vector (EDIT_MODE_SKIN_DESIGN.md §11.2):
    // a drag held in Animations and a switch across would otherwise take those
    // with it.
    Forget(*actor);
    for (usize i = 0; i < nodes_.size() && i < targets_.size(); ++i) {
        const u32 node = nodes_[i];
        if (targets_[i] < 0 || node >= pose.skin.size())
            continue;
        actor->hostOverrides.push_back({targets_[i], back * pose.skin[node] * space, /*replace=*/true});
    }
    overridden_ = actor;
}

void LiveMesh::Forget(model::Actor& actor) {
    edit::ForgetOverrides(actor.hostOverrides, targets_);
}

void LiveMesh::Hold(const edit::EditSession& session, const edit::PoseTime& at) {
    dragging_ = false;
    heldGeneration_ = session.Generation();
    heldAt_ = at;
}

void LiveMesh::Clear(ViewerApp& app) {
    dragging_ = false;
    model::Actor* actor = app.Playback().FocusActor();
    // A rebuilt actor never had them; the old one went with its overrides.
    if (overridden_ && actor == overridden_)
        Forget(*actor);
    overridden_ = nullptr;
}

void LiveMesh::Tick(ViewerApp& app, const edit::EditSession* session, bool shown) {
    if (!overridden_ || dragging_)
        return;
    model::Actor* actor = app.Playback().FocusActor();
    if (actor != overridden_) {
        overridden_ = nullptr;
        return;
    }
    // An undo, a playhead move or leaving the workspace: they no longer show
    // the document.
    const edit::PoseTime now = app.Edit().PlayheadTime();
    const bool moved = !session || session->Generation() != heldGeneration_ || now.clip != heldAt_.clip ||
                       now.ms != heldAt_.ms || now.globalMs != heldAt_.globalMs;
    if (moved || !shown)
        Clear(app);
}

} // namespace whiteout::flakes

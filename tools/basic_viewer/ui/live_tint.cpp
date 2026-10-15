#include "ui/live_tint.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "edit/drawn_file.h"
#include "edit/edit_session.h"
#include "edit/mesh_edits.h"
#include "renderer/model/model_instance.h"

namespace whiteout::flakes {

namespace model = renderer::model;

void LiveTint::Write(ViewerApp& app, const edit::EditSession& session,
                     const std::vector<u32>& meshes) {
    model::Actor* actor = app.Playback().FocusActor();
    const DocumentState& state = app.Documents().ActiveState();
    if (!actor || !state.drawn->Live(edit::LiveKind::Tint))
        return;
    const auto& model = session.Document().models[session.ModelIndex()];
    std::vector<model::GeosetTintOverride> overrides;
    for (const u32 m : meshes) {
        if (m >= model.meshes.size() || m >= state.drawn->Parts().size())
            continue;
        const edit::MeshProps props = edit::CaptureMeshProps(model.meshes[m]);
        for (const u32 geoset : state.drawn->Parts()[m])
            overrides.push_back({static_cast<i32>(geoset), props.tint.color,
                                 props.tint.hidden ? 0.0f : props.tint.alpha});
    }
    actor->geosetTintOverrides = std::move(overrides);
    overridden_ = actor;
    dragging_ = true;
}

void LiveTint::Hold(const edit::EditSession& session) {
    dragging_ = false;
    heldGeneration_ = session.Generation();
}

void LiveTint::Clear(ViewerApp& app) {
    dragging_ = false;
    model::Actor* actor = app.Playback().FocusActor();
    // A rebuilt actor never had them; the old one went with its overrides.
    if (overridden_ && actor == overridden_)
        actor->geosetTintOverrides.clear();
    overridden_ = nullptr;
}

void LiveTint::Tick(ViewerApp& app, const edit::EditSession* session, bool shown) {
    if (!overridden_ || dragging_)
        return;
    if (app.Playback().FocusActor() != overridden_) {
        overridden_ = nullptr;
        return;
    }
    if (!shown || !session || session->Generation() != heldGeneration_)
        Clear(app);
}

} // namespace whiteout::flakes

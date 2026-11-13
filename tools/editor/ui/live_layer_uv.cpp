#include "ui/live_layer_uv.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "edit/drawn_file.h"
#include "edit/edit_session.h"
#include "edit/timeline_state.h"
#include "edit/tvanim.h"
#include "renderer/model/model_instance.h"

namespace whiteout::flakes {

namespace model = renderer::model;

void LiveLayerUv::Set(ViewerApp& app, const edit::EditSession&, const edit::TvSubject& subject,
                      const ::whiteout::models::wem::Matrix3x2f& matrix) {
    model::Actor* actor = app.Playback().FocusActor();
    if (!actor || !app.Documents().ActiveState().drawn->Live(edit::LiveKind::LayerUv))
        return;
    // The file's own numbering: a material is its slot, and the layer is the
    // one the export's map gave the subject's ordinal.
    model::LayerUvOverride override;
    override.materialId = static_cast<i32>(subject.slot);
    override.layerIndex = static_cast<i32>(subject.layer);
    for (int c = 0; c < 3; ++c) {
        override.row0[c] = matrix.m[0][c];
        override.row1[c] = matrix.m[1][c];
    }
    actor->layerUvOverrides.assign(1, override);
    overridden_ = actor;
    dragging_ = true;
}

void LiveLayerUv::Hold(const edit::EditSession& session) {
    dragging_ = false;
    heldGeneration_ = session.Generation();
    heldClip_ = session.Timeline().clip;
    heldMs_ = session.Timeline().ms;
}

void LiveLayerUv::Clear(ViewerApp& app) {
    dragging_ = false;
    model::Actor* actor = app.Playback().FocusActor();
    // A rebuilt actor never had it; the old one went with its override.
    if (overridden_ && actor == overridden_)
        actor->layerUvOverrides.clear();
    overridden_ = nullptr;
}

void LiveLayerUv::Tick(ViewerApp& app, const edit::EditSession* session, bool shown) {
    if (!overridden_ || dragging_)
        return;
    if (app.Playback().FocusActor() != overridden_) {
        overridden_ = nullptr;
        return;
    }
    // The matrix is one moment's: another playhead, or another document
    // state, is the built actor's own to show.
    if (!shown || !session || session->Generation() != heldGeneration_ || session->Timeline().clip != heldClip_ ||
        session->Timeline().ms != heldMs_)
        Clear(app);
}

} // namespace whiteout::flakes

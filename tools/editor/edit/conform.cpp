#include "edit/conform.h"

#include "edit/anim_sample.h"
#include "edit/bone_display.h"
#include "edit/facefx_edit.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/rigging/detect.h>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

void ConformBinds(wem::Document& document) {
    for (wem::Model& model : document.models) {
        wem::SeedBindFrames(model.nodes);
        wem::FoldPivotRotations(model.nodes);
        // The model's own FaceFX actor fits at its bind, until a re-bind in
        // Nodes moves one under it.
        SeedFaceFxFit(model.nodes);
    }
}

void ConformRigs(wem::Document& document) {
    for (u32 m = 0; m < document.models.size(); ++m) {
        wem::RigDetectOptions options;
        options.poses = RigPosesOf(document, m);
        wem::EnsureRig(document.models[m], options);
        EnsureDisplay(document.models[m]);
    }
}

void ConformForEditing(wem::Document& document) {
    ConformBinds(document);
    ConformRigs(document);
}

} // namespace whiteout::flakes::edit

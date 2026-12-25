// What the Edit Mode service remembers of the user's choices: what an import and an
// export do, the colour of a mesh with no material, and the level of detail shown.

#include "edit/edit_document.h"

#include "documents/document_loader.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "documents/workshop_state.h"
#include "edit/drawn_file.h"
#include "edit/edit_defaults.h"
#include "edit/edit_units.h"
#include "edit/element_selection.h"
#include "edit/extents_tool.h"
#include "edit/facefx_edit.h"
#include "edit/host/edit_document_impl.h"
#include "edit/host/host_shared.h"
#include "edit/mesh_pose.h"
#include "edit/profile_edits.h"
#include "edit/sc2_entry.h"
#include "edit/skin_pose.h"
#include "edit/workshop_donor.h"
#include "export/lod_simplify.h"
#include "export/profile_crossing.h"
#include "export/sc2_corn_build.h"
#include "export/wc3_to_sc2_export.h"
#include "face/face_fit.h"
#include "features/face_files.h"
#include "io/file_content_provider.h"
#include "io/load_task.h"
#include "io/mdx_model_adapter.h"
#include "io/wem/wem_export.h"
#include "io/wem/wem_import.h"
#include "io/wem/wem_profiles.h"
#include "localization.h"
#include "renderer/model/model_instance.h"
#include "renderer/model/model_loader.h"
#include "renderer/render_service.h"
#include "settings_ini.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <algorithm>
#include <utility>

namespace whiteout::flakes {

namespace {

namespace model = renderer::model;
namespace wem = ::whiteout::models::wem;

/// What a frozen mesh's colour is multiplied by.
constexpr f32 kFrozenDim = 0.4f;

} // namespace

void EditService::UseBuiltInDefaults() {
    *defaults_ = {};
    keepDefaults_ = false;
    impl_->optimize = {};
    impl_->optimize.meshes = impl_->optimize.nodes = impl_->optimize.materials = impl_->optimize.keys = false;
    impl_->optimize.ask = false;
    impl_->sc2Entry = {};
    impl_->sc2Entry.dropHelpers = impl_->sc2Entry.exactKeys = impl_->sc2Entry.reduceKeys = false;
    impl_->sc2Entry.rebuildLimbs = impl_->sc2Entry.ask = false;
}

void EditService::AnswerOnTheSpot() {
    impl_->workers.reset();
}

void EditService::SetOptimize(const ConversionOptimize& optimize, bool save) {
    impl_->optimize = optimize;
    if (save)
        SaveConversionOptimize(optimize);
}

bool EditService::EnterConverts() const {
    const Document* doc = documents_.Active();
    return doc && !doc->state.edit && !doc->state.interchangeDocument;
}

bool EditService::EntersStarCraft() const {
    if (!EnterConverts())
        return false;
    wem::ProfileId profile = wem::ProfileId::Count;
    Refusal(&profile);
    return wem::IsStarCraft(profile);
}

const Sc2EntryChoices& EditService::Sc2Entry() const {
    return impl_->sc2Entry;
}

void EditService::SetSc2Entry(const Sc2EntryChoices& choices, bool save) {
    impl_->sc2Entry = choices;
    if (save)
        SaveSc2EntryChoices(choices);
}

void EditService::KeepDefaults(bool settled) {
    if (!keepDefaults_)
        return;
    if (const edit::EditSession* session = Session()) {
        defaultsUnsaved_ |= edit::TakeFromSession(*defaults_, *session);
        const u32 tool = static_cast<u32>(Workshop().tool);
        defaultsUnsaved_ |= std::exchange(defaults_->workshopTool, tool) != tool;
    }
    if (defaultsUnsaved_ && settled) {
        edit::SaveEditDefaults(*defaults_);
        defaultsUnsaved_ = false;
    }
}

void EditService::SetNoMaterialColor(const Vector3f& color, bool save) {
    noMaterialColor_ = color;
    if (save)
        SaveNoMaterialColor(color);
    const DocumentState& state = documents_.ActiveState();
    if (state.edit)
        if (model::Actor* actor = playback_.FocusActor())
            PaintNoMaterial(state, *actor);
}

void EditService::PaintNoMaterial(const DocumentState& state, model::Actor& actor) const {
    actor.geosetColorScales.clear();
    for (const u32 geoset : state.geosetsWithoutMaterial)
        actor.geosetColorScales.push_back({static_cast<i32>(geoset), noMaterialColor_});
    // A frozen mesh is drawn dim, as 3ds Max greys one: still there to model
    // against, plainly not what a click takes. The scales multiply, so one
    // without a material is its colour dimmed.
    for (const i32 geoset : state.frozenGeosets)
        actor.geosetColorScales.push_back({geoset, Vector3f{kFrozenDim, kFrozenDim, kFrozenDim}});
}

void EditService::RepaintGeosets() {
    const DocumentState& state = documents_.ActiveState();
    if (state.edit)
        if (model::Actor* actor = playback_.FocusActor())
            PaintNoMaterial(state, *actor);
}

u32 EditService::LodPreview() const {
    const Document* doc = documents_.Active();
    return doc && doc->state.edit ? doc->state.lodPreview : 0;
}

const char* EditService::LodPreviewBlocked() const {
    const Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return nullptr;
    const edit::EditSession& session = *doc->state.edit;
    if (!edit::WritesLevelLadder(session.DrawnProfile()))
        return "edit.mesh.lods.m3";
    if (io::MdxVersionForWemProfile(session.DrawnProfile()) <= 800)
        return "edit.mesh.lods.classic";
    if (!LodSimplifierAvailable())
        return "edit.mesh.lods.nomeshopt";
    const std::vector<wem::Model>& models = session.Document().models;
    if (session.ModelIndex() >= models.size() || !models[session.ModelIndex()].lodExport.generate)
        return "viewport.lod.generate_off";
    return nullptr;
}

void EditService::SetLodPreview(u32 level) {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit || doc->state.lodPreview == level)
        return;
    edit::EditSession& session = *doc->state.edit;
    // The element levels are off while the drawn meshes are not the
    // document's; an open gesture is applied first, as a level switch does.
    session.Settle();
    session.SetLevel(edit::MeshLevel::Mesh);
    doc->state.lodPreview = std::min<u32>(level, 3);
    RebuildActor(*doc, /*forced=*/true);
}

} // namespace whiteout::flakes

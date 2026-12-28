#include "documents/document.h"

#include "documents/d2r_wardrobe_state.h"
#include "documents/d3_wardrobe_state.h"
#include "documents/d4_wardrobe_state.h"
#include "documents/model_formats.h"
#include "documents/repose_state.h"
#include "documents/wardrobe_state.h"
#include "documents/workshop_state.h"
#include "documents/wow_wardrobe_state.h"
#include "edit/drawn_file.h"
#include "edit/edit_session.h"
#include "io/wc3/replaceable_resolver.h"
#include "renderer/render_service.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/reference_planes.h>

namespace whiteout::flakes {

DocumentState::DocumentState()
    : wardrobe(std::make_unique<WardrobeView>()), d2rWardrobe(std::make_unique<D2rWardrobeState>()),
      d3Wardrobe(std::make_unique<D3WardrobeState>()), d4Wardrobe(std::make_unique<D4WardrobeState>()),
      wowWardrobe(std::make_unique<WowWardrobeState>()),
      references(std::make_unique<::whiteout::models::wem::ReferenceSetup>()), drawn(std::make_unique<edit::DrawnFile>()),
      repose(std::make_unique<ReposeState>()), workshop(std::make_unique<WorkshopState>()) {}
DocumentState::DocumentState(DocumentState&&) noexcept = default;
DocumentState& DocumentState::operator=(DocumentState&&) noexcept = default;
DocumentState::~DocumentState() = default;

::whiteout::models::wem::ProfileId DocumentState::ShownProfile() const {
    return edit ? edit->Profile() : interchangeProfile;
}

bool ShownAsWc3(const DocumentState& state) {
    const auto shown = state.ShownProfile();
    return shown != ::whiteout::models::wem::ProfileId::Count ? ::whiteout::models::wem::IsWc3(shown)
                                                              : IsModelKind(state.modelPath, ModelKind::Wc3Model);
}

io::ReplaceableScene ReplaceablesShown(renderer::RenderService& service, const DocumentState& state) {
    io::ReplaceableScene scene = service.ReplaceablesOf(service.Scene());
    scene.modelPath = io::PathToUtf8(state.modelPath);
    if (state.edit)
        scene.modelName = state.edit->Document().name;
    return scene;
}

} // namespace whiteout::flakes

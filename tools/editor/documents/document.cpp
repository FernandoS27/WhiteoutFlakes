#include "documents/document.h"

#include "documents/d2r_wardrobe_state.h"
#include "documents/d3_wardrobe_state.h"
#include "documents/d4_wardrobe_state.h"
#include "documents/repose_state.h"
#include "documents/wardrobe_state.h"
#include "documents/workshop_state.h"
#include "documents/wow_wardrobe_state.h"
#include "edit/drawn_file.h"
#include "edit/edit_session.h"

#include <whiteout/models/wem/converters.h>

namespace whiteout::flakes {

DocumentState::DocumentState()
    : wardrobe(std::make_unique<WardrobeView>()), d2rWardrobe(std::make_unique<D2rWardrobeState>()),
      d3Wardrobe(std::make_unique<D3WardrobeState>()), d4Wardrobe(std::make_unique<D4WardrobeState>()),
      wowWardrobe(std::make_unique<WowWardrobeState>()), drawn(std::make_unique<edit::DrawnFile>()),
      repose(std::make_unique<ReposeState>()), workshop(std::make_unique<WorkshopState>()) {}
DocumentState::DocumentState(DocumentState&&) noexcept = default;
DocumentState& DocumentState::operator=(DocumentState&&) noexcept = default;
DocumentState::~DocumentState() = default;

::whiteout::models::wem::ProfileId DocumentState::ShownProfile() const {
    return edit ? edit->Profile() : interchangeProfile;
}

} // namespace whiteout::flakes

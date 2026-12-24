#include "documents/document.h"

#include "documents/d4_wardrobe_state.h"
#include "documents/repose_state.h"
#include "documents/workshop_state.h"
#include "edit/drawn_file.h"
#include "edit/edit_session.h"

#include <whiteout/models/wem/converters.h>

namespace whiteout::flakes {

DocumentState::DocumentState()
    : d4Wardrobe(std::make_unique<D4WardrobeState>()), drawn(std::make_unique<edit::DrawnFile>()),
      repose(std::make_unique<ReposeState>()), workshop(std::make_unique<WorkshopState>()) {}
DocumentState::DocumentState(DocumentState&&) noexcept = default;
DocumentState& DocumentState::operator=(DocumentState&&) noexcept = default;
DocumentState::~DocumentState() = default;

::whiteout::models::wem::ProfileId DocumentState::ShownProfile() const {
    return edit ? edit->Profile() : interchangeProfile;
}

} // namespace whiteout::flakes

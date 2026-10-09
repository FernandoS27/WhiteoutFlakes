#include "documents/document.h"

#include "documents/repose_state.h"
#include "documents/workshop_state.h"
#include "edit/edit_session.h"

#include <whiteout/models/wem/converters.h>

namespace whiteout::flakes {

DocumentState::DocumentState()
    : repose(std::make_unique<ReposeState>()), workshop(std::make_unique<WorkshopState>()) {}
DocumentState::DocumentState(DocumentState&&) noexcept = default;
DocumentState& DocumentState::operator=(DocumentState&&) noexcept = default;
DocumentState::~DocumentState() = default;

} // namespace whiteout::flakes

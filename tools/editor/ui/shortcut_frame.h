#pragma once

// What the sections of `ViewerUI::HandleShortcuts` read, as it stands past the
// guard: there is a session, and no text field, drag or Alt holds the keys.

#include "documents/document.h"

struct ImGuiIO;

namespace whiteout::flakes {

namespace edit {
class EditSession;
}

struct ShortcutFrame {
    /// Null for Preview's, over a model that is not being edited.
    edit::EditSession* session;
    const DocumentState& state;
    const ImGuiIO& io;
    /// A popup is up.
    bool asking;
    /// The tab is in Edit mode.
    bool editing;

    /// Editing, in workspace @p w.
    bool In(Workspace w) const {
        return editing && state.workspace == w;
    }
};

} // namespace whiteout::flakes

#pragma once

// ============================================================================
// Preferences ▸ Hotkeys: every command in the hotkeys registry (ui/hotkeys.h)
// under its heading, with the keys that run it, where it is live, and what
// else a key already runs there. A binding is changed by clicking it and
// pressing the new key; each change is written to the settings ini at once.
// ============================================================================

#include "ui/hotkeys.h"

#include <string>
#include <utility>

namespace whiteout::flakes {

class HotkeysWindow {
public:
    /// @p filter prefills the search, for `--ui-shot`.
    void Open(std::string filter = {}) {
        open_ = true;
        filter_ = std::move(filter);
    }
    void Build();

private:
    void BuildRow(const hotkeys::Command& command);
    /// Reads the key the pressed binding button is waiting for; true once it
    /// has one.
    bool Listen();
    void StopListening();

    bool open_ = false;
    /// The command a binding button is waiting on, and which of its bindings
    /// the key replaces (one past the last adds one).
    hotkeys::Hotkey listening_ = hotkeys::Hotkey::Count;
    usize slot_ = 0;
    std::string filter_;
};

} // namespace whiteout::flakes

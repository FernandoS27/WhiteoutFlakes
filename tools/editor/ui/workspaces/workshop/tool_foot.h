#pragma once

// ============================================================================
// The foot of a Workshop tool's panel, which stays in view while the panel
// scrolls: what the tool last said, and its main button under it, as wide as
// the panel (EDIT_MODE_REFINEMENT_PLAN.md §4.4). A tool fills a `ToolFoot` as
// it builds its panel; the Workshop's panel draws it.
// ============================================================================

#include "icon.h"
#include "whiteout/flakes/types.h"

#include <functional>

namespace whiteout::flakes {

namespace edit {
class EditSession;
class ToolMessage;
} // namespace edit

struct ToolFoot {
    struct Button {
        /// Catalog keys; no label, no button.
        const char* label = nullptr;
        ui::Icon icon = ui::Icon::None;
        const char* tip = nullptr;
        /// Why it cannot be pressed, or null: its tooltip then, and for the
        /// main button the line above it.
        const char* refusal = nullptr;
        /// The rows say why already: only the tooltip repeats it.
        bool refusalSaid = false;
        std::function<void()> press;
    };
    /// What the tool said last, or null for a tool that says nothing.
    edit::ToolMessage* message = nullptr;
    /// What the button is about, above everything: a run's progress, a result.
    std::function<void()> rows;
    /// The accent button, which Enter presses too.
    Button main;
    /// Another beside it, plain.
    Button other;
    /// Drawn last, under the same ids as the buttons: a question one opens.
    std::function<void()> popups;
};

class ToolFootBar {
public:
    /// Enter: the main button is pressed as the foot is next drawn, unless the
    /// tool has none or says why not.
    void PressMain() {
        pressed_ = true;
    }
    /// How tall the foot last stood, 0 for none: what the panel above it leaves.
    f32 Height() const {
        return height_;
    }
    void Build(const ToolFoot& foot, const edit::EditSession& session);

private:
    bool pressed_ = false;
    f32 height_ = 0.0f;
};

} // namespace whiteout::flakes

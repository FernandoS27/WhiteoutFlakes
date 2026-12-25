#pragma once

// How a view draws an answer that is worked out beside the frame
// (`edit::Shown`): dim once it has been outdated for a moment, so a number that
// is quick to come does not blink, and a word where there is none yet.

#include "localization.h"

#include <imgui.h>

namespace whiteout::flakes::ui {

/// What is drawn while this stands is dim when @p late. For the number alone:
/// a dim button would read as one that cannot be pressed.
class StaleDim {
public:
    explicit StaleDim(bool late) {
        const f32 alpha = ImGui::GetStyle().Alpha;
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, late ? alpha * 0.5f : alpha);
    }
    ~StaleDim() {
        ImGui::PopStyleVar();
    }
    StaleDim(const StaleDim&) = delete;
    StaleDim& operator=(const StaleDim&) = delete;
};

/// In the place of a number there has never been: blank at first, then a word.
inline const char* Awaited(bool late) {
    return late ? i18n::tr("app.counting") : " ";
}

} // namespace whiteout::flakes::ui

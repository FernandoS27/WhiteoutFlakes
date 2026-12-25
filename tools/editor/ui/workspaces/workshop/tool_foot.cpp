#include "ui/workspaces/workshop/tool_foot.h"

#include "edit/edit_session.h"
#include "edit/tool_message.h"
#include "imgui_ribbon.h"
#include "ui/form_kit.h"
#include "ui/hotkeys.h"
#include "ui/widgets.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>

namespace whiteout::flakes {

namespace {

using form_kit::NoteText;
using form_kit::T;

/// The message in its own ink: what was done, what was refused, or a note.
void Said(const edit::ToolMessage& message) {
    using Kind = edit::ToolMessage::Kind;
    if (message.kind() == Kind::Note) {
        NoteText(message.text().c_str());
        return;
    }
    ui::Warn(message.kind() == Kind::Done ? ui::kDoneGreen : ui::kWarnAmber, message.text().c_str());
}

/// @p button's icon and words over the item just drawn, together in its middle.
void Face(const ToolFoot::Button& button, bool accent) {
    const char* words = T(button.label);
    const ImVec2 lo = ImGui::GetItemRectMin();
    const ImVec2 hi = ImGui::GetItemRectMax();
    const f32 glyph = ImGui::GetFrameHeight();
    const f32 left = std::max(lo.x, std::floor((lo.x + hi.x - glyph - ImGui::CalcTextSize(words).x) * 0.5f));
    const ui::IconPaint paint = ui::SoftButtonPaint(accent);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(lo, hi, true);
    ui::DrawIcon(dl, button.icon, ImVec2(left + glyph * 0.5f, (lo.y + hi.y) * 0.5f), ui::IconSmall(), paint);
    dl->AddText(ImVec2(left + glyph, lo.y + ImGui::GetStyle().FramePadding.y), paint.ink, words);
    dl->PopClipRect();
}

/// True when @p button was pressed. @p accent marks the main one.
bool Press(const ToolFoot::Button& button, f32 width, bool accent) {
    const bool refused = button.refusal != nullptr;
    ImGui::BeginDisabled(refused);
    if (accent)
        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
    const bool pressed = ImGui::Button((std::string("###") + button.label).c_str(), ImVec2(width, 0.0f));
    if (accent)
        ImGui::PopStyleColor();
    Face(button, accent);
    ImGui::EndDisabled();
    const char* words = refused ? button.refusal : button.tip;
    if (words != nullptr && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ui::Tooltip((accent ? hotkeys::WithKeys(T(words), hotkeys::Hotkey::Apply) : std::string(T(words))).c_str());
    return pressed;
}

} // namespace

void ToolFootBar::Build(const ToolFoot& foot, const edit::EditSession& session) {
    const bool entered = std::exchange(pressed_, false);
    if (foot.message != nullptr)
        foot.message->Follow(session.Serial(), session.Revision());
    const bool says = foot.message != nullptr && !foot.message->empty();
    if (!says && !foot.rows && foot.main.label == nullptr && foot.other.label == nullptr) {
        height_ = 0.0f;
        return;
    }
    const f32 top = ImGui::GetCursorPosY();
    ImGui::Separator();
    if (foot.rows)
        foot.rows();
    // What it said is about the press just made; why it cannot be pressed
    // again waits for that to go.
    if (says)
        Said(*foot.message);
    else if (foot.main.label != nullptr && foot.main.refusal != nullptr && !foot.main.refusalSaid)
        NoteText(T(foot.main.refusal));

    const ImGuiStyle& style = ImGui::GetStyle();
    const f32 other = foot.other.label != nullptr ? ui::IconButtonWidth(T(foot.other.label)) : 0.0f;
    if (foot.main.label != nullptr) {
        const f32 width = ImGui::GetContentRegionAvail().x - (other > 0.0f ? other + style.ItemSpacing.x : 0.0f);
        const bool pressed = Press(foot.main, width, true);
        if ((pressed || (entered && foot.main.refusal == nullptr)) && foot.main.press)
            foot.main.press();
        if (other > 0.0f)
            ImGui::SameLine();
    }
    if (foot.other.label != nullptr && Press(foot.other, other, false) && foot.other.press)
        foot.other.press();
    if (foot.popups)
        foot.popups();
    height_ = ImGui::GetCursorPosY() - top - style.ItemSpacing.y;
}

} // namespace whiteout::flakes

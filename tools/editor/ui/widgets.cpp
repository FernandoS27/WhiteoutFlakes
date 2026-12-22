#include "ui/hotkeys.h"
#include "ui/text_layout.h"
#include "ui/widgets.h"

#include "imgui_palette.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "ui/ui_metrics.h"

#include <imgui_stdlib.h>
#include <nfd.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <vector>

namespace whiteout::flakes::ui {

bool KeyCombo(const char* label, i32& index, std::span<const char* const> keys) {
    std::vector<const char*> items;
    items.reserve(keys.size());
    for (const char* key : keys)
        items.push_back(i18n::tr(key));
    return ImGui::Combo(label, &index, items.data(), static_cast<i32>(items.size()));
}

bool ColorEditRgb8(const char* label, tools::Rgb8& color, ImGuiColorEditFlags flags, bool round) {
    std::array<f32, 3> rgb = tools::ToUnitRgb(color);
    if (!ImGui::ColorEdit3(label, rgb.data(), flags))
        return false;
    color = round ? tools::FromUnitRgbRounded(rgb.data()) : tools::FromUnitRgbTruncated(rgb.data());
    return true;
}

bool PathRow(const PathRowSpec& spec, std::string& path, const std::string& resetTo) {
    bool commit = false;
    ImGui::SetNextItemWidth(-spec.reserve);
    ImGui::InputText(spec.inputId, &path);
    if (ImGui::IsItemDeactivatedAfterEdit())
        commit = true;
    ImGui::SameLine();
    if (ImGui::Button(i18n::tr(spec.browseKey))) {
        NFD::UniquePathU8 outPath;
        nfdresult_t picked = NFD_CANCEL;
        if (spec.filterSpec) {
            nfdu8filteritem_t filter[1] = {{spec.filterName, spec.filterSpec}};
            picked = NFD::OpenDialog(outPath, filter, 1);
        } else {
            picked = NFD::PickFolder(outPath);
        }
        if (picked == NFD_OKAY) {
            path = outPath.get();
            commit = true;
        }
    }
    ImGui::SameLine();
    if (ImGui::Button(i18n::tr(spec.resetKey))) {
        path = resetTo;
        commit = true;
    }
    ImGui::SameLine();
    ImGui::TextUnformatted(spec.label);
    return commit;
}

bool IconButton(const char* id, Icon icon, const char* label, f32 width, bool active, bool* cut) {
    static constexpr const char* kEllipsis = "\xE2\x80\xA6";
    const ImVec2 pad = ImGui::GetStyle().FramePadding;
    // The box a ribbon's glyph button draws in, its air the room round the ink.
    const f32 glyph = ImGui::GetFrameHeight();
    const f32 before = glyph + pad.x * 0.5f; // the label's left edge
    const f32 wide = ImGui::CalcTextSize(label).x;
    if (active)
        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
    ImGui::PushID(id);
    const bool pressed = ImGui::Button("##icon_button", ImVec2(width > 0.0f ? width : before + wide + pad.x, 0.0f));
    ImGui::PopID();
    if (active)
        ImGui::PopStyleColor();
    const ImVec2 lo = ImGui::GetItemRectMin();
    const ImVec2 hi = ImGui::GetItemRectMax();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImU32 ink = ImGui::GetColorU32(ImGuiCol_Text);
    DrawIcon(dl, icon, ImVec2(std::floor(lo.x + glyph * 0.5f), std::floor((lo.y + hi.y) * 0.5f)),
             std::floor(glyph * 0.95f), ink);
    const ImVec2 at(lo.x + before, lo.y + pad.y);
    const f32 room = hi.x - pad.x - at.x;
    const bool fits = wide <= room + 0.5f;
    if (cut)
        *cut = !fits;
    if (fits) {
        dl->AddText(at, ink, label);
        return pressed;
    }
    const f32 dots = ImGui::CalcTextSize(kEllipsis).x;
    const char* end = label + std::strlen(label);
    const char* stop = label;
    const f32 kept = ImGui::GetFont()
                         ->CalcTextSizeA(ImGui::GetFontSize(), std::max(room - dots, 0.0f), 0.0f, label, end, &stop)
                         .x;
    dl->AddText(at, ink, label, stop);
    dl->AddText(ImVec2(at.x + kept, at.y), ink, kEllipsis);
    return pressed;
}

void HelpMarker(const char* text) {
    ImGui::SameLine();
    ImGui::TextDisabled("(?)");
    if (ImGui::IsItemHovered()) {
        ImGui::BeginTooltip();
        ui::WrappedText(text, ImGui::GetFontSize() * 28.0f);
        ImGui::EndTooltip();
    }
}

void Warn(ImU32 colour, const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, ui::ChromeInk(colour));
    ui::WrappedText(text);
    ImGui::PopStyleColor();
}

void ErrorText(const char* caption, const char* detail) {
    ImGui::TextColored(ErrorInk(), "%s",
                       i18n::Formatted("app.label_value", caption, detail).c_str());
}

bool GoToButton(UiContext& ctx, const char* id, UiContext::GoToRequest::Kind kind, u32 index, bool enabled) {
    using Kind = UiContext::GoToRequest::Kind;
    ImGui::BeginDisabled(!enabled);
    const bool pressed = ImGui::ArrowButton(id, ImGuiDir_Right);
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        const char* tip = kind == Kind::Mesh       ? "goto.mesh"
                          : kind == Kind::Material ? "goto.material"
                          : kind == Kind::Texture  ? "goto.texture"
                                                   : "goto.node";
        ImGui::SetTooltip("%s", i18n::tr(tip));
    }
    if (pressed)
        ctx.GoTo(kind, index);
    return pressed;
}

f32 GoToFieldWidth() {
    return std::max(ImGui::CalcItemWidth() - ImGui::GetFrameHeight() - ImGui::GetStyle().ItemInnerSpacing.x, 1.0f);
}

void GoToThenLabel(UiContext& ctx, const char* label, UiContext::GoToRequest::Kind kind, u32 index, bool enabled) {
    const f32 inner = ImGui::GetStyle().ItemInnerSpacing.x;
    ImGui::SameLine(0.0f, inner);
    GoToButton(ctx, "##goto", kind, index, enabled);
    ImGui::SameLine(0.0f, inner);
    ImGui::TextUnformatted(label);
}

namespace {

struct LastHint {
    int frame = -1;
    std::string text;
};

LastHint& Hint() {
    static LastHint hint;
    return hint;
}

} // namespace

const char* PointerHintThisFrame() {
    const LastHint& hint = Hint();
    return hint.frame == ImGui::GetFrameCount() ? hint.text.c_str() : nullptr;
}

void DrawPointerHint(ImDrawList* dl, const char* rawText, ImU32 colour, const char* rawSecond) {
    if (!dl || !rawText || !ImGui::IsMousePosValid())
        return;
    // A hint that names a command's key names it as it is bound now.
    const std::string expanded = hotkeys::Expand(rawText);
    Hint() = {ImGui::GetFrameCount(), expanded};
    const std::string expandedSecond = rawSecond ? hotkeys::Expand(rawSecond) : std::string();
    const char* text = expanded.c_str();
    const char* second = rawSecond ? expandedSecond.c_str() : nullptr;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    // On a plate: the words sit over the model, and a textured mesh is the
    // worst background a line of text can have.
    const ImVec2 at(mouse.x + 16.0f, mouse.y + 14.0f);
    const ImVec2 first = ImGui::CalcTextSize(text);
    const ImVec2 under = second ? ImGui::CalcTextSize(second) : ImVec2(0.0f, 0.0f);
    const ImVec2 extent(std::max(first.x, under.x), first.y + under.y);
    dl->AddRectFilled(ImVec2(at.x - 4.0f, at.y - 2.0f),
                      ImVec2(at.x + extent.x + 4.0f, at.y + extent.y + 2.0f), kPointerPlate, 3.0f);
    dl->AddText(at, colour, text);
    if (second)
        dl->AddText(ImVec2(at.x, at.y + first.y), kPointerQuiet, second);
}

void DrawPointerReadout(ImDrawList* dl, const char* text) {
    if (!dl || !text || !*text || !ImGui::IsMousePosValid())
        return;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const ImVec2 size = ImGui::CalcTextSize(text);
    const ImVec2 at(mouse.x + 16.0f, mouse.y - 8.0f - size.y);
    dl->AddRectFilled(ImVec2(at.x - 4.0f, at.y - 2.0f), ImVec2(at.x + size.x + 4.0f, at.y + size.y + 2.0f),
                      kPointerPlate, 3.0f);
    dl->AddText(at, IM_COL32(255, 210, 96, 255), text);
}

} // namespace whiteout::flakes::ui

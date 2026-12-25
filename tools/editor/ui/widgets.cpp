#include "ui/hotkeys.h"
#include "ui/node_glyphs.h"
#include "ui/text_layout.h"
#include "ui/widgets.h"

#include "imgui_palette.h"
#include "imgui_ribbon.h"
#include "imgui_saved_sizes.h"
#include "localization.h"
#include "number_fields.h"
#include "ui/ui_metrics.h"

#include <imgui_internal.h>
#include <imgui_stdlib.h>
#include <nfd.hpp>
#include <whiteout/models/wem/document.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

namespace whiteout::flakes::ui {

std::string MeshLabel(const ::whiteout::models::wem::Model& model, u32 mesh) {
    if (mesh >= model.meshes.size())
        return "?";
    if (!model.meshes[mesh].name.empty())
        return model.meshes[mesh].name;
    char line[64];
    std::snprintf(line, sizeof(line), i18n::tr("uv.window.mesh.unnamed"), mesh);
    return line;
}

bool BeginModal(const char* title, const char* id, ImGuiWindowFlags flags, bool* open) {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImGuiStyle& style = ImGui::GetStyle();
    // ImGui sizes a window by its contents, and cuts a longer title short.
    const f32 cross = open ? ImGui::GetFontSize() + style.ItemInnerSpacing.x : 0.0f;
    const f32 width = ImGui::CalcTextSize(title, nullptr, true).x + style.FramePadding.x * 2.0f + cross;
    ImGui::SetNextWindowSizeConstraints(ImVec2(std::min(width, vp->WorkSize.x), 0.0f), vp->WorkSize);
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    return ImGui::BeginPopupModal((std::string(title) + id).c_str(), open, flags);
}

bool KeyCombo(const char* label, i32& index, std::span<const char* const> keys) {
    std::vector<const char*> items;
    items.reserve(keys.size());
    for (const char* key : keys)
        items.push_back(i18n::tr(key));
    return ImGui::Combo(label, &index, items.data(), static_cast<i32>(items.size()));
}

bool ColorEditRgb8(const char* label, tools::Rgb8& color, ImGuiColorEditFlags flags, bool round) {
    std::array<f32, 3> rgb = tools::ToUnitRgb(color);
    if (!ui::ColorEdit3(label, rgb.data(), flags))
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
    // The square a ribbon's glyph button is, its air the room round the ink.
    const f32 glyph = ImGui::GetFrameHeight();
    const f32 before = glyph + pad.x * 0.5f; // the label's left edge
    const f32 wide = ImGui::CalcTextSize(label).x;
    ImGui::PushID(id);
    const bool pressed =
        SoftButton("##icon_button", ImVec2(width > 0.0f ? width : IconButtonWidth(label), 0.0f), active);
    ImGui::PopID();
    const ImVec2 lo = ImGui::GetItemRectMin();
    const ImVec2 hi = ImGui::GetItemRectMax();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const IconPaint paint = SoftButtonPaint(active);
    const ImU32 ink = paint.ink;
    DrawIcon(dl, icon, ImVec2(lo.x + glyph * 0.5f, (lo.y + hi.y) * 0.5f), IconSmall(), paint);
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

f32 IconButtonWidth(const char* label) {
    return ImGui::GetFrameHeight() + ImGui::GetStyle().FramePadding.x * 1.5f + ImGui::CalcTextSize(label).x;
}

void SameLineIfRoom(f32 width) {
    const f32 right = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
    if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + width <= right)
        ImGui::SameLine();
}

void SameLineForCheckbox(const char* label) {
    SameLineIfRoom(ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize(label).x);
}

bool PickInViewButton(const char* id, bool waiting) {
    const f32 side = ImGui::GetFrameHeight();
    ImGui::PushID(id);
    const bool pressed = SoftButton("##pick", ImVec2(side, side), waiting);
    ImGui::PopID();
    const ImVec2 lo = ImGui::GetItemRectMin();
    DrawIcon(ImGui::GetWindowDrawList(), Icon::Pointer, ImVec2(lo.x + side * 0.5f, lo.y + side * 0.5f), IconSmall(),
             SoftButtonPaint(waiting));
    if (ImGui::IsItemHovered())
        Tooltip(hotkeys::Expand(i18n::tr("edit.pick.view.tip")).c_str());
    return pressed;
}

namespace {

/// A section's header, @p draw painting its icon at a centre, a side and the
/// ground it stands on; none where @p iconed is off.
template <class Draw>
bool SectionHeader(const char* key, bool iconed, bool openByDefault, const char* label, Draw&& draw) {
    const bool steered =
        (ImGui::GetCurrentContext()->NextItemData.HasFlags & ImGuiNextItemDataFlags_HasOpen) != 0;
    if (!steered)
        ImGui::SetNextItemOpen(SavedOpen(key, openByDefault),
                               LayoutJustCleared() ? ImGuiCond_Always : ImGuiCond_Once);
    // Its own words start where ImGui puts them: the icon stands on spaces.
    const f32 glyph = IconSmall();
    std::string text;
    if (iconed)
        text.append(static_cast<usize>(std::ceil((glyph + ImGui::GetStyle().ItemInnerSpacing.x * 2.0f) /
                                                 std::max(ImGui::CalcTextSize(" ").x, 1.0f))),
                    ' ');
    text += label != nullptr ? label : i18n::tr(key);
    // An id no field under it has: a section and the one field in it are often
    // named by one key.
    text += "###section:";
    text += key;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const bool open = ImGui::CollapsingHeader(text.c_str());
    if (!steered && ImGui::IsItemToggledOpen())
        SetSavedOpen(key, open, openByDefault);
    if (iconed && ImGui::IsItemVisible()) {
        const f32 x = at.x + ImGui::GetFontSize() + ImGui::GetStyle().FramePadding.x * 3.0f;
        const f32 y = (ImGui::GetItemRectMin().y + ImGui::GetItemRectMax().y) * 0.5f;
        const ImU32 ground = ImGui::GetColorU32(ImGui::IsItemActive()    ? ImGuiCol_HeaderActive
                                                : ImGui::IsItemHovered() ? ImGuiCol_HeaderHovered
                                                                         : ImGuiCol_Header);
        draw(ImVec2(x + glyph * 0.5f, y), glyph, ground);
    }
    return open;
}

} // namespace

bool Section(const char* key, Icon icon, bool openByDefault, const char* label) {
    return SectionHeader(key, icon != Icon::None, openByDefault, label, [icon](ImVec2 centre, f32 side, ImU32 ground) {
        DrawIcon(ImGui::GetWindowDrawList(), icon, centre, side,
                 IconPaint::InkOn(ground, ImGui::GetColorU32(ImGuiCol_Text)));
    });
}

bool KindSection(const char* key, ::whiteout::models::wem::NodeKind kind, bool openByDefault, const char* label) {
    return SectionHeader(key, true, openByDefault, label, [kind](ImVec2 centre, f32 side, ImU32) {
        DrawNodeIcon(ImGui::GetWindowDrawList(), kind, centre, side, ImGui::GetColorU32(ImGuiCol_Text));
    });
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

void InkDash(ImU32 ink) {
    const f32 size = ImGui::GetFontSize();
    // Level with the words of what follows: a framed control's, or a line's.
    const f32 line = std::max(ImGui::GetCurrentWindow()->DC.CurrLineSize.y, size);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const f32 middle = at.y + ImGui::GetCurrentWindow()->DC.CurrLineTextBaseOffset + size * 0.5f;
    ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(at.x, middle - size * 0.1f),
                                              ImVec2(at.x + size * 0.8f, middle + size * 0.1f), ink);
    ImGui::Dummy(ImVec2(size * 0.8f, line));
    ImGui::SameLine();
}

void RefusedUnder(const char* key) {
    if (key != nullptr)
        Warn(kWarnAmber, i18n::tr(key));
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

void PushPickedRows() {
    ImGui::PushStyleColor(ImGuiCol_Header, PickedRowColor());
}

std::string FitName(std::string_view name, f32 room) {
    static constexpr const char* kEllipsis = "\xE2\x80\xA6";
    const auto wide = [](std::string_view text) {
        return ImGui::CalcTextSize(text.data(), text.data() + text.size()).x;
    };
    if (wide(name) <= room)
        return std::string(name);
    // Where each character starts: never half a UTF-8 sequence.
    std::vector<usize> starts;
    for (usize i = 0; i < name.size(); ++i)
        if ((static_cast<u8>(name[i]) & 0xC0) != 0x80)
            starts.push_back(i);
    const auto cut = [&](usize kept) {
        const usize tail = kept / 2;
        std::string text(name.substr(0, starts[kept - tail]));
        text += kEllipsis;
        if (tail > 0)
            text += name.substr(starts[starts.size() - tail]);
        return text;
    };
    // The most characters that fit, never fewer than tell something.
    usize least = std::min<usize>(4, starts.size() - 1);
    usize most = starts.size() - 1;
    if (most == 0)
        return std::string(name);
    while (least < most) {
        const usize half = (least + most + 1) / 2;
        if (wide(cut(half)) <= room)
            least = half;
        else
            most = half - 1;
    }
    return cut(least);
}

void NameText(std::string_view name) {
    const std::string fitted = FitName(name, ImGui::GetContentRegionAvail().x);
    ImGui::TextUnformatted(fitted.c_str(), fitted.c_str() + fitted.size());
    if (fitted.size() != name.size() && ImGui::IsItemHovered())
        ImGui::SetTooltip("%.*s", static_cast<int>(name.size()), name.data());
}

bool PickRow(const char* label, bool picked, ImGuiSelectableFlags flags, const ImVec2& size) {
    const std::string_view whole(label);
    const std::string_view name = whole.substr(0, whole.find("##"));
    const f32 room = size.x > 0.0f ? size.x : ImGui::GetContentRegionAvail().x + std::min(size.x, 0.0f);
    std::string fitted = name.empty() ? std::string() : FitName(name, room);
    const bool cut = fitted.size() != name.size();
    if (cut) {
        fitted += "###";
        fitted += whole;
    }
    PushPickedRows();
    const bool pressed = ImGui::Selectable(cut ? fitted.c_str() : label, picked, flags, size);
    ImGui::PopStyleColor();
    // A tooltip of the row's own, said after this one, takes its place.
    if (cut && ImGui::IsItemHovered())
        ImGui::SetTooltip("%.*s", static_cast<int>(name.size()), name.data());
    return pressed;
}

void RowQuiet(bool picked, const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, RowQuietInk(picked));
    ImGui::TextUnformatted(text);
    ImGui::PopStyleColor();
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

#include "ui/select_glyphs.h"

#include "localization.h"

#include <imgui.h>

#include <array>

namespace whiteout::flakes::ui {

namespace {

using hotkeys::Hotkey;

struct Verb {
    const char* id;
    SelectLook look;
};

// In SelectVerb's order.
constexpr std::array<Verb, static_cast<usize>(SelectVerb::Count)> kVerbs = {{
    {"all", {Icon::SelectAll, "edit.select_all", "skin.tip.all", nullptr, Hotkey::SelectAll}},
    {"none", {Icon::SelectNone, "edit.select_none", "skin.tip.none", nullptr, Hotkey::SelectNone}},
    {"invert", {Icon::SelectInvert, "edit.select_invert", "skin.tip.invert", nullptr, Hotkey::SelectInvert}},
    {"grow", {Icon::Grow, "edit.mesh.select.grow", "skin.tip.grow", nullptr, Hotkey::SelectGrow}},
    {"shrink", {Icon::Shrink, "edit.mesh.select.shrink", "skin.tip.shrink", nullptr, Hotkey::SelectShrink}},
    {"linked", {Icon::Islands, "edit.mesh.select.linked", "edit.mesh.select.linked", nullptr, Hotkey::SelectLinked}},
    {"loop", {Icon::SelectLoop, "edit.mesh.select.loop", "edit.mesh.select.loop", nullptr, Hotkey::SelectLoop}},
    {"ring", {Icon::SelectRing, "edit.mesh.select.ring", "edit.mesh.select.ring", nullptr, Hotkey::SelectRing}},
    {"subtree",
     {Icon::Nodes, "edit.select_subtree", "edit.wheel.select_subtree", "edit.select_subtree.tip", Hotkey::Count}},
    {"bymaterial",
     {Icon::Material, "edit.mesh.select_by_material", "edit.mesh.select_by_material",
      "edit.mesh.select_by_material.tip", Hotkey::Count}},
    {"box", {Icon::RegionBox, "edit.select.box", "edit.select.box", "edit.select.box.tip", Hotkey::Count}},
    {"lasso", {Icon::RegionLasso, "edit.select.lasso", "edit.select.lasso", "edit.select.lasso.tip", Hotkey::Count}},
    {"through",
     {Icon::Through, "edit.mesh.select.through", "edit.mesh.select.through", "edit.mesh.select.through.tip",
      Hotkey::Count}},
    {"path", {Icon::ShortestPath, "edit.mesh.path", "edit.mesh.path", "edit.mesh.path.tip", Hotkey::Count}},
    {"partial", {Icon::PartialLoop, "edit.mesh.partial", "edit.mesh.partial", "edit.mesh.partial.tip", Hotkey::Count}},
    {"soft",
     {Icon::SoftSelection, "edit.mesh.section.soft", "edit.mesh.section.soft", "edit.mesh.section.soft.tip",
      Hotkey::MeshSoftSelection}},
}};

const Verb& Of(SelectVerb verb) {
    return kVerbs[static_cast<usize>(verb)];
}

} // namespace

const SelectLook& LookOf(SelectVerb verb) {
    return Of(verb).look;
}

std::string SelectTip(SelectVerb verb, const char* tipKey, const char* note, std::optional<Hotkey> keys) {
    const SelectLook& look = LookOf(verb);
    std::string text = i18n::tr(look.nameKey);
    if (const char* tip = tipKey ? tipKey : look.tipKey)
        text = text + "\n" + i18n::tr(tip);
    if (note)
        text = text + "\n" + i18n::tr(note);
    const std::string expanded = hotkeys::Expand(text.c_str());
    const Hotkey hotkey = keys.value_or(look.hotkey);
    return hotkey == Hotkey::Count ? expanded : hotkeys::WithKeys(expanded.c_str(), hotkey);
}

RibbonPress SelectGlyph(bool first, SelectVerb verb, bool enabled, bool active, bool menu) {
    return SelectGlyphWith(first, verb, SelectTip(verb), enabled, active, menu);
}

RibbonPress SelectGlyphWith(bool first, SelectVerb verb, const std::string& tip, bool enabled, bool active,
                            bool menu) {
    if (!first)
        ImGui::SameLine(0.0f, RibbonIconGap());
    const std::string id = std::string("##sel.") + Of(verb).id;
    return RibbonIconButton(id.c_str(), LookOf(verb).icon, tip.empty() ? nullptr : tip.c_str(), enabled, active,
                            menu);
}

void DragGlyphs(bool first, bool& lasso, bool* through, bool enabled) {
    if (SelectGlyph(first, SelectVerb::Box, enabled, !lasso) == RibbonPress::Main)
        lasso = false;
    if (SelectGlyph(false, SelectVerb::Lasso, enabled, lasso) == RibbonPress::Main)
        lasso = true;
    if (through && SelectGlyph(false, SelectVerb::Through, enabled, *through) == RibbonPress::Main)
        *through = !*through;
}

bool SelectButton(SelectVerb verb, const SelectButtonOptions& options) {
    const SelectLook& look = LookOf(verb);
    const ImGuiStyle& style = ImGui::GetStyle();
    // No taller than a compact button, which is one line high.
    const f32 glyph = options.compact ? ImGui::GetFontSize() - 1.0f : IconSmall();
    const std::string text =
        std::string(options.label ? options.label : i18n::tr(look.wordKey)) + "##selb." + Of(verb).id;
    // The glyph sits in the room a wider left padding leaves before the word.
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(style.FramePadding.x * 2.0f + glyph,
                                                           options.compact ? 0.0f : style.FramePadding.y));
    ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));
    ImGui::BeginDisabled(!options.enabled);
    const bool pressed = SoftButton(text.c_str(), options.size, options.active);
    ImGui::EndDisabled();
    ImGui::PopStyleVar(2);
    const ImVec2 lo = ImGui::GetItemRectMin();
    const ImVec2 hi = ImGui::GetItemRectMax();
    DrawIcon(ImGui::GetWindowDrawList(), look.icon,
             ImVec2(lo.x + style.FramePadding.x + glyph * 0.5f, (lo.y + hi.y) * 0.5f), glyph,
             SoftButtonPaint(options.active));
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        // A button in its tool's own words says only what it adds to them.
        if (options.label) {
            const std::string text = hotkeys::Expand(i18n::tr(options.tipKey ? options.tipKey : look.nameKey));
            const Hotkey hotkey = options.keys.value_or(look.hotkey);
            Tooltip((hotkey == Hotkey::Count ? text : hotkeys::WithKeys(text.c_str(), hotkey)).c_str());
        } else {
            Tooltip(SelectTip(verb, options.tipKey, nullptr, options.keys).c_str());
        }
    }
    return pressed && options.enabled;
}

} // namespace whiteout::flakes::ui

#include "ui/mixed_fields.h"

#include "localization.h"
#include "ui/widgets.h"

#include <imgui_internal.h> // MixedValue, PushMultiItemsWidths, TempInputIsActive
#include <imgui_stdlib.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <type_traits>

namespace whiteout::flakes::ui {

namespace {

template <class I>
constexpr ImGuiDataType TypeOf() {
    if constexpr (std::is_same_v<I, u8>)
        return ImGuiDataType_U8;
    else if constexpr (std::is_same_v<I, u16>)
        return ImGuiDataType_U16;
    else if constexpr (std::is_same_v<I, u32>)
        return ImGuiDataType_U32;
    else
        return ImGuiDataType_S32;
}

/// ImGui's `DragScalarN` over a widget of the caller's, ID for ID.
template <class Part>
bool Row(const char* label, i32 parts, Part&& part) {
    if (parts == 1)
        return part(0, label);
    bool changed = false;
    const f32 inner = ImGui::GetStyle().ItemInnerSpacing.x;
    ImGui::BeginGroup();
    ImGui::PushID(label);
    ImGui::PushMultiItemsWidths(parts, ImGui::CalcItemWidth());
    for (i32 i = 0; i < parts; ++i) {
        ImGui::PushID(i);
        if (i > 0)
            ImGui::SameLine(0.0f, inner);
        changed |= part(i, "");
        ImGui::PopID();
        ImGui::PopItemWidth();
    }
    ImGui::PopID();
    if (const char* end = ImGui::FindRenderedTextEnd(label); end != label) {
        ImGui::SameLine(0.0f, inner);
        ImGui::TextUnformatted(label, end);
    }
    ImGui::EndGroup();
    return changed;
}

} // namespace

bool MixedCheckbox(const char* label, bool& value, bool mixed) {
    bool on = value && !mixed;
    ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, mixed);
    const bool pressed = ImGui::Checkbox(label, &on);
    ImGui::PopItemFlag();
    if (pressed)
        value = on;
    return pressed;
}

bool MixedKeyCombo(const char* label, i32& index, std::span<const char* const> keys, bool mixed) {
    if (!mixed)
        return KeyCombo(label, index, keys);
    bool picked = false;
    if (ImGui::BeginCombo(label, kMixed)) {
        for (usize i = 0; i < keys.size(); ++i) {
            ImGui::PushID(static_cast<i32>(i));
            if (ImGui::Selectable(i18n::tr(keys[i]), false)) {
                index = static_cast<i32>(i);
                picked = true;
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    return picked;
}

bool MixedDrag(const char* label, f32* v, i32 parts, f32 speed, f32 lo, f32 hi, const char* format,
               ImGuiSliderFlags flags, u32 mixed, u32* written) {
    return Row(label, parts, [&](i32 i, const char* id) {
        const bool differs = (mixed >> i & 1u) != 0;
        // While a number is typed over the mark, no number is the one there:
        // ImGui reports a change only where the value is not what it was.
        f32 value = v[i];
        if (differs && ImGui::TempInputIsActive(ImGui::GetID(id)))
            value = std::numeric_limits<f32>::quiet_NaN();
        if (!ImGui::DragFloat(id, &value, speed, lo, hi, ShownAs(format, differs), flags) || std::isnan(value))
            return false;
        v[i] = value;
        if (written)
            *written |= 1u << i;
        return true;
    });
}

template <class I>
bool MixedDragInt(const char* label, I* v, i32 parts, f32 speed, I lo, I hi, u32 mixed, u32* written) {
    return Row(label, parts, [&](i32 i, const char* id) {
        const bool differs = (mixed >> i & 1u) != 0;
        bool changed = false;
        if (differs && ImGui::TempInputIsActive(ImGui::GetID(id))) {
            // As in `MixedDrag`, over a number that can be none.
            f64 value = std::numeric_limits<f64>::quiet_NaN();
            changed = ImGui::DragScalar(id, ImGuiDataType_Double, &value, speed, nullptr, nullptr, "%.0f") &&
                      !std::isnan(value);
            if (changed)
                v[i] = static_cast<I>(std::clamp(value, static_cast<f64>(lo), static_cast<f64>(hi)));
        } else {
            changed = ImGui::DragScalar(id, TypeOf<I>(), &v[i], speed, &lo, &hi,
                                        ShownAs(std::is_signed_v<I> ? "%d" : "%u", differs),
                                        ImGuiSliderFlags_AlwaysClamp);
        }
        if (changed && written)
            *written |= 1u << i;
        return changed;
    });
}
template bool MixedDragInt<u8>(const char*, u8*, i32, f32, u8, u8, u32, u32*);
template bool MixedDragInt<u16>(const char*, u16*, i32, f32, u16, u16, u32, u32*);
template bool MixedDragInt<u32>(const char*, u32*, i32, f32, u32, u32, u32, u32*);
template bool MixedDragInt<i32>(const char*, i32*, i32, f32, i32, i32, u32, u32*);

bool MixedSlider(const char* label, f32* v, f32 lo, f32 hi, const char* format, bool mixed) {
    f32 value = *v;
    if (mixed && ImGui::TempInputIsActive(ImGui::GetID(label)))
        value = std::numeric_limits<f32>::quiet_NaN();
    if (!ImGui::SliderFloat(label, &value, lo, hi, ShownAs(format, mixed)) || std::isnan(value))
        return false;
    *v = value;
    return true;
}

bool MixedSliderInt(const char* label, i32* v, i32 lo, i32 hi, bool mixed) {
    if (!mixed || !ImGui::TempInputIsActive(ImGui::GetID(label)))
        return ImGui::SliderInt(label, v, lo, hi, ShownAs("%d", mixed));
    f64 value = std::numeric_limits<f64>::quiet_NaN();
    const f64 least = lo, most = hi;
    if (!ImGui::SliderScalar(label, ImGuiDataType_Double, &value, &least, &most, "%.0f") || std::isnan(value))
        return false;
    *v = static_cast<i32>(std::clamp(value, least, most));
    return true;
}

template <class I>
bool MixedInput(const char* label, I& v, const char* format, ImGuiInputTextFlags flags, bool mixed) {
    if (!mixed)
        return ImGui::InputScalar(label, TypeOf<I>(), &v, nullptr, nullptr, format, flags);
    std::string typed;
    if (!ImGui::InputTextWithHint(label, kMixed, &typed, flags) || typed.empty())
        return false;
    ImGui::DataTypeApplyFromText(typed.c_str(), TypeOf<I>(), &v, format, nullptr);
    return true;
}
template bool MixedInput<u16>(const char*, u16&, const char*, ImGuiInputTextFlags, bool);
template bool MixedInput<u32>(const char*, u32&, const char*, ImGuiInputTextFlags, bool);
template bool MixedInput<i32>(const char*, i32&, const char*, ImGuiInputTextFlags, bool);

bool MixedText(const char* label, std::string& text, bool mixed) {
    if (!mixed)
        return ImGui::InputText(label, &text);
    std::string typed;
    if (!ImGui::InputTextWithHint(label, kMixed, &typed))
        return false;
    text = std::move(typed);
    return true;
}

bool MixedColor(const char* label, f32* colour, i32 parts, ImGuiColorEditFlags flags, bool mixed) {
    constexpr const char* kEdit = "##colour";
    ImGui::BeginGroup();
    ImGui::PushID(label);
    // Typed into, or picked from: what is written there has to show.
    ImGuiStorage* storage = ImGui::GetStateStorage();
    const ImGuiID heldId = ImGui::GetID("held");
    ImGui::PushID(kEdit);
    const bool picking = ImGui::IsPopupOpen("picker");
    ImGui::PopID();
    const bool marked = mixed && !picking && !storage->GetBool(heldId);
    const f32 inner = ImGui::GetStyle().ItemInnerSpacing.x;
    const f32 inputs = ImGui::CalcItemWidth() - ImGui::GetFrameHeight() - inner;
    if (marked) {
        // Its tooltip would be as unreadable as its numbers.
        flags |= ImGuiColorEditFlags_NoTooltip;
        ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32_BLACK_TRANS);
    }
    const bool changed =
        parts == 4 ? ImGui::ColorEdit4(kEdit, colour, flags) : ImGui::ColorEdit3(kEdit, colour, flags);
    if (marked)
        ImGui::PopStyleColor();
    storage->SetBool(heldId, ImGui::IsItemActive());
    if (marked) {
        const ImVec2 from = ImGui::GetItemRectMin();
        const f32 height = ImGui::GetItemRectSize().y;
        const f32 cell = (inputs - inner * static_cast<f32>(parts - 1)) / static_cast<f32>(parts);
        const ImVec2 dash = ImGui::CalcTextSize(kMixed);
        for (i32 i = 0; i < parts; ++i)
            ImGui::GetWindowDrawList()->AddText(
                ImVec2(from.x + (cell + inner) * static_cast<f32>(i) + (cell - dash.x) * 0.5f,
                       from.y + (height - dash.y) * 0.5f),
                ImGui::GetColorU32(ImGuiCol_Text), kMixed);
    }
    ImGui::SameLine(0.0f, inner);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label, ImGui::FindRenderedTextEnd(label));
    ImGui::PopID();
    ImGui::EndGroup();
    return changed;
}

} // namespace whiteout::flakes::ui

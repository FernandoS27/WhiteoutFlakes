#pragma once

// What the StarCraft II and Heroes material forms' files share:
// material_forms_sc2.cpp and material_forms_sc2_layer.cpp (material_panel.h).

#include "localization.h"
#include "ui/mixed_fields.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/native/m3_native.h>

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <span>

namespace whiteout::flakes::material_ui {

namespace native = ::whiteout::models::wem::native;

inline constexpr f32 kRadians = 3.14159265358979f / 180.0f;

/// A combo over an enum's values, named by @p keys in value order and each
/// explained by @p tips where given; the combo itself by @p tip. A value past
/// them, which a newer file may hold, shows as its number. True on a pick.
/// @p mixed: the picked materials do not share it, and any is a pick.
template <class E>
bool EnumCombo(const char* label, E& value, std::span<const char* const> keys, std::span<const char* const> tips = {},
               const char* tip = nullptr, bool mixed = false) {
    const u32 current = static_cast<u32>(value);
    char raw[16];
    std::snprintf(raw, sizeof(raw), "%u", current);
    bool picked = false;
    const char* const shown = mixed                   ? ui::kMixed
                              : current < keys.size() ? i18n::tr(keys[current])
                                                      : raw;
    const bool open = ImGui::BeginCombo(label, shown);
    if (!open && tip)
        ImGui::SetItemTooltip("%s", i18n::tr(tip));
    if (open) {
        for (u32 i = 0; i < keys.size(); ++i) {
            const bool held = i == current && !mixed;
            if (ImGui::Selectable(i18n::tr(keys[i]), held) && !held) {
                value = static_cast<E>(i);
                picked = true;
            }
            if (i < tips.size())
                ImGui::SetItemTooltip("%s", i18n::tr(tips[i]));
        }
        ImGui::EndCombo();
    }
    return picked;
}

/// BGRA bytes as the RGBA a colour edit takes, and back.
inline void ToRgba(const native::M3ColorBGRA& c, f32 out[4]) {
    out[0] = c.r / 255.0f;
    out[1] = c.g / 255.0f;
    out[2] = c.b / 255.0f;
    out[3] = c.a / 255.0f;
}
inline native::M3ColorBGRA FromRgba(const f32 rgba[4]) {
    const auto byte = [](f32 v) { return static_cast<u8>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
    native::M3ColorBGRA c;
    c.r = byte(rgba[0]);
    c.g = byte(rgba[1]);
    c.b = byte(rgba[2]);
    c.a = byte(rgba[3]);
    return c;
}

/// Whether the file binds an `AnimRef` to a stream: what "keyed" falls back
/// to for a ref no channel carries.
template <class V>
bool Keyed(const native::M3AnimRef<V>& ref) {
    return ref.flags != 0;
}

} // namespace whiteout::flakes::material_ui

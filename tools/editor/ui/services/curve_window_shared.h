#pragma once

// What the Curve Editor window's files share (curve_window.h).

#include "ui/ui_metrics.h"
#include "whiteout/flakes/types.h"

#include <imgui.h>
#include <whiteout/models/wem/geometry/attributes.h>

#include <algorithm>
#include <array>
#include <cstring>

namespace whiteout::flakes::curve_ui {

namespace wem = ::whiteout::models::wem;

inline constexpr f32 kRadToDeg = 57.2957795130823f;

inline ImU32 Colour(const ui::Rgba& c, f32 alpha = 1.0f) {
    return ImGui::ColorConvertFloat4ToU32(ImVec4(c.r, c.g, c.b, c.a * alpha));
}

/// One element of @p type as up to four floats: a rotation's quaternion, an
/// integer as its number.
inline std::array<f32, 4> Floats(wem::geom::AttrType type, const u8* bytes) {
    std::array<f32, 4> out{};
    if (type == wem::geom::AttrType::U32) {
        u32 v = 0;
        std::memcpy(&v, bytes, sizeof(v));
        out[0] = static_cast<f32>(v);
    } else {
        std::memcpy(out.data(), bytes, std::min<usize>(wem::geom::AttrTypeSize(type), sizeof(out)));
    }
    return out;
}

inline Quaternion QuatAt(const u8* bytes) {
    Quaternion q{};
    std::memcpy(&q, bytes, sizeof(q));
    return q;
}

/// The next toolbar item beside the last, @p spacing after it (the style's when
/// negative), when @p width still fits, and at the start of the next line
/// otherwise.
inline void Flow(f32 width, f32 spacing = -1.0f) {
    ImGui::SameLine(0.0f, spacing);
    if (ImGui::GetContentRegionAvail().x < width)
        ImGui::NewLine();
}

} // namespace whiteout::flakes::curve_ui

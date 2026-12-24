#include "ui/services/effect_wave_popover.h"

#include "edit/effect_gizmo_math.h"
#include "imgui_dp.h"
#include "imgui_palette.h"
#include "renderer/sc2/sc2_element.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <vector>

namespace whiteout::flakes::ui {

namespace wem = ::whiteout::models::wem;

f32 WavePeriod(const wem::Sc2Variation& wave) {
    return edit::Sc2WavePeriod(wave.type, wave.frequency.initValue);
}

void DrawWavePlot(const wem::Sc2Variation& wave, f32 phase, f32 seconds, std::span<const f32> marks) {
    const f32 width = std::max(ImGui::GetContentRegionAvail().x, f32{ui::Dp(160.0f)});
    const f32 height = ImGui::GetTextLineHeight() * 4.0f;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(width, height));
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(at, ImVec2(at.x + width, at.y + height), WellColor(), 3.0f);
    const f32 mid = at.y + height * 0.5f;
    draw->AddLine(ImVec2(at.x, mid), ImVec2(at.x + width, mid), WellInkQuiet());

    const f32 amplitude = wave.amplitude.initValue;
    const f32 frequency = wave.frequency.initValue;
    const u32 type = static_cast<u32>(wave.type);
    const f32 reach = std::max(std::abs(amplitude), 1e-6f);
    const f32 scale = (height * 0.42f) / reach;
    // On a well, which stays dark under both interfaces.
    const ImU32 ink = IM_COL32(240, 150, 70, 255);
    if (wave.type == wem::Sc2WaveCurve::Random) {
        // Each sample draws anew: what can come out, not one draw.
        draw->AddRectFilled(ImVec2(at.x, mid - reach * scale), ImVec2(at.x + width, mid + reach * scale),
                            (ink & 0x00FFFFFFu) | 0x40000000u);
    } else if (wave.type != wem::Sc2WaveCurve::None) {
        const int samples = std::max(64, static_cast<int>(width));
        std::vector<ImVec2> line;
        line.reserve(static_cast<usize>(samples) + 1);
        for (int i = 0; i <= samples; ++i) {
            const f32 t = seconds * static_cast<f32>(i) / static_cast<f32>(samples);
            const f32 v = renderer::sc2::SampleWave(type, frequency * t + phase, amplitude);
            line.push_back(ImVec2(at.x + width * static_cast<f32>(i) / static_cast<f32>(samples), mid - v * scale));
        }
        draw->AddPolyline(line.data(), static_cast<int>(line.size()), ink, ImDrawFlags_None, 1.5f);
    }
    for (const f32 t : marks) {
        if (t < 0.0f || t > seconds)
            continue;
        const f32 x = at.x + width * t / seconds;
        draw->AddLine(ImVec2(x, at.y), ImVec2(x, at.y + height), WellInk());
    }
}

} // namespace whiteout::flakes::ui

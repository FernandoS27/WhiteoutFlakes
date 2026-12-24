// The Effects panel's StarCraft II Life and flipbook (EDIT_MODE_SC2_EFFECTS_PLAN.md
// X6, D§8): one particle's life in five lanes, each the runtime's own
// interpolation, with Mid, its stop, its hold, the links and the smoothing;
// and the flipbook, which the material decides, with its grid, its walk and
// *Play as a flipbook*. Members of `EffectAids` kept apart; each gesture is
// one journal entry.

#include "imgui_ribbon.h"
#include "ui/text_layout.h"
#include "ui/workspaces/effects/effect_aids.h"
#include "ui/workspaces/effects/effect_aids_shared.h"

#include "edit/edit_session.h"
#include "edit/effect_edits.h"
#include "edit/effect_life.h"
#include "edit/material_edits.h"
#include "edit/sc2_effect_fields.h"
#include "imgui_dp.h"
#include "imgui_palette.h"
#include "localization.h"
#include "number_fields.h"
#include "renderer/model/model_source_utils.h"
#include "texture_thumbnail_cache.h"
#include "ui/form_kit.h"
#include "ui/services/curve_editor.h"
#include "ui/texture_view.h"
#include "ui/theme_ink.h"
#include "ui/track_controls.h"
#include "ui/widgets.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
namespace native = ::whiteout::models::wem::native;

using effect_ui::Id;
using effect_ui::kWarn;
using form_kit::T;

ImU32 Hot() {
    return ui::Ink(ui::Colors().active);
}

constexpr f32 kStopPixels = 6.0f;
constexpr u32 kRandomFlipbookStart = 0x10000u; // m3::ParticleFlag::RandomFlipbookStart

ImU32 Rgba(const Vector3f& rgb) {
    const auto byte = [](f32 v) { return static_cast<int>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
    return IM_COL32(byte(rgb.x), byte(rgb.y), byte(rgb.z), 255);
}

constexpr const char* kSmoothingKeys[] = {"edit.smoothing.linear", "edit.smoothing.linear_smooth",
                                          "edit.smoothing.bezier", "edit.smoothing.linear_hold",
                                          "edit.smoothing.bezier_hold"};

/// A lane's value range, its random end's included, with headroom.
template <class Value>
std::pair<f32, f32> RangeOf(const std::vector<edit::Sc2LifePoint>& life, const std::vector<edit::Sc2LifePoint>& far,
                            Value value) {
    f32 lo = 0.0f, hi = 1e-6f;
    for (const auto* points : {&life, &far})
        for (const edit::Sc2LifePoint& q : *points) {
            lo = std::min(lo, value(q));
            hi = std::max(hi, value(q));
        }
    return {lo * 1.15f, hi * 1.15f};
}

/// The cells one particle walks through, each over the part of its life it shows.
void CellStrip(const std::vector<edit::Sc2LifePoint>& life, f32 width) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImU32 ink = ui::WellInk();
    const ImU32 quiet = ui::WellInkQuiet();
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const ImVec2 b(a.x + width, a.y + ImGui::GetFrameHeight());
    ImGui::Dummy(ImVec2(width, b.y - a.y));
    dl->AddRectFilled(a, b, ui::WellColor());
    i32 last = life.empty() ? -1 : life[0].cell;
    f32 from = a.x;
    for (usize i = 1; i <= life.size(); ++i) {
        if (i < life.size() && life[i].cell == last)
            continue;
        const f32 x = i == life.size() ? b.x : a.x + life[i].age * width;
        if (x - from > 16.0f) {
            char cell[16];
            std::snprintf(cell, sizeof(cell), "%d", last + 1);
            dl->AddText(ImVec2(from + 3.0f, a.y + 2.0f), ink, cell);
        }
        if (i < life.size()) {
            dl->AddLine(ImVec2(x, a.y), ImVec2(x, b.y), quiet);
            last = life[i].cell;
        }
        from = x;
    }
}

} // namespace

void EffectAids::BuildSc2Life(edit::EditSession& session, u32 node) {
    wem::NodeTree* tree = session.Nodes();
    if (!tree || node >= tree->size())
        return;
    auto* found = std::get_if<wem::Sc2ParticleEmitterPayload>(&tree->nodes[node].payload);
    if (!found || found->isCopy())
        return;
    if (shotPane_ == 2)
        ImGui::SetScrollHereY(0.0f);
    if (!ui::Section("effects.life", ui::Icon::Curve))
        return;
    wem::Sc2ParticleEmitterPayload& p = *found;
    ImGui::PushID("sc2-life");
    // On selection, the lanes whose mid times agree with the size's start
    // linked (D§8.3); the links are the session's, never the file's.
    if (lifeLinksNode_ != node) {
        lifeLinksNode_ = node;
        for (u32 lane = 0; lane < 4; ++lane)
            lifeLinks_[lane] = std::abs(edit::Sc2LaneMid(p, lane) - p.sizeMidTime) < 1e-6f;
    }
    const edit::Sc2FlipbookStatus flipbook =
        edit::Sc2FlipbookOf(session.Document(), session.ModelIndex(), session.Profile(), p);
    constexpr u32 kSamples = 64;
    const edit::Sc2ElementKeys keys = edit::Sc2ElementKeysOf(p);
    const std::vector<edit::Sc2LifePoint> life = edit::Sc2LifeLanes(p, keys, kSamples, flipbook.Plays());
    // The random end, as a particle drawing it entirely would live.
    const bool ranges = p.sizeRandomEnable || p.colorRandomEnable || p.alphaRandomEnable || p.rotationRandomEnable;
    const std::vector<edit::Sc2LifePoint> far =
        ranges ? edit::Sc2LifeLanes(p, edit::Sc2ElementKeysOf(p, true), kSamples, false)
               : std::vector<edit::Sc2LifePoint>{};

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImU32 ink = ui::WellInk();
    const ImU32 quiet = ui::WellInkQuiet();
    ImGui::TextDisabled("%s %.2f s", T("edit.field.lifespan"), static_cast<double>(p.lifetime.initValue));
    if (keys.sizeWraps || keys.turnWraps) {
        ImGui::SameLine();
        ImGui::TextColored(ui::ChromeInk(kWarn), "%s", T("effects.life.wraps"));
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("%s", T("effects.life.wraps.tip"));
    }

    constexpr ui::Dp kLabel{70.0f};
    constexpr f32 kLane = 30.0f;
    const f32 width = std::max(ImGui::GetContentRegionAvail().x - kLabel, 60.0f);
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const auto yOf = [](f32 v, f32 lo, f32 hi, const ImVec2& a, const ImVec2& b) {
        const f32 span = hi - lo > 1e-6f ? hi - lo : 1.0f;
        return b.y - 3.0f - (v - lo) / span * (b.y - a.y - 6.0f);
    };
    const auto vOf = [](f32 y, f32 lo, f32 hi, const ImVec2& a, const ImVec2& b) {
        const f32 span = hi - lo > 1e-6f ? hi - lo : 1.0f;
        return lo + (b.y - 3.0f - y) / (b.y - a.y - 6.0f) * span;
    };
    const auto curve = [&](const ImVec2& a, const ImVec2& b, const std::vector<edit::Sc2LifePoint>& points,
                           auto&& value, f32 lo, f32 hi, ImU32 colour) {
        for (usize i = 1; i < points.size(); ++i)
            dl->AddLine(ImVec2(a.x + points[i - 1].age * width, yOf(value(points[i - 1]), lo, hi, a, b)),
                        ImVec2(a.x + points[i].age * width, yOf(value(points[i]), lo, hi, a, b)), colour, 2.0f);
    };
    const auto smoothing = [&](u32 mid) {
        wem::Sc2Smoothing& mode = edit::Sc2LaneSmoothing(p, mid);
        const int now = std::clamp(static_cast<int>(mode), 0, 4);
        ImGui::SetNextItemWidth(std::clamp(ImGui::GetContentRegionAvail().x, f32{ui::Dp(60.0f)}, f32{ui::Dp(130.0f)}));
        if (ImGui::BeginCombo("##mode", T(kSmoothingKeys[now]))) {
            for (int m = 0; m < 5; ++m)
                if (ImGui::Selectable(T(kSmoothingKeys[m]), m == now) && m != now) {
                    Touch(session, node);
                    mode = static_cast<wem::Sc2Smoothing>(m);
                    session.MarkWritten();
                }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("%s", T("effects.life.smoothing.tip"));
    };
    // One lane: its plot, its keys at birth, the mid stop and death, the mid
    // stop and its hold bars; then Mid, the link and the smoothing under it. A
    // drag is the lane's from press to release, and what it started on.
    const auto lane = [&](const char* label, u32 mid, auto&& plot, auto&& keyAt, auto&& setKey, bool withMode) {
        ImGui::PushID(label);
        ImGui::TextUnformatted(T(label));
        ImGui::SameLine(kLabel);
        const ImVec2 a = ImGui::GetCursorScreenPos();
        const ImVec2 b(a.x + width, a.y + kLane);
        ImGui::InvisibleButton("##lane", ImVec2(width, kLane));
        const bool activated = ImGui::IsItemActivated();
        const bool active = ImGui::IsItemActive();
        const bool hovered = ImGui::IsItemHovered();
        dl->AddRectFilled(a, b, ui::WellColor());
        plot(a, b);
        const bool off = edit::MidIsOff(edit::Sc2LaneMid(p, mid));
        const f32 midTime = off ? 1.0f : std::clamp(edit::Sc2LaneMid(p, mid), 0.0f, 1.0f);
        const f32 xs[3] = {a.x, a.x + midTime * width, b.x};
        const bool mine = lifeDragLane_ == static_cast<i32>(mid);
        // What the pointer is over: a key, else the mid stop, else a hold bar.
        // A keyed lane's keys are drawn hollow and stay put.
        const bool keyed = edit::Sc2LifeKeysKeyed(session.Document(), session.ModelIndex(), node, mid);
        i32 nearKey = -1;
        bool overKeyed = false;
        f32 ys[3] = {-1.0f, -1.0f, -1.0f};
        for (int k = 0; k < 3; ++k) {
            const std::optional<f32> y = keyAt(k, a, b);
            if (!y || (k == 1 && off))
                continue;
            ys[k] = *y;
            if (!hovered || std::abs(mouse.x - xs[k]) > kStopPixels || std::abs(mouse.y - *y) > kStopPixels)
                continue;
            if (keyed)
                overKeyed = true;
            else if (nearKey < 0)
                nearKey = k;
        }
        if (overKeyed)
            ImGui::SetTooltip("%s", T("effects.life.keyed.tip"));
        const bool hold = !off && edit::Sc2HoldMode(edit::Sc2LaneSmoothing(p, mid));
        const f32 holdHalf = edit::Sc2LaneHold(p, mid) * width;
        const bool nearMid = !off && hovered && nearKey < 0 && std::abs(mouse.x - xs[1]) <= kStopPixels;
        const bool nearHold = hold && hovered && nearKey < 0 && !nearMid &&
                              (std::abs(mouse.x - (xs[1] - holdHalf)) <= kStopPixels ||
                               std::abs(mouse.x - (xs[1] + holdHalf)) <= kStopPixels);
        if (hold)
            for (const f32 side : {-holdHalf, holdHalf})
                dl->AddLine(ImVec2(xs[1] + side, a.y), ImVec2(xs[1] + side, b.y),
                            (mine && lifeDrag_ == 22) || nearHold ? Hot() : quiet, 2.0f);
        if (!off)
            dl->AddTriangleFilled(ImVec2(xs[1], b.y - 7.0f), ImVec2(xs[1] - 5.0f, b.y), ImVec2(xs[1] + 5.0f, b.y),
                                  (mine && lifeDrag_ == 21) || nearMid ? Hot() : ink);
        for (int k = 0; k < 3; ++k) {
            if (ys[k] < 0.0f)
                continue;
            const ImU32 colour = (mine && lifeDrag_ == 10 + k) || nearKey == k ? Hot() : ink;
            if (keyed)
                dl->AddCircle(ImVec2(xs[k], ys[k]), 3.5f, colour, 0, 1.5f);
            else
                dl->AddCircleFilled(ImVec2(xs[k], ys[k]), 3.5f, colour);
        }
        if (nearMid || nearHold || nearKey >= 0)
            ImGui::SetMouseCursor(nearKey >= 0 ? ImGuiMouseCursor_ResizeNS : ImGuiMouseCursor_ResizeEW);
        if (activated) {
            lifeDrag_ = nearKey >= 0 ? static_cast<u8>(10 + nearKey) : nearMid ? 21 : nearHold ? 22 : 0;
            lifeDragLane_ = static_cast<i32>(mid);
        }
        if (active && mine && lifeDrag_ != 0) {
            Touch(session, node);
            const f32 t = std::clamp((mouse.x - a.x) / width, 0.0f, 1.0f);
            if (lifeDrag_ == 21) {
                // The linked lanes move with it (D§8.3).
                const f32 to = edit::MidOnTime(t);
                for (u32 l = 0; l < 4; ++l)
                    if (l == mid || (lifeLinks_[mid] && lifeLinks_[l] && !edit::MidIsOff(edit::Sc2LaneMid(p, l))))
                        edit::Sc2LaneMid(p, l) = to;
            } else if (lifeDrag_ == 22) {
                edit::Sc2LaneHold(p, mid) = std::min(std::abs(t - midTime), std::min(midTime, 1.0f - midTime));
            } else {
                setKey(lifeDrag_ - 10, a, b, mouse.y);
            }
            session.MarkWritten();
        }
        // Under the plot: its curve button under the name, then Mid, the link,
        // the smoothing.
        const f32 rowX = ImGui::GetCursorPosX();
        LifeCurves(session, node, mid, keyed);
        ImGui::SameLine();
        ImGui::SetCursorPosX(rowX + kLabel);
        bool on = !off;
        if (ImGui::Checkbox(T("edit.field.mid"), &on)) {
            Touch(session, node);
            edit::Sc2LaneMid(p, mid) = edit::ToggleMid(session, node, mid, edit::Sc2LaneMid(p, mid), on);
            session.MarkWritten();
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("%s", T("effects.life.mid.tip"));
        ImGui::SameLine();
        ImGui::BeginDisabled(off);
        bool linked = lifeLinks_[mid];
        if (ImGui::Checkbox(T("effects.life.link"), &linked))
            lifeLinks_[mid] = linked;
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", T("effects.life.link.tip"));
        if (withMode) {
            ImGui::SameLine();
            smoothing(mid);
        }
        // Bezier converts the middle key at Size's mid time, whatever this one's.
        if (mid != 0 && edit::Sc2LaneSmoothing(p, mid) == wem::Sc2Smoothing::Bezier &&
            std::abs(edit::Sc2LaneMid(p, mid) - p.sizeMidTime) > 1e-6f) {
            ImGui::SameLine();
            ImGui::TextColored(ui::ChromeInk(kWarn), "%s", T("effects.life.bezier_mid"));
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                ImGui::SetTooltip("%s", T("effects.life.bezier_mid.tip"));
        }
        ImGui::PopID();
    };
    const auto none = [](int, const ImVec2&, const ImVec2&) { return std::optional<f32>{}; };
    const auto ignore = [](int, const ImVec2&, const ImVec2&, f32) {};

    // Colour: the gradient, the random end's under it; its keys are swatches.
    lane(
        "effects.life.colour", 1,
        [&](const ImVec2& a, const ImVec2& b) {
            const bool two = !far.empty() && p.colorRandomEnable;
            const f32 h = two ? (b.y - a.y) * 0.5f : b.y - a.y;
            for (usize i = 0; i + 1 < life.size(); ++i) {
                const f32 x0 = a.x + life[i].age * width, x1 = a.x + life[i + 1].age * width + 0.5f;
                dl->AddRectFilled(ImVec2(x0, a.y), ImVec2(x1, a.y + h), Rgba(life[i].colour));
                if (two)
                    dl->AddRectFilled(ImVec2(x0, a.y + h), ImVec2(x1, b.y), Rgba(far[i].colour));
            }
        },
        none, ignore, true);
    {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + kLabel);
        const bool keyed = edit::Sc2LifeKeysKeyed(session.Document(), session.ModelIndex(), node, 1);
        ImGui::BeginDisabled(keyed);
        wem::Sc2Property<Vector4f>* stops[3] = {&p.colorStart, &p.colorMid, &p.colorEnd};
        static constexpr const char* kStops[3] = {"effects.life.start", "effects.life.middle", "effects.life.end"};
        for (int k = 0; k < 3; ++k) {
            if (k)
                ImGui::SameLine();
            ImGui::PushID(k);
            Vector4f& c = stops[k]->initValue;
            f32 rgb[3] = {c.x, c.y, c.z};
            if (ui::ColorEdit3(T(kStops[k]), rgb, ImGuiColorEditFlags_NoInputs)) {
                Touch(session, node);
                c.x = rgb[0];
                c.y = rgb[1];
                c.z = rgb[2];
                session.MarkWritten();
            }
            ImGui::PopID();
        }
        ImGui::EndDisabled();
        if (keyed && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", T("effects.life.keyed.tip"));
    }
    // Alpha: a curve over the checkers; its own mid, the colour's mode.
    lane(
        "edit.field.alpha", 2,
        [&](const ImVec2& a, const ImVec2& b) {
            ui::DrawCheckers(dl, a, b, 5.0f);
            if (!far.empty() && p.alphaRandomEnable)
                curve(a, b, far, [](const edit::Sc2LifePoint& q) { return q.alpha; }, 0.0f, 1.0f, quiet);
            curve(a, b, life, [](const edit::Sc2LifePoint& q) { return q.alpha; }, 0.0f, 1.0f, ink);
        },
        [&](int k, const ImVec2& a, const ImVec2& b) {
            return std::optional<f32>(yOf(keys.colour[static_cast<usize>(k)].w, 0.0f, 1.0f, a, b));
        },
        [&](int k, const ImVec2& a, const ImVec2& b, f32 y) {
            wem::Sc2Property<Vector4f>& stop = k == 0 ? p.colorStart : k == 1 ? p.colorMid : p.colorEnd;
            stop.initValue.w = std::clamp(vOf(y, 0.0f, 1.0f, a, b), 0.0f, 1.0f);
        },
        false);
    // Size: the full width drawn, its random end beside it.
    {
        const auto value = [](const edit::Sc2LifePoint& q) { return q.size; };
        const auto [lo, hi] = RangeOf(life, far, value);
        lane(
            "effects.life.size", 0,
            [&](const ImVec2& a, const ImVec2& b) {
                if (!far.empty() && p.sizeRandomEnable)
                    curve(a, b, far, value, lo, hi, quiet);
                curve(a, b, life, value, lo, hi, ink);
            },
            [&](int k, const ImVec2& a, const ImVec2& b) {
                return std::optional<f32>(yOf((&p.sizeAnimation.initValue.x)[k], lo, hi, a, b));
            },
            [&](int k, const ImVec2& a, const ImVec2& b, f32 y) {
                (&p.sizeAnimation.initValue.x)[k] = std::max(vOf(y, lo, hi, a, b), 0.0f);
            },
            true);
    }
    // Rotation: its keys as the element stores them (Relative chained).
    {
        const auto value = [](const edit::Sc2LifePoint& q) { return q.turn; };
        const auto [lo0, hi0] = RangeOf(life, far, value);
        const f32 lo = std::min(lo0, -0.1f), hi = std::max(hi0, 0.1f);
        lane(
            "edit.panel.rotation", 3,
            [&](const ImVec2& a, const ImVec2& b) {
                const f32 zero = yOf(0.0f, lo, hi, a, b);
                dl->AddLine(ImVec2(a.x, zero), ImVec2(b.x, zero), quiet);
                if (!far.empty() && p.rotationRandomEnable)
                    curve(a, b, far, value, lo, hi, quiet);
                curve(a, b, life, value, lo, hi, ink);
            },
            [&](int k, const ImVec2& a, const ImVec2& b) {
                return std::optional<f32>(yOf(keys.turn[static_cast<usize>(k)], lo, hi, a, b));
            },
            [&](int k, const ImVec2& a, const ImVec2& b, f32 y) {
                // The stored key moves by what the element's key moved.
                (&p.rotationAnimation.initValue.x)[k] += vOf(y, lo, hi, a, b) - keys.turn[static_cast<usize>(k)];
            },
            true);
    }
    // Cells: the walk, when the material plays it.
    ImGui::TextUnformatted(T("effects.life.cells"));
    ImGui::SameLine(kLabel);
    if (flipbook.Plays()) {
        CellStrip(life, width);
    } else {
        ImGui::TextDisabled("%s", T(flipbook.grid ? "effects.life.cells.unmapped" : "effects.life.cells.none"));
    }
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
        lifeDrag_ = 0;
    Settle(session);
    ImGui::PopID();
}

void EffectAids::LifeCurves(edit::EditSession& session, u32 node, u32 lane, bool keyed) {
    std::string tip = T("effects.keyed.curves");
    if (keyed)
        tip.append("\n").append(T("effects.life.keyed.tip"));
    if (!track_ui::CurveButton("##curves", keyed, tip.c_str()))
        return;
    const std::span<const wem::Sc2ParticleProperty> properties = edit::Sc2LifeLaneProperties(lane);
    std::vector<edit::TrackRow> rows;
    for (edit::TrackRow& row : edit::NodeTracks(session.Document(), session.ModelIndex(), node))
        if (row.target.channel == wem::Channel::EmitterProperty &&
            std::any_of(properties.begin(), properties.end(), [&](wem::Sc2ParticleProperty property) {
                return row.target.sub == wem::EmitterPropertySub(static_cast<u32>(property));
            }))
            rows.push_back(std::move(row));
    curves_.OpenTrack(rows);
}

void EffectAids::BuildSc2Flipbook(edit::EditSession& session, u32 node) {
    wem::NodeTree* tree = session.Nodes();
    if (!tree || node >= tree->size())
        return;
    auto* found = std::get_if<wem::Sc2ParticleEmitterPayload>(&tree->nodes[node].payload);
    if (!found || found->isCopy())
        return;
    wem::Sc2ParticleEmitterPayload& p = *found;
    const edit::Sc2FlipbookStatus status =
        edit::Sc2FlipbookOf(session.Document(), session.ModelIndex(), session.Profile(), p);
    // With no grid and no mapping there is nothing to say; the form's grid
    // fields start one.
    if (!status.grid && !status.mapped)
        return;
    if (shotPane_ == 1)
        ImGui::SetScrollHereY(0.0f);
    if (!ui::Section("effects.flipbook.pane", ui::Icon::Frames))
        return;
    ImGui::PushID("sc2-flipbook");
    BeginFrame();
    // The status, as the runtime decides it (`M3ParticleFlipbookUv`).
    if (status.Plays())
        ui::WrappedText(T("effects.flipbook.plays"));
    else if (!status.grid)
        ui::WrappedTextDisabled(T("effects.flipbook.no_grid"));
    else if (status.layer < 0)
        ui::WrappedTextColored(ui::ChromeInk(kWarn), T("effects.flipbook.no_layer"));
    else
        ui::WrappedTextColored(ui::ChromeInk(kWarn), T("effects.flipbook.unmapped"));
    // Play as a flipbook: the material's first filled layer mapped, one entry.
    if (status.grid && !status.mapped && status.layer >= 0) {
        if (ImGui::Button(T("effects.flipbook.play"))) {
            if (const std::optional<native::M3Material> block =
                    edit::Sc2FlipbookBlock(session.Document(), session.ModelIndex(), session.Profile(), p)) {
                edit::MaterialValueEdit e = edit::SetM3MaterialBlock(session.Document(), session.ModelIndex(),
                                                                     session.Profile(), status.material, *block);
                if (!e.empty())
                    session.Commit(std::move(e));
            }
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("%s", T("effects.flipbook.play.tip"));
    }
    if (!status.grid) {
        ImGui::PopID();
        return;
    }
    // The grid over the layer's image, cut by the authored fractions; the cells
    // walked lit, Start, Mid and End named. A drag from one cell to another
    // sets Start and End, Mid between.
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const f32 width = std::max(ImGui::GetContentRegionAvail().x, 40.0f);
    const f32 side = std::min(width, 200.0f);
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const ImVec2 lo(a.x + (width - side) * 0.5f, a.y), hi(lo.x + side, a.y + side);
    ImGui::InvisibleButton("##grid", ImVec2(width, side));
    const bool activated = ImGui::IsItemActivated();
    const bool active = ImGui::IsItemActive();
    ui::DrawCheckers(dl, lo, hi, 8.0f);
    bool missing = false;
    if (!status.texture.empty() && paneCache_) {
        const std::string key = renderer::model::NormalizeTextureKey(std::string_view(status.texture));
        const tools::TextureThumbnail& image = paneCache_->Acquire(key, frame_);
        if (image.ok)
            dl->AddImage(Id(image.texture), lo, hi);
        missing = !image.ok && !image.error.empty();
    }
    const u32 cols = p.flipbookColumns, rows = p.flipbookRows;
    const f32 cw = (p.flipbookColumnFraction > 0.0f ? p.flipbookColumnFraction : 1.0f / cols) * side;
    const f32 ch = (p.flipbookRowFraction > 0.0f ? p.flipbookRowFraction : 1.0f / rows) * side;
    const edit::Sc2FlipbookWalk walk = edit::Sc2WalkOf(p);
    const u32 first = std::min({walk.start, walk.mid, walk.end}), last = std::max({walk.start, walk.mid, walk.end});
    const auto cellAt = [&](const ImVec2& m) -> i32 {
        if (m.x < lo.x || m.y < lo.y)
            return -1;
        const u32 c = static_cast<u32>((m.x - lo.x) / cw), r = static_cast<u32>((m.y - lo.y) / ch);
        return c < cols && r < rows ? static_cast<i32>(r * cols + c) : -1;
    };
    for (u32 r = 0; r < rows; ++r)
        for (u32 c = 0; c < cols; ++c) {
            const u32 cell = r * cols + c;
            const ImVec2 c0(lo.x + static_cast<f32>(c) * cw, lo.y + static_cast<f32>(r) * ch);
            const bool walked = cell >= first && cell <= last;
            dl->AddRect(c0, ImVec2(c0.x + cw, c0.y + ch), walked ? Hot() : IM_COL32(255, 255, 255, 80), 0.0f, 0,
                        walked ? 2.0f : 1.0f);
            if (cw < 16.0f || ch < 12.0f)
                continue;
            const char* tag = cell == walk.start ? " S" : cell == walk.mid ? " M" : cell == walk.end ? " E" : "";
            char label[24];
            std::snprintf(label, sizeof(label), "%u%s", cell + 1, tag);
            dl->AddText(ImVec2(c0.x + 3.0f, c0.y + 2.0f), IM_COL32(255, 255, 255, 230), label);
        }
    if (activated)
        flipbookDragFrom_ = cellAt(ImGui::GetIO().MousePos);
    if (active && flipbookDragFrom_ >= 0)
        if (const i32 to = cellAt(ImGui::GetIO().MousePos); to >= 0) {
            edit::Sc2FlipbookWalk next;
            next.start = static_cast<u32>(flipbookDragFrom_);
            next.end = static_cast<u32>(to);
            next.mid = (next.start + next.end) / 2;
            if (next.start != walk.start || next.mid != walk.mid || next.end != walk.end) {
                Touch(session, node);
                edit::SetSc2Walk(p, next);
                session.MarkWritten();
            }
        }
    // Start, Mid and End, counted from 1 as the Art Tools show them.
    int fields[3] = {static_cast<int>(walk.start) + 1, static_cast<int>(walk.mid) + 1, static_cast<int>(walk.end) + 1};
    static constexpr const char* kFields[3] = {"effects.life.start", "effects.life.middle", "effects.life.end"};
    const int cells = static_cast<int>(std::max(cols * rows, 1u));
    for (int k = 0; k < 3; ++k) {
        if (k)
            ImGui::SameLine();
        ImGui::SetNextItemWidth(ui::Dp(56.0f));
        if (ui::DragInt(T(kFields[k]), &fields[k], 0.1f, 1, cells)) {
            Touch(session, node);
            edit::Sc2FlipbookWalk next = walk;
            (k == 0 ? next.start : k == 1 ? next.mid : next.end) =
                static_cast<u32>(std::clamp(fields[k], 1, cells) - 1);
            edit::SetSc2Walk(p, next);
            session.MarkWritten();
        }
    }
    // Missing here is missing on the model: it draws the placeholder.
    if (missing)
        ImGui::TextColored(ui::ChromeInk(kWarn), "%s", T("tex.preview.missing"));
    bool random = (p.flags & kRandomFlipbookStart) != 0;
    if (ImGui::Checkbox(T("effects.flipbook.random_start"), &random)) {
        Touch(session, node);
        p.flags = random ? p.flags | kRandomFlipbookStart : p.flags & ~kRandomFlipbookStart;
        session.MarkWritten();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("%s", T("effects.flipbook.random_start.tip"));
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
        flipbookDragFrom_ = -1;
    Settle(session);
    ImGui::PopID();
}

} // namespace whiteout::flakes

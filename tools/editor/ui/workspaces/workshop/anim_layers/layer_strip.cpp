#include "ui/workspaces/workshop/anim_layers/layer_strip.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "documents/workshop_state.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/skin_state.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "ui/form_kit.h"
#include "ui/hotkeys.h"
#include "ui/track_controls.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"
#include "ui/widgets.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
using tools::BarPart;
using tools::ClipBar;

using form_kit::T;

constexpr i32 kOutputRow = 0;
constexpr i32 kMainRow = 1;
/// The step the transport's step keys take: a frame at 30 fps.
constexpr u32 kStepMs = 33;

/// The output's bar is red and the main's violet, as the Cutscene Editor's
/// model and first layer are.
constexpr ImU32 kOutputColour = IM_COL32(190, 45, 40, 255);
constexpr ImU32 kMainColour = IM_COL32(118, 96, 200, 255);

f64 Seconds(f64 ms) {
    return ms / 1000.0;
}

/// A bar's label: the clip, what it lays when not everything, its speed when
/// rescaled, and how many cycles it plays when more than one.
std::string BarLabel(const wem::Document& document, u32 model, const edit::AnimLayer& layer, bool main) {
    std::string label = layer.name;
    const u32 clipMs = edit::ClipMs(document.clips[layer.clip]);
    if (!main && layer.tracks.kind == edit::LayerTracks::Kind::TrackSet &&
        layer.tracks.index < document.models[model].trackSets.size())
        label += "  (" + document.models[model].trackSets[layer.tracks.index].name + ")";
    char part[64];
    if (std::abs(layer.bar.scale - 1.0f) > 1e-3f) {
        std::snprintf(part, sizeof(part), "  %.0f%%", 100.0 / layer.bar.scale);
        label += part;
    }
    const f64 cycles = static_cast<f64>(edit::BarMs(layer.bar, clipMs)) / edit::CycleMs(layer.bar, clipMs);
    if (layer.bar.repeat && cycles > 1.01) {
        std::snprintf(part, sizeof(part), "  \xC3\x97%.3g", cycles);
        label += part;
    }
    return label;
}

} // namespace

ImU32 LayerColour(usize index) {
    static constexpr ImU32 kColours[] = {IM_COL32(222, 140, 50, 255),  IM_COL32(60, 150, 220, 255),
                                         IM_COL32(90, 175, 80, 255),   IM_COL32(200, 90, 170, 255),
                                         IM_COL32(200, 180, 60, 255),  IM_COL32(60, 180, 170, 255)};
    return kColours[index % std::size(kColours)];
}

LayerStrip::LayerStrip(UiContext& ctx) : ctx_(ctx) {}

edit::AnimLayer* LayerStrip::RowLayer(i32 row) {
    edit::AnimLayering& layering = ctx_.app.Edit().Workshop().layering;
    if (row == kMainRow)
        return &layering.main;
    if (row >= 2 && static_cast<usize>(row - 2) < layering.layers.size())
        return &layering.layers[static_cast<usize>(row - 2)];
    return nullptr;
}

void LayerStrip::GoToStart() {
    ctx_.app.Edit().SeekWorkshopLayers(0);
}

void LayerStrip::GoToEnd() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (session)
        ctx_.app.Edit().SeekWorkshopLayers(edit::LayeringMs(session->Document(), ctx_.app.Edit().Workshop().layering));
}

void LayerStrip::TogglePlay() {
    PlaybackController& playback = ctx_.app.Playback();
    playback.SetPaused(!playback.IsPaused());
}

void LayerStrip::Step(i32 direction) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const WorkshopState& ws = ctx_.app.Edit().Workshop();
    const i64 length = edit::LayeringMs(session->Document(), ws.layering);
    const i64 at = std::clamp<i64>(static_cast<i64>(ws.layersMs) + direction * static_cast<i64>(kStepMs), 0, length);
    ctx_.app.Playback().SetPaused(true);
    ctx_.app.Edit().SeekWorkshopLayers(static_cast<u32>(at));
}

void LayerStrip::Build() {
    ViewerApp& app = ctx_.app;
    const DocumentState& state = app.Documents().ActiveState();
    edit::EditSession* session = app.Edit().Session();
    if (state.mode != ViewerMode::Edit || state.workspace != Workspace::Workshop ||
        state.workshop->tool != WorkshopState::Tool::AnimLayers || !session) {
        // A drag the tool was left in the middle of never happened.
        bars_.drag = tools::ClipBarsState::Drag::None;
        return;
    }
    WorkshopState& ws = app.Edit().Workshop();
    edit::ResolveLayering(session->Document(), session->ModelIndex(), ws.layering);
    ws.layering.mirrorAxis = static_cast<wem::skinning::MirrorAxis>(session->SkinTools().mirrorAxis);
    const u32 length = edit::LayeringMs(session->Document(), ws.layering);

    // From the rail to the right panel, above the work area's bottom: the
    // rectangle `ViewportRect` leaves under the view.
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ui::LayerStripRows rows = ui::LayerStripHeights(app);
    const f32 height = rows.total();
    const f32 left = vp->WorkPos.x + ui::RibbonMetrics().railW;
    const f32 width = std::max(1.0f, vp->WorkSize.x - ui::RibbonMetrics().railW - ui::InspectorWidth(app));
    ImGui::SetNextWindowPos(ImVec2(left, vp->WorkPos.y + vp->WorkSize.y - height));
    ImGui::SetNextWindowSize(ImVec2(width, height));
    constexpr ImGuiWindowFlags kFlags =
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus;
    // The strip packs its rows edge to edge; a popup it opens is laid out as
    // any other is.
    popupPadding_ = ImGui::GetStyle().WindowPadding;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    if (ImGui::Begin("##layerstrip", nullptr, kFlags)) {
        rulerHeight_ = rows.ruler;
        rowHeight_ = rows.row;
        BuildControls(length);
        const ImVec2 top = ImGui::GetCursorScreenPos();
        const f32 names = std::min(f32{ui::kLayerStripNamesWidth}, width * 0.4f);
        BuildNames(*session, top, names);
        ImGui::SetCursorScreenPos(ImVec2(top.x + names, top.y));
        const f32 bottom = ImGui::GetWindowPos().y + height;
        BuildBars(*session, ImVec2(width - names, std::max(bottom - top.y, 1.0f)));
        BuildMenus(*session);
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

void LayerStrip::BuildControls(u32 length) {
    const WorkshopState& ws = ctx_.app.Edit().Workshop();
    const bool playing = !ctx_.app.Playback().IsPaused();
    const ImGuiStyle& style = ImGui::GetStyle();
    const f32 rowHeight = ui::LayerStripHeights(ctx_.app).controls;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddRectFilled(at, ImVec2(at.x + ImGui::GetWindowWidth(), at.y + rowHeight),
                                              ImGui::GetColorU32(ImGuiCol_MenuBarBg));
    ImGui::SetCursorScreenPos(ImVec2(at.x + style.ItemSpacing.x, at.y + (rowHeight - ImGui::GetFrameHeight()) * 0.5f));
    using hotkeys::Hotkey;
    const f32 gap = track_ui::ToolGap();
    if (track_ui::ToolButton("##lsstart", ui::Icon::GoStart, false, T("timeline.start"),
                             hotkeys::KeysLine(Hotkey::GoToStart).c_str()))
        GoToStart();
    ImGui::SameLine(0.0f, gap);
    if (track_ui::ToolButton("##lsback", ui::Icon::StepBack, false, T("timeline.step_back"),
                             hotkeys::KeysLine(Hotkey::StepBack).c_str()))
        Step(-1);
    ImGui::SameLine(0.0f, gap);
    if (track_ui::ToolButton("##lsplay", playing ? ui::Icon::Pause : ui::Icon::Play, playing,
                             T(playing ? "layers.pause" : "layers.play"), hotkeys::KeysLine(Hotkey::PlayPause).c_str(),
                             length > 0))
        TogglePlay();
    ImGui::SameLine(0.0f, gap);
    if (track_ui::ToolButton("##lsforward", ui::Icon::StepForward, false, T("timeline.step_forward"),
                             hotkeys::KeysLine(Hotkey::StepForward).c_str()))
        Step(1);
    ImGui::SameLine(0.0f, gap);
    if (track_ui::ToolButton("##lsend", ui::Icon::GoEnd, false, T("timeline.end"),
                             hotkeys::KeysLine(Hotkey::GoToEnd).c_str()))
        GoToEnd();
    ImGui::SameLine(0.0f, style.ItemSpacing.x * 2.0f);
    ImGui::AlignTextToFramePadding();
    ImGui::Text("%.3f / %.3f s", Seconds(ws.layersMs), Seconds(length));
    ImGui::SameLine(0.0f, style.ItemSpacing.x * 2.0f);
    if (track_ui::ToolButton("##lsframe", ui::Icon::FrameKeys, false, T("layers.strip.frame"),
                             T("layers.strip.frame.tip")))
        bars_.fitted = false;
    // How the bars are worked, said while there is room, and asked for when not.
    ImGui::SameLine(0.0f, style.ItemSpacing.x * 2.0f);
    ImGui::AlignTextToFramePadding();
    const char* hint = T("layers.strip.hint");
    if (ImGui::CalcTextSize(hint).x <= ImGui::GetContentRegionAvail().x - style.ItemSpacing.x) {
        ImGui::TextDisabled("%s", hint);
    } else {
        ImGui::TextDisabled("(?)");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", hint);
    }
    ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + rowHeight));
}

bool LayerRowMenu(edit::AnimLayering& layering, i32& selected, usize at) {
    if (!ImGui::BeginPopupContextItem("##rowmenu"))
        return false;
    // The one pointed at is the one it acts on, and what the panel shows.
    selected = static_cast<i32>(at);
    bool changed = false;
    if (ImGui::MenuItem(T("layers.duplicate"))) {
        edit::DuplicateLayer(layering, selected, at);
        changed = true;
    }
    ImGui::MenuItem(T("layers.enabled"), nullptr, &layering.layers[at].enabled);
    ImGui::Separator();
    if (ImGui::MenuItem(T("layers.earlier"), nullptr, false, at > 0))
        changed |= edit::MoveLayer(layering, selected, at, -1);
    if (ImGui::MenuItem(T("layers.later"), nullptr, false, at + 1 < layering.layers.size()))
        changed |= edit::MoveLayer(layering, selected, at, 1);
    ImGui::Separator();
    if (ImGui::MenuItem(T("layers.remove"), hotkeys::Label(hotkeys::Hotkey::Delete).c_str())) {
        edit::RemoveLayer(layering, selected, at);
        changed = true;
    }
    ImGui::EndPopup();
    return changed;
}

void LayerStrip::BuildNames(edit::EditSession& session, ImVec2 at, f32 width) {
    const wem::Document& document = session.Document();
    WorkshopState& ws = ctx_.app.Edit().Workshop();
    std::vector<edit::AnimLayer>& layers = ws.layering.layers;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const f32 bottom = ImGui::GetWindowPos().y + ImGui::GetWindowHeight();
    dl->AddRectFilled(at, ImVec2(at.x + width, bottom), ImGui::GetColorU32(ImGuiCol_FrameBg, 0.6f));
    dl->AddLine(ImVec2(at.x + width - 1.0f, at.y), ImVec2(at.x + width - 1.0f, bottom),
                ImGui::GetColorU32(ImGuiCol_Border));
    const f32 frame = ImGui::GetFrameHeight();
    const f32 pad = ImGui::GetStyle().ItemSpacing.x;
    const i32 rows = 2 + static_cast<i32>(layers.size());
    for (i32 r = 0; r < rows; ++r) {
        const f32 y = at.y + rulerHeight_ + static_cast<f32>(r) * rowHeight_;
        if (y >= bottom)
            break;
        ImGui::SetCursorScreenPos(ImVec2(at.x + pad, y + (rowHeight_ - frame) * 0.5f));
        ImGui::PushID(r);
        const auto swatch = [&](ImU32 colour) {
            const f32 side = ImGui::GetTextLineHeight() * 0.6f;
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const f32 mid = p.y + frame * 0.5f;
            dl->AddRectFilled(ImVec2(p.x, mid - side * 0.5f), ImVec2(p.x + side, mid + side * 0.5f), colour,
                              side * 0.25f);
            ImGui::Dummy(ImVec2(side, frame));
            ImGui::SameLine();
        };
        if (r == kOutputRow) {
            swatch(kOutputColour);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(ws.layersName.empty() ? T("layers.strip.output") : ws.layersName.c_str());
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", T("layers.strip.output.tip"));
        } else {
            const bool main = r == kMainRow;
            edit::AnimLayer& layer = main ? ws.layering.main : layers[static_cast<usize>(r - 2)];
            const i32 index = main ? -1 : r - 2;
            if (!main) {
                ImGui::Checkbox("##on", &layer.enabled);
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("%s", T("layers.enabled.tip"));
                ImGui::SameLine(0.0f, pad * 0.5f);
            }
            swatch(main ? kMainColour : LayerColour(static_cast<usize>(r - 2)));
            const bool known = edit::IsLayerSource(document, session.ModelIndex(), layer.clip);
            std::string label = main ? std::string(T("layers.strip.main")) + ": " + layer.name : layer.name;
            if (!known)
                ImGui::PushStyleColor(ImGuiCol_Text, ui::RowQuietInk(ws.layersSelected == index));
            const f32 w = std::max(at.x + width - pad - ImGui::GetCursorScreenPos().x, 10.0f);
            if (ui::PickRow((label + "##row").c_str(), ws.layersSelected == index, 0, ImVec2(w, frame)))
                ws.layersSelected = index;
            if (!known)
                ImGui::PopStyleColor();
            if (!main && LayerRowMenu(ws.layering, ws.layersSelected, static_cast<usize>(r - 2))) {
                ImGui::PopID();
                return;
            }
        }
        ImGui::PopID();
    }
}

void LayerStrip::BuildBars(edit::EditSession& session, ImVec2 size) {
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    WorkshopState& ws = ctx_.app.Edit().Workshop();
    const edit::AnimLayering& layering = ws.layering;
    const u32 length = edit::LayeringMs(document, layering);
    const bool haveMain = edit::IsLayerSource(document, model, layering.main.clip);

    const usize count = 2 + layering.layers.size();
    labels_.assign(count, {});
    strength_.assign(count, {});
    std::vector<ClipBar> rows(count);
    labels_[kOutputRow] = ws.layersName.empty() ? T("layers.strip.output") : ws.layersName;
    ClipBar& output = rows[kOutputRow];
    output.startMs = 0.0;
    output.endMs = length;
    output.color = kOutputColour;
    output.movable = false;
    output.startEdge = false;
    output.blends = false;
    const auto barOf = [&](usize row, const edit::AnimLayer& layer, bool main, ImU32 colour, bool selected) {
        ClipBar& bar = rows[row];
        if (!edit::IsLayerSource(document, model, layer.clip)) {
            bar.startMs = bar.endMs = layer.bar.startMs;
            bar.dimmed = true;
            return;
        }
        const u32 clipMs = edit::ClipMs(document.clips[layer.clip]);
        labels_[row] = BarLabel(document, model, layer, main);
        bar.startMs = layer.bar.startMs;
        bar.endMs = static_cast<f64>(edit::BarEndMs(layer.bar, clipMs));
        bar.cycleMs = edit::CycleMs(layer.bar, clipMs);
        bar.hold = !layer.bar.repeat;
        bar.reversed = layer.bar.reversed;
        bar.mirrored = layer.bar.mirrored;
        bar.blendInMs = layer.bar.blendInMs;
        bar.blendOutMs = layer.bar.blendOutMs;
        bar.color = colour;
        bar.selected = selected;
        bar.dimmed = !main && !layer.enabled;
        bar.blends = !main;
        bar.reorderable = !main;
        if (main)
            return;
        // How strongly it lays, sampled across the bar.
        std::vector<ImVec2>& line = strength_[row];
        constexpr u32 kSamples = 96;
        for (u32 s = 0; s <= kSamples; ++s) {
            const f64 at = bar.startMs + (bar.endMs - bar.startMs) * s / kSamples;
            line.emplace_back(static_cast<f32>(at), edit::LayerStrengthAt(document, layer, at));
        }
        bar.strength = line;
    };
    if (haveMain)
        barOf(kMainRow, layering.main, true, kMainColour, ws.layersSelected < 0);
    for (usize i = 0; i < layering.layers.size(); ++i)
        barOf(2 + i, layering.layers[i], false, LayerColour(i), ws.layersSelected == static_cast<i32>(i));
    for (usize r = 0; r < count; ++r)
        rows[r].label = labels_[r].c_str();

    tools::ClipBarsInput in;
    in.rows = rows;
    in.playheadMs = static_cast<f32>(ws.layersMs);
    in.lengthMs = length;
    in.rulerHeight = rulerHeight_;
    in.rowHeight = rowHeight_;
    in.minLabelSpacing = ui::kTimelineLabelSpacing;
    in.editable = haveMain;
    in.note = haveMain ? nullptr : T("layers.main.none");
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const tools::ClipBarsResult result = tools::ClipBars("##layerbars", in, bars_, size);
    // The harness has no pointer to open the menu under: it opens over its bar.
    if (shotMenu_ >= 0 && static_cast<usize>(shotMenu_) < rows.size())
        shotMenuAt_ = ImVec2(tools::clipbars::MsToX(bars_.view, rows[static_cast<usize>(shotMenu_)].startMs) + 20.0f,
                             origin.y + rulerHeight_ + static_cast<f32>(shotMenu_) * rowHeight_);

    if (result.seek)
        ctx_.app.Edit().SeekWorkshopLayers(static_cast<u32>(std::max(std::lround(result.seekMs), 0l)));
    const auto select = [&](i32 row) {
        if (row == kMainRow)
            ws.layersSelected = -1;
        else if (row >= 2)
            ws.layersSelected = row - 2;
    };
    if (result.clicked >= 0)
        select(result.clicked);
    if (result.doubleClicked == kOutputRow)
        ws.layering.lengthMs = 0;
    Apply(session, result);
    if (result.rightClicked >= 0) {
        select(result.rightClicked);
        menuRow_ = result.rightClicked;
        ImGui::OpenPopup("##layerbarmenu");
    } else if (result.rightClickedEmpty && haveMain) {
        menuMs_ = std::max(result.rightClickedMs, 0.0f);
        ImGui::OpenPopup("##layeremptymenu");
    }

    // What a drag does, said while it does it; what a bar is, on hover.
    if (result.moving && result.row >= kMainRow) {
        const edit::AnimLayer* layer = RowLayer(result.row);
        if (layer && edit::IsLayerSource(document, model, layer->clip)) {
            const u32 clipMs = edit::ClipMs(document.clips[layer->clip]);
            if (result.part == BarPart::BlendIn || result.part == BarPart::BlendOut)
                ImGui::SetTooltip("%s %.3f s   %s %.3f s", T("layers.bar.blend_in"), Seconds(layer->bar.blendInMs),
                                  T("layers.bar.blend_out"), Seconds(layer->bar.blendOutMs));
            else
                ImGui::SetTooltip("%s %.3f s   %s %.3f s   %s %.0f%%", T("layers.bar.start"),
                                  Seconds(layer->bar.startMs), T("layers.bar.length"),
                                  Seconds(edit::BarMs(layer->bar, clipMs)), T("layers.bar.speed"),
                                  100.0 / layer->bar.scale);
        }
    } else if (result.moving && result.row == kOutputRow) {
        ImGui::SetTooltip("%s %.3f s", T("layers.bar.length"), Seconds(edit::LayeringMs(document, ws.layering)));
    } else if (result.hoveredRow >= 0 && bars_.drag == tools::ClipBarsState::Drag::None &&
               !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) {
        if (result.hoveredRow == kOutputRow)
            ImGui::SetTooltip("%s", T("layers.strip.output.tip"));
        else if (const edit::AnimLayer* layer = RowLayer(result.hoveredRow))
            ImGui::SetTooltip("%s\n%s", layer->name.c_str(), T("layers.bar.tip"));
    }
}

void LayerStrip::Apply(edit::EditSession& session, const tools::ClipBarsResult& result) {
    if (result.row < 0 || result.part == BarPart::None)
        return;
    WorkshopState& ws = ctx_.app.Edit().Workshop();
    edit::AnimLayer* layer = RowLayer(result.row);
    if (result.began) {
        beforeLength_ = ws.layering.lengthMs;
        if (layer)
            before_ = layer->bar;
        if (result.row == kMainRow)
            ws.layersSelected = -1;
        else if (result.row >= 2)
            ws.layersSelected = result.row - 2;
    }
    if (result.cancelled) {
        ws.layering.lengthMs = beforeLength_;
        if (layer)
            layer->bar = before_;
        return;
    }
    if (!result.moving && !result.ended)
        return;
    if (result.row == kOutputRow) {
        if (result.part == BarPart::End)
            ws.layering.lengthMs = static_cast<u32>(std::max<i64>(1, std::llround(result.endMs)));
        return;
    }
    // Dropped on another layer's row: it takes that place in the stack, and
    // the ones between close up.
    if (result.ended && result.part == BarPart::Body && result.row >= 2 && result.targetRow >= 2) {
        std::vector<edit::AnimLayer>& layers = ws.layering.layers;
        const usize from = static_cast<usize>(result.row - 2);
        const usize to = static_cast<usize>(result.targetRow - 2);
        if (from < layers.size() && to < layers.size()) {
            if (edit::AnimLayer* moved = RowLayer(result.row))
                moved->bar.startMs = static_cast<i32>(std::llround(result.startMs));
            edit::AnimLayer taken = std::move(layers[from]);
            layers.erase(layers.begin() + static_cast<std::ptrdiff_t>(from));
            layers.insert(layers.begin() + static_cast<std::ptrdiff_t>(to), std::move(taken));
            ws.layersSelected = static_cast<i32>(to);
        }
        return;
    }
    const wem::Document& document = session.Document();
    if (!layer || !edit::IsLayerSource(document, session.ModelIndex(), layer->clip))
        return;
    const u32 clipMs = edit::ClipMs(document.clips[layer->clip]);
    const u32 was = edit::BarMs(before_, clipMs);
    edit::LayerBar bar = before_;
    switch (result.part) {
    case BarPart::Body:
        bar.startMs = static_cast<i32>(std::llround(result.startMs));
        break;
    case BarPart::Start: {
        // The end stays; the start moves, and with Shift the clip is
        // stretched to fill what it now spans rather than trimmed.
        const i64 end = static_cast<i64>(before_.startMs) + was;
        const u32 span = static_cast<u32>(std::max<i64>(1, end - std::llround(result.startMs)));
        if (result.rescale) {
            bar.scale = edit::ClampedScale(before_.scale * static_cast<f32>(span) / static_cast<f32>(was));
            bar.lengthMs = before_.lengthMs > 0 ? span : 0;
        } else {
            bar.lengthMs = span;
        }
        bar.startMs = static_cast<i32>(end - edit::BarMs(bar, clipMs));
        break;
    }
    case BarPart::End: {
        const u32 span = static_cast<u32>(std::max<i64>(1, std::llround(result.endMs - before_.startMs)));
        if (result.rescale) {
            bar.scale = edit::ClampedScale(before_.scale * static_cast<f32>(span) / static_cast<f32>(was));
            bar.lengthMs = before_.lengthMs > 0 ? span : 0;
        } else {
            bar.lengthMs = span;
        }
        break;
    }
    case BarPart::BlendIn:
        bar.blendInMs = static_cast<u32>(std::llround(result.blendInMs));
        break;
    case BarPart::BlendOut:
        bar.blendOutMs = static_cast<u32>(std::llround(result.blendOutMs));
        break;
    case BarPart::None:
        break;
    }
    layer->bar = bar;
}

void LayerStrip::BuildMenus(edit::EditSession& session) {
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    WorkshopState& ws = ctx_.app.Edit().Workshop();
    if (shotMenu_ >= 0) {
        menuRow_ = shotMenu_;
        ImGui::OpenPopup("##layerbarmenu", ImGuiPopupFlags_NoReopen);
        ImGui::SetNextWindowPos(shotMenuAt_, ImGuiCond_Always, ImVec2(0.0f, 1.0f));
    }
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, popupPadding_);
    if (ImGui::BeginPopup("##layerbarmenu")) {
        const u32 length = edit::LayeringMs(document, ws.layering);
        if (menuRow_ == kOutputRow) {
            if (ImGui::MenuItem(T("layers.bar.fit_output"), nullptr, false, ws.layering.lengthMs > 0))
                ws.layering.lengthMs = 0;
        } else if (edit::AnimLayer* layer = RowLayer(menuRow_)) {
            edit::LayerBar& bar = layer->bar;
            const u32 clipMs = layer->clip < document.clips.size() ? edit::ClipMs(document.clips[layer->clip]) : 0;
            ImGui::MenuItem(T("layers.bar.repeat"), nullptr, &bar.repeat);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", T("layers.bar.repeat.tip"));
            ImGui::MenuItem(T("layers.bar.reverse"), nullptr, &bar.reversed);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", T("layers.bar.reverse.tip"));
            ImGui::MenuItem(T("layers.bar.mirror"), nullptr, &bar.mirrored);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", T("layers.bar.mirror.tip"));
            ImGui::Separator();
            if (ImGui::MenuItem(T("layers.bar.one_cycle"), nullptr, false, bar.lengthMs > 0))
                bar.lengthMs = 0;
            const i64 fill = static_cast<i64>(length) - bar.startMs;
            if (ImGui::MenuItem(T("layers.bar.fill"), nullptr, false, fill > 0 && fill != edit::BarMs(bar, clipMs)))
                bar.lengthMs = static_cast<u32>(fill);
            if (ImGui::MenuItem(T("layers.bar.normal_speed"), nullptr, false, std::abs(bar.scale - 1.0f) > 1e-4f))
                bar.scale = 1.0f;
            if (ImGui::MenuItem(T("layers.bar.to_playhead")))
                bar.startMs = static_cast<i32>(ws.layersMs);
            if (menuRow_ >= 2) {
                ImGui::Separator();
                ImGui::MenuItem(T("layers.bar.enabled"), nullptr, &layer->enabled);
                if (ImGui::MenuItem(T("layers.remove"))) {
                    edit::RemoveLayer(ws.layering, ws.layersSelected, static_cast<usize>(menuRow_ - 2));
                    ImGui::CloseCurrentPopup();
                }
            }
        }
        ImGui::EndPopup();
    }
    if (ImGui::BeginPopup("##layeremptymenu")) {
        if (ImGui::BeginMenu(T("layers.bar.add_here"))) {
            for (const u32 c : edit::ListTimelineClips(document, model).animations) {
                char label[256];
                std::snprintf(label, sizeof(label), "%s##addclip%u", document.clips[c].name.c_str(), c);
                if (ImGui::MenuItem(label)) {
                    edit::AnimLayer layer = edit::NewLayer(document, c);
                    layer.bar.startMs = static_cast<i32>(std::lround(menuMs_));
                    ws.layering.layers.push_back(std::move(layer));
                    ws.layersSelected = static_cast<i32>(ws.layering.layers.size()) - 1;
                }
            }
            ImGui::EndMenu();
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
}

} // namespace whiteout::flakes

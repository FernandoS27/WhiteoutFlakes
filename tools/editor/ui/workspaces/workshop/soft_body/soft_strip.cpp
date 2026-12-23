#include "ui/workspaces/workshop/soft_body/soft_strip.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/workshop_state.h"
#include "edit/anim_clip_read.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/physics_edits.h"
#include "edit/soft_edits.h"
#include "imgui_palette.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "ui/form_kit.h"
#include "ui/hotkeys.h"
#include "ui/pick_lists.h"
#include "ui/track_controls.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"
#include "ui/widgets.h"

#include <imgui_internal.h> // ScrollbarEx

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
using tools::BarPart;
using tools::ClipBar;

using form_kit::T;

/// The step the transport's step keys take: a frame at 30 fps.
constexpr u32 kStepMs = 33;

/// An effect's colour, by its place in the list: the strip's and the panel's.
/// A kick's bar and chip: the view's arrow's.
constexpr ImU32 kKickColour = IM_COL32(250, 96, 96, 255);

ImU32 EffectColour(usize index) {
    static constexpr ImU32 kColours[] = {IM_COL32(60, 180, 170, 255),  IM_COL32(222, 140, 50, 255),
                                         IM_COL32(118, 96, 200, 255),  IM_COL32(90, 175, 80, 255),
                                         IM_COL32(200, 90, 170, 255), IM_COL32(60, 150, 220, 255)};
    return kColours[index % std::size(kColours)];
}

u32 LengthOf(const edit::EditSession& session, const WorkshopState::Soft& soft) {
    const wem::Document& document = session.Document();
    return edit::IsModelClip(document, session.ModelIndex(), soft.clip) ? edit::ClipMs(document.clips[soft.clip]) : 0;
}

} // namespace

SoftStrip::SoftStrip(UiContext& ctx) : ctx_(ctx) {}

void SoftStrip::ShowClip(u32 clip) {
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    soft.clip = clip;
    soft.ms = 0;
    bars_.fitted = false;
    if (clip == ~0u)
        soft.playing = false;
}

void SoftStrip::StepClip(i32 step) {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const auto clips = edit::SoftClips(session->Document(), session->ModelIndex());
    const auto at = std::find(clips.begin(), clips.end(), ctx_.app.Edit().Workshop().soft.clip);
    const i32 next = (at == clips.end() ? -1 : static_cast<i32>(at - clips.begin())) + step;
    if (next >= -1 && next < static_cast<i32>(clips.size()))
        ShowClip(next < 0 ? ~0u : clips[static_cast<usize>(next)]);
}

void SoftStrip::GoToStart() {
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    soft.ms = 0;
}

void SoftStrip::GoToEnd() {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    if (session)
        soft.ms = LengthOf(*session, soft);
    soft.playing = false;
}

void SoftStrip::TogglePlay() {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    if (session)
        soft.TogglePlay(LengthOf(*session, soft));
}

void SoftStrip::Step(i32 direction) {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    if (!session)
        return;
    const i64 length = LengthOf(*session, soft);
    soft.playing = false;
    soft.ms = static_cast<u32>(std::clamp<i64>(static_cast<i64>(soft.ms) + direction * static_cast<i64>(kStepMs), 0, length));
}

void SoftStrip::Build() {
    ViewerApp& app = ctx_.app;
    edit::EditSession* session = app.Edit().Session();
    if (!ui::SoftStripUp(app)) {
        // A drag the tool was left in the middle of never happened.
        bars_.drag = tools::ClipBarsState::Drag::None;
        dragEffect_ = 0;
        return;
    }
    // From the rail to the right panel, above the work area's bottom: the
    // rectangle `ViewportRect` leaves under the view.
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ui::SoftStripRows rows = ui::SoftStripHeights(app);
    const f32 height = rows.total();
    const f32 left = vp->WorkPos.x + ui::RibbonMetrics().railW;
    const f32 width = std::max(1.0f, vp->WorkSize.x - ui::RibbonMetrics().railW - ui::InspectorWidth(app));
    ImGui::SetNextWindowPos(ImVec2(left, vp->WorkPos.y + vp->WorkSize.y - height));
    ImGui::SetNextWindowSize(ImVec2(width, height));
    constexpr ImGuiWindowFlags kFlags =
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus;
    popupPadding_ = ImGui::GetStyle().WindowPadding;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    if (ImGui::Begin("##softstrip", nullptr, kFlags)) {
        rulerHeight_ = rows.ruler;
        rowHeight_ = rows.row;
        BuildControls(*session);
        const ImVec2 top = ImGui::GetCursorScreenPos();
        const f32 names = std::min(ui::kLayerStripNamesWidth, width * 0.4f);
        BuildNames(*session, top, names);
        ImGui::SetCursorScreenPos(ImVec2(top.x + names, top.y));
        const f32 bottom = ImGui::GetWindowPos().y + height;
        BuildBars(*session, ImVec2(width - names, std::max(bottom - top.y, 1.0f)));
        BuildMenu(*session);
        // A pick made on the strip is in view already: its rows stay put.
        const WorkshopState::Soft& soft = app.Edit().Workshop().soft;
        revealedEffect_ = soft.effect;
        revealedKick_ = soft.kick;
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

void SoftStrip::BuildControls(edit::EditSession& session) {
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 length = LengthOf(session, soft);
    const ImGuiStyle& style = ImGui::GetStyle();
    const f32 rowHeight = ui::SoftStripHeights(ctx_.app).controls;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddRectFilled(at, ImVec2(at.x + ImGui::GetWindowWidth(), at.y + rowHeight),
                                              ImGui::GetColorU32(ImGuiCol_MenuBarBg));
    ImGui::SetCursorScreenPos(ImVec2(at.x + style.ItemSpacing.x, at.y + (rowHeight - ImGui::GetFrameHeight()) * 0.5f));
    // Which animation the view shows: or none, the model at rest.
    const bool clipped = edit::IsModelClip(document, model, soft.clip);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 11.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, popupPadding_);
    const std::vector<u32> clips = edit::SoftClips(document, model);
    if (ui::SearchCombo combo("##softclip", clipped ? document.clips[soft.clip].name.c_str() : T("soft.strip.rest"),
                              clips.size(), ImGuiComboFlags_HeightLarge);
        combo) {
        const u32 was = clipped ? soft.clip : ~0u;
        if (combo.Row(T("soft.strip.rest"), !clipped))
            ShowClip(~0u);
        for (const u32 c : clips) {
            const char* name = document.clips[c].name.empty() ? "-" : document.clips[c].name.c_str();
            if (!combo.Shows(name))
                continue;
            ImGui::PushID(static_cast<int>(c));
            if (combo.Row(name, was == c))
                ShowClip(c);
            // The chip (§11.4): an effect acts here, and whether a bake holds it.
            if (edit::SoftActsIn(document, model, c)) {
                const bool baked = document.clips[c].physics && document.clips[c].physics->baked;
                ImGui::SameLine();
                ImGui::TextDisabled("%s", T(baked ? "soft.strip.baked" : "soft.strip.unbaked"));
            }
            ImGui::PopID();
        }
    }
    ImGui::PopStyleVar();
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("soft.strip.clip.tip"));
    // The box may have gone to rest this frame: what follows reads the clip it left.
    const bool shown = edit::IsModelClip(document, model, soft.clip);
    ImGui::SameLine(0.0f, style.ItemSpacing.x * 2.0f);
    using hotkeys::Hotkey;
    const f32 gap = track_ui::ToolGap();
    if (track_ui::ToolButton("##ssstart", ui::Icon::GoStart, false, T("timeline.start"),
                             hotkeys::KeysLine(Hotkey::GoToStart).c_str(), length > 0))
        GoToStart();
    ImGui::SameLine(0.0f, gap);
    if (track_ui::ToolButton("##ssback", ui::Icon::StepBack, false, T("timeline.step_back"),
                             hotkeys::KeysLine(Hotkey::StepBack).c_str(), length > 0))
        Step(-1);
    ImGui::SameLine(0.0f, gap);
    if (track_ui::ToolButton("##ssplay", soft.playing ? ui::Icon::Pause : ui::Icon::Play, soft.playing,
                             T(soft.playing ? "layers.pause" : "layers.play"),
                             hotkeys::KeysLine(Hotkey::PlayPause).c_str(), length > 0))
        TogglePlay();
    ImGui::SameLine(0.0f, gap);
    if (track_ui::ToolButton("##ssforward", ui::Icon::StepForward, false, T("timeline.step_forward"),
                             hotkeys::KeysLine(Hotkey::StepForward).c_str(), length > 0))
        Step(1);
    ImGui::SameLine(0.0f, gap);
    if (track_ui::ToolButton("##ssend", ui::Icon::GoEnd, false, T("timeline.end"),
                             hotkeys::KeysLine(Hotkey::GoToEnd).c_str(), length > 0))
        GoToEnd();
    ImGui::SameLine(0.0f, style.ItemSpacing.x * 2.0f);
    ImGui::AlignTextToFramePadding();
    ImGui::Text("%.3f / %.3f s", static_cast<double>(soft.ms) / 1000.0, static_cast<double>(length) / 1000.0);
    if (shown) {
        ImGui::SameLine(0.0f, style.ItemSpacing.x * 2.0f);
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", T(document.clips[soft.clip].looping ? "soft.strip.loops" : "soft.strip.once"));
        if (edit::SoftActsIn(document, model, soft.clip)) {
            const bool baked = document.clips[soft.clip].physics && document.clips[soft.clip].physics->baked;
            ImGui::SameLine(0.0f, style.ItemSpacing.x * 2.0f);
            ImGui::AlignTextToFramePadding();
            if (baked)
                ImGui::TextDisabled("%s", T("soft.strip.baked"));
            else
                ImGui::TextColored(ui::ChromeInk(ImVec4(0.95f, 0.72f, 0.35f, 1.0f)), "%s", T("soft.strip.unbaked"));
        }
    }
    ImGui::SameLine(0.0f, style.ItemSpacing.x * 2.0f);
    if (track_ui::ToolButton("##ssframe", ui::Icon::FrameKeys, false, T("layers.strip.frame"),
                             T("layers.strip.frame.tip")))
        bars_.fitted = false;
    // How the bars are worked, said while there is room, and asked for when not.
    ImGui::SameLine(0.0f, style.ItemSpacing.x * 2.0f);
    ImGui::AlignTextToFramePadding();
    const char* hint = T("soft.strip.hint");
    if (ImGui::CalcTextSize(hint).x <= ImGui::GetContentRegionAvail().x - style.ItemSpacing.x) {
        ImGui::TextDisabled("%s", hint);
    } else {
        ImGui::TextDisabled("(?)");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", hint);
    }
    ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + rowHeight));
}

void SoftStrip::BuildNames(edit::EditSession& session, ImVec2 at, f32 width) {
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::SoftBody& body = *document.models[model].physics.softBody(soft.body);
    const bool clipped = edit::IsModelClip(document, model, soft.clip);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const f32 bottom = ImGui::GetWindowPos().y + ImGui::GetWindowHeight();
    dl->AddRectFilled(at, ImVec2(at.x + width, bottom), ImGui::GetColorU32(ImGuiCol_FrameBg, 0.6f));
    dl->AddLine(ImVec2(at.x + width - 1.0f, at.y), ImVec2(at.x + width - 1.0f, bottom),
                ImGui::GetColorU32(ImGuiCol_Border));
    const f32 frame = ImGui::GetFrameHeight();
    const f32 pad = ImGui::GetStyle().ItemSpacing.x;
    // A row a kick of the body's Jiggle, under the effects': its marks are when
    // it lands.
    const std::vector<edit::SoftKick> kicks = edit::SoftKicksOf(body);
    const wem::SoftEffect* jiggle = edit::SoftJiggleOf(body);
    const i32 count = static_cast<i32>(body.effects.size() + kicks.size());
    visible_ = std::max(static_cast<i32>(std::floor((bottom - at.y - rulerHeight_) / std::max(rowHeight_, 1.0f))), 1);
    // A pick made elsewhere -- the panel's list, the view -- scrolls its row
    // into view.
    const auto reveal = [&](usize row) {
        const i32 line = static_cast<i32>(row);
        if (line < firstRow_)
            firstRow_ = line;
        else if (line >= firstRow_ + visible_)
            firstRow_ = line - visible_ + 1;
    };
    if (soft.effect != revealedEffect_) {
        revealedEffect_ = soft.effect;
        for (usize r = 0; r < body.effects.size(); ++r)
            if (body.effects[r].id == soft.effect)
                reveal(r);
    }
    if (soft.kick != revealedKick_) {
        revealedKick_ = soft.kick;
        for (usize k = 0; k < kicks.size(); ++k)
            if (kicks[k].id == soft.kick)
                reveal(body.effects.size() + k);
    }
    // The wheel here scrolls the rows; over the bars it zooms.
    if (ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(at, ImVec2(at.x + width, bottom)) &&
        ImGui::GetIO().MouseWheel != 0.0f && bars_.drag == tools::ClipBarsState::Drag::None)
        firstRow_ -= static_cast<i32>(ImGui::GetIO().MouseWheel);
    firstRow_ = std::clamp(firstRow_, 0, std::max(0, count - visible_));
    // More rows than fit: a scrollbar down the column's edge.
    f32 right = at.x + width;
    if (count > visible_) {
        const f32 bar = ImGui::GetStyle().ScrollbarSize;
        right -= bar + 1.0f;
        ImS64 scroll = firstRow_;
        ImGui::ScrollbarEx(ImRect(ImVec2(right, at.y + rulerHeight_), ImVec2(right + bar, bottom)),
                           ImGui::GetID("##softrows"), ImGuiAxis_Y, &scroll, visible_, count);
        firstRow_ = std::clamp(static_cast<i32>(scroll), 0, count - visible_);
    }
    for (usize r = 0; r < body.effects.size(); ++r) {
        const wem::SoftEffect& effect = body.effects[r];
        const i32 line = static_cast<i32>(r) - firstRow_;
        if (line < 0)
            continue;
        if (line >= visible_)
            break;
        const f32 y = at.y + rulerHeight_ + static_cast<f32>(line) * rowHeight_;
        ImGui::SetCursorScreenPos(ImVec2(at.x + pad, y + (rowHeight_ - frame) * 0.5f));
        ImGui::PushID(static_cast<int>(effect.id));
        const f32 side = ImGui::GetTextLineHeight() * 0.6f;
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const f32 mid = p.y + frame * 0.5f;
        dl->AddRectFilled(ImVec2(p.x, mid - side * 0.5f), ImVec2(p.x + side, mid + side * 0.5f), EffectColour(r),
                          side * 0.25f);
        ImGui::Dummy(ImVec2(side, frame));
        ImGui::SameLine();
        // The effect's name picks it, as its row in the panel does; where it
        // has no span in this animation, a button places it for the whole of it.
        const bool placed =
            clipped && !wem::SoftSpansOf(document, model, soft.clip, body.id, effect.id).empty();
        const char* place = T("soft.strip.place");
        const f32 button = clipped && !placed ? ImGui::CalcTextSize(place).x + ImGui::GetStyle().FramePadding.x * 2.0f + pad
                                              : 0.0f;
        const f32 w = std::max(right - pad - button - ImGui::GetCursorScreenPos().x, 10.0f);
        if (!effect.enabled)
            ImGui::PushStyleColor(ImGuiCol_Text, ui::RowQuietInk(soft.effect == effect.id));
        if (ui::PickRow((effect.name + "##row").c_str(), soft.effect == effect.id, 0, ImVec2(w, frame)))
            soft.effect = effect.id;
        if (!effect.enabled)
            ImGui::PopStyleColor();
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right) && clipped) {
            menuEffect_ = effect.id;
            ImGui::OpenPopup("##softspanmenu");
        }
        if (clipped && !placed) {
            ImGui::SameLine();
            const u32 id = effect.id;
            if (ImGui::SmallButton(place)) {
                Write(session, id, {wem::SoftSpan{0.0f, document.clips[soft.clip].duration, 0.0f, 0.0f}});
                ImGui::PopID();
                return;
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", T("soft.strip.place.tip"));
        }
        // The menu opened from a name is begun under the names' own id.
        if (menuEffect_ == effect.id && BuildMenu(session)) {
            ImGui::PopID();
            return;
        }
        ImGui::PopID();
    }
    for (usize k = 0; k < kicks.size() && jiggle != nullptr; ++k) {
        const u32 id = kicks[k].id;
        const i32 line = static_cast<i32>(body.effects.size() + k) - firstRow_;
        if (line < 0)
            continue;
        if (line >= visible_)
            break;
        const f32 y = at.y + rulerHeight_ + static_cast<f32>(line) * rowHeight_;
        ImGui::SetCursorScreenPos(ImVec2(at.x + pad, y + (rowHeight_ - frame) * 0.5f));
        ImGui::PushID(static_cast<int>(id));
        const f32 side = ImGui::GetTextLineHeight() * 0.6f;
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const f32 mid = p.y + frame * 0.5f;
        dl->AddTriangleFilled(ImVec2(p.x, mid - side * 0.5f), ImVec2(p.x + side, mid), ImVec2(p.x, mid + side * 0.5f),
                              kKickColour);
        ImGui::Dummy(ImVec2(side, frame));
        ImGui::SameLine();
        char name[64];
        std::snprintf(name, sizeof name, T("soft.kick.name"), static_cast<unsigned>(k + 1));
        const char* here = T("soft.kick.here");
        const f32 button = clipped ? ImGui::CalcTextSize(here).x + ImGui::GetStyle().FramePadding.x * 2.0f + pad : 0.0f;
        const f32 w = std::max(right - pad - button - ImGui::GetCursorScreenPos().x, 10.0f);
        if (ui::PickRow((std::string(name) + "##row").c_str(), soft.kick == id, 0, ImVec2(w, frame))) {
            soft.kick = id;
            soft.effect = jiggle->id;
        }
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right) && clipped) {
            menuEffect_ = id;
            ImGui::OpenPopup("##softspanmenu");
        }
        if (clipped) {
            ImGui::SameLine();
            if (ImGui::SmallButton(here)) {
                KickHere(session, id);
                ImGui::PopID();
                return;
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", T("soft.kick.here.tip"));
        }
        if (menuEffect_ == id && BuildMenu(session)) {
            ImGui::PopID();
            return;
        }
        ImGui::PopID();
    }
}

void SoftStrip::KickHere(edit::EditSession& session, u32 kick) {
    const WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    const u32 model = session.ModelIndex();
    if (!edit::IsModelClip(session.Document(), model, soft.clip))
        return;
    std::vector<f32> marks = edit::SoftKickMarks(session.Document(), model, soft.clip, soft.body, kick);
    marks.push_back(static_cast<f32>(soft.ms) / 1000.0f);
    session.Settle();
    session.Commit(edit::SetSoftKickMarks(session.Document(), model, soft.clip, soft.body, kick, marks));
}

void SoftStrip::BuildBars(edit::EditSession& session, ImVec2 size) {
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::SoftBody& body = *document.models[model].physics.softBody(soft.body);
    const bool clipped = edit::IsModelClip(document, model, soft.clip);
    const u32 length = LengthOf(session, soft);

    drawn_.clear();
    labels_.clear();
    std::vector<ClipBar> bars;
    // The line a row is drawn on, as the names scrolled them; -1 off the strip.
    const auto lineOf = [&](usize row) {
        const i32 line = static_cast<i32>(row) - firstRow_;
        return line >= 0 && line < visible_ ? line : -1;
    };
    for (usize r = 0; clipped && r < body.effects.size(); ++r) {
        const wem::SoftEffect& effect = body.effects[r];
        const i32 line = lineOf(r);
        if (line < 0)
            continue;
        // A drag shows its own spans until it is let go.
        const std::vector<wem::SoftSpan> spans = dragEffect_ == effect.id
                                                     ? dragSpans_
                                                     : wem::SoftSpansOf(document, model, soft.clip, body.id, effect.id);
        if (spans.empty() && effect.everywhere) {
            // On in every animation that keys nothing of it: shown, not held.
            ClipBar bar;
            bar.startMs = 0.0;
            bar.endMs = length;
            bar.color = EffectColour(r);
            bar.derived = true;
            bar.movable = bar.startEdge = bar.endEdge = bar.blends = false;
            bar.row = line;
            bar.dimmed = !effect.enabled;
            bars.push_back(bar);
            drawn_.push_back({effect.id, 0, true});
            labels_.push_back(T("soft.strip.everywhere"));
            continue;
        }
        for (usize s = 0; s < spans.size(); ++s) {
            ClipBar bar;
            bar.startMs = static_cast<f64>(spans[s].start) * 1000.0;
            bar.endMs = static_cast<f64>(spans[s].end) * 1000.0;
            bar.blendInMs = static_cast<f64>(spans[s].easeIn) * 1000.0;
            bar.blendOutMs = static_cast<f64>(spans[s].easeOut) * 1000.0;
            bar.color = EffectColour(r);
            bar.selected = soft.effect == effect.id;
            bar.dimmed = !effect.enabled;
            bar.row = line;
            bars.push_back(bar);
            drawn_.push_back({effect.id, static_cast<u32>(s), false});
            labels_.push_back(effect.name);
        }
    }
    // A kick's marks: short bars that only move. A mark is its bar's start.
    const std::vector<edit::SoftKick> kicks = clipped ? edit::SoftKicksOf(body) : std::vector<edit::SoftKick>{};
    const wem::SoftEffect* jiggle = edit::SoftJiggleOf(body);
    for (usize k = 0; k < kicks.size(); ++k) {
        const u32 id = kicks[k].id;
        const i32 line = lineOf(body.effects.size() + k);
        if (line < 0)
            continue;
        const std::vector<wem::SoftSpan> spans =
            dragEffect_ == id ? dragSpans_ : wem::SoftSpansOf(document, model, soft.clip, body.id, id);
        for (usize s = 0; s < spans.size(); ++s) {
            ClipBar bar;
            bar.startMs = static_cast<f64>(spans[s].start) * 1000.0;
            bar.endMs = static_cast<f64>(spans[s].end) * 1000.0;
            bar.color = kKickColour;
            bar.selected = soft.kick == id;
            bar.dimmed = jiggle != nullptr && !jiggle->enabled;
            bar.startEdge = bar.endEdge = bar.blends = false;
            bar.row = line;
            bars.push_back(bar);
            drawn_.push_back({id, static_cast<u32>(s), false});
            labels_.emplace_back();
        }
    }
    const usize rowCount = body.effects.size() + kicks.size();
    // What a row or a bar names: an effect, or a kick of the Jiggle.
    const auto pick = [&](u32 id) {
        if (edit::SoftIsKick(body, id)) {
            soft.kick = id;
            soft.effect = jiggle != nullptr ? jiggle->id : soft.effect;
        } else {
            soft.effect = id;
        }
    };
    const auto rowId = [&](i32 line) -> u32 {
        if (line < 0 || static_cast<usize>(line + firstRow_) >= rowCount)
            return 0;
        const usize r = static_cast<usize>(line + firstRow_);
        return r < body.effects.size() ? body.effects[r].id : kicks[r - body.effects.size()].id;
    };
    for (usize i = 0; i < bars.size(); ++i)
        bars[i].label = labels_[i].c_str();

    tools::ClipBarsInput in;
    in.rows = bars;
    in.playheadMs = static_cast<f32>(soft.ms);
    in.lengthMs = length;
    in.rulerHeight = rulerHeight_;
    in.rowHeight = rowHeight_;
    in.minLabelSpacing = ui::kTimelineLabelSpacing;
    in.editable = clipped;
    in.note = !clipped ? T("soft.strip.rest.note") : body.effects.empty() ? T("soft.strip.none") : nullptr;
    in.rowCount = std::clamp(static_cast<i32>(rowCount) - firstRow_, 1, visible_);
    in.fromZero = true;
    const tools::ClipBarsResult result = tools::ClipBars("##softbars", in, bars_, size);

    if (result.seek) {
        soft.ms = static_cast<u32>(std::clamp<long>(std::lround(result.seekMs), 0l, static_cast<long>(length)));
        soft.playing = false;
    }
    const auto drawnAt = [&](i32 index) -> const Drawn* {
        return index >= 0 && static_cast<usize>(index) < drawn_.size() ? &drawn_[static_cast<usize>(index)] : nullptr;
    };
    if (const Drawn* clicked = drawnAt(result.clicked))
        pick(clicked->effect);
    // A click on an empty stretch of a row picks what the row is of.
    if (const u32 id = rowId(result.clickedRow); id != 0)
        pick(id);
    if (const Drawn* menu = drawnAt(result.rightClicked)) {
        pick(menu->effect);
        menuEffect_ = menu->effect;
        ImGui::OpenPopup("##softspanmenu");
    } else if (const u32 id = result.rightClickedEmpty ? rowId(result.rightClickedRow) : 0; id != 0) {
        menuEffect_ = id;
        ImGui::OpenPopup("##softspanmenu");
    }

    // A drag of a bar: its spans held aside while it moves, written when it is let go.
    const Drawn* dragged = drawnAt(result.row);
    if (dragged != nullptr && !dragged->derived && result.part != BarPart::None) {
        if (result.began) {
            dragEffect_ = dragged->effect;
            dragSpans_ = wem::SoftSpansOf(document, model, soft.clip, body.id, dragged->effect);
            pick(dragged->effect);
        }
        if (result.cancelled) {
            dragEffect_ = 0;
        } else if ((result.moving || result.ended) && dragEffect_ == dragged->effect &&
                   dragged->span < dragSpans_.size()) {
            wem::SoftSpan& span = dragSpans_[dragged->span];
            const f32 seconds = static_cast<f32>(length) / 1000.0f;
            f32 start = static_cast<f32>(result.startMs / 1000.0), end = static_cast<f32>(result.endMs / 1000.0);
            // Moved whole, a span keeps its length: it stops against the
            // clip's end rather than being pressed short there, or to nothing.
            if (result.part == BarPart::Body) {
                const f32 kept = std::min(std::max(end - start, 0.0f), seconds);
                start = std::clamp(start, 0.0f, seconds - kept);
                end = start + kept;
            }
            span.start = std::clamp(start, 0.0f, seconds);
            span.end = std::clamp(end, span.start, seconds);
            span.easeIn = std::clamp(static_cast<f32>(result.blendInMs / 1000.0), 0.0f, span.end - span.start);
            span.easeOut =
                std::clamp(static_cast<f32>(result.blendOutMs / 1000.0), 0.0f, span.end - span.start - span.easeIn);
            if (result.moving)
                ImGui::SetTooltip("%.3f - %.3f s", static_cast<double>(span.start), static_cast<double>(span.end));
            if (result.ended) {
                const u32 effect = dragEffect_;
                const std::vector<wem::SoftSpan> spans = dragSpans_;
                dragEffect_ = 0;
                Write(session, effect, spans);
            }
        }
    } else if (bars_.drag == tools::ClipBarsState::Drag::None) {
        dragEffect_ = 0;
    }
}

bool SoftStrip::BuildMenu(edit::EditSession& session) {
    bool committed = false;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, popupPadding_);
    if (ImGui::BeginPopup("##softspanmenu")) {
        const WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
        const wem::Document& document = session.Document();
        const u32 model = session.ModelIndex();
        const u32 effect = menuEffect_;
        const wem::SoftBody* body = document.models[model].physics.softBody(soft.body);
        const wem::SoftEffect* record = body ? body->effect(effect) : nullptr;
        const bool clipped = edit::IsModelClip(document, model, soft.clip);
        const auto whole = [&](u32 clip) { return wem::SoftSpan{0.0f, document.clips[clip].duration, 0.0f, 0.0f}; };
        const auto placed = [&](u32 clip) {
            return !wem::SoftSpansOf(document, model, clip, soft.body, effect).empty();
        };
        // A kick's row: a mark at the playhead, or none in this animation.
        if (body != nullptr && edit::SoftIsKick(*body, effect)) {
            if (ImGui::MenuItem(T("soft.kick.here"), nullptr, false, clipped)) {
                KickHere(session, effect);
                committed = true;
            } else if (ImGui::MenuItem(T("soft.strip.clear"), nullptr, false, clipped && placed(soft.clip))) {
                Write(session, effect, {});
                committed = true;
            }
            ImGui::EndPopup();
            ImGui::PopStyleVar();
            return committed;
        }
        // One press a frame: a commit moves the document under the rest.
        bool done = record == nullptr;
        if (done)
            ImGui::CloseCurrentPopup();
        if (!done && ImGui::MenuItem(T("soft.strip.whole"), nullptr, false, clipped)) {
            done = true;
            Write(session, effect, {whole(soft.clip)});
        }
        if (!done && ImGui::MenuItem(T("soft.strip.every"))) {
            done = true;
            session.Settle();
            if (!edit::SoftReadsProgress(*record)) {
                // A level is on in every animation that keys nothing of it (§9).
                wem::SoftEffect value = *record;
                value.everywhere = true;
                session.Commit(edit::SetSoftEffect(session.Document(), model, soft.body, value));
            } else {
                // A progress runs over the whole of each, one undo step.
                session.BeginGroup(T("soft.strip.every"));
                for (const u32 clip : edit::SoftClips(document, model)) {
                    const wem::SoftSpan span = whole(clip);
                    session.Commit(
                        edit::SetSoftSpansIn(session.Document(), model, {clip}, soft.body, effect, {&span, 1}));
                }
                session.EndGroup();
            }
        }
        if (!done && ImGui::BeginMenu(T("soft.strip.choose"))) {
            // Ticked, the effect runs over the whole of that animation; the menu
            // stays open for the next.
            ImGui::PushItemFlag(ImGuiItemFlags_AutoClosePopups, false);
            for (const u32 clip : edit::SoftClips(document, model)) {
                const bool has = placed(clip);
                ImGui::PushID(static_cast<int>(clip));
                const bool pressed =
                    ImGui::MenuItem(document.clips[clip].name.empty() ? "-" : document.clips[clip].name.c_str(), nullptr, has);
                ImGui::PopID();
                if (!pressed)
                    continue;
                const wem::SoftSpan span = whole(clip);
                done = true;
                session.Settle();
                session.Commit(edit::SetSoftSpansIn(session.Document(), model, {clip}, soft.body, effect,
                                                    has ? std::span<const wem::SoftSpan>{}
                                                        : std::span<const wem::SoftSpan>{&span, 1}));
                break;
            }
            ImGui::PopItemFlag();
            ImGui::EndMenu();
        }
        if (!done && ImGui::MenuItem(T("soft.strip.clear"), nullptr, false, clipped && placed(soft.clip))) {
            done = true;
            Write(session, effect, {});
        }
        committed = done && record != nullptr;
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
    return committed;
}

void SoftStrip::Write(edit::EditSession& session, u32 effect, const std::vector<wem::SoftSpan>& spans) {
    const WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    if (!edit::IsModelClip(session.Document(), session.ModelIndex(), soft.clip))
        return;
    session.Settle();
    session.Commit(
        edit::SetSoftSpansIn(session.Document(), session.ModelIndex(), {soft.clip}, soft.body, effect, spans));
}

} // namespace whiteout::flakes

#include "ui/physics_timeline.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/node_shapes.h"
#include "edit/physics_edits.h"
#include "edit/physics_forces.h"
#include "edit/physics_list.h"
#include "edit/physics_tune.h"
#include "edit/timeline_state.h"
#include "imgui_palette.h"
#include "imgui_ribbon.h"
#include "imgui_window_chrome.h"
#include "localization.h"
#include "ui/hotkeys.h"
#include "ui/track_controls.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"

// The chooser's boxes read mixed where a clip is on for part of it:
// ImGuiItemFlags_MixedValue lives here.
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <optional>
#include <span>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
using Kind = edit::SimulateRow::Kind;
using Pick = edit::PhysicsPick;

const char* T(const char* key) {
    return i18n::tr(key);
}

// R§12.1's, as the view draws the bodies; a drop a lighter blue, since the
// rig rather than the body asked for it.
constexpr ImU32 kDynamic = IM_COL32(90, 170, 255, 255);
constexpr ImU32 kDropped = IM_COL32(150, 200, 255, 255);
constexpr ImU32 kStatic = IM_COL32(140, 140, 146, 255);
constexpr ImU32 kField = IM_COL32(90, 200, 220, 255);
constexpr ImU32 kWorld = IM_COL32(240, 190, 80, 255);
/// The cloth's ink in the view.
constexpr ImU32 kCloth = IM_COL32(200, 140, 230, 255);
/// A soft body's spans: the Soft Body tool's own strip's green.
constexpr ImU32 kSoft = IM_COL32(120, 205, 150, 255);

constexpr edit::TimeScale kScales[] = {edit::TimeScale::Milliseconds, edit::TimeScale::Fps30,
                                       edit::TimeScale::Fps50, edit::TimeScale::Fps60};

std::string ScaleName(edit::TimeScale scale, bool brief = false) {
    const u32 fps = edit::FramesPerSecond(scale);
    if (fps == 0)
        return T(brief ? "timeline.scale.ms.short" : "timeline.scale.ms");
    char text[32];
    std::snprintf(text, sizeof(text), T("timeline.scale.fps"), fps);
    return text;
}

std::string NodeName(const wem::NodeTree& tree, u32 node) {
    if (node >= tree.size())
        return "?";
    const wem::Node& self = tree.nodes[node];
    return self.name.empty() ? std::string(wem::ToString(self.kind)) : self.name;
}

/// @p ms as a time is asked for: onto the snap step when snap is on, Ctrl
/// inverting it (§5.3).
i32 Snapped(const edit::TimelineState& timeline, f64 ms) {
    const f64 step = edit::SnapStepMs(timeline);
    const bool snap = edit::SnapOn(timeline) != ImGui::GetIO().KeyCtrl;
    return static_cast<i32>(std::lround(snap && step > 0.0 ? std::round(ms / step) * step : ms));
}

/// Whether @p row reads as picked: a body by itself, its bone or its ragdoll,
/// as the verbs resolve a pick (§5.3); a rig or a field by itself. @p bodies
/// is what @p picks resolve to as bodies.
bool RowPicked(const edit::SimulateRow& row, const edit::PhysicsSelection& picks, std::span<const u32> bodies) {
    switch (row.kind) {
    case Kind::Rig:
        return picks.Contains(Pick{Pick::Kind::Rig, row.record});
    case Kind::Member:
    case Kind::Loose:
        return std::find(bodies.begin(), bodies.end(), row.record) != bodies.end();
    case Kind::Field:
        return picks.Contains(Pick{Pick::Kind::Force, row.index});
    case Kind::Cloth:
        return picks.Contains(Pick{Pick::Kind::Cloth, row.record});
    default:
        return false;
    }
}

/// A cloth's row name: its recipe's, else the section its faces draw in.
std::string ClothName(const wem::Model& model, u32 index) {
    const wem::Cloth& cloth = model.physics.cloths[index];
    if (cloth.recipe && !cloth.recipe->name.empty())
        return cloth.recipe->name;
    const wem::SectionRef at = cloth.bindings.empty() ? cloth.cage : cloth.bindings.front().section;
    if (at.mesh < model.meshes.size() && at.section < model.meshes[at.mesh].sections.size() &&
        !model.meshes[at.mesh].sections[at.section].name.empty())
        return model.meshes[at.mesh].sections[at.section].name;
    return "#" + std::to_string(index + 1);
}

/// What @p session's picks resolve to as bodies.
std::vector<u32> PickedBodies(const edit::EditSession& session) {
    return edit::Resolve(session.Document().models[session.ModelIndex()], session.PhysicsPicks(),
                         edit::PhysicsNeed::Bodies)
        .ids;
}

/// A fold's triangle: down while open.
bool FoldArrow(const char* id, bool open, f32 size) {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(size, size));
    const ImU32 ink = ImGui::GetColorU32(ImGui::IsItemHovered() ? ImGuiCol_Text : ImGuiCol_TextDisabled);
    const f32 r = size * 0.28f;
    const ImVec2 c(at.x + size * 0.5f, at.y + size * 0.5f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (open)
        dl->AddTriangleFilled(ImVec2(c.x - r, c.y - r * 0.6f), ImVec2(c.x + r, c.y - r * 0.6f), ImVec2(c.x, c.y + r * 0.8f),
                              ink);
    else
        dl->AddTriangleFilled(ImVec2(c.x - r * 0.6f, c.y - r), ImVec2(c.x - r * 0.6f, c.y + r), ImVec2(c.x + r * 0.8f, c.y),
                              ink);
    return pressed;
}

} // namespace

PhysicsTimeline::PhysicsTimeline(UiContext& ctx) : ctx_(ctx) {}

void PhysicsTimeline::Build() {
    ViewerApp& app = ctx_.app;
    EditService& editor = app.Edit();
    edit::EditSession* session = editor.Session();
    if (!session || !editor.PhysicsSimulating()) {
        // A drag the mode was left in the middle of never happened.
        if (drag_.active && session)
            EndDrag(*session, false);
        drag_ = {};
        bars_.drag = tools::ClipBarsState::Drag::None;
        resizing_ = false;
        chooser_.open = false;
        revealed_.reset();
        return;
    }
    // From the rail to the right panel, above the work area's bottom: the
    // rectangle `ViewportRect` leaves under the view (§5.1).
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ui::PhysicsStripRows rows = ui::PhysicsStripHeights(app);
    const f32 height = rows.total();
    const f32 left = vp->WorkPos.x + ui::RibbonMetrics().railW;
    const f32 width = std::max(1.0f, vp->WorkSize.x - ui::RibbonMetrics().railW - ui::InspectorWidth(app));
    ImGui::SetNextWindowPos(ImVec2(left, vp->WorkPos.y + vp->WorkSize.y - height));
    ImGui::SetNextWindowSize(ImVec2(width, height));
    constexpr ImGuiWindowFlags kFlags =
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus;
    // The strip packs its rows edge to edge; a menu it opens is laid out as
    // any other is.
    popupPadding_ = ImGui::GetStyle().WindowPadding;
    popupSpacing_ = ImGui::GetStyle().ItemSpacing;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, 0.0f));
    if (ImGui::Begin("##physicstimeline", nullptr, kFlags)) {
        rulerHeight_ = rows.ruler;
        rowHeight_ = rows.row;
        Refresh(*session);
        rows_ = edit::SimulateRows(session->Document(), session->ModelIndex(), session->Timeline().clip,
                                   session->PhysicsView());
        firstRow_ = std::clamp(firstRow_, 0, std::max(0, static_cast<i32>(rows_.size()) - static_cast<i32>(rows.rows)));
        const ImVec2 top = ImGui::GetCursorScreenPos();
        // First, so it takes the pointer before the ruler under it does.
        BuildResize(*session, top, width);
        ImGui::SetCursorScreenPos(top);
        const f32 lanes = std::max(height - rows.controls, 1.0f);
        RevealPrimary(*session, static_cast<i32>(std::floor((lanes - rulerHeight_) / std::max(rowHeight_, 1.0f))));
        const f32 names = std::min(ui::kPhysicsStripNamesWidth, width * 0.4f);
        BuildNames(*session, top, names, lanes);
        ImGui::SetCursorScreenPos(ImVec2(top.x + names, top.y));
        BuildLanes(*session, ImVec2(width - names, lanes));
        ImGui::SetCursorScreenPos(ImVec2(top.x, top.y + lanes));
        BuildControls(*session, rows.controls);
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
    BuildChooser(*session);
}

void PhysicsTimeline::Refresh(const edit::EditSession& session) {
    const u32 clip = session.Timeline().clip;
    // The generation counts a drag's writes too, which no revision does.
    if (!session.HasLive() && session.Serial() == switchesSession_ && session.Generation() == switchesGeneration_ &&
        clip == switchesClip_)
        return;
    switches_ = edit::SampleSwitches(session.Document(), session.ModelIndex(), clip);
    switchesSession_ = session.Serial();
    switchesGeneration_ = session.Generation();
    switchesClip_ = clip;
}

void PhysicsTimeline::BuildResize(edit::EditSession& session, ImVec2 at, f32 width) {
    edit::SimulateView& view = session.PhysicsView().sim;
    ImGui::SetCursorScreenPos(at);
    ImGui::InvisibleButton("##simresize", ImVec2(width, 4.0f));
    if (ImGui::IsItemHovered() || ImGui::IsItemActive())
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
    const f32 y = ImGui::GetIO().MousePos.y;
    if (ImGui::IsItemActivated()) {
        resizing_ = true;
        resizeFromY_ = y;
        resizeFromRows_ = ui::PhysicsStripHeights(ctx_.app).rows;
    }
    if (resizing_ && ImGui::IsItemActive() && rowHeight_ > 0.0f) {
        const i32 rows = static_cast<i32>(resizeFromRows_) + static_cast<i32>(std::lround((resizeFromY_ - y) / rowHeight_));
        view.rows = static_cast<u32>(std::max(rows, 3));
    } else {
        resizing_ = false;
    }
    // A double-click hands the height back to the rows.
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
        view.rows = 0;
}

void PhysicsTimeline::BuildNames(edit::EditSession& session, ImVec2 at, f32 width, f32 height) {
    const wem::Document& document = session.Document();
    const wem::Model& model = document.models[session.ModelIndex()];
    edit::PhysicsViewOptions& view = session.PhysicsView();
    edit::PhysicsSelection& picks = session.PhysicsPicks();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 end(at.x + width, at.y + height);
    dl->AddRectFilled(at, end, ImGui::GetColorU32(ImGuiCol_FrameBg, 0.6f));
    dl->AddLine(ImVec2(end.x - 1.0f, at.y), ImVec2(end.x - 1.0f, end.y), ImGui::GetColorU32(ImGuiCol_Border));
    // The wheel here scrolls the rows; over the lanes it zooms.
    if (ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(at, end) && ImGui::GetIO().MouseWheel != 0.0f)
        firstRow_ -= static_cast<i32>(ImGui::GetIO().MouseWheel);
    const i32 visible = static_cast<i32>(std::floor((height - rulerHeight_) / std::max(rowHeight_, 1.0f)));
    firstRow_ = std::clamp(firstRow_, 0, std::max(0, static_cast<i32>(rows_.size()) - visible));

    const f32 pad = ImGui::GetStyle().ItemSpacing.x;
    const f32 indent = rowHeight_;
    ImGui::PushStyleVar(ImGuiStyleVar_SelectableTextAlign, ImVec2(0.0f, 0.5f));
    // The theme's selected grey is a shade off the column behind it: the
    // accent at half strength, as the Physics and Nodes lists paint a pick.
    ImVec4 chosen = ImGui::GetStyleColorVec4(ImGuiCol_HeaderActive);
    chosen.w = 0.45f;
    ImGui::PushStyleColor(ImGuiCol_Header, chosen);
    ImGui::PushClipRect(at, end, true);
    const std::vector<u32> bodies = PickedBodies(session);
    const auto pick = [&](const Pick& target) {
        if (ImGui::GetIO().KeyCtrl)
            picks.Toggle(target);
        else
            picks.Set(target);
    };
    // A right click opens the row's menu at the playhead, on the selection
    // when the row is in it.
    i32 menuAt = -1;
    u32 openSoft = 0;
    const auto row = [&](const edit::SimulateRow& r, i32 index, const std::string& label, const Pick& target, f32 x,
                         const char* badge = nullptr) {
        const f32 w = std::max(end.x - pad - x, 10.0f);
        const bool picked = RowPicked(r, picks, bodies);
        ImGui::SetCursorScreenPos(ImVec2(x, ImGui::GetCursorScreenPos().y));
        if (ImGui::Selectable(label.c_str(), picked, 0, ImVec2(w, rowHeight_ - 1.0f)))
            pick(target);
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
            if (!picked)
                pick(target);
            menuAt = index;
        }
        if (badge != nullptr) {
            const ImVec2 size = ImGui::CalcTextSize(badge);
            const ImVec2 lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
            dl->AddText(ImVec2(hi.x - size.x - pad * 0.5f, (lo.y + hi.y - size.y) * 0.5f),
                        ImGui::GetColorU32(ImGuiCol_TextDisabled), badge);
        }
    };
    const auto header = [&](const char* title, bool* folded) {
        const f32 y = ImGui::GetCursorScreenPos().y;
        ImGui::SetCursorScreenPos(ImVec2(at.x + pad * 0.5f, y));
        if (folded != nullptr && FoldArrow("##fold", !*folded, rowHeight_))
            *folded = !*folded;
        const ImVec2 size = ImGui::CalcTextSize(title);
        dl->AddText(ImVec2(at.x + pad * 0.5f + rowHeight_, y + (rowHeight_ - size.y) * 0.5f),
                    ImGui::GetColorU32(ImGuiCol_TextDisabled), title);
    };

    for (i32 i = 0; i < visible && firstRow_ + i < static_cast<i32>(rows_.size()); ++i) {
        const edit::SimulateRow& r = rows_[static_cast<usize>(firstRow_ + i)];
        ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + rulerHeight_ + static_cast<f32>(i) * rowHeight_));
        ImGui::PushID(firstRow_ + i);
        switch (r.kind) {
        case Kind::RigHeader:
            header(T("physics.list.rigs"), nullptr);
            break;
        case Kind::LooseHeader:
            header(T("physics.list.loose"), nullptr);
            break;
        case Kind::ForcesHeader:
            header(T("physics.list.forces"), &view.sim.forcesFolded);
            break;
        case Kind::WorldHeader:
            header(T("physics.sim.world"), &view.sim.worldFolded);
            break;
        case Kind::ClothHeader:
            header(T("physics.list.cloths"), nullptr);
            break;
        case Kind::Cloth:
            row(r, firstRow_ + i, ClothName(model, r.index), Pick{Pick::Kind::Cloth, r.record},
                at.x + pad * 0.5f + indent * 1.5f);
            break;
        case Kind::SoftHeader:
            header(T("physics.list.soft"), nullptr);
            break;
        case Kind::Soft: {
            // No pick of Physics': the body is the Workshop's, and a double
            // click opens its tool on it.
            const f32 x = at.x + pad * 0.5f + indent * 1.5f;
            ImGui::SetCursorScreenPos(ImVec2(x, ImGui::GetCursorScreenPos().y));
            ImGui::Selectable(model.physics.soft[r.index].name.c_str(), false, ImGuiSelectableFlags_AllowDoubleClick,
                              ImVec2(std::max(end.x - pad - x, 10.0f), rowHeight_ - 1.0f));
            if (ImGui::IsItemHovered()) {
                ui::Tooltip(T("physics.sim.soft.name.tip"));
                if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                    openSoft = r.record;
            }
            break;
        }
        case Kind::Rig: {
            const wem::PhysicsRig& rig = model.physics.rigs[r.index];
            const auto it = std::find(view.sim.folded.begin(), view.sim.folded.end(), rig.id);
            ImGui::SetCursorScreenPos(ImVec2(at.x + pad * 0.5f, ImGui::GetCursorScreenPos().y));
            if (FoldArrow("##fold", it == view.sim.folded.end(), rowHeight_)) {
                if (it == view.sim.folded.end())
                    view.sim.folded.push_back(rig.id);
                else
                    view.sim.folded.erase(it);
            }
            ImGui::SameLine(0.0f, 0.0f);
            row(r, firstRow_ + i, rig.name, Pick{Pick::Kind::Rig, rig.id}, ImGui::GetCursorScreenPos().x,
                T(edit::RigStartKey(rig.start)));
            break;
        }
        case Kind::Member:
        case Kind::Loose: {
            const wem::PhysicsBody& body = model.physics.bodies[r.index];
            row(r, firstRow_ + i, NodeName(model.nodes, body.node), Pick{Pick::Kind::Body, body.id},
                at.x + pad * 0.5f + indent * 1.5f);
            break;
        }
        case Kind::Field:
            row(r, firstRow_ + i, NodeName(model.nodes, r.index), Pick{Pick::Kind::Force, r.index},
                at.x + pad * 0.5f + indent * 1.5f);
            break;
        case Kind::World: {
            const wem::BakeWorldForce& force = document.clips[session.Timeline().clip].physics->world[r.index];
            char label[64];
            std::snprintf(label, sizeof(label), "%s %u",
                          T(force.kind == wem::BakeWorldForce::Kind::Wind ? "physics.test.wind" : "physics.test.blast"),
                          r.index + 1);
            ImGui::SetCursorScreenPos(ImVec2(at.x + pad * 0.5f + indent * 1.5f, ImGui::GetCursorScreenPos().y));
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(label);
            break;
        }
        }
        ImGui::PopID();
    }
    ImGui::PopClipRect();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    if (openSoft != 0) {
        // Workshop ▸ Soft Body on that body, in the clip and at the time shown here.
        const u32 clip = session.Timeline().clip;
        ctx_.app.Edit().OpenSoftBody(openSoft, edit::IsModelClip(document, session.ModelIndex(), clip) ? clip : ~0u,
                                     static_cast<u32>(std::max(view.sim.ms, 0)));
        return;
    }
    // Opened out here, where the lanes' menu is begun; with no clip the lanes
    // build no menu to open.
    if (menuAt >= 0 && edit::IsModelClip(session.Document(), session.ModelIndex(), session.Timeline().clip)) {
        menuRow_ = menuAt;
        menuFor_ = rows_[static_cast<usize>(menuAt)];
        menuMs_ = static_cast<u32>(std::max(view.sim.ms, 0));
        ImGui::OpenPopup("##simmenu");
    }
}

void PhysicsTimeline::BuildLanes(edit::EditSession& session, ImVec2 size) {
    EditService& editor = ctx_.app.Edit();
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::Model& owner = document.models[model];
    const edit::TimelineState& timeline = session.Timeline();
    const edit::SimulateView& view = session.PhysicsView().sim;
    const edit::PhysicsSelection& picks = session.PhysicsPicks();
    const std::vector<u32> bodies = PickedBodies(session);
    const bool valid = edit::IsModelClip(document, model, timeline.clip);
    const u32 duration = valid ? edit::ClipMs(document.clips[timeline.clip]) : 0;
    if (fittedClip_ != timeline.clip || fittedSession_ != session.Serial()) {
        bars_.fitted = false;
        fittedClip_ = timeline.clip;
        fittedSession_ = session.Serial();
    }

    std::vector<tools::ClipBar> bars;
    labels_.clear();
    strength_.clear();
    info_.clear();
    const bool editing = !view.playing;
    const auto spanPicked = [&](edit::SpanPick::Row row, u32 record, u32 startMs) {
        return std::find(picks.spans.begin(), picks.spans.end(), edit::SpanPick{row, record, startMs}) !=
               picks.spans.end();
    };
    // Selection repaints: a picked record's spans in the selection's colour, a
    // picked span lighter still; never a ring.
    const auto paint = [](ImU32 base, bool record, bool span) {
        return span ? edit::SelectedHoveredRgba() : record ? edit::SelectedRgba() : base;
    };
    const auto add = [&](i32 lane, tools::ClipBar bar, std::string label, BarInfo info,
                         std::vector<ImVec2> line = {}) {
        bar.row = lane;
        if (bar.derived || !editing)
            bar.movable = bar.startEdge = bar.endEdge = bar.blends = false;
        bars.push_back(bar);
        labels_.push_back(std::move(label));
        strength_.push_back(std::move(line));
        info.row = firstRow_ + lane;
        info.startMs = static_cast<u32>(std::max(bar.startMs, 0.0));
        info_.push_back(info);
    };
    const auto derived = [&](const edit::SwitchSpan& s, ImU32 colour) {
        tools::ClipBar bar;
        bar.startMs = s.startMs;
        bar.endMs = std::min<u32>(s.endMs, duration);
        bar.derived = true;
        bar.color = colour;
        bar.blends = false;
        return bar;
    };
    const auto keyed = [&](const edit::KeyedSpan& s, ImU32 colour) {
        tools::ClipBar bar;
        bar.startMs = s.startMs;
        bar.endMs = s.endMs;
        bar.color = colour;
        bar.blendOutMs = s.endMs - s.blendFromMs;
        bar.blendsIn = false;
        return bar;
    };
    const i32 visible = static_cast<i32>(std::floor((size.y - rulerHeight_) / std::max(rowHeight_, 1.0f)));
    for (i32 lane = 0; valid && lane < visible && firstRow_ + lane < static_cast<i32>(rows_.size()); ++lane) {
        const edit::SimulateRow& r = rows_[static_cast<usize>(firstRow_ + lane)];
        const bool picked = RowPicked(r, picks, bodies);
        switch (r.kind) {
        case Kind::Rig: {
            bool held = false;
            const std::vector<edit::KeyedSpan> spans =
                edit::KeyedSpans(document, model, timeline.clip, {edit::SwitchRow::Kind::Rig, r.record}, &held);
            if (!held) {
                for (const edit::SwitchSpan& s : edit::RigSpans(switches_, r.index))
                    add(lane, derived(s, picked ? edit::SelectedRgba() : kDropped), T(edit::SwitchLabelKey(s.why, true)),
                        BarInfo{});
                break;
            }
            for (u32 i = 0; i < spans.size(); ++i)
                add(lane,
                    keyed(spans[i], paint(kDropped, picked, spanPicked(edit::SpanPick::Row::Rig, r.record, spans[i].startMs))),
                    T("physics.sim.span.ragdoll_now"), BarInfo{BarInfo::What::Switch, -1, i});
            break;
        }
        case Kind::Member:
        case Kind::Loose: {
            const edit::SwitchRow row{edit::SwitchRow::Kind::Body, r.record};
            if (edit::BodyStateOf(owner.physics.bodies[r.index]) == edit::BodyState::Static) {
                edit::SwitchSpan whole;
                whole.endMs = duration;
                add(lane, derived(whole, picked ? edit::SelectedRgba() : kStatic), T("physics.state.static"), BarInfo{});
                break;
            }
            bool held = false;
            const std::vector<edit::KeyedSpan> spans = edit::Keyable(owner, row)
                                                           ? edit::KeyedSpans(document, model, timeline.clip, row, &held)
                                                           : std::vector<edit::KeyedSpan>{};
            // The rule's other reasons under, the body's own keys on top.
            for (const edit::SwitchSpan& s : edit::BodySpans(switches_, r.index)) {
                if (held && s.why == wem::SwitchWhy::Keyed)
                    continue;
                const bool dropped = s.why == wem::SwitchWhy::Dropped || s.why == wem::SwitchWhy::Death ||
                                     s.why == wem::SwitchWhy::Carried || s.why == wem::SwitchWhy::Simulate;
                add(lane, derived(s, picked ? edit::SelectedRgba() : dropped ? kDropped : kDynamic),
                    T(edit::SwitchLabelKey(s.why, false)), BarInfo{});
            }
            for (const edit::SwitchSpan& s : edit::ExemptSpans(switches_, r.index))
                add(lane, derived(s, picked ? edit::SelectedRgba() : kStatic), T(edit::SwitchLabelKey(s.why, false)),
                    BarInfo{});
            if (held)
                for (u32 i = 0; i < spans.size(); ++i)
                    add(lane,
                        keyed(spans[i],
                              paint(kDynamic, picked, spanPicked(edit::SpanPick::Row::Body, r.record, spans[i].startMs))),
                        T("physics.state.dynamic"), BarInfo{BarInfo::What::Switch, -1, i});
            break;
        }
        case Kind::Field: {
            std::vector<std::pair<f32, f32>> curve;
            edit::FieldSpans(document, model, timeline.clip, r.index, &curve);
            std::vector<ImVec2> line;
            for (const auto& [ms, share] : curve)
                line.emplace_back(ms, share);
            bool held = false;
            const std::vector<edit::FieldSpan> spans =
                edit::KeyedFieldSpans(document, model, timeline.clip, r.index, &held);
            for (u32 i = 0; i < spans.size(); ++i) {
                tools::ClipBar bar;
                bar.startMs = spans[i].startMs;
                bar.endMs = spans[i].endMs;
                bar.blendInMs = spans[i].rampInMs;
                bar.blendOutMs = spans[i].rampOutMs;
                bar.derived = !held;
                bar.color = paint(kField, picked, spanPicked(edit::SpanPick::Row::Field, r.index, spans[i].startMs));
                add(lane, bar, NodeName(owner.nodes, r.index),
                    held ? BarInfo{BarInfo::What::Field, -1, i} : BarInfo{}, line);
            }
            break;
        }
        case Kind::Cloth: {
            // Where it draws: its keys, else its own *Active* over the clip.
            bool held = false;
            const std::vector<edit::KeyedSpan> spans =
                edit::KeyedSpans(document, model, timeline.clip, {edit::SwitchRow::Kind::Cloth, r.record}, &held);
            for (u32 i = 0; i < spans.size(); ++i) {
                if (!held) {
                    edit::SwitchSpan whole;
                    whole.startMs = spans[i].startMs;
                    whole.endMs = spans[i].endMs;
                    add(lane, derived(whole, picked ? edit::SelectedRgba() : kCloth), T("physics.sim.span.active"),
                        BarInfo{});
                    continue;
                }
                tools::ClipBar bar =
                    keyed(spans[i], paint(kCloth, picked, spanPicked(edit::SpanPick::Row::Cloth, r.record, spans[i].startMs)));
                bar.blends = false;
                add(lane, bar, T("physics.sim.span.active"), BarInfo{BarInfo::What::Switch, -1, i});
            }
            break;
        }
        case Kind::Soft: {
            // Each effect's spans, read only: the Soft Body tool places them.
            const wem::SoftBody& body = owner.physics.soft[r.index];
            for (const edit::SoftRowSpan& span : edit::SoftRowSpans(document, model, timeline.clip, r.record)) {
                tools::ClipBar bar;
                bar.startMs = span.startMs;
                bar.endMs = span.endMs;
                bar.blendInMs = span.easeInMs;
                bar.blendOutMs = span.easeOutMs;
                bar.derived = true;
                bar.color = kSoft;
                const wem::SoftEffect* effect = body.effect(span.effect);
                add(lane, bar, effect != nullptr ? effect->name : std::string(), BarInfo{});
            }
            break;
        }
        case Kind::World: {
            const wem::BakeWorldForce& force = document.clips[timeline.clip].physics->world[r.index];
            tools::ClipBar bar;
            bar.color = paint(kWorld, false, spanPicked(edit::SpanPick::Row::World, r.index, 0));
            bar.startMs = force.start * 1000.0;
            if (force.kind == wem::BakeWorldForce::Kind::Blast) {
                bar.marker = true;
                bar.endMs = bar.startMs;
                bar.startEdge = bar.endEdge = bar.blends = false;
                add(lane, bar, T("physics.test.blast"), BarInfo{BarInfo::What::World, -1, r.index});
            } else {
                bar.endMs = std::max(force.end, force.start) * 1000.0;
                bar.blendInMs = force.rampIn * 1000.0;
                bar.blendOutMs = force.rampOut * 1000.0;
                add(lane, bar, T("physics.test.wind"), BarInfo{BarInfo::What::World, -1, r.index});
            }
            break;
        }
        default:
            break;
        }
    }
    for (usize b = 0; b < bars.size(); ++b) {
        bars[b].label = labels_[b].c_str();
        bars[b].strength = strength_[b];
    }

    tools::ClipBarsInput in;
    in.rows = bars;
    in.rowCount = std::max(visible, 0);
    in.playheadMs = static_cast<f32>(view.ms);
    in.lengthMs = duration;
    in.rulerHeight = rulerHeight_;
    in.rowHeight = rowHeight_;
    in.minLabelSpacing = ui::kTimelineLabelSpacing;
    in.editable = editing;
    in.note = valid ? nullptr : T("timeline.no_animation");
    in.fromZero = true;
    lanesAt_ = ImGui::GetCursorScreenPos();
    const tools::ClipBarsResult result = tools::ClipBars("##simlanes", in, bars_, size);
    if (!valid)
        return;
    if (result.seek)
        editor.SeekSimulate(Snapped(timeline, result.seekMs));
    HandleLanes(session, result, duration);

    // What a span is, on hover; what a drag does, while it does it.
    if (result.moving && drag_.active) {
        ImGui::SetTooltip("%.3f - %.3f s", result.startMs / 1000.0, result.endMs / 1000.0);
    } else if (result.hoveredRow >= 0 && static_cast<usize>(result.hoveredRow) < info_.size() &&
               bars_.drag == tools::ClipBarsState::Drag::None && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) {
        const tools::ClipBar& bar = bars[static_cast<usize>(result.hoveredRow)];
        const edit::SimulateRow& r = rows_[static_cast<usize>(info_[static_cast<usize>(result.hoveredRow)].row)];
        const char* tip = nullptr;
        if (r.kind == Kind::Rig) {
            tip = T(edit::RigWhyKey(!bar.derived));
        } else if (r.kind == Kind::Member || r.kind == Kind::Loose) {
            // The state the span's first step holds says why.
            const u32 step = std::min(static_cast<u32>(bar.startMs) / std::max(switches_.stepMs, 1u),
                                      switches_.steps > 0 ? switches_.steps - 1 : 0);
            if (r.index < switches_.bodies && switches_.steps > 0)
                tip = T(edit::SwitchWhyKey(
                    switches_.states[static_cast<std::size_t>(step) * switches_.bodies + r.index]));
            if (edit::BodyStateOf(owner.physics.bodies[r.index]) == edit::BodyState::Static)
                tip = T("physics.state.static.tip");
        } else if (r.kind == Kind::Field) {
            tip = T("physics.sim.field.tip");
        } else if (r.kind == Kind::Cloth) {
            tip = T("physics.sim.cloth.tip");
        } else if (r.kind == Kind::Soft) {
            tip = T("physics.sim.soft.tip");
        } else if (r.kind == Kind::World) {
            tip = T(bar.marker ? "physics.sim.blast.tip" : "physics.sim.wind.tip");
        }
        if (bar.marker)
            ImGui::SetTooltip("%s\n%.3f s", tip ? tip : "", bar.startMs / 1000.0);
        else
            ImGui::SetTooltip("%s\n%.3f - %.3f s", tip ? tip : "", bar.startMs / 1000.0, bar.endMs / 1000.0);
    }
}

// ---- Editing the lanes (§5.3) --------------------------------------------------------

namespace {

/// A row's record as the view picks it.
std::optional<Pick> PickOf(const edit::SimulateRow& row) {
    switch (row.kind) {
    case Kind::Rig:
        return Pick{Pick::Kind::Rig, row.record};
    case Kind::Member:
    case Kind::Loose:
        return Pick{Pick::Kind::Body, row.record};
    case Kind::Field:
        return Pick{Pick::Kind::Force, row.index};
    case Kind::Cloth:
        return Pick{Pick::Kind::Cloth, row.record};
    default:
        return std::nullopt;
    }
}

/// A row's span as the selection names it.
edit::SpanPick SpanOf(const edit::SimulateRow& row, u32 startMs) {
    switch (row.kind) {
    case Kind::Rig:
        return {edit::SpanPick::Row::Rig, row.record, startMs};
    case Kind::Field:
        return {edit::SpanPick::Row::Field, row.index, startMs};
    case Kind::World:
        return {edit::SpanPick::Row::World, row.index, 0};
    case Kind::Cloth:
        return {edit::SpanPick::Row::Cloth, row.record, startMs};
    default:
        return {edit::SpanPick::Row::Body, row.record, startMs};
    }
}

} // namespace

void PhysicsTimeline::HandleLanes(edit::EditSession& session, const tools::ClipBarsResult& result, u32 durationMs) {
    if (result.clicked >= 0)
        Click(session, result.clicked);
    else if (result.clickedRow >= 0 && !ImGui::GetIO().KeyCtrl)
        session.PhysicsPicks().spans.clear();
    if (result.began)
        BeginDrag(session, result.row);
    if (drag_.active && (result.moving || result.ended))
        UpdateDrag(session, result, durationMs);
    if (drag_.active && (result.ended || result.cancelled))
        EndDrag(session, result.ended);
    // The row menu, at the time under the pointer.
    const i32 lane = result.rightClicked >= 0 && static_cast<usize>(result.rightClicked) < info_.size()
                         ? info_[static_cast<usize>(result.rightClicked)].row - firstRow_
                         : result.rightClickedRow;
    if ((result.rightClicked >= 0 || result.rightClickedEmpty) && lane >= 0 &&
        firstRow_ + lane < static_cast<i32>(rows_.size())) {
        menuRow_ = firstRow_ + lane;
        menuFor_ = rows_[static_cast<usize>(menuRow_)];
        menuMs_ = static_cast<u32>(std::clamp(Snapped(session.Timeline(), result.rightClickedMs), 0,
                                              static_cast<i32>(durationMs)));
        // A selection the row is in stays, for the menu to act on.
        if (result.rightClicked >= 0 &&
            !RowPicked(rows_[static_cast<usize>(menuRow_)], session.PhysicsPicks(), PickedBodies(session)))
            Click(session, result.rightClicked);
        ImGui::OpenPopup("##simmenu");
    }
    // The harness has no right button: the first body's menu, over its row.
    if (shotMenu_) {
        for (usize r = 0; r < rows_.size(); ++r)
            if (rows_[r].kind == Kind::Member || rows_[r].kind == Kind::Loose) {
                menuRow_ = static_cast<i32>(r);
                menuFor_ = rows_[r];
                break;
            }
        menuMs_ = static_cast<u32>(std::clamp(session.PhysicsView().sim.ms, 0, static_cast<i32>(durationMs)));
        ImGui::OpenPopup("##simmenu", ImGuiPopupFlags_NoReopen);
        ImGui::SetNextWindowPos(ImVec2(tools::clipbars::MsToX(bars_.view, menuMs_) + 20.0f,
                                       lanesAt_.y + rulerHeight_ + static_cast<f32>(menuRow_ - firstRow_) * rowHeight_),
                                ImGuiCond_Always, ImVec2(0.0f, 1.0f));
    }
    BuildMenu(session, durationMs);
}

void PhysicsTimeline::Click(edit::EditSession& session, i32 bar) {
    if (bar < 0 || static_cast<usize>(bar) >= info_.size())
        return;
    const BarInfo& info = info_[static_cast<usize>(bar)];
    const edit::SimulateRow& row = rows_[static_cast<usize>(info.row)];
    edit::PhysicsSelection& picks = session.PhysicsPicks();
    const bool ctrl = ImGui::GetIO().KeyCtrl;
    if (const std::optional<Pick> target = PickOf(row)) {
        if (ctrl)
            picks.Toggle(*target);
        else
            picks.Set(*target);
    }
    // A default picks its owner and no span (§5.3).
    if (info.what == BarInfo::What::Derived) {
        if (!ctrl)
            picks.spans.clear();
        return;
    }
    const edit::SpanPick span = SpanOf(row, info.startMs);
    const auto at = std::find(picks.spans.begin(), picks.spans.end(), span);
    if (!ctrl)
        picks.spans.assign(1, span);
    else if (at != picks.spans.end())
        picks.spans.erase(at);
    else
        picks.spans.push_back(span);
}

void PhysicsTimeline::BeginDrag(edit::EditSession& session, i32 bar) {
    if (bar < 0 || static_cast<usize>(bar) >= info_.size() ||
        info_[static_cast<usize>(bar)].what == BarInfo::What::Derived)
        return;
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 clip = session.Timeline().clip;
    drag_ = {};
    drag_.active = true;
    drag_.info = info_[static_cast<usize>(bar)];
    drag_.startMs = drag_.info.startMs;
    const edit::SimulateRow& row = rows_[static_cast<usize>(drag_.info.row)];
    // Detached as every key edit is; a world force is a setting, not a key.
    drag_.key = edit::BeginKeyDrag(document, model, clip, drag_.info.what != BarInfo::What::World);
    if (drag_.info.what == BarInfo::What::Switch) {
        drag_.row = {row.kind == Kind::Rig     ? edit::SwitchRow::Kind::Rig
                     : row.kind == Kind::Cloth ? edit::SwitchRow::Kind::Cloth
                                               : edit::SwitchRow::Kind::Body,
                     row.record};
        drag_.spans = edit::KeyedSpans(document, model, clip, drag_.row);
    } else if (drag_.info.what == BarInfo::What::Field) {
        drag_.fields = edit::KeyedFieldSpans(document, model, clip, row.index);
    }
    ctx_.app.Edit().PlaySimulate(false);
}

void PhysicsTimeline::UpdateDrag(edit::EditSession& session, const tools::ClipBarsResult& result, u32 durationMs) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 clip = session.Timeline().clip;
    const edit::TimelineState& timeline = session.Timeline();
    const edit::SimulateRow& row = rows_[static_cast<usize>(drag_.info.row)];
    const i32 end = static_cast<i32>(durationMs);
    // The end the pointer moved on the snap, the other where it was; the
    // clip's own ends as they are, off the snap or not. A move keeps the
    // length inside the clip.
    const auto onSnap = [&](f64 ms) {
        const i32 at = static_cast<i32>(std::lround(ms));
        return at <= 0 || at >= end ? std::clamp(at, 0, end) : std::clamp(Snapped(timeline, ms), 0, end);
    };
    i32 from = std::clamp(static_cast<i32>(std::lround(result.startMs)), 0, end);
    i32 to = std::clamp(static_cast<i32>(std::lround(result.endMs)), 0, end);
    if (result.part == tools::BarPart::Start) {
        from = onSnap(result.startMs);
    } else if (result.part == tools::BarPart::End) {
        to = onSnap(result.endMs);
    } else if (result.part == tools::BarPart::Body) {
        const i32 length = static_cast<i32>(std::lround(result.endMs - result.startMs));
        from = std::clamp(onSnap(result.startMs), 0, std::max(end - length, 0));
        to = from + length;
    }
    const u32 blendOut = static_cast<u32>(std::max(0l, std::lround(result.blendOutMs)));
    const u32 blendIn = static_cast<u32>(std::max(0l, std::lround(result.blendInMs)));
    edit::ResetKeyDrag(document, model, drag_.key);
    switch (drag_.info.what) {
    case BarInfo::What::Switch: {
        std::vector<edit::KeyedSpan> spans = drag_.spans;
        if (drag_.info.index >= spans.size())
            break;
        edit::KeyedSpan& span = spans[drag_.info.index];
        const u32 handBack = span.endMs - span.blendFromMs;
        span.startMs = static_cast<u32>(from);
        span.endMs = static_cast<u32>(std::max(to, from + 1));
        span.blendFromMs = span.endMs - std::min(result.part == tools::BarPart::BlendOut ? blendOut : handBack,
                                                 span.endMs - span.startMs);
        drag_.startMs = span.startMs;
        edit::WriteSpans(document, model, clip, drag_.row, spans);
        break;
    }
    case BarInfo::What::Field: {
        std::vector<edit::FieldSpan> spans = drag_.fields;
        if (drag_.info.index >= spans.size())
            break;
        edit::FieldSpan& span = spans[drag_.info.index];
        span.startMs = static_cast<u32>(from);
        span.endMs = static_cast<u32>(std::max(to, from + 1));
        if (result.part == tools::BarPart::BlendIn)
            span.rampInMs = blendIn;
        if (result.part == tools::BarPart::BlendOut)
            span.rampOutMs = blendOut;
        drag_.startMs = span.startMs;
        edit::WriteFieldSpans(document, model, clip, row.index, spans);
        break;
    }
    case BarInfo::What::World: {
        std::optional<wem::ClipPhysics>& physics = document.clips[clip].physics;
        if (!physics || drag_.info.index >= physics->world.size())
            break;
        wem::BakeWorldForce& force = physics->world[drag_.info.index];
        force.start = static_cast<f32>(from) / 1000.0f;
        if (force.kind == wem::BakeWorldForce::Kind::Wind) {
            force.end = static_cast<f32>(std::max(to, from + 1)) / 1000.0f;
            force.rampIn = static_cast<f32>(blendIn) / 1000.0f;
            force.rampOut = static_cast<f32>(blendOut) / 1000.0f;
        }
        break;
    }
    default:
        break;
    }
    session.MarkWritten();
}

void PhysicsTimeline::EndDrag(edit::EditSession& session, bool keep) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    edit::PhysicsSelection& picks = session.PhysicsPicks();
    if (keep) {
        edit::AnimEdit edit = edit::DiffClips(document, model, drag_.key.before);
        if (!edit.empty())
            session.Commit(std::move(edit));
        // The selection follows the span it dragged, as it now stands: merged
        // into a neighbour, that one; gone, none.
        const edit::SimulateRow& row = rows_[static_cast<usize>(drag_.info.row)];
        std::erase(picks.spans, SpanOf(row, drag_.info.startMs));
        const u32 clip = session.Timeline().clip;
        std::optional<u32> now = drag_.startMs;
        if (drag_.info.what == BarInfo::What::Switch) {
            now.reset();
            for (const edit::KeyedSpan& span : edit::KeyedSpans(document, model, clip, drag_.row))
                if (span.startMs <= drag_.startMs && drag_.startMs < span.endMs)
                    now = span.startMs;
        } else if (drag_.info.what == BarInfo::What::Field) {
            now.reset();
            for (const edit::FieldSpan& span : edit::KeyedFieldSpans(document, model, clip, row.index))
                if (span.startMs <= drag_.startMs && drag_.startMs < span.endMs)
                    now = span.startMs;
        }
        if (now)
            picks.spans.push_back(SpanOf(row, *now));
    } else {
        edit::CancelKeyDrag(document, model, drag_.key);
    }
    session.MarkWritten();
    drag_ = {};
}

void PhysicsTimeline::BuildMenu(edit::EditSession& session, u32 durationMs) {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, popupPadding_);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, popupSpacing_);
    if (ImGui::BeginPopup("##simmenu")) {
        // The row it was opened on, wherever an undo has moved it; gone, the
        // menu goes too.
        const auto same = [&](const edit::SimulateRow& row) {
            return row.kind == menuFor_.kind && row.record == menuFor_.record && row.index == menuFor_.index;
        };
        if (menuRow_ < 0 || menuRow_ >= static_cast<i32>(rows_.size()) || !same(rows_[static_cast<usize>(menuRow_)])) {
            const auto found = std::find_if(rows_.begin(), rows_.end(), same);
            menuRow_ = found != rows_.end() ? static_cast<i32>(found - rows_.begin()) : -1;
        }
        if (menuRow_ >= 0)
            BuildMenuItems(session, durationMs);
        else
            ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar(2);
}

void PhysicsTimeline::BuildMenuItems(edit::EditSession& session, u32 durationMs) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 clip = session.Timeline().clip;
    const wem::Model& owner = document.models[model];
    const edit::SimulateRow row = rows_[static_cast<usize>(menuRow_)];
    const u32 ms = std::min(menuMs_, durationMs);
    const Targets targets = TargetsOf(session, row);
    // Not detached for a world force, a setting rather than a key: the clip
    // stays on its window.
    const auto commit = [&](std::vector<u32> clips, const std::function<void()>& write, bool detach = true) {
        session.Commit(edit::SpanEdit(document, model, std::move(clips), write, detach));
        session.PhysicsPicks().spans.clear();
    };
    const auto item = [](const char* key, bool enabled = true) { return ImGui::MenuItem(T(key), nullptr, false, enabled); };
    // Several picked rows: the menu says it acts on them all.
    if (const usize many = targets.rows.size() + targets.fields.size(); many > 1) {
        char text[64];
        std::snprintf(text, sizeof(text), T("physics.sim.menu.many"), static_cast<unsigned>(many));
        ImGui::TextDisabled("%s", text);
        ImGui::Separator();
    }
    // A verb on each target's spans in the clip.
    const auto eachRow = [&](const std::function<std::vector<edit::KeyedSpan>(std::vector<edit::KeyedSpan>)>& verb) {
        commit({clip}, [&] {
            for (const edit::SwitchRow& target : targets.rows)
                edit::WriteSpans(document, model, clip, target, verb(edit::KeyedSpans(document, model, clip, target)));
        });
    };
    const auto eachField = [&](const std::function<std::vector<edit::FieldSpan>(std::vector<edit::FieldSpan>)>& verb) {
        commit({clip}, [&] {
            for (const u32 node : targets.fields)
                edit::WriteFieldSpans(document, model, clip, node,
                                      verb(edit::KeyedFieldSpans(document, model, clip, node)));
        });
    };
    const auto under = [ms](std::vector<edit::KeyedSpan>& spans) {
        return std::find_if(spans.begin(), spans.end(),
                            [ms](const edit::KeyedSpan& span) { return span.startMs <= ms && ms < span.endMs; });
    };
    // The switch rows' verbs, on a body's own switch or a rig's drop.
    const auto switchMenu = [&](const char* onKey, const char* offKey) {
        const bool keyable = !targets.rows.empty();
        if (item(onKey, keyable))
            eachRow([&](std::vector<edit::KeyedSpan> spans) { return edit::OnFrom(std::move(spans), ms, durationMs); });
        if (item(offKey, keyable))
            eachRow([&](std::vector<edit::KeyedSpan> spans) {
                return edit::OffFrom(std::move(spans), ms, edit::kSwitchBlendMs);
            });
        // The span under the time handed back over its last stretch.
        bool handed = false;
        for (const edit::SwitchRow& target : targets.rows) {
            std::vector<edit::KeyedSpan> spans = edit::KeyedSpans(document, model, clip, target);
            handed = handed || under(spans) != spans.end();
        }
        if (ImGui::BeginMenu(T("physics.sim.menu.blend_out"), handed)) {
            for (const u32 blend : {0u, 100u, 250u, 500u}) {
                char label[32];
                std::snprintf(label, sizeof(label), "%.2f s", blend / 1000.0);
                if (ImGui::MenuItem(label))
                    eachRow([&](std::vector<edit::KeyedSpan> spans) {
                        if (const auto span = under(spans); span != spans.end())
                            span->blendFromMs = span->endMs - std::min(blend, span->endMs - span->startMs);
                        return spans;
                    });
            }
            ImGui::EndMenu();
        }
        return keyable;
    };
    // *…in every animation*, and the window that picks which (§5.3).
    const auto everyClip = [&](const char* onKey, const char* offKey, bool enabled) {
        for (const bool on : {true, false}) {
            if (!item(on ? onKey : offKey, enabled))
                continue;
            std::vector<edit::ClipSwitch> switches;
            for (const u32 each : edit::ListTimelineClips(document, model).animations)
                switches.push_back({each, on});
            session.Commit(edit::SwitchWholeClips(document, model, switches, targets.rows, targets.fields));
            session.PhysicsPicks().spans.clear();
        }
        if (item("physics.sim.menu.choose_clips", enabled))
            OpenChooser(session, targets);
    };
    switch (row.kind) {
    case Kind::Member:
    case Kind::Loose: {
        const bool keyable = switchMenu("physics.sim.menu.dynamic_from", "physics.sim.menu.follows_from");
        if (item("physics.sim.menu.dynamic_whole", keyable))
            eachRow([&](std::vector<edit::KeyedSpan>) {
                return std::vector<edit::KeyedSpan>{edit::KeyedSpan{0, durationMs, durationMs}};
            });
        if (item("physics.sim.menu.clear", keyable))
            commit({clip}, [&] {
                for (const edit::SwitchRow& target : targets.rows)
                    edit::ClearSpans(document, model, clip, target);
            });
        ImGui::Separator();
        everyClip("physics.sim.menu.dynamic_every", "physics.sim.menu.follows_every", keyable);
        if (!keyable)
            ImGui::TextDisabled("%s", T("physics.sim.menu.not_keyable"));
        ImGui::Separator();
        if (item("physics.sim.menu.select_body"))
            session.PhysicsPicks().Set({Pick::Kind::Body, row.record});
        break;
    }
    case Kind::Rig: {
        switchMenu("physics.sim.menu.ragdoll_from", "physics.sim.menu.stop_from");
        const std::vector<u32> deaths = edit::DeathClips(document, model);
        if (item("physics.sim.menu.every_death", !deaths.empty()))
            commit(deaths, [&] {
                for (const u32 death : deaths) {
                    const u32 length = wem::ClipMs(document.clips[death]);
                    for (const edit::SwitchRow& target : targets.rows)
                        edit::WriteSpans(document, model, death, target, {edit::KeyedSpan{0, length, length}});
                }
            });
        if (item("physics.sim.menu.clear"))
            commit({clip}, [&] {
                for (const edit::SwitchRow& target : targets.rows)
                    edit::ClearSpans(document, model, clip, target);
            });
        ImGui::Separator();
        if (item("physics.sim.menu.select_members")) {
            std::vector<Pick> members;
            for (const edit::SwitchRow& target : targets.rows)
                if (const wem::PhysicsRig* rig = owner.physics.rig(target.record))
                    for (const u32 body : rig->bodies)
                        members.push_back({Pick::Kind::Body, body});
            session.PhysicsPicks().SetAll(members);
        }
        break;
    }
    case Kind::Cloth: {
        // Off, it keeps moving and its faces take their own skin: nothing to
        // hand back over.
        if (item("physics.sim.menu.on_from"))
            eachRow([&](std::vector<edit::KeyedSpan> spans) { return edit::OnFrom(std::move(spans), ms, durationMs); });
        if (item("physics.sim.menu.off_from"))
            eachRow([&](std::vector<edit::KeyedSpan> spans) { return edit::OffFrom(std::move(spans), ms, 0); });
        if (item("physics.sim.menu.on_whole"))
            eachRow([&](std::vector<edit::KeyedSpan>) {
                return std::vector<edit::KeyedSpan>{edit::KeyedSpan{0, durationMs, durationMs}};
            });
        if (item("physics.sim.menu.clear"))
            commit({clip}, [&] {
                for (const edit::SwitchRow& target : targets.rows)
                    edit::ClearSpans(document, model, clip, target);
            });
        ImGui::Separator();
        everyClip("physics.sim.menu.on_every", "physics.sim.menu.off_every", !targets.rows.empty());
        ImGui::Separator();
        if (item("physics.sim.menu.select_cloth"))
            session.PhysicsPicks().Set({Pick::Kind::Cloth, row.record});
        break;
    }
    case Kind::Field: {
        if (item("physics.sim.menu.on_from"))
            eachField([&](std::vector<edit::FieldSpan> spans) {
                return edit::FieldOnFrom(std::move(spans), ms, durationMs);
            });
        if (item("physics.sim.menu.off_from"))
            eachField([&](std::vector<edit::FieldSpan> spans) { return edit::FieldOffFrom(std::move(spans), ms); });
        if (item("physics.sim.menu.pulse"))
            eachField([&](std::vector<edit::FieldSpan> spans) {
                return edit::FieldPulse(std::move(spans), ms, durationMs);
            });
        if (item("physics.sim.menu.clear"))
            commit({clip}, [&] {
                for (const u32 node : targets.fields)
                    edit::ClearFieldSpans(document, model, clip, node);
            });
        ImGui::Separator();
        everyClip("physics.sim.menu.on_every", "physics.sim.menu.off_every", !targets.fields.empty());
        break;
    }
    case Kind::World:
    case Kind::WorldHeader: {
        if (item("physics.sim.menu.add_wind"))
            commit({clip}, [&] { edit::AddWorldForce(document, clip, wem::BakeWorldForce::Kind::Wind, ms); }, false);
        if (item("physics.sim.menu.add_blast"))
            commit({clip}, [&] { edit::AddWorldForce(document, clip, wem::BakeWorldForce::Kind::Blast, ms); }, false);
        if (row.kind == Kind::World && item("physics.sim.menu.delete")) {
            const std::vector<edit::SpanPick> gone{SpanOf(row, 0)};
            session.Commit(edit::DeleteSpans(document, model, clip, gone));
            session.PhysicsPicks().spans.clear();
        }
        break;
    }
    default:
        ImGui::CloseCurrentPopup();
        break;
    }
}

PhysicsTimeline::Targets PhysicsTimeline::TargetsOf(const edit::EditSession& session,
                                                    const edit::SimulateRow& row) const {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const edit::PhysicsSelection& picks = session.PhysicsPicks();
    Targets out;
    switch (row.kind) {
    case Kind::Rig:
        if (!picks.Contains(Pick{Pick::Kind::Rig, row.record})) {
            out.rows.push_back({edit::SwitchRow::Kind::Rig, row.record});
            break;
        }
        for (const Pick& pick : picks.items)
            if (pick.kind == Pick::Kind::Rig && model.physics.rig(pick.id) != nullptr)
                out.rows.push_back({edit::SwitchRow::Kind::Rig, pick.id});
        break;
    case Kind::Member:
    case Kind::Loose: {
        std::vector<u32> bodies = PickedBodies(session);
        if (std::find(bodies.begin(), bodies.end(), row.record) == bodies.end())
            bodies.assign(1, row.record);
        for (const u32 body : bodies)
            if (edit::Keyable(model, {edit::SwitchRow::Kind::Body, body}))
                out.rows.push_back({edit::SwitchRow::Kind::Body, body});
        break;
    }
    case Kind::Cloth:
        if (!picks.Contains(Pick{Pick::Kind::Cloth, row.record})) {
            out.rows.push_back({edit::SwitchRow::Kind::Cloth, row.record});
            break;
        }
        for (const Pick& pick : picks.items)
            if (pick.kind == Pick::Kind::Cloth && model.physics.cloth(pick.id) != nullptr)
                out.rows.push_back({edit::SwitchRow::Kind::Cloth, pick.id});
        break;
    case Kind::Field:
        if (!picks.Contains(Pick{Pick::Kind::Force, row.index})) {
            out.fields.push_back(row.index);
            break;
        }
        for (const Pick& pick : picks.items)
            if (pick.kind == Pick::Kind::Force && edit::ForceFieldOf(model, pick.id) != nullptr)
                out.fields.push_back(pick.id);
        break;
    default:
        break;
    }
    return out;
}

void PhysicsTimeline::OpenChooser(const edit::EditSession& session, Targets targets) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    chooser_ = {};
    chooser_.open = true;
    chooser_.session = session.Serial();
    chooser_.numbering = session.Numbering();
    chooser_.clips = session.ClipNumbering();
    if (targets.rows.size() + targets.fields.size() == 1) {
        if (!targets.fields.empty())
            chooser_.name = NodeName(model.nodes, targets.fields.front());
        else if (const wem::PhysicsBody* body = model.physics.body(targets.rows.front().record))
            chooser_.name = NodeName(model.nodes, body->node);
        for (u32 c = 0; c < model.physics.cloths.size(); ++c)
            if (targets.rows.front().kind == edit::SwitchRow::Kind::Cloth &&
                model.physics.cloths[c].id == targets.rows.front().record)
                chooser_.name = ClothName(model, c);
    }
    chooser_.targets = std::move(targets);
}

void PhysicsTimeline::BuildChooser(edit::EditSession& session) {
    Chooser& chooser = chooser_;
    if (!chooser.open)
        return;
    // Another document, or node numbers moved under it: its targets are gone.
    if (session.Serial() != chooser.session || session.Numbering() != chooser.numbering ||
        session.ClipNumbering() != chooser.clips) {
        chooser.open = false;
        return;
    }
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::Model& owner = document.models[model];
    const Targets& targets = chooser.targets;
    const bool fields = !targets.fields.empty();
    const bool cloths = !targets.rows.empty() && targets.rows.front().kind == edit::SwitchRow::Kind::Cloth;
    const std::vector<u32> clips = edit::ListTimelineClips(document, model).animations;
    // Across the targets: on in all of it, off in all of it, or neither.
    const auto now = [&](u32 clip) {
        bool on = false, off = false;
        const auto add = [&](edit::WholeClip state) {
            on = on || state != edit::WholeClip::Off;
            off = off || state != edit::WholeClip::On;
        };
        for (const edit::SwitchRow& row : targets.rows)
            add(edit::WholeClipOf(document, model, clip, row));
        for (const u32 node : targets.fields)
            add(edit::FieldWholeClipOf(document, model, clip, node));
        return on && off ? edit::WholeClip::Part : on ? edit::WholeClip::On : edit::WholeClip::Off;
    };
    const auto asked = [&](u32 clip) -> std::optional<bool> {
        for (const auto& [c, on] : chooser.ticked)
            if (c == clip)
                return on;
        return std::nullopt;
    };
    const auto tick = [&](u32 clip, bool on) {
        for (auto& [c, value] : chooser.ticked)
            if (c == clip) {
                value = on;
                return;
            }
        chooser.ticked.emplace_back(clip, on);
    };
    // The ragdolls whose drop moves a target body, whatever its own switch.
    std::vector<edit::SwitchRow> drops;
    for (const wem::PhysicsRig& rig : owner.physics.rigs)
        if (std::any_of(targets.rows.begin(), targets.rows.end(), [&](const edit::SwitchRow& row) {
                const wem::PhysicsBody* body = owner.physics.body(row.record);
                return body != nullptr && !body->exemptFromRagdoll &&
                       std::find(rig.bodies.begin(), rig.bodies.end(), row.record) != rig.bodies.end();
            }))
            drops.push_back({edit::SwitchRow::Kind::Rig, rig.id});

    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    // "###" keeps the window's identity when the language changes its title.
    const std::string title = std::string(T("physics.sim.clips.title")) + "###simclips";
    if (!ui::BeginToolWindow(title.c_str(), &chooser.open,
                             ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::End();
        return;
    }
    char what[256];
    if (!chooser.name.empty())
        std::snprintf(what, sizeof(what),
                      T(fields   ? "physics.sim.clips.field_one"
                        : cloths ? "physics.sim.clips.cloth_one"
                                 : "physics.sim.clips.body_one"),
                      chooser.name.c_str());
    else
        std::snprintf(what, sizeof(what),
                      T(fields   ? "physics.sim.clips.field_many"
                        : cloths ? "physics.sim.clips.cloth_many"
                                 : "physics.sim.clips.body_many"),
                      static_cast<unsigned>(targets.rows.size() + targets.fields.size()));
    ImGui::TextUnformatted(what);
    if (ImGui::SmallButton(T("physics.sim.clips.all")))
        for (const u32 clip : clips)
            tick(clip, true);
    ImGui::SameLine();
    if (ImGui::SmallButton(T("physics.sim.clips.none")))
        for (const u32 clip : clips)
            tick(clip, false);

    // A box per animation, as wide as the longest name and its note.
    const ImGuiStyle& style = ImGui::GetStyle();
    f32 names = 0.0f;
    for (const u32 clip : clips)
        names = std::max(names, ImGui::CalcTextSize(document.clips[clip].name.c_str()).x);
    const f32 note = drops.empty() ? 0.0f : ImGui::CalcTextSize(T("physics.sim.clips.ragdoll")).x + style.ItemSpacing.x;
    const f32 width = std::max(ImGui::GetFrameHeight() + style.ItemInnerSpacing.x + names + note +
                                   style.WindowPadding.x * 2.0f + style.ScrollbarSize,
                               ui::kDialogButtonWidth + ui::kDialogCancelWidth + style.ItemSpacing.x);
    const f32 height = static_cast<f32>(std::clamp<usize>(clips.size(), 1, 14)) * ImGui::GetFrameHeightWithSpacing() +
                       style.WindowPadding.y * 2.0f;
    if (ImGui::BeginChild("##clips", ImVec2(width, height), ImGuiChildFlags_Borders)) {
        for (const u32 clip : clips) {
            const edit::WholeClip state = now(clip);
            const std::optional<bool> wanted = asked(clip);
            bool on = wanted.value_or(state == edit::WholeClip::On);
            const bool mixed = !wanted && state == edit::WholeClip::Part;
            char label[256];
            std::snprintf(label, sizeof(label), "%s##clip%u", document.clips[clip].name.c_str(), clip);
            ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, mixed);
            if (ImGui::Checkbox(label, &on))
                tick(clip, mixed || on);
            ImGui::PopItemFlag();
            if (std::any_of(drops.begin(), drops.end(), [&](const edit::SwitchRow& rig) {
                    return !edit::KeyedSpans(document, model, clip, rig).empty();
                })) {
                ImGui::SameLine();
                ImGui::TextDisabled("%s", T("physics.sim.clips.ragdoll"));
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("%s", T("physics.sim.clips.ragdoll.tip"));
            }
        }
    }
    ImGui::EndChild();
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
    ImGui::TextDisabled("%s", T("physics.sim.clips.tip"));
    ImGui::PopTextWrapPos();

    // Apply writes the clips changed from how they play, as one entry.
    std::vector<edit::ClipSwitch> switches;
    for (const auto& [clip, on] : chooser.ticked)
        if (edit::IsModelClip(document, model, clip) && now(clip) != (on ? edit::WholeClip::On : edit::WholeClip::Off))
            switches.push_back({clip, on});
    ImGui::Spacing();
    ImGui::BeginDisabled(switches.empty());
    if (ImGui::Button(T("physics.sim.clips.apply"), ImVec2(ui::kDialogButtonWidth, 0.0f))) {
        session.Commit(edit::SwitchWholeClips(document, model, switches, targets.rows, targets.fields));
        session.PhysicsPicks().spans.clear();
        chooser.open = false;
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button(T("app.cancel"), ImVec2(ui::kDialogCancelWidth, 0.0f)))
        chooser.open = false;
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && ImGui::IsKeyPressed(ImGuiKey_Escape))
        chooser.open = false;
    ImGui::End();
}

void PhysicsTimeline::OpenChooserForShot() {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    for (const edit::SimulateRow& row : edit::SimulateRows(session->Document(), session->ModelIndex(),
                                                           session->Timeline().clip, session->PhysicsView()))
        if (row.kind == Kind::Member || row.kind == Kind::Loose) {
            OpenChooser(*session, TargetsOf(*session, row));
            return;
        }
}

void PhysicsTimeline::RevealPrimary(const edit::EditSession& session, i32 visible) {
    const edit::PhysicsPick* primary = session.PhysicsPicks().Primary();
    const std::optional<Pick> now = primary != nullptr ? std::optional<Pick>(*primary) : std::nullopt;
    if (now == revealed_)
        return;
    revealed_ = now;
    if (!now || visible <= 0)
        return;
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    edit::PhysicsSelection one;
    one.Set(*now);
    const std::vector<u32> bodies = edit::Resolve(model, one, edit::PhysicsNeed::Bodies).ids;
    // Its own row, else the ragdoll folded over it.
    i32 at = -1;
    for (usize r = 0; r < rows_.size() && at < 0; ++r)
        if (RowPicked(rows_[r], one, bodies))
            at = static_cast<i32>(r);
    for (usize r = 0; r < rows_.size() && at < 0; ++r) {
        if (rows_[r].kind != Kind::Rig)
            continue;
        const wem::PhysicsRig& rig = model.physics.rigs[rows_[r].index];
        if (std::any_of(bodies.begin(), bodies.end(), [&](u32 id) {
                return std::find(rig.bodies.begin(), rig.bodies.end(), id) != rig.bodies.end();
            }))
            at = static_cast<i32>(r);
    }
    if (at < 0)
        return;
    if (at < firstRow_)
        firstRow_ = at;
    else if (at >= firstRow_ + visible)
        firstRow_ = at - visible + 1;
}

void PhysicsTimeline::BuildControls(edit::EditSession& session, f32 height) {
    EditService& editor = ctx_.app.Edit();
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    edit::TimelineState& timeline = session.Timeline();
    edit::SimulateView& view = session.PhysicsView().sim;
    const ImGuiStyle& style = ImGui::GetStyle();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const f32 width = ImGui::GetWindowWidth();
    ImGui::GetWindowDrawList()->AddRectFilled(at, ImVec2(at.x + width, at.y + height),
                                              ImGui::GetColorU32(ImGuiCol_MenuBarBg));
    ImGui::SetCursorScreenPos(ImVec2(at.x + style.ItemSpacing.x, at.y + std::floor((height - ImGui::GetFrameHeight()) * 0.5f)));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(style.ItemInnerSpacing.x, 0.0f));
    const f32 gap = style.ItemSpacing.x * 2.0f;

    // The clip: the animations alone, since a global loop has no run (§3.1).
    const edit::TimelineClips clips = edit::ListTimelineClips(document, model);
    const bool valid = edit::IsModelClip(document, model, timeline.clip);
    ImGui::SetNextItemWidth(ui::kTimelineClipComboWidth);
    if (ImGui::BeginCombo("##simclip", valid ? document.clips[timeline.clip].name.c_str() : "")) {
        for (const u32 c : clips.animations) {
            char label[256];
            std::snprintf(label, sizeof(label), "%s##clip%u", document.clips[c].name.c_str(), c);
            if (ImGui::Selectable(label, c == timeline.clip))
                editor.SetSimulateClip(c);
            if (c == timeline.clip)
                ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    if (!valid) {
        ImGui::PopStyleVar();
        return;
    }
    const u32 duration = edit::ClipMs(document.clips[timeline.clip]);

    // The transport.
    using hotkeys::Hotkey;
    const f32 tool = track_ui::ToolGap();
    ImGui::SameLine(0.0f, gap);
    if (track_ui::ToolButton("##simstart", ui::Icon::GoStart, false, T("timeline.start"),
                             hotkeys::KeysLine(Hotkey::GoToStart).c_str()))
        GoToStart();
    ImGui::SameLine(0.0f, tool);
    if (track_ui::ToolButton("##simprev", ui::Icon::PrevKey, false, T("physics.sim.prev_switch"),
                             hotkeys::KeysLine(Hotkey::PreviousKey).c_str()))
        SeekAdjacentSwitch(-1);
    ImGui::SameLine(0.0f, tool);
    if (track_ui::ToolButton("##simback", ui::Icon::StepBack, false, T("timeline.step_back"),
                             hotkeys::KeysLine(Hotkey::StepBack).c_str()))
        Step(-1);
    ImGui::SameLine(0.0f, tool);
    if (track_ui::ToolButton("##simplay", view.playing ? ui::Icon::Pause : ui::Icon::Play, view.playing,
                             T(view.playing ? "physics.pause" : "physics.play"),
                             hotkeys::KeysLine(Hotkey::PlayPause).c_str(), duration > 0))
        TogglePlay();
    ImGui::SameLine(0.0f, tool);
    if (track_ui::ToolButton("##simforward", ui::Icon::StepForward, false, T("timeline.step_forward"),
                             hotkeys::KeysLine(Hotkey::StepForward).c_str()))
        Step(1);
    ImGui::SameLine(0.0f, tool);
    if (track_ui::ToolButton("##simnext", ui::Icon::NextKey, false, T("physics.sim.next_switch"),
                             hotkeys::KeysLine(Hotkey::NextKey).c_str()))
        SeekAdjacentSwitch(1);
    ImGui::SameLine(0.0f, tool);
    if (track_ui::ToolButton("##simend", ui::Icon::GoEnd, false, T("timeline.end"),
                             hotkeys::KeysLine(Hotkey::GoToEnd).c_str()))
        GoToEnd();

    // The time: seconds, or a frame in a frame scale.
    ImGui::SameLine(0.0f, gap);
    const u32 fps = edit::FramesPerSecond(timeline.scale);
    f32 typed = static_cast<f32>(view.ms) / 1000.0f * (fps != 0 ? static_cast<f32>(fps) : 1.0f);
    ImGui::SetNextItemWidth(ui::kTimelineTimeFieldWidth);
    if (ImGui::InputFloat("##simtime", &typed, 0.0f, 0.0f, fps != 0 ? "%.1f" : "%.3f",
                          ImGuiInputTextFlags_EnterReturnsTrue))
        editor.SeekSimulate(Snapped(timeline, typed * 1000.0f / (fps != 0 ? static_cast<f32>(fps) : 1.0f)));
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("timeline.time"));

    ImGui::SameLine(0.0f, gap);
    ImGui::SetNextItemWidth(ui::kTimelineScaleComboWidth);
    if (ImGui::BeginCombo("##simscale", ScaleName(timeline.scale, true).c_str())) {
        for (const edit::TimeScale scale : kScales)
            if (ImGui::Selectable(ScaleName(scale).c_str(), scale == timeline.scale))
                timeline.scale = scale;
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("timeline.scale.tip"));
    if (fps == 0) {
        ImGui::SameLine(0.0f, gap);
        ImGui::Checkbox(T("timeline.snap"), &timeline.snap);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", T("timeline.snap.tip"));
    }

    // The Test's speeds.
    ImGui::SameLine(0.0f, gap);
    static constexpr std::pair<f32, const char*> kSpeeds[] = {
        {1.0f, "physics.test.speed_full"}, {0.5f, "physics.test.speed_half"}, {0.25f, "physics.test.speed_quarter"}};
    const auto speedText = [](f32 speed) {
        return speed >= 1.0f ? "1\xC3\x97" : speed >= 0.5f ? "\xC2\xBD\xC3\x97" : "\xC2\xBC\xC3\x97";
    };
    ImGui::SetNextItemWidth(ui::kPhysicsStripSpeedWidth);
    if (ImGui::BeginCombo("##simspeed", speedText(view.speed))) {
        for (const auto& [speed, key] : kSpeeds)
            if (ImGui::Selectable(T(key), std::abs(view.speed - speed) < 1e-3f))
                view.speed = speed;
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("physics.test.speed"));

    // A baked clip plays as a Rebake would write it, or as its keys (§8.4).
    const wem::Clip& clip = document.clips[timeline.clip];
    if (clip.physics.has_value() && clip.physics->baked.has_value()) {
        ImGui::SameLine(0.0f, gap);
        ImGui::Checkbox(T("physics.sim.show_baked"), &view.showBaked);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", T("physics.sim.show_baked.tip"));
    }

    // The recording's state and how settled it is (§6, §7.5): said while
    // there is room, one glyph and its tooltip when not.
    const wem::BakeRun* run = editor.SimulateRecording();
    char state[96];
    f32 progress = 1.0f;
    ImU32 lamp = IM_COL32(110, 200, 110, 255);
    if (editor.SimulateRunning()) {
        progress = editor.SimulateProgress();
        std::snprintf(state, sizeof(state), T("physics.sim.state.running"), static_cast<int>(progress * 100.0f));
        lamp = IM_COL32(240, 190, 80, 255);
    } else if (run == nullptr) {
        std::snprintf(state, sizeof(state), "%s", T("physics.sim.state.none"));
        progress = 0.0f;
        lamp = kStatic;
    } else if (editor.SimulateOutOfDate()) {
        std::snprintf(state, sizeof(state), "%s", T("physics.sim.state.out_of_date"));
        lamp = IM_COL32(240, 190, 80, 255);
    } else {
        std::snprintf(state, sizeof(state), "%s", T("physics.sim.state.ready"));
    }
    char settled[96] = "";
    if (clip.physics.has_value() && clip.physics->baked.has_value())
        std::snprintf(settled, sizeof(settled), T("physics.sim.seam"),
                      static_cast<double>(clip.physics->baked->seamAfter));
    else if (run != nullptr && !run->settling.empty())
        std::snprintf(settled, sizeof(settled), T("physics.sim.settled"), static_cast<double>(run->settling.back()));
    ImGui::SameLine(0.0f, gap);
    const f32 room = ImGui::GetContentRegionAvail().x - style.ItemSpacing.x;
    const f32 settledWidth = settled[0] != 0 ? ImGui::CalcTextSize(settled).x + gap : 0.0f;
    if (room >= ui::kPhysicsStripStateWidth + settledWidth) {
        ImGui::ProgressBar(progress, ImVec2(ui::kPhysicsStripStateWidth, 0.0f), state);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", T("physics.sim.state.tip"));
        if (settled[0] != 0) {
            ImGui::SameLine(0.0f, gap);
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("%s", settled);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", T("physics.sim.settled.tip"));
        }
    } else {
        const f32 side = ImGui::GetFrameHeight();
        const ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::Dummy(ImVec2(side, side));
        ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(p.x + side * 0.5f, p.y + side * 0.5f), side * 0.22f,
                                                    ui::ChromeInk(lamp));
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s\n%s", state, settled);
    }
    ImGui::PopStyleVar();
}

// ---- The keys ----------------------------------------------------------------

void PhysicsTimeline::TogglePlay() {
    EditService& editor = ctx_.app.Edit();
    if (edit::EditSession* session = editor.Session())
        editor.PlaySimulate(!session->PhysicsView().sim.playing);
}

void PhysicsTimeline::GoToStart() {
    ctx_.app.Edit().SeekSimulate(0);
}

void PhysicsTimeline::GoToEnd() {
    ctx_.app.Edit().SeekSimulate(std::numeric_limits<i32>::max());
}

void PhysicsTimeline::Step(i32 direction) {
    EditService& editor = ctx_.app.Edit();
    const edit::EditSession* session = editor.Session();
    if (!session)
        return;
    const edit::TimelineState& timeline = session->Timeline();
    // A frame, or a snap step; with snap off, one step of the recording.
    const wem::BakeRun* run = editor.SimulateRecording();
    const f64 step = edit::SnapOn(timeline) ? edit::SnapStepMs(timeline) : (run ? run->dt * 1000.0 : 1000.0 / 60.0);
    const f64 at = static_cast<f64>(session->PhysicsView().sim.ms) / step;
    const f64 next = direction > 0 ? std::floor(at + 1e-6) + 1.0 : std::ceil(at - 1e-6) - 1.0;
    editor.SeekSimulate(static_cast<i32>(std::lround(next * step)));
}

std::vector<i32> PhysicsTimeline::SwitchTimes(const edit::EditSession& session) {
    Refresh(session);
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const edit::PhysicsSelection& picks = session.PhysicsPicks();
    // Picked as the rows read picked: a body by its bone or its ragdoll too.
    const std::vector<u32> bodies = PickedBodies(session);
    const auto chosen = [&](const Pick& pick) {
        return picks.Empty() || picks.Contains(pick) ||
               (pick.kind == Pick::Kind::Body && std::find(bodies.begin(), bodies.end(), pick.id) != bodies.end());
    };
    std::vector<i32> out;
    const auto add = [&](const std::vector<edit::SwitchSpan>& spans) {
        for (const edit::SwitchSpan& s : spans) {
            out.push_back(static_cast<i32>(s.startMs));
            out.push_back(static_cast<i32>(s.endMs));
        }
    };
    for (u32 r = 0; r < switches_.rigs && r < model.physics.rigs.size(); ++r)
        if (chosen(Pick{Pick::Kind::Rig, model.physics.rigs[r].id}))
            add(edit::RigSpans(switches_, r));
    for (u32 b = 0; b < switches_.bodies && b < model.physics.bodies.size(); ++b)
        if (chosen(Pick{Pick::Kind::Body, model.physics.bodies[b].id}))
            add(edit::BodySpans(switches_, b));
    for (const u32 node : edit::ForceFieldsOf(model))
        if (chosen(Pick{Pick::Kind::Force, node}))
            add(edit::FieldSpans(session.Document(), session.ModelIndex(), session.Timeline().clip, node));
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

void PhysicsTimeline::SeekAdjacentSwitch(i32 direction) {
    EditService& editor = ctx_.app.Edit();
    const edit::EditSession* session = editor.Session();
    if (!session || !edit::IsModelClip(session->Document(), session->ModelIndex(), session->Timeline().clip))
        return;
    const std::vector<i32> times = SwitchTimes(*session);
    const i32 ms = session->PhysicsView().sim.ms;
    if (direction < 0) {
        for (auto it = times.rbegin(); it != times.rend(); ++it)
            if (*it < ms) {
                editor.SeekSimulate(*it);
                return;
            }
    } else {
        for (const i32 t : times)
            if (t > ms) {
                editor.SeekSimulate(t);
                return;
            }
    }
}

void PhysicsTimeline::SwitchSelection() {
    EditService& editor = ctx_.app.Edit();
    edit::EditSession* session = editor.Session();
    if (!session || !editor.PhysicsSimulating() || drag_.active)
        return;
    const u32 clip = session->Timeline().clip;
    if (!edit::IsModelClip(session->Document(), session->ModelIndex(), clip))
        return;
    const i32 ms = std::max(session->PhysicsView().sim.ms, 0);
    session->Commit(edit::SwitchPicks(session->Document(), session->ModelIndex(), clip, session->PhysicsPicks(),
                                      static_cast<u32>(ms), edit::SwitchVerb::Toggle));
    session->PhysicsPicks().spans.clear();
}

void PhysicsTimeline::DeleteSelected() {
    EditService& editor = ctx_.app.Edit();
    edit::EditSession* session = editor.Session();
    if (!session || !editor.PhysicsSimulating() || drag_.active || session->PhysicsPicks().spans.empty())
        return;
    const std::vector<edit::SpanPick> spans = session->PhysicsPicks().spans;
    session->Commit(edit::DeleteSpans(session->Document(), session->ModelIndex(), session->Timeline().clip, spans));
    session->PhysicsPicks().spans.clear();
}

} // namespace whiteout::flakes

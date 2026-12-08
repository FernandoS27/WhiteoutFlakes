// The dope sheet's names column (EDIT_MODE_ANIMATION_NEXT_PLAN.md T3): each
// row's name and fold arrow, under the switch back to the track bar.

#include "ui/workspaces/animations/animation_timeline.h"

#include "edit/anim_channels.h"
#include "edit/edit_session.h"
#include "edit/timeline_state.h"
#include "imgui_palette.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "ui/ui_context.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

/// A track's name as the right panel words it: its owner, then the track.
std::string TrackName(const edit::TrackRow& row) {
    std::string text = row.label;
    for (const char* key : {row.ofKey, row.nameKey})
        if (key && *key) {
            if (!text.empty())
                text += ' ';
            text += i18n::tr(key);
        }
    return text;
}

/// The sheet's title as a button, the switch glyph after it, in the column's
/// @p width and the ruler's @p height at @p at; its caller owes it a tooltip.
bool SwitchButton(ImVec2 at, f32 width, f32 height) {
    const char* title = i18n::tr("dope.title");
    const f32 pad = 6.0f;
    const f32 glyph = std::floor(height);
    const ImVec2 p0(at.x + 2.0f, at.y + 1.0f);
    const f32 wide = pad + ImGui::CalcTextSize(title).x + pad * 0.5f + glyph;
    const ImVec2 p1(std::max(p0.x + 1.0f, std::min(p0.x + wide, at.x + width - 2.0f)),
                    std::max(p0.y + 1.0f, at.y + height - 1.0f));
    ImGui::SetCursorScreenPos(p0);
    const bool pressed = ImGui::InvisibleButton("##dopeswitch", ImVec2(p1.x - p0.x, p1.y - p0.y));
    const ImGuiCol fill = ImGui::IsItemActive()    ? ImGuiCol_ButtonActive
                          : ImGui::IsItemHovered() ? ImGuiCol_ButtonHovered
                                                   : ImGuiCol_Button;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p0, p1, ImGui::GetColorU32(fill), ImGui::GetStyle().FrameRounding);
    const ImU32 ink = ImGui::GetColorU32(ImGuiCol_Text);
    const f32 cy = std::floor((p0.y + p1.y) * 0.5f);
    const f32 glyphX = std::floor(p1.x - glyph * 0.5f);
    // A narrow column cuts the title short, never the glyph.
    dl->PushClipRect(p0, ImVec2(std::max(p0.x, glyphX - glyph * 0.4f), p1.y), true);
    dl->AddText(ImVec2(p0.x + pad, std::floor(cy - ImGui::GetTextLineHeight() * 0.5f)), ink, title);
    dl->PopClipRect();
    ui::DrawIcon(dl, ui::Icon::Switch, ImVec2(glyphX, cy), glyph, ink);
    return pressed;
}

} // namespace

void AnimationTimeline::BuildDopeNames(edit::EditSession& session, ImVec2 at, ImVec2 size, f32 rulerHeight,
                                       f32 rowHeight) {
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::NodeTree* tree = session.Nodes();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 end(at.x + size.x, at.y + size.y);
    dl->AddRectFilled(at, ImVec2(end.x, at.y + rulerHeight),
                      ui::Toward(ImGui::GetColorU32(ImGuiCol_WindowBg), ImGui::GetColorU32(ImGuiCol_Text), 0.08f));
    if (SwitchButton(at, size.x, rulerHeight)) {
        session.Timeline().rows = 0;
        ctx_.MarkSettingsDirty();
    }
    if (ImGui::IsItemHovered())
        ui::Tooltip(i18n::tr("dope.switch.tip"));
    dl->PushClipRect(ImVec2(at.x, at.y + rulerHeight), end, true);
    const i32 count = static_cast<i32>(dopeRows_.size());
    const i32 shown = std::max(1, static_cast<i32>((size.y - rulerHeight) / std::max(rowHeight, 1.0f)));
    const f32 indent = std::floor(rowHeight * 0.9f);
    std::optional<u32> fold;
    for (i32 r = dopeFirst_; r < count && r < dopeFirst_ + shown + 1; ++r) {
        const edit::DopeRow& row = dopeRows_[static_cast<usize>(r)];
        const f32 y = at.y + rulerHeight + static_cast<f32>(r - dopeFirst_) * rowHeight;
        ImGui::PushID(r);
        f32 x = at.x + 4.0f;
        if (row.kind == edit::DopeRow::Kind::Node) {
            // The fold arrow: a node's tracks, one row each.
            ImGui::SetCursorScreenPos(ImVec2(x, y));
            if (ImGui::InvisibleButton("##fold", ImVec2(indent, rowHeight)))
                fold = row.node;
            const f32 cx = x + indent * 0.5f, cy = y + rowHeight * 0.5f, h = rowHeight * 0.22f;
            const ImU32 ink = ImGui::GetColorU32(ImGui::IsItemHovered() ? ImGuiCol_Text : ImGuiCol_TextDisabled);
            if (row.open)
                dl->AddTriangleFilled(ImVec2(cx - h, cy - h * 0.6f), ImVec2(cx + h, cy - h * 0.6f),
                                      ImVec2(cx, cy + h * 0.8f), ink);
            else
                dl->AddTriangleFilled(ImVec2(cx - h * 0.6f, cy - h), ImVec2(cx + h * 0.8f, cy),
                                      ImVec2(cx - h * 0.6f, cy + h), ink);
            x += indent;
        } else if (row.kind == edit::DopeRow::Kind::Track || row.kind == edit::DopeRow::Kind::Events) {
            x += indent * 2.0f;
        }
        std::string label;
        if (row.kind == edit::DopeRow::Kind::Summary) {
            label = i18n::tr("dope.summary");
        } else if (row.kind == edit::DopeRow::Kind::Events) {
            label = i18n::tr("track.events");
        } else if (row.kind == edit::DopeRow::Kind::Node) {
            label = tree && row.node < tree->size() ? tree->nodes[row.node].name : std::string();
        } else if (const wem::AnimChannel* channel = document.models[model].animChannels.find(row.channels.front())) {
            label = TrackName(edit::RowOfChannel(document, model, *channel));
            // An IK group's row is another node's track: named as the group names it.
            if (channel->target.node != row.node)
                for (const edit::TrackRow& ik : edit::IkTracks(document, model, row.node))
                    if (ik.channel == channel->id)
                        label = TrackName(ik);
        }
        ImGui::SetCursorScreenPos(ImVec2(x, y));
        const bool selected = row.kind == edit::DopeRow::Kind::Node && session.Selection().Contains(row.node);
        if (ImGui::Selectable((label + "##name").c_str(), selected, ImGuiSelectableFlags_None,
                              ImVec2(std::max(1.0f, end.x - x - 2.0f), rowHeight)) &&
            row.kind != edit::DopeRow::Kind::Summary) {
            // The rows stay as they stand: the click picks a node, it does not
            // close the list up on it.
            dopeHeld_ = dopeNodes_;
            if (dopeHeld_.empty())
                for (const edit::DopeRow& each : dopeRows_)
                    if (each.kind == edit::DopeRow::Kind::Node)
                        dopeHeld_.push_back(each.node);
            if (ImGui::GetIO().KeyCtrl)
                session.Selection().Toggle(row.node);
            else
                session.Selection().Set(row.node);
            dopeHeldFor_ = session.Selection().Nodes();
            if (dopeHeldFor_.empty())
                dopeHeld_.clear();
        }
        if (row.kind == edit::DopeRow::Kind::Track && ImGui::BeginPopupContextItem("##track")) {
            if (ImGui::MenuItem(i18n::tr("dope.open_curves")))
                ctx_.curveChannelRequested = row.channels.front();
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }
    dl->PopClipRect();
    if (fold) {
        const auto it = std::find(dopeOpen_.begin(), dopeOpen_.end(), *fold);
        if (it == dopeOpen_.end())
            dopeOpen_.push_back(*fold);
        else
            dopeOpen_.erase(it);
    }
    // The wheel over the names scrolls the rows, as over the keys.
    if (ImGui::IsMouseHoveringRect(at, end) && ImGui::GetIO().MouseWheel != 0.0f)
        dopeFirst_ = std::clamp(dopeFirst_ - static_cast<i32>(std::lround(ImGui::GetIO().MouseWheel)), 0,
                                std::max(0, count - shown));
}

} // namespace whiteout::flakes

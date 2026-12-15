#include "ui/services/animation_manager.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/anim_cycle.h"
#include "edit/anim_edits.h"
#include "edit/anim_mirror.h"
#include "edit/anim_pose.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/edit_step.h"
#include "edit/timeline_state.h"
#include "imgui_saved_sizes.h"
#include "imgui_window_chrome.h"
#include "localization.h"
#include "ui/form_kit.h"
#include "ui/game_names_ui.h"
#include "ui/text_layout.h"
#include "ui/ui_context.h"
#include "ui/ui_metrics.h"
#include "ui/widgets.h"

#include <imgui.h>
// The mixed state of Looping's checkbox over several rows:
// ImGuiItemFlags_MixedValue lives here.
#include <imgui_internal.h>
#include <imgui_stdlib.h>

#include <whiteout/models/wem/anim/transition.h>

#include <algorithm>
#include <cstdio>
#include <optional>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

/// A check mark drawn where a checkbox would be: the Looping column is read
/// here, not edited in the row.
void CheckMark() {
    const f32 h = ImGui::GetTextLineHeight();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImU32 col = ImGui::GetColorU32(ImGuiCol_CheckMark);
    const f32 th = std::max(1.5f, h * 0.12f);
    dl->PathLineTo(ImVec2(p.x + h * 0.15f, p.y + h * 0.52f));
    dl->PathLineTo(ImVec2(p.x + h * 0.40f, p.y + h * 0.78f));
    dl->PathLineTo(ImVec2(p.x + h * 0.88f, p.y + h * 0.22f));
    dl->PathStroke(col, ImDrawFlags_None, th);
    ImGui::Dummy(ImVec2(h, h));
}

using form_kit::Id;
using form_kit::Tip;

/// The global loops among @p clips (@p loops), or the animations.
std::vector<u32> OfKind(const wem::Document& document, const std::vector<u32>& clips, bool loops) {
    std::vector<u32> out;
    for (const u32 c : clips)
        if (edit::IsGlobalLoop(document.clips[c]) == loops)
            out.push_back(c);
    return out;
}

/// The animations among @p clips: what Duplicate, Mirror and the animation
/// fields act on, a global loop having none of them.
std::vector<u32> AnimationsOf(const wem::Document& document, const std::vector<u32>& clips) {
    return OfKind(document, clips, false);
}

/// What a dragged row carries: nothing, the rows being the window's.
constexpr const char* kRowsPayload = "WDX_CLIP_ROWS";

/// Inside the table while rows are dragged: the place between the rows of
/// their kind, @p tops and @p bottoms, that the pointer is nearest (0 above
/// the first, their count below the last), marked by a line, and returned on
/// the frame the rows are dropped. Held near the table's top or bottom, it
/// scrolls.
std::optional<usize> DropBetween(const std::vector<f32>& tops, const std::vector<f32>& bottoms) {
    const ImRect area = ImGui::GetCurrentWindow()->InnerRect;
    const f32 header = ImGui::TableGetHeaderRowHeight();
    const ImVec2 pointer = ImGui::GetMousePos();
    if (pointer.x >= area.Min.x && pointer.x <= area.Max.x) {
        const f32 edge = ImGui::GetTextLineHeightWithSpacing();
        const f32 step = edge * 12.0f * ImGui::GetIO().DeltaTime;
        if (pointer.y < area.Min.y + header + edge)
            ImGui::SetScrollY(std::max(ImGui::GetScrollY() - step, 0.0f));
        else if (pointer.y > area.Max.y - edge)
            ImGui::SetScrollY(std::min(ImGui::GetScrollY() + step, ImGui::GetScrollMaxY()));
    }
    usize slot = 0;
    while (slot < tops.size() && pointer.y > (tops[slot] + bottoms[slot]) * 0.5f)
        ++slot;
    std::optional<usize> dropped;
    // The target's hover test is clipped, and the clip here is the last
    // column's: the whole table body, so every column takes the drop.
    ImGui::PushClipRect(area.Min, area.Max, false);
    if (ImGui::BeginDragDropTargetCustom(area, ImGui::GetID("##cliporder"))) {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(
                kRowsPayload, ImGuiDragDropFlags_AcceptBeforeDelivery | ImGuiDragDropFlags_AcceptNoDrawDefaultRect)) {
            const f32 y = slot == 0 ? tops.front() : bottoms[slot - 1];
            ImDrawList* dl = ImGui::GetWindowDrawList();
            // Under the frozen header, never over it.
            dl->PushClipRect(ImVec2(area.Min.x, area.Min.y + header), area.Max, false);
            dl->AddLine(ImVec2(area.Min.x, y), ImVec2(area.Max.x, y), ImGui::GetColorU32(ImGuiCol_DragDropTarget),
                        std::max(2.0f, ImGui::GetTextLineHeight() * 0.12f));
            dl->PopClipRect();
            if (payload->IsDelivery())
                dropped = slot;
        }
        ImGui::EndDragDropTarget();
    }
    ImGui::PopClipRect();
    return dropped;
}

} // namespace

AnimationManager::AnimationManager(UiContext& ctx) : ctx_(ctx) {}

void AnimationManager::Open() {
    open_ = true;
    const edit::EditSession* session = ctx_.app.Edit().Session();
    session_ = session;
    selected_ = session ? session->Timeline().clip : wem::kInvalidIndex;
    picked_ = {selected_};
    anchor_ = selected_;
    if (session)
        clipNumbering_ = session->ClipNumbering();
}

void AnimationManager::OpenForShot(u32 clip) {
    Open();
    selected_ = clip;
    picked_ = {clip};
    anchor_ = clip;
}

void AnimationManager::PickForShot(std::vector<u32> clips, edit::DurationMode mode) {
    Open();
    durationMode_ = mode;
    if (clips.empty())
        return;
    selected_ = clips.back();
    anchor_ = clips.front();
    std::sort(clips.begin(), clips.end());
    picked_ = std::move(clips);
}

void AnimationManager::OpenNew() {
    Open();
    openNew_ = true;
}

void AnimationManager::Build() {
    if (!open_)
        return;
    ViewerApp& app = ctx_.app;
    const DocumentState& state = app.Documents().ActiveState();
    edit::EditSession* session = app.Edit().Session();
    if (state.mode != ViewerMode::Edit || !session || session != session_) {
        open_ = false;
        return;
    }
    // Drawn only in Animations, like the Curve Editor; it keeps its rows while
    // hidden.
    if (state.workspace != Workspace::Animations)
        return;
    // An animation added or removed behind the window renumbers the clips: the
    // picked rows are indices, and start over from the one whose fields show
    // (§8.2).
    if (session->ClipNumbering() != clipNumbering_) {
        Renumbered(*session);
        picked_ = {selected_};
        anchor_ = selected_;
    }

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ui::SetNextWindowSavedSize("animationmanager", ImVec2(ui::kAnimationManagerWidth, ui::kAnimationManagerHeight),
                               ImGuiCond_Appearing);
    char title[128];
    std::snprintf(title, sizeof(title), "%s###animationmanager", i18n::tr("animations.title"));
    focused_ = false;
    if (ui::BeginToolWindow(title, &open_)) {
        ui::KeepWindowSize("animationmanager");
        BuildTable(*session);
        focused_ = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    }
    ImGui::End();
}

bool AnimationManager::HadFocus() const {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    return open_ && focused_ && session == session_ &&
           ctx_.app.Documents().ActiveState().workspace == Workspace::Animations;
}

void AnimationManager::PickAll() {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const edit::TimelineClips clips = edit::ListTimelineClips(session->Document(), session->ModelIndex());
    picked_ = clips.animations;
    picked_.insert(picked_.end(), clips.globalLoops.begin(), clips.globalLoops.end());
    std::sort(picked_.begin(), picked_.end());
}

void AnimationManager::RequestDelete() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const std::vector<u32> picked = Picked(*session);
    u32 keys = 0;
    for (const u32 c : picked)
        keys += edit::TrsKeyCount(session->Document(), session->ModelIndex(), c);
    // Asked only when there is something to lose (§7.6).
    if (keys > 0)
        confirmDelete_ = true;
    else
        DeletePicked(*session, picked);
}

void AnimationManager::DeletePicked(edit::EditSession& session, const std::vector<u32>& picked) {
    if (picked.empty())
        return;
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    // From the last, so each index still names its clip; then the row that
    // took the first one's place is picked, as a list leaves it.
    std::vector<u32> going = picked;
    std::reverse(going.begin(), going.end());
    CommitEach(session, "animations.delete", going,
               [&](u32 c) { return edit::EditStep(edit::RemoveClip(document, model, c)); });
    const edit::TimelineClips left = edit::ListTimelineClips(document, model);
    selected_ = edit::IsModelClip(document, model, picked.front()) ? picked.front()
                : !left.animations.empty()                         ? left.animations.back()
                                                                   : wem::kInvalidIndex;
    picked_ = {selected_};
    anchor_ = selected_;
}

void AnimationManager::Reorder(edit::EditSession& session, const std::vector<u32>& order) {
    edit::ClipOrderEdit edit = edit::ReorderClips(session.Document(), session.ModelIndex(), order);
    if (edit.empty())
        return;
    const std::vector<u32> remap = edit.remap;
    session.Commit(std::move(edit));
    // The rows moved, not the picks: each follows its clip, and the window
    // keeps them rather than starting over as after an add or a removal.
    const auto follow = [&](u32& clip) {
        if (clip < remap.size())
            clip = remap[clip];
    };
    follow(selected_);
    follow(anchor_);
    follow(fieldsClip_);
    for (u32& c : picked_)
        follow(c);
    std::sort(picked_.begin(), picked_.end());
    clipNumbering_ = session.ClipNumbering();
}

void AnimationManager::Renumbered(edit::EditSession& session) {
    clipNumbering_ = session.ClipNumbering();
    if (!edit::IsModelClip(session.Document(), session.ModelIndex(), selected_))
        selected_ = session.Timeline().clip;
    std::erase_if(picked_, [&](u32 c) { return !edit::IsModelClip(session.Document(), session.ModelIndex(), c); });
    fieldsClip_ = wem::kInvalidIndex;
}

std::vector<u32> AnimationManager::Picked(const edit::EditSession& session) const {
    std::vector<u32> out;
    for (const u32 c : picked_)
        if (edit::IsModelClip(session.Document(), session.ModelIndex(), c))
            out.push_back(c);
    if (out.empty() && edit::IsModelClip(session.Document(), session.ModelIndex(), selected_))
        out.push_back(selected_);
    return out;
}

void AnimationManager::Click(u32 clip, const std::vector<u32>& order) {
    const ImGuiIO& io = ImGui::GetIO();
    if (io.KeyShift && anchor_ != wem::kInvalidIndex) {
        const auto a = std::find(order.begin(), order.end(), anchor_);
        const auto b = std::find(order.begin(), order.end(), clip);
        if (a != order.end() && b != order.end()) {
            picked_.assign(std::min(a, b), std::max(a, b) + 1);
            std::sort(picked_.begin(), picked_.end());
            selected_ = clip;
            return;
        }
    }
    anchor_ = clip;
    if (io.KeyCtrl) {
        const auto at = std::lower_bound(picked_.begin(), picked_.end(), clip);
        if (at != picked_.end() && *at == clip) {
            // The last row stays picked: the fields always show one.
            if (picked_.size() > 1) {
                picked_.erase(at);
                if (selected_ == clip)
                    selected_ = picked_.front();
            }
        } else {
            picked_.insert(at, clip);
            selected_ = clip;
        }
        return;
    }
    picked_ = {clip};
    selected_ = clip;
}

void AnimationManager::BuildTable(edit::EditSession& session) {
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const edit::TimelineClips clips = edit::ListTimelineClips(document, model);
    if (!edit::IsModelClip(document, model, selected_)) {
        selected_ = !clips.animations.empty()    ? clips.animations.front()
                    : !clips.globalLoops.empty() ? clips.globalLoops.front()
                                                 : wem::kInvalidIndex;
        picked_ = {selected_};
        anchor_ = selected_;
    }
    if (!std::binary_search(picked_.begin(), picked_.end(), selected_))
        picked_.insert(std::lower_bound(picked_.begin(), picked_.end(), selected_), selected_);
    std::vector<u32> order = clips.animations;
    order.insert(order.end(), clips.globalLoops.begin(), clips.globalLoops.end());

    // The commands and the picked rows' fields go under the table; the table
    // takes the rest.
    const f32 footer = ImGui::GetFrameHeightWithSpacing() * 10.5f;
    // StarCraft II's sequences state a frequency where Warcraft III's state a
    // rarity, and each its own blend in and out.
    const bool sc2 = wem::IsStarCraft(session.DrawnProfile());
    const int columns = sc2 ? 8 : 7;
    constexpr ImGuiTableFlags kFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
                                       ImGuiTableFlags_BordersOuterH | ImGuiTableFlags_ScrollY |
                                       ImGuiTableFlags_SizingStretchProp;
    u32 clicked = wem::kInvalidIndex;
    // Each row's top and bottom on the screen, by kind (the animations, then
    // the loops): a drop lands between two rows of the dragged kind.
    std::vector<f32> tops[2];
    std::vector<f32> bottoms[2];
    std::optional<usize> dropAt;
    if (ImGui::BeginTable("##clips", columns, kFlags, ImVec2(0.0f, -footer))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        const std::string widest = std::to_string(std::max<usize>(clips.animations.size(), 1) - 1);
        ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed,
                                std::max(ImGui::CalcTextSize("#").x, ImGui::CalcTextSize(widest.c_str()).x));
        ImGui::TableSetupColumn(i18n::tr("animations.col.name"), ImGuiTableColumnFlags_None, 3.0f);
        ImGui::TableSetupColumn(i18n::tr("animations.col.duration"), ImGuiTableColumnFlags_None, 1.2f);
        ImGui::TableSetupColumn(i18n::tr("animations.col.looping"), ImGuiTableColumnFlags_None, 1.0f);
        ImGui::TableSetupColumn(i18n::tr("animations.col.move_speed"), ImGuiTableColumnFlags_None, 1.2f);
        ImGui::TableSetupColumn(i18n::tr(sc2 ? "animations.col.frequency" : "animations.col.rarity"),
                                ImGuiTableColumnFlags_None, 1.0f);
        if (sc2)
            ImGui::TableSetupColumn(i18n::tr("animations.col.blend"), ImGuiTableColumnFlags_None, 1.2f);
        ImGui::TableSetupColumn(i18n::tr("animations.col.keys"), ImGuiTableColumnFlags_None, 0.9f);
        ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
        for (int column = 0; column < columns; ++column) {
            ImGui::TableSetColumnIndex(column);
            ImGui::TableHeader(ImGui::TableGetColumnName(column));
            if (column == 0)
                Tip("animations.col.id.tip");
            if (sc2 && column == 6)
                Tip("animations.col.blend.tip");
        }

        // The theme's selected-row grey is a shade off the rows behind it, too
        // faint to count several picks by: the accent, at half strength.
        ImVec4 pickedInk = ImGui::GetStyleColorVec4(ImGuiCol_HeaderActive);
        pickedInk.w = 0.45f;
        ImGui::PushStyleColor(ImGuiCol_Header, pickedInk);
        const u32 current = session.Timeline().clip;
        const auto section = [](const char* key) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(1);
            ImGui::TextDisabled("%s", i18n::tr(key));
        };
        // @p id: the animation's place among the animations, the number an
        // export gives it and the game plays it by; a global loop has none.
        const auto row = [&](u32 c, bool animation, u32 id) {
            const wem::Clip& clip = document.clips[c];
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (animation)
                ImGui::Text("%u", id);
            ImGui::TableNextColumn();
            // The timeline's row wears a dot, and says so when hovered.
            const f32 dot = ImGui::GetTextLineHeight() * 0.5f;
            const ImVec2 at = ImGui::GetCursorScreenPos();
            if (c == current)
                ImGui::GetWindowDrawList()->AddCircleFilled(
                    ImVec2(at.x + dot * 0.5f, at.y + ImGui::GetTextLineHeight() * 0.5f), dot * 0.4f,
                    ImGui::GetColorU32(ImGuiCol_ButtonActive));
            ImGui::SetCursorScreenPos(ImVec2(at.x + dot * 1.4f, at.y));
            char label[256];
            std::snprintf(label, sizeof(label), "%s##clip%u", clip.name.c_str(), c);
            if (ImGui::Selectable(label, std::binary_search(picked_.begin(), picked_.end(), c),
                                  ImGuiSelectableFlags_SpanAllColumns |
                                      ImGuiSelectableFlags_AllowDoubleClick)) {
                clicked = c;
                // Double-click: this is the one to edit, so the timeline shows
                // it (§7.2).
                if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                    ctx_.app.Edit().SetTimelineClip(c);
            }
            if (c == current && ImGui::IsItemHovered() && !ImGui::IsDragDropActive())
                ImGui::SetTooltip("%s", i18n::tr("animations.current"));
            tops[animation ? 0 : 1].push_back(ImGui::GetItemRectMin().y);
            bottoms[animation ? 0 : 1].push_back(ImGui::GetItemRectMax().y);
            // A row drags to a new place among its kind (§7.10): the picked
            // rows of that kind together when it is one of them, else it alone.
            if (ImGui::BeginDragDropSource()) {
                dragRows_ = std::binary_search(picked_.begin(), picked_.end(), c)
                                ? OfKind(document, Picked(session), !animation)
                                : std::vector<u32>{c};
                ImGui::SetDragDropPayload(kRowsPayload, nullptr, 0);
                if (dragRows_.size() == 1) {
                    ImGui::TextUnformatted(document.clips[dragRows_.front()].name.c_str());
                } else {
                    char line[96];
                    std::snprintf(line, sizeof(line), i18n::tr("animations.picked"),
                                  static_cast<int>(dragRows_.size()));
                    ImGui::TextUnformatted(line);
                }
                ImGui::EndDragDropSource();
            }
            ImGui::TableNextColumn();
            ImGui::Text("%.3f", static_cast<double>(clip.duration));
            ImGui::TableNextColumn();
            if (animation && clip.looping)
                CheckMark();
            ImGui::TableNextColumn();
            if (animation)
                ImGui::Text("%.1f", static_cast<double>(wem::ClipMoveSpeed(clip)));
            ImGui::TableNextColumn();
            if (animation && sc2)
                ImGui::Text("%u", edit::Sc2FieldsOf(clip).frequency);
            else if (animation)
                ImGui::Text("%.0f", static_cast<double>(wem::ClipRarity(clip)));
            if (sc2) {
                ImGui::TableNextColumn();
                if (animation)
                    ImGui::Text("%u / %u", wem::ClipBlendIn(clip), wem::ClipBlendOut(clip));
            }
            ImGui::TableNextColumn();
            ImGui::Text("%u", edit::TrsKeyCount(document, model, c));
        };

        section("animations.section.sequences");
        for (u32 id = 0; id < clips.animations.size(); ++id)
            row(clips.animations[id], true, id);
        if (!clips.globalLoops.empty()) {
            section("animations.section.globals");
            for (const u32 c : clips.globalLoops)
                row(c, false, 0);
        }
        ImGui::PopStyleColor();
        const ImGuiPayload* dragged = ImGui::GetDragDropPayload();
        if (dragged && dragged->IsDataType(kRowsPayload) && !dragRows_.empty() &&
            edit::IsModelClip(document, model, dragRows_.front())) {
            const usize kind = edit::IsGlobalLoop(document.clips[dragRows_.front()]) ? 1 : 0;
            if (!tops[kind].empty())
                dropAt = DropBetween(tops[kind], bottoms[kind]);
        }
        ImGui::EndTable();
    }
    if (clicked != wem::kInvalidIndex)
        Click(clicked, order);
    if (dropAt) {
        const bool loops = edit::IsGlobalLoop(document.clips[dragRows_.front()]);
        std::vector<u32> moved =
            loops ? clips.animations : edit::MovedOrder(clips.animations, dragRows_, *dropAt);
        const std::vector<u32> tail =
            loops ? edit::MovedOrder(clips.globalLoops, dragRows_, *dropAt) : clips.globalLoops;
        moved.insert(moved.end(), tail.begin(), tail.end());
        Reorder(session, moved);
    }

    BuildCommands(session);
    ImGui::Separator();
    BuildFields(session);
}

void AnimationManager::CommitClipEdit(edit::EditSession& session, edit::EditStep step) {
    const bool renumbers = edit::RenumbersClips(step);
    session.Commit(std::move(step));
    if (renumbers)
        Renumbered(session);
}

void AnimationManager::CommitEach(edit::EditSession& session, const char* labelKey, const std::vector<u32>& clips,
                                  const std::function<edit::EditStep(u32)>& make) {
    const bool group = clips.size() > 1;
    if (group) {
        char label[160];
        i18n::Format(label, sizeof(label), "animations.undo.many", i18n::tr(labelKey),
                     static_cast<int>(clips.size()));
        session.BeginGroup(label);
    }
    for (const u32 c : clips)
        CommitClipEdit(session, make(c));
    if (group)
        session.EndGroup();
}

void AnimationManager::BuildCommands(edit::EditSession& session) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const std::vector<u32> picked = Picked(session);
    const std::vector<u32> animations = AnimationsOf(document, picked);
    const bool any = !picked.empty();

    const bool pressedNew = ImGui::Button(i18n::tr("animations.new"));
    if (shotHoldNew_)
        ImGui::OpenPopup("##animationnew", ImGuiPopupFlags_NoReopen);
    if (pressedNew || openNew_) {
        openNew_ = false;
        newName_.clear();
        newDuration_ = 1.0f;
        newKind_ = 0;
        newLooping_ = true;
        ImGui::OpenPopup("##animationnew");
    }
    BuildNewPopup(session);

    // A global loop runs its channels on its own clock and no other; a copy
    // would put each on a second one (§7.4). Picked among animations, the
    // loops are left out.
    ImGui::SameLine();
    ImGui::BeginDisabled(animations.empty());
    if (ImGui::Button(i18n::tr("animations.duplicate"))) {
        const usize before = document.clips.size();
        CommitEach(session, "animations.duplicate", animations, [&](u32 c) {
            char name[256];
            std::snprintf(name, sizeof(name), i18n::tr("animations.copy_suffix"), document.clips[c].name.c_str());
            return edit::EditStep(edit::DuplicateClip(document, model, c, name));
        });
        // The copies, appended, are what is picked now.
        if (document.clips.size() > before) {
            picked_.clear();
            for (usize c = before; c < document.clips.size(); ++c)
                picked_.push_back(static_cast<u32>(c));
            selected_ = picked_.back();
            anchor_ = picked_.front();
        }
    }
    ImGui::EndDisabled();
    if (any && animations.empty())
        Tip("animations.duplicate.global");

    ImGui::SameLine();
    ImGui::BeginDisabled(!any);
    if (ImGui::Button(i18n::tr("animations.reverse")))
        CommitEach(session, "animations.reverse", picked,
                   [&](u32 c) { return edit::EditStep(edit::ReverseClip(document, model, c)); });
    ImGui::EndDisabled();
    Tip("animations.reverse.tip");

    // Each side takes the other's motion. A loop's channels would move onto
    // channels the animations may key, a second clock under them (§7.9).
    ImGui::SameLine();
    ImGui::BeginDisabled(animations.empty());
    if (ImGui::Button(i18n::tr("animations.mirror")))
        ImGui::OpenPopup("##animationmirror");
    ImGui::EndDisabled();
    Tip(any && animations.empty() ? "animations.mirror.global" : "animations.mirror.tip");
    BuildMirrorPopup(session);

    // The cycle tools (EDIT_MODE_ANIMATION_NEXT_PLAN.md P2), beside Mirror:
    // each over the picked animations, which a global loop is not.
    ImGui::SameLine();
    ImGui::BeginDisabled(animations.empty());
    if (ImGui::Button(i18n::tr("animations.seamless")))
        ImGui::OpenPopup("##animationseamless");
    ImGui::EndDisabled();
    Tip("animations.seamless.tip");
    BuildSeamlessPopup(session);
    ImGui::SameLine();
    ImGui::BeginDisabled(animations.empty());
    if (ImGui::Button(i18n::tr("animations.offset_half")))
        ImGui::OpenPopup("##animationoffset");
    ImGui::EndDisabled();
    Tip("animations.offset_half.tip");
    BuildOffsetPopup(session);

    ImGui::SameLine();
    ImGui::BeginDisabled(!any);
    if (ImGui::Button(i18n::tr("animations.delete")))
        RequestDelete();
    ImGui::EndDisabled();
    if (confirmDelete_) {
        confirmDelete_ = false;
        ImGui::OpenPopup("##animationdelete");
    }
    BuildDeletePopup(session);

    // The picked rows one place up or down among their kind (§7.10), at the
    // row's end.
    const edit::TimelineClips listed = edit::ListTimelineClips(document, model);
    const std::vector<u32> list = listed.all();
    const auto nudged = [&](i32 step) {
        std::vector<u32> out = edit::NudgedOrder(listed.animations, picked, step);
        const std::vector<u32> loops = edit::NudgedOrder(listed.globalLoops, picked, step);
        out.insert(out.end(), loops.begin(), loops.end());
        return out;
    };
    const std::vector<u32> up = nudged(-1);
    const std::vector<u32> down = nudged(1);
    const ImGuiStyle& style = ImGui::GetStyle();
    const f32 arrows = ImGui::GetFrameHeight() * 2.0f + style.ItemSpacing.x;
    ImGui::SameLine();
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(ImGui::GetContentRegionAvail().x - arrows, 0.0f));
    ImGui::BeginDisabled(up == list);
    if (ImGui::ArrowButton("##clipup", ImGuiDir_Up))
        Reorder(session, up);
    ImGui::EndDisabled();
    Tip("animations.move_up.tip");
    ImGui::SameLine();
    ImGui::BeginDisabled(down == list);
    if (ImGui::ArrowButton("##clipdown", ImGuiDir_Down))
        Reorder(session, down);
    ImGui::EndDisabled();
    Tip("animations.move_down.tip");
}

void AnimationManager::BuildNewPopup(edit::EditSession& session) {
    if (!ImGui::BeginPopup("##animationnew"))
        return;
    static constexpr const char* kKinds[] = {"animations.kind.animation", "animations.kind.global"};
    if (ImGui::IsWindowAppearing())
        ImGui::SetKeyboardFocusHere();
    ImGui::SetNextItemWidth(ui::kSettingsFieldWidth);
    ImGui::InputText(i18n::tr("animations.name"), &newName_);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", i18n::tr("animations.name.tip"));
    ImGui::SetNextItemWidth(ui::kSettingsFieldWidth);
    ui::KeyCombo(i18n::tr("animations.kind"), newKind_, kKinds);

    // §10.8: what it starts from. A global loop starts empty: seeding one
    // with a pose would put a second clock under channels that have one.
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const edit::TimelineClips clips = edit::ListTimelineClips(document, model);
    const bool loop = newKind_ == 1;
    if (!edit::IsPoseSource(document, model, basedSource_))
        basedSource_ = clips.animations.empty() ? wem::kInvalidIndex : clips.animations.front();
    const bool sourced = !loop && basedSource_ != wem::kInvalidIndex;
    ImGui::BeginDisabled(loop || basedSource_ == wem::kInvalidIndex);
    ImGui::TextUnformatted(i18n::tr("animations.based_on"));
    ImGui::RadioButton(i18n::tr("animations.based_on.empty"), &basedOn_, 0);
    ImGui::RadioButton(i18n::tr("animations.based_on.copy"), &basedOn_, 1);
    ImGui::RadioButton(i18n::tr("animations.based_on.pose"), &basedOn_, 2);
    if (basedOn_ != 0 && basedSource_ != wem::kInvalidIndex) {
        ImGui::Indent();
        ImGui::SetNextItemWidth(ui::kSettingsFieldWidth);
        if (ImGui::BeginCombo("##basedsource", document.clips[basedSource_].name.c_str())) {
            for (const u32 clip : clips.animations) {
                ImGui::PushID(static_cast<int>(clip));
                if (ImGui::Selectable(document.clips[clip].name.c_str(), clip == basedSource_))
                    basedSource_ = clip;
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        if (basedOn_ == 2) {
            ImGui::SetNextItemWidth(ui::kSettingsFieldWidth);
            ImGui::InputInt(i18n::tr("animations.based_on.ms"), &basedMs_, 1, 33);
            basedMs_ = std::clamp(basedMs_, 0,
                                  static_cast<i32>(edit::ClipMs(document.clips[basedSource_])));
        }
        ImGui::Unindent();
    }
    ImGui::EndDisabled();

    // A copy takes its source's length and looping: that is what "copy" means,
    // and the row's own fields change them afterwards, one gesture each.
    const bool copying = sourced && basedOn_ == 1;
    ImGui::BeginDisabled(copying);
    ImGui::SetNextItemWidth(ui::kSettingsFieldWidth);
    ImGui::InputFloat(i18n::tr("animations.duration"), &newDuration_, 0.0f, 0.0f, "%.3f");
    newDuration_ = std::max(newDuration_, 0.001f);
    if (newKind_ == 0)
        ImGui::Checkbox(i18n::tr("animations.looping"), &newLooping_);
    ImGui::EndDisabled();
    if (edit::ClipNameTaken(session.Document(), session.ModelIndex(), wem::kInvalidIndex, newName_))
        ui::Warn(ui::kWarnAmber, i18n::tr("animations.name.duplicate"));

    ImGui::Separator();
    ImGui::BeginDisabled(newName_.empty());
    if (ImGui::Button(i18n::tr("animations.create"), ImVec2(ui::kDialogButtonWidth, 0.0f))) {
        edit::NewClip spec;
        spec.name = newName_;
        spec.duration = newDuration_;
        spec.globalLoop = newKind_ == 1;
        spec.looping = newLooping_;
        edit::ClipAddEdit add =
            copying ? edit::DuplicateClip(session.Document(), model, basedSource_, newName_)
            : sourced && basedOn_ == 2
                ? edit::AddClipFromPose(session.Document(), model, spec, basedSource_,
                                        static_cast<u32>(basedMs_))
                : edit::AddClip(session.Document(), model, spec);
        if (!add.empty()) {
            CommitClipEdit(session, std::move(add));
            selected_ = static_cast<u32>(session.Document().clips.size() - 1);
            picked_ = {selected_};
            anchor_ = selected_;
            // The new animation is the one to edit: the timeline shows it (§7.3).
            ctx_.app.Edit().SetTimelineClip(selected_);
        }
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button(i18n::tr("app.cancel"), ImVec2(ui::kDialogCancelWidth, 0.0f)))
        ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

void AnimationManager::BuildMirrorPopup(edit::EditSession& session) {
    if (!ImGui::BeginPopup("##animationmirror"))
        return;
    wem::Document& document = session.Document();
    const std::vector<u32> animations = AnimationsOf(document, Picked(session));
    ImGui::TextUnformatted(i18n::tr("animations.mirror.axis"));
    ImGui::SameLine();
    ImGui::RadioButton("X", &mirrorAxis_, 0);
    ImGui::SameLine();
    ImGui::RadioButton("Y", &mirrorAxis_, 1);
    ImGui::SameLine();
    ImGui::RadioButton("Z", &mirrorAxis_, 2);
    ui::WrappedTextDisabled(i18n::tr("animations.mirror.pairs"), ImGui::GetFontSize() * 24.0f);
    ImGui::Separator();
    ImGui::BeginDisabled(animations.empty());
    if (ImGui::Button(i18n::tr("animations.mirror"), ImVec2(ui::kDialogButtonWidth, 0.0f))) {
        // One entry for every picked animation, the pairs it declares with it.
        CommitClipEdit(session, edit::MirrorClips(document, session.ModelIndex(), animations,
                                                  static_cast<wem::skinning::MirrorAxis>(mirrorAxis_)));
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button(i18n::tr("app.cancel"), ImVec2(ui::kDialogCancelWidth, 0.0f)))
        ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

namespace {

/// "3.2° at Bone_Leg_L, 0.4 units": where a loop's last frame jumps to its first.
std::string SeamText(const wem::Model& model, const edit::LoopSeam& seam) {
    const std::string where =
        seam.node < model.nodes.size() ? model.nodes.nodes[seam.node].name : std::string();
    char line[256];
    i18n::Format(line, sizeof(line), "animations.seam", static_cast<double>(seam.degrees),
                 where.c_str(), static_cast<double>(seam.distance));
    return line;
}

} // namespace

void AnimationManager::BuildSeamlessPopup(edit::EditSession& session) {
    if (!ImGui::BeginPopup("##animationseamless"))
        return;
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const std::vector<u32> animations = AnimationsOf(document, Picked(session));
    ImGui::SetNextItemWidth(ui::kSettingsFieldWidth);
    ImGui::InputInt(i18n::tr("animations.seamless.blend"), &seamBlendMs_, 10, 100);
    seamBlendMs_ = std::clamp(seamBlendMs_, 0, 10000);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", i18n::tr("animations.seamless.blend.tip"));
    // Each row's seam now; after, it is none.
    ImGui::TextDisabled("%s", i18n::tr("animations.seamless.now"));
    for (const u32 c : animations) {
        const edit::LoopSeam seam = edit::MeasureSeam(document, model, c);
        const std::string line = i18n::Formatted("app.label_value", document.clips[c].name,
                                                 SeamText(document.models[model], seam));
        ImGui::BulletText("%s", line.c_str());
    }
    ImGui::Separator();
    ImGui::BeginDisabled(animations.empty());
    if (ImGui::Button(i18n::tr("animations.seamless.apply"), ImVec2(ui::kDialogButtonWidth, 0.0f))) {
        CommitEach(session, "animations.seamless", animations, [&](u32 c) {
            return edit::EditStep(edit::MakeSeamless(document, model, c, static_cast<u32>(seamBlendMs_)));
        });
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button(i18n::tr("app.cancel"), ImVec2(ui::kDialogCancelWidth, 0.0f)))
        ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

void AnimationManager::BuildOffsetPopup(edit::EditSession& session) {
    if (!ImGui::BeginPopup("##animationoffset"))
        return;
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const std::vector<u32> animations = AnimationsOf(document, Picked(session));
    ImGui::TextUnformatted(i18n::tr("animations.offset_half.side"));
    ImGui::SameLine();
    ImGui::RadioButton(i18n::tr("animations.offset_half.left"), &offsetSide_, 0);
    ImGui::SameLine();
    ImGui::RadioButton(i18n::tr("animations.offset_half.right"), &offsetSide_, 1);
    // The rig record says which nodes are on a side; without one there is
    // nothing to move.
    const wem::RigSide side = offsetSide_ == 0 ? wem::RigSide::Left : wem::RigSide::Right;
    const wem::NodeTree& tree = document.models[model].nodes;
    const bool sided = std::any_of(tree.nodes.begin(), tree.nodes.end(),
                                   [&](const wem::Node& node) { return !node.removed && node.rig.side == side; });
    if (!sided)
        ui::Warn(ui::kWarnAmber, i18n::tr("animations.offset_half.no_side"));
    ImGui::Separator();
    ImGui::BeginDisabled(animations.empty() || !sided);
    if (ImGui::Button(i18n::tr("animations.offset_half.apply"), ImVec2(ui::kDialogButtonWidth, 0.0f))) {
        CommitEach(session, "animations.offset_half", animations, [&](u32 c) {
            return edit::EditStep(edit::OffsetHalfCycle(document, model, c, side));
        });
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button(i18n::tr("app.cancel"), ImVec2(ui::kDialogCancelWidth, 0.0f)))
        ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

void AnimationManager::BuildDeletePopup(edit::EditSession& session) {
    if (!ImGui::BeginPopupModal("##animationdelete", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        return;
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const std::vector<u32> picked = Picked(session);
    if (picked.empty()) {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    u32 keys = 0;
    for (const u32 c : picked)
        keys += edit::TrsKeyCount(document, model, c);
    char line[320];
    if (picked.size() == 1)
        i18n::Format(line, sizeof(line), "animations.delete.confirm",
                     document.clips[picked[0]].name.c_str(), static_cast<int>(keys));
    else
        i18n::Format(line, sizeof(line), "animations.delete.confirm_many",
                     static_cast<int>(picked.size()), static_cast<int>(keys));
    ImGui::TextUnformatted(line);
    ImGui::Separator();
    if (ImGui::Button(i18n::tr("animations.delete"), ImVec2(ui::kDialogButtonWidth, 0.0f))) {
        DeletePicked(session, picked);
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button(i18n::tr("app.cancel"), ImVec2(ui::kDialogCancelWidth, 0.0f)))
        ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

void AnimationManager::BuildFields(edit::EditSession& session) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    if (!edit::IsModelClip(document, model, selected_))
        return;
    const std::vector<u32> picked = Picked(session);
    const std::vector<u32> animations = AnimationsOf(document, picked);
    const bool many = picked.size() > 1;
    const bool animation = !edit::IsGlobalLoop(document.clips[selected_]);
    // Each buffer follows the document except while its field is being typed
    // in, so an undo shows at once and a half-typed value is not overwritten.
    const bool fresh = fieldsClip_ != selected_;
    fieldsClip_ = selected_;
    const f32 width = ui::kSettingsFieldWidth;
    const auto following = [&](bool editing) { return fresh || !editing; };
    ImGui::PushID("animfields");

    // Name: committed on Enter or on leaving the field (§7.5). Several rows
    // have several names, so the line says how many are picked instead.
    if (many) {
        char line[96];
        std::snprintf(line, sizeof(line), i18n::tr("animations.picked"), static_cast<int>(picked.size()));
        ImGui::TextUnformatted(line);
    } else {
        if (following(nameEditing_))
            nameBuffer_ = document.clips[selected_].name;
        ImGui::SetNextItemWidth(width);
        ImGui::InputText(i18n::tr("animations.name"), &nameBuffer_);
        nameEditing_ = ImGui::IsItemActive();
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", i18n::tr("animations.name.tip"));
        if (ImGui::IsItemDeactivatedAfterEdit() && !nameBuffer_.empty() &&
            nameBuffer_ != document.clips[selected_].name)
            CommitClipEdit(session, edit::SetClipName(document, model, selected_, nameBuffer_));
        // StarCraft II's and Heroes' animation-name tokens (S6.0), each a word
        // of the name: "Attack", then "Spell" makes "Attack Spell".
        if (std::string named = nameBuffer_;
            ui::GameNamePicker(ctx_.app, "clipname", named, session.DrawnProfile(), edit::GameNameList::AnimTokens,
                               /*word=*/true) &&
            named != document.clips[selected_].name) {
            nameBuffer_ = named;
            CommitClipEdit(session, edit::SetClipName(document, model, selected_, named));
        }
        if (edit::ClipNameTaken(document, model, selected_, document.clips[selected_].name))
            ui::Warn(ui::kWarnAmber, i18n::tr("animations.name.duplicate"));
    }

    // Duration, applied to every picked row on Enter, with what a shorter one
    // costs said first; then what it does to the keys.
    if (following(durationEditing_))
        durationBuffer_ = document.clips[selected_].duration;
    ImGui::SetNextItemWidth(width);
    const bool entered = ImGui::InputFloat(i18n::tr("animations.duration"), &durationBuffer_, 0.0f, 0.0f,
                                           "%.3f", ImGuiInputTextFlags_EnterReturnsTrue);
    durationEditing_ = ImGui::IsItemActive();
    i32 mode = static_cast<i32>(durationMode_);
    const auto modeButton = [&](const char* key, const char* tip, edit::DurationMode value) {
        ImGui::SameLine();
        ImGui::RadioButton(Id(key).c_str(), &mode, static_cast<i32>(value));
        Tip(tip);
    };
    modeButton("animations.mode.extend", "animations.mode.extend.tip", edit::DurationMode::Extend);
    modeButton("animations.mode.stretch", "animations.mode.stretch.tip", edit::DurationMode::Stretch);
    modeButton("animations.mode.repeat", "animations.mode.repeat.tip", edit::DurationMode::Repeat);
    durationMode_ = static_cast<edit::DurationMode>(mode);
    const f32 pending = std::max(durationBuffer_, 0.001f);
    edit::DurationEffect effect;
    for (const u32 c : picked) {
        if (edit::Milliseconds(pending) == edit::ClipMs(document.clips[c]))
            continue;
        const edit::DurationEffect one = edit::PreviewDuration(document, model, c, pending, durationMode_);
        effect.erased += one.erased;
        effect.merged += one.merged;
    }
    char line[160];
    if (effect.erased) {
        std::snprintf(line, sizeof(line), i18n::tr("animations.trim_warning"), static_cast<int>(effect.erased));
        ui::Warn(ui::kWarnAmber, line);
    }
    if (effect.merged) {
        std::snprintf(line, sizeof(line), i18n::tr("animations.merge_warning"), static_cast<int>(effect.merged));
        ui::Warn(ui::kWarnAmber, line);
    }
    // How often the row whose fields show plays in the new length.
    const u32 was = edit::ClipMs(document.clips[selected_]);
    if (durationMode_ == edit::DurationMode::Repeat && was > 0 && edit::Milliseconds(pending) > was) {
        std::snprintf(line, sizeof(line), i18n::tr("animations.repeat_count"),
                      static_cast<double>(edit::Milliseconds(pending)) / static_cast<double>(was));
        ImGui::TextDisabled("%s", line);
    }
    if (entered)
        CommitEach(session, "animations.duration", picked, [&](u32 c) {
            return edit::EditStep(edit::SetClipDuration(document, model, c, pending, durationMode_));
        });

    // Looping, move speed and rarity: the animations' own properties, set on
    // every picked one. They touch no key and do not detach it (§7.5).
    if (animation) {
        const bool looping = document.clips[selected_].looping;
        const bool mixed = std::any_of(animations.begin(), animations.end(),
                                       [&](u32 c) { return document.clips[c].looping != looping; });
        bool shown = looping && !mixed;
        ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, mixed);
        if (ImGui::Checkbox(Id("animations.looping").c_str(), &shown))
            CommitEach(session, "animations.looping", animations,
                       [&](u32 c) { return edit::EditStep(edit::SetClipLooping(document, model, c, shown)); });
        ImGui::PopItemFlag();
        // Where the loop's last frame jumps to its first (P2), read again only
        // after an edit.
        if (looping && !many) {
            if (seamClip_ != selected_ || seamGeneration_ != session.Generation()) {
                const edit::LoopSeam seam = edit::MeasureSeam(document, model, selected_);
                seamClip_ = selected_;
                seamGeneration_ = session.Generation();
                seamDegrees_ = seam.degrees;
                seamDistance_ = seam.distance;
                seamNode_ = seam.node;
            }
            edit::LoopSeam seam;
            seam.degrees = seamDegrees_;
            seam.distance = seamDistance_;
            seam.node = seamNode_;
            ImGui::TextDisabled("%s", SeamText(document.models[model], seam).c_str());
            Tip("animations.seam.tip");
        }

        if (following(speedEditing_))
            moveSpeed_ = wem::ClipMoveSpeed(document.clips[selected_]);
        ImGui::SetNextItemWidth(width);
        ImGui::InputFloat(i18n::tr("animations.move_speed"), &moveSpeed_, 0.0f, 0.0f, "%.1f");
        speedEditing_ = ImGui::IsItemActive();
        if (ImGui::IsItemDeactivatedAfterEdit())
            CommitEach(session, "animations.move_speed", animations, [&](u32 c) {
                return edit::EditStep(edit::SetClipMoveSpeed(document, model, c, moveSpeed_));
            });

        // StarCraft II's sequences state a frequency instead, with its fields
        // below.
        const bool sc2 = wem::IsStarCraft(session.DrawnProfile());
        if (!sc2) {
            if (following(rarityEditing_))
                rarity_ = wem::ClipRarity(document.clips[selected_]);
            ImGui::SetNextItemWidth(width);
            ImGui::InputFloat(i18n::tr("animations.rarity"), &rarity_, 0.0f, 0.0f, "%.2f");
            rarityEditing_ = ImGui::IsItemActive();
            if (ImGui::IsItemDeactivatedAfterEdit())
                CommitEach(session, "animations.rarity", animations, [&](u32 c) {
                    return edit::EditStep(edit::SetClipRarity(document, model, c, rarity_));
                });
        }

        // Warcraft III blends every switch over one time, the model's: the
        // field sets it on every animation, picked or not.
        if (!sc2 && wem::GameOf(session.DrawnProfile()) == wem::Game::Warcraft) {
            const u32 blend = wem::ModelBlendIn(document, model);
            int typed = static_cast<int>(blend);
            ImGui::SetNextItemWidth(width);
            if (ImGui::InputInt(i18n::tr("animations.blend_time"), &typed, 10, 50,
                                ImGuiInputTextFlags_EnterReturnsTrue) &&
                typed >= 0 && static_cast<u32>(typed) != blend)
                CommitClipEdit(session, edit::SetModelBlend(document, model, static_cast<u32>(typed)));
            Tip("animations.blend_time.tip");
        }

        // What StarCraft II's sequences hold beside them (S6.4), set on every
        // picked animation, each keeping its other fields.
        if (sc2) {
            const edit::Sc2SequenceFields shown = edit::Sc2FieldsOf(document.clips[selected_]);
            const auto commit = [&](const char* label, auto&& change) {
                CommitEach(session, label, animations, [&](u32 c) {
                    edit::Sc2SequenceFields fields = edit::Sc2FieldsOf(document.clips[c]);
                    change(fields);
                    return edit::EditStep(edit::SetClipSc2Fields(document, model, c, fields));
                });
            };
            bool global = shown.alwaysGlobal;
            if (ImGui::Checkbox(i18n::tr("animations.always_global"), &global))
                commit("animations.always_global", [&](edit::Sc2SequenceFields& f) { f.alwaysGlobal = global; });
            Tip("animations.always_global.tip");
            bool previewer = shown.globalInPreviewer;
            if (ImGui::Checkbox(i18n::tr("animations.global_previewer"), &previewer))
                commit("animations.global_previewer",
                       [&](edit::Sc2SequenceFields& f) { f.globalInPreviewer = previewer; });
            Tip("animations.global_previewer.tip");
            const auto number = [&](const char* key, const char* tip, u32 value, auto&& change) {
                int typed = static_cast<int>(value);
                ImGui::SetNextItemWidth(width);
                if (ImGui::InputInt(i18n::tr(key), &typed, 1, 10, ImGuiInputTextFlags_EnterReturnsTrue) &&
                    typed >= 0 && static_cast<u32>(typed) != value)
                    commit(key, [&](edit::Sc2SequenceFields& f) { change(f, static_cast<u32>(typed)); });
                Tip(tip);
            };
            number("animations.blend_in", "animations.blend_in.tip", shown.blendInMs,
                   [](edit::Sc2SequenceFields& f, u32 v) { f.blendInMs = v; });
            number("animations.blend_out", "animations.blend_out.tip", shown.blendOutMs,
                   [](edit::Sc2SequenceFields& f, u32 v) { f.blendOutMs = v; });
            number("animations.frequency", "animations.frequency.tip", shown.frequency,
                   [](edit::Sc2SequenceFields& f, u32 v) { f.frequency = v; });
            number("animations.replay_start", "animations.replay.tip", shown.replayStart,
                   [](edit::Sc2SequenceFields& f, u32 v) { f.replayStart = v; });
            number("animations.replay_end", "animations.replay.tip", shown.replayEnd,
                   [](edit::Sc2SequenceFields& f, u32 v) { f.replayEnd = v; });
        }
    }

    // The kind is chosen when the clip is made (§7.3).
    const std::string kind = i18n::Formatted(
        "app.label_value", i18n::tr("animations.kind"),
        i18n::tr(animation ? "animations.kind.animation" : "animations.kind.global"));
    ImGui::TextDisabled("%s", kind.c_str());
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", i18n::tr("animations.kind.fixed"));

    // How its keys are read, which only a conversion changes
    // (WEM_ANIMATION_RUNTIME_DESIGN.md §3.7).
    const wem::ReadRule rule = document.clips[selected_].readRule;
    const std::string readAs =
        i18n::Formatted("app.label_value", i18n::tr("animations.read_as"),
                        i18n::tr(rule == wem::ReadRule::Sc2   ? "animations.read_as.sc2"
                                 : rule == wem::ReadRule::Wow ? "animations.read_as.wow"
                                                              : "animations.read_as.wc3"));
    ImGui::TextDisabled("%s", readAs.c_str());
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", i18n::tr("animations.read_as.tip"));
    // An animation an `.m3a` beside the model supplied (S6.7): the export
    // writes it into the `.m3`.
    if (document.clips[selected_].native.value("external", 0) != 0) {
        const std::string& file = document.clips[selected_].native.text("external");
        char line[320];
        std::snprintf(line, sizeof(line), i18n::tr("animations.external"), file.empty() ? "-" : file.c_str());
        ImGui::TextDisabled("%s", line);
        Tip("animations.external.tip");
    }
    ImGui::PopID();
}

} // namespace whiteout::flakes

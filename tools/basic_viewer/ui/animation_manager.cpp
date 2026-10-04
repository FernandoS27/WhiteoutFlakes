#include "ui/animation_manager.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/anim_edits.h"
#include "edit/anim_pose.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "imgui_window_chrome.h"
#include "localization.h"
#include "ui/ui_context.h"
#include "ui/ui_metrics.h"
#include "ui/widgets.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cstdio>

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

} // namespace

AnimationManager::AnimationManager(UiContext& ctx) : ctx_(ctx) {}

void AnimationManager::Open() {
    open_ = true;
    const edit::EditSession* session = ctx_.app.Edit().Session();
    session_ = session;
    selected_ = session ? session->Timeline().clip : wem::kInvalidIndex;
}

void AnimationManager::OpenForShot(u32 clip) {
    Open();
    selected_ = clip;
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
    // Drawn only in Animations, like the Curve Editor; it keeps its row while
    // hidden.
    if (state.workspace != Workspace::Animations)
        return;
    // An animation added or removed renumbers the clips: the selected row is
    // read again (§8.2).
    if (session->ClipNumbering() != clipNumbering_) {
        clipNumbering_ = session->ClipNumbering();
        if (!edit::IsModelClip(session->Document(), session->ModelIndex(), selected_))
            selected_ = session->Timeline().clip;
        fieldsClip_ = wem::kInvalidIndex;
    }

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(ui::kAnimationManagerWidth, ui::kAnimationManagerHeight),
                             ImGuiCond_Appearing);
    char title[128];
    std::snprintf(title, sizeof(title), "%s###animationmanager", i18n::tr("animations.title"));
    if (ui::BeginToolWindow(title, &open_))
        BuildTable(*session);
    ImGui::End();
}

void AnimationManager::BuildTable(edit::EditSession& session) {
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const edit::TimelineClips clips = edit::ListTimelineClips(document, model);
    if (!edit::IsModelClip(document, model, selected_))
        selected_ = !clips.animations.empty()    ? clips.animations.front()
                    : !clips.globalLoops.empty() ? clips.globalLoops.front()
                                                 : wem::kInvalidIndex;

    // The commands and the selected row's fields go under the table; the table
    // takes the rest.
    const f32 footer = ImGui::GetFrameHeightWithSpacing() * 8.5f;
    constexpr ImGuiTableFlags kFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
                                       ImGuiTableFlags_BordersOuterH | ImGuiTableFlags_ScrollY |
                                       ImGuiTableFlags_SizingStretchProp;
    if (ImGui::BeginTable("##clips", 6, kFlags, ImVec2(0.0f, -footer))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn(i18n::tr("animations.col.name"), ImGuiTableColumnFlags_None, 3.0f);
        ImGui::TableSetupColumn(i18n::tr("animations.col.duration"), ImGuiTableColumnFlags_None, 1.2f);
        ImGui::TableSetupColumn(i18n::tr("animations.col.looping"), ImGuiTableColumnFlags_None, 1.0f);
        ImGui::TableSetupColumn(i18n::tr("animations.col.move_speed"), ImGuiTableColumnFlags_None, 1.2f);
        ImGui::TableSetupColumn(i18n::tr("animations.col.rarity"), ImGuiTableColumnFlags_None, 1.0f);
        ImGui::TableSetupColumn(i18n::tr("animations.col.keys"), ImGuiTableColumnFlags_None, 0.9f);
        ImGui::TableHeadersRow();

        const u32 current = session.Timeline().clip;
        const auto section = [](const char* key) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextDisabled("%s", i18n::tr(key));
        };
        const auto row = [&](u32 c, bool animation) {
            const wem::Clip& clip = document.clips[c];
            ImGui::TableNextRow();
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
            if (ImGui::Selectable(label, c == selected_,
                                  ImGuiSelectableFlags_SpanAllColumns |
                                      ImGuiSelectableFlags_AllowDoubleClick)) {
                selected_ = c;
                // Double-click: this is the one to edit, so the timeline shows
                // it (§7.2).
                if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                    ctx_.app.Edit().SetTimelineClip(c);
            }
            if (c == current && ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", i18n::tr("animations.current"));
            ImGui::TableNextColumn();
            ImGui::Text("%.3f", static_cast<double>(clip.duration));
            ImGui::TableNextColumn();
            if (animation && clip.looping)
                CheckMark();
            ImGui::TableNextColumn();
            if (animation)
                ImGui::Text("%.1f", static_cast<double>(wem::ClipMoveSpeed(clip)));
            ImGui::TableNextColumn();
            if (animation)
                ImGui::Text("%.0f", static_cast<double>(wem::ClipRarity(clip)));
            ImGui::TableNextColumn();
            ImGui::Text("%u", edit::TrsKeyCount(document, model, c));
        };

        section("animations.section.sequences");
        for (const u32 c : clips.animations)
            row(c, true);
        if (!clips.globalLoops.empty()) {
            section("animations.section.globals");
            for (const u32 c : clips.globalLoops)
                row(c, false);
        }
        ImGui::EndTable();
    }

    BuildCommands(session);
    ImGui::Separator();
    BuildFields(session);
}

void AnimationManager::CommitClipEdit(edit::EditSession& session, edit::EditStep step) {
    session.Commit(std::move(step));
}

void AnimationManager::BuildCommands(edit::EditSession& session) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const bool valid = edit::IsModelClip(document, model, selected_);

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
    // would put each on a second one (§7.4).
    ImGui::SameLine();
    const bool loop = valid && edit::IsGlobalLoop(document.clips[selected_]);
    ImGui::BeginDisabled(!valid || loop);
    if (ImGui::Button(i18n::tr("animations.duplicate"))) {
        char name[256];
        std::snprintf(name, sizeof(name), i18n::tr("animations.copy_suffix"),
                      document.clips[selected_].name.c_str());
        edit::ClipAddEdit add = edit::DuplicateClip(document, model, selected_, name);
        if (!add.empty()) {
            CommitClipEdit(session, std::move(add));
            selected_ = static_cast<u32>(document.clips.size() - 1);
        }
    }
    ImGui::EndDisabled();
    if (loop && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", i18n::tr("animations.duplicate.global"));

    ImGui::SameLine();
    ImGui::BeginDisabled(!valid);
    if (ImGui::Button(i18n::tr("animations.reverse")))
        CommitClipEdit(session, edit::ReverseClip(document, model, selected_));
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", i18n::tr("animations.reverse.tip"));

    ImGui::SameLine();
    ImGui::BeginDisabled(!valid);
    if (ImGui::Button(i18n::tr("animations.delete"))) {
        // Asked only when there is something to lose (§7.6).
        if (edit::TrsKeyCount(document, model, selected_) > 0)
            confirmDelete_ = true;
        else
            CommitClipEdit(session, edit::RemoveClip(document, model, selected_));
    }
    ImGui::EndDisabled();
    if (confirmDelete_) {
        confirmDelete_ = false;
        ImGui::OpenPopup("##animationdelete");
    }
    BuildDeletePopup(session);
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

void AnimationManager::BuildDeletePopup(edit::EditSession& session) {
    if (!ImGui::BeginPopupModal("##animationdelete", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        return;
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    if (!edit::IsModelClip(document, model, selected_)) {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    char line[320];
    std::snprintf(line, sizeof(line), i18n::tr("animations.delete.confirm"),
                  document.clips[selected_].name.c_str(),
                  static_cast<int>(edit::TrsKeyCount(document, model, selected_)));
    ImGui::TextUnformatted(line);
    ImGui::Separator();
    if (ImGui::Button(i18n::tr("animations.delete"), ImVec2(ui::kDialogButtonWidth, 0.0f))) {
        CommitClipEdit(session, edit::RemoveClip(document, model, selected_));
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
    const bool animation = !edit::IsGlobalLoop(document.clips[selected_]);
    // Each buffer follows the document except while its field is being typed
    // in, so an undo shows at once and a half-typed value is not overwritten.
    const bool fresh = fieldsClip_ != selected_;
    fieldsClip_ = selected_;
    const f32 width = ui::kSettingsFieldWidth;
    const auto following = [&](bool editing) { return fresh || !editing; };
    ImGui::PushID("animfields");

    // Name: committed on Enter or on leaving the field (§7.5).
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
    if (edit::ClipNameTaken(document, model, selected_, document.clips[selected_].name))
        ui::Warn(ui::kWarnAmber, i18n::tr("animations.name.duplicate"));

    // Duration, applied on Enter, with what a shorter one costs said first.
    if (following(durationEditing_))
        durationBuffer_ = document.clips[selected_].duration;
    ImGui::SetNextItemWidth(width);
    const bool entered = ImGui::InputFloat(i18n::tr("animations.duration"), &durationBuffer_, 0.0f, 0.0f,
                                           "%.3f", ImGuiInputTextFlags_EnterReturnsTrue);
    durationEditing_ = ImGui::IsItemActive();
    ImGui::SameLine();
    ImGui::Checkbox(i18n::tr("animations.stretch"), &stretch_);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", i18n::tr("animations.stretch.tip"));
    const f32 pending = std::max(durationBuffer_, 0.001f);
    if (edit::Milliseconds(pending) != edit::ClipMs(document.clips[selected_])) {
        const edit::DurationEffect effect =
            edit::PreviewDuration(document, model, selected_, pending, stretch_);
        char line[160];
        if (effect.erased) {
            std::snprintf(line, sizeof(line), i18n::tr("animations.trim_warning"),
                          static_cast<int>(effect.erased));
            ui::Warn(ui::kWarnAmber, line);
        }
        if (effect.merged) {
            std::snprintf(line, sizeof(line), i18n::tr("animations.merge_warning"),
                          static_cast<int>(effect.merged));
            ui::Warn(ui::kWarnAmber, line);
        }
    }
    if (entered)
        CommitClipEdit(session, edit::SetClipDuration(document, model, selected_, pending, stretch_));

    // Looping, move speed and rarity: the animation's own properties. They
    // touch no key and do not detach it (§7.5).
    if (animation) {
        bool looping = document.clips[selected_].looping;
        if (ImGui::Checkbox(i18n::tr("animations.looping"), &looping))
            CommitClipEdit(session, edit::SetClipLooping(document, model, selected_, looping));

        if (following(speedEditing_))
            moveSpeed_ = wem::ClipMoveSpeed(document.clips[selected_]);
        ImGui::SetNextItemWidth(width);
        ImGui::InputFloat(i18n::tr("animations.move_speed"), &moveSpeed_, 0.0f, 0.0f, "%.1f");
        speedEditing_ = ImGui::IsItemActive();
        if (ImGui::IsItemDeactivatedAfterEdit())
            CommitClipEdit(session, edit::SetClipMoveSpeed(document, model, selected_, moveSpeed_));

        if (following(rarityEditing_))
            rarity_ = wem::ClipRarity(document.clips[selected_]);
        ImGui::SetNextItemWidth(width);
        ImGui::InputFloat(i18n::tr("animations.rarity"), &rarity_, 0.0f, 0.0f, "%.2f");
        rarityEditing_ = ImGui::IsItemActive();
        if (ImGui::IsItemDeactivatedAfterEdit())
            CommitClipEdit(session, edit::SetClipRarity(document, model, selected_, rarity_));
    }

    // The kind is chosen when the clip is made (§7.3).
    ImGui::TextDisabled("%s: %s", i18n::tr("animations.kind"),
                        i18n::tr(animation ? "animations.kind.animation" : "animations.kind.global"));
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", i18n::tr("animations.kind.fixed"));

    // How its keys are read, which only a conversion changes
    // (WEM_ANIMATION_RUNTIME_DESIGN.md §3.7).
    const wem::ReadRule rule = document.clips[selected_].readRule;
    ImGui::TextDisabled("%s: %s", i18n::tr("animations.read_as"),
                        i18n::tr(rule == wem::ReadRule::Sc2   ? "animations.read_as.sc2"
                                 : rule == wem::ReadRule::Wow ? "animations.read_as.wow"
                                                              : "animations.read_as.wc3"));
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", i18n::tr("animations.read_as.tip"));
    ImGui::PopID();
}

} // namespace whiteout::flakes

#include "ui/profile_panel.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/profile_edits.h"
#include "export/sc2_corn_build.h"
#include "io/wem/wem_profiles.h"
#include "localization.h"
#include "ui/hotkeys.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"
#include "ui/workspace_layout.h"

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

const char* T(const char* key) {
    return i18n::tr(key);
}

/// A command that says why when it is refused, rather than greying out mute.
bool CommandButton(const char* labelKey, const char* tipKey, edit::ProfileRefusal refusal) {
    ImGui::BeginDisabled(refusal != edit::ProfileRefusal::None);
    const bool pressed = ImGui::Button(T(labelKey));
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", T(refusal == edit::ProfileRefusal::None ? tipKey
                                                                         : edit::ProfileRefusalKey(refusal)));
    return pressed && refusal == edit::ProfileRefusal::None;
}

void Line(const char* formatKey, int value) {
    char line[160];
    std::snprintf(line, sizeof(line), T(formatKey), value);
    ImGui::TextUnformatted(line);
}

void Note(const char* key) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", T(key));
    ImGui::PopStyleColor();
}

} // namespace

ProfilePanel::ProfilePanel(UiContext& ctx) : ctx_(ctx) {}

wem::ProfileId ProfilePanel::Selected(const edit::EditSession& session) const {
    return edit::WorkspaceProfile(selected_) ? selected_ : session.Profile();
}

wem::ProfileId ProfilePanel::DeriveSource(const edit::EditSession& session) const {
    return edit::WorkspaceProfile(from_) && session.Document().carries(from_) ? from_ : session.Profile();
}

void ProfilePanel::Build() {
    ViewerApp& app = ctx_.app;
    const DocumentState& state = app.Documents().ActiveState();
    edit::EditSession* session = app.Edit().Session();
    if (state.mode != ViewerMode::Edit || state.workspace != Workspace::Profiles || !session)
        return;
    // The Save the Add asked for has run: made where it gave the model a folder.
    if (addAfterSave_ && !ctx_.saveRequested) {
        addAfterSave_ = false;
        if (app.Edit().WritesBeside()) {
            edit::CrossingChoices choices;
            choices.textures = savedTextures_;
            choices.particles = savedParticles_;
            app.Edit().AddProfile(crossProfile_, crossFrom_, &choices);
        }
    }

    // The Nodes inspector's frame: the panels are never up together.
    if (ui::BeginSidePanel(app, Workspace::Profiles, T("ribbon.mode.profiles"))) {
        Note("profiles.panel.intro");
        ImGui::Spacing();
        BuildList(*session);
        ImGui::Spacing();
        BuildDetails(*session);
        ImGui::Spacing();
        ImGui::Separator();
        Note("profiles.panel.independent");
    }
    ImGui::End();
    BuildCrossPopup(*session);
}

void ProfilePanel::RequestAdd(wem::ProfileId profile, wem::ProfileId from) {
    // Asked wherever the crossing bakes; Classic made from StarCraft does not.
    const bool toWc3 = wem::IsWc3Hd(profile) && wem::IsStarCraft(from);
    if (!toWc3 && !(wem::IsStarCraft(profile) && wem::IsWc3(from))) {
        ctx_.app.Edit().AddProfile(profile, from);
        return;
    }
    crossRequested_ = true;
    crossProfile_ = profile;
    crossFrom_ = from;
}

void ProfilePanel::BuildCrossPopup(edit::EditSession& session) {
    if (crossRequested_) {
        ImGui::OpenPopup("##profile.cross");
        crossRequested_ = false;
    }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal("##profile.cross", nullptr,
                                ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings))
        return;
    ViewerApp& app = ctx_.app;
    char title[256];
    std::snprintf(title, sizeof(title), T("profiles.cross.title"), T(edit::ProfileNameKey(crossProfile_)),
                  T(edit::ProfileNameKey(crossFrom_)));
    ImGui::TextUnformatted(title);
    ImGui::Separator();
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 26.0f);
    // StarCraft made from Warcraft III bakes maps alone: no particles to build.
    const bool toWc3 = wem::IsWc3(crossProfile_);
    Note(toWc3 ? "profiles.cross.prompt" : "profiles.cross.prompt_sc2");
    ImGui::Spacing();
    // Both write beside the model; one with no folder is saved first.
    const bool beside = app.Edit().WritesBeside();
    bool textures = crossTextures_;
    if (ImGui::Checkbox(T("profiles.cross.textures"), &textures))
        crossTextures_ = textures;
    Note(toWc3 ? "profiles.cross.textures_hint" : "profiles.cross.textures_hint_sc2");
    bool particles = false;
    if (toWc3) {
        ImGui::Spacing();
        const bool systems = CarriesSc2Emitters(session.Document());
        particles = systems && crossParticles_;
        ImGui::BeginDisabled(!systems);
        if (ImGui::Checkbox(T("profiles.cross.particles"), &particles))
            crossParticles_ = particles;
        ImGui::EndDisabled();
        Note(systems ? "dialog.mdx.particles_sc2_hint" : "profiles.cross.no_systems");
    }
    if (!beside)
        Note("profiles.cross.no_folder");
    ImGui::PopTextWrapPos();
    ImGui::Separator();
    const bool confirm = ImGui::Button(T("profiles.add"), ImVec2(ui::kDialogButtonWidth, 0.0f)) ||
                         hotkeys::Pressed(hotkeys::Hotkey::Apply);
    ImGui::SameLine();
    const bool cancel =
        ImGui::Button(T("app.cancel"), ImVec2(ui::kDialogCancelWidth, 0.0f)) || hotkeys::Pressed(hotkeys::Hotkey::Cancel);
    if (confirm && !beside && (textures || particles)) {
        addAfterSave_ = true;
        savedTextures_ = textures;
        savedParticles_ = particles;
        ctx_.saveRequested = true;
    } else if (confirm) {
        edit::CrossingChoices choices;
        choices.textures = textures;
        choices.particles = particles;
        app.Edit().AddProfile(crossProfile_, crossFrom_, &choices);
    }
    if (confirm || cancel)
        ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

void ProfilePanel::BuildList(edit::EditSession& session) {
    ViewerApp& app = ctx_.app;
    const std::vector<edit::ProfileRow> rows =
        edit::ProfileRows(session.Document(), session.ModelIndex(), session.Profile());
    const wem::ProfileId selected = Selected(session);
    constexpr ImGuiTableFlags kTable =
        ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit;
    if (!ImGui::BeginTable("##profiles", 3, kTable))
        return;
    ImGui::TableSetupColumn(T("profiles.col.profile"), ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn(T("profiles.col.state"), ImGuiTableColumnFlags_WidthFixed);
    ImGui::TableSetupColumn(T("profiles.col.materials"), ImGuiTableColumnFlags_WidthFixed);
    ImGui::TableHeadersRow();
    wem::ProfileId activate = wem::ProfileId::Count;
    for (const edit::ProfileRow& row : rows) {
        ImGui::TableNextRow();
        ImGui::PushID(static_cast<int>(row.profile));
        if (!row.carried)
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TableNextColumn();
        if (ImGui::Selectable(T(edit::ProfileNameKey(row.profile)), row.profile == selected,
                              ImGuiSelectableFlags_SpanAllColumns |
                                  ImGuiSelectableFlags_AllowDoubleClick)) {
            selected_ = row.profile;
            // A double click is Make Active, where Make Active would be taken.
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                activate = row.profile;
        }
        ImGui::TableNextColumn();
        if (row.active) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_CheckMark));
            ImGui::TextUnformatted(T("profiles.state.active"));
            ImGui::PopStyleColor();
        } else {
            ImGui::TextUnformatted(T(row.carried ? "profiles.state.carried" : "profiles.state.absent"));
        }
        ImGui::TableNextColumn();
        if (row.carried)
            ImGui::Text("%u", row.materials);
        else
            ImGui::TextUnformatted("-");
        if (!row.carried)
            ImGui::PopStyleColor();
        ImGui::PopID();
    }
    ImGui::EndTable();
    if (activate != wem::ProfileId::Count &&
        edit::CanActivateProfile(session.Document(), activate, session.Profile()) ==
            edit::ProfileRefusal::None)
        app.Edit().ActivateProfile(activate);
}

void ProfilePanel::BuildDetails(edit::EditSession& session) {
    ViewerApp& app = ctx_.app;
    const wem::Document& document = session.Document();
    const wem::ProfileId profile = Selected(session);
    const std::vector<edit::ProfileRow> rows =
        edit::ProfileRows(document, session.ModelIndex(), session.Profile());
    const auto found = std::find_if(rows.begin(), rows.end(),
                                    [&](const edit::ProfileRow& row) { return row.profile == profile; });
    if (found == rows.end())
        return;
    const edit::ProfileRow& row = *found;

    ImGui::SeparatorText(T(edit::ProfileNameKey(profile)));
    if (row.carried) {
        Line("profiles.detail.materials", static_cast<int>(row.materials));
        Line("profiles.detail.sections", static_cast<int>(row.sections));
        Line("profiles.detail.channels", static_cast<int>(row.channels));
        if (const u32 version = io::MdxVersionForWemProfile(profile))
            Line("profiles.detail.written", static_cast<int>(version));
        else if (const u32 m3 = io::M3VersionForWemProfile(profile))
            Line("profiles.detail.written_m3", static_cast<int>(m3));
        else
            Note("profiles.detail.written.none");
        if (row.isDefault)
            Note("profiles.detail.default");
    } else {
        Note("profiles.state.absent");
    }
    if (profile == wem::ProfileId::Generic)
        Note("profiles.detail.generic");
    if (profile == wem::ProfileId::Wc3Definitive)
        Note("profiles.detail.definitive");
    ImGui::Spacing();

    if (!row.carried) {
        // Only a carried profile can be derived from; the list offers the
        // editor's three, the ones this workspace can speak for.
        const wem::ProfileId from = DeriveSource(session);
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.6f);
        if (ImGui::BeginCombo(T("profiles.derive_from"), T(edit::ProfileNameKey(from)))) {
            for (const wem::ProfileId source : edit::kWorkspaceProfiles) {
                if (!document.carries(source))
                    continue;
                if (ImGui::Selectable(T(edit::ProfileNameKey(source)), source == from))
                    from_ = source;
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", T("profiles.derive_from.tip"));
        if (wem::IsStarCraft(profile) && wem::IsWc3(from))
            Note("profiles.detail.crosses");
        else if (wem::IsWc3(profile) && wem::IsStarCraft(from))
            Note("profiles.detail.crosses_wc3");
        if (CommandButton("profiles.add", "profiles.add.tip", edit::CanAddProfile(document, profile, from)))
            RequestAdd(profile, from);
        // Reforged and Definitive hold the same materials, so one is made of
        // the other by name alone, and so do StarCraft II and Heroes: offered
        // where there is one to rename. On its own line: the label names a
        // profile, and is long in any catalog.
        if (const wem::ProfileId twin = edit::ConvertSource(document, profile); twin != wem::ProfileId::Count) {
            char label[160];
            std::snprintf(label, sizeof(label), T("profiles.convert"), T(edit::ProfileNameKey(twin)));
            if (ImGui::Button(label))
                app.Edit().ConvertProfile(profile);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", T(wem::IsStarCraft(profile) ? "profiles.convert.tip_game"
                                                                    : "profiles.convert.tip"));
        }
        return;
    }
    // What Make Active will do, said before it is pressed: across games it is
    // a conversion, or the undo of the one that left this profile.
    if (wem::GameOf(profile) != wem::GameOf(document.defaultProfile) && profile != wem::ProfileId::Generic) {
        const bool back = edit::CursorBeforeMove(session, profile) != edit::kNoMove;
        Note(back ? "profiles.detail.moves_back" : "profiles.detail.moves");
        if (!back && edit::MoveRestatesRig(document, profile))
            Note("profiles.detail.restates");
    }
    if (CommandButton("profiles.activate", "profiles.activate.tip",
                      edit::CanActivateProfile(document, profile, session.Profile())))
        app.Edit().ActivateProfile(profile);
    ImGui::SameLine();
    if (CommandButton("profiles.delete", "profiles.delete.tip",
                      edit::CanRemoveProfile(document, profile, session.Profile())))
        app.Edit().RemoveProfile(profile);
}

} // namespace whiteout::flakes

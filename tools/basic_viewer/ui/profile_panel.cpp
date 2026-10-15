#include "ui/profile_panel.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/profile_edits.h"
#include "io/wem/wem_profiles.h"
#include "localization.h"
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
        if (CommandButton("profiles.add", "profiles.add.tip", edit::CanAddProfile(document, profile, from)))
            app.Edit().AddProfile(profile, from);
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
    if (CommandButton("profiles.activate", "profiles.activate.tip",
                      edit::CanActivateProfile(document, profile, session.Profile())))
        app.Edit().ActivateProfile(profile);
    ImGui::SameLine();
    if (CommandButton("profiles.delete", "profiles.delete.tip",
                      edit::CanRemoveProfile(document, profile, session.Profile())))
        app.Edit().RemoveProfile(profile);
}

} // namespace whiteout::flakes

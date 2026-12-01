// The Profiles workspace's ribbon group: Add, Make Active and Delete, on the
// panel's row.

#include "ui/workspaces/profiles/profiles_workspace.h"

#include "app/viewer_app.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/profile_edits.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "ui/ribbon_kit.h"
#include "ui/workspaces/profiles/profile_panel.h"

#include <imgui.h>

#include <array>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

using ribbon_kit::ColumnWidth;

} // namespace

void ProfilesWorkspace::Ribbon(UiFrame&) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    static constexpr std::array<const char*, 2> kKeys = {"profiles.activate", "profiles.delete"};
    ui::RibbonGroup(i18n::tr("ribbon.group.profiles"), ui::Icon::Profiles, [&] {
        const auto why = [](edit::ProfileRefusal refusal, const char* tip) {
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s", i18n::tr(refusal == edit::ProfileRefusal::None
                                                     ? tip
                                                     : edit::ProfileRefusalKey(refusal)));
        };
        const wem::Document* document = session ? &session->Document() : nullptr;
        bool missing = false;
        for (const wem::ProfileId profile : edit::kWorkspaceProfiles)
            missing = missing || (document && !document->carries(profile));
        const bool openAdd = ui::RibbonButton("##profile.add", ui::Icon::Profiles,
                                              i18n::tr("profiles.add"), missing, false);
        const ui::PopupAnchor anchor = ui::ItemPopupAnchor();
        if (openAdd)
            ImGui::OpenPopup("##profileaddmenu");
        if (ShotHolds("##profileadd"))
            ImGui::OpenPopup("##profileaddmenu", ImGuiPopupFlags_NoReopen);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", i18n::tr(missing ? "profiles.add.tip" : "profiles.refused.all_carried"));
        ui::SetNextPopupUnder(anchor);
        if (ImGui::BeginPopup("##profileaddmenu")) {
            const wem::ProfileId from =
                session ? panel_.DeriveSource(*session) : wem::ProfileId::Count;
            for (const wem::ProfileId profile : edit::kWorkspaceProfiles) {
                if (!document || document->carries(profile))
                    continue;
                const edit::ProfileRefusal refusal = edit::CanAddProfile(*document, profile, from);
                if (ImGui::MenuItem(i18n::tr(edit::ProfileNameKey(profile)), nullptr, false,
                                    refusal == edit::ProfileRefusal::None)) {
                    panel_.Select(profile);
                    panel_.RequestAdd(profile, from);
                }
                why(refusal, "profiles.add.tip");
            }
            ImGui::EndPopup();
        }

        const f32 w = ColumnWidth(kKeys.data(), static_cast<i32>(kKeys.size()));
        ui::BeginRibbonRows(2, 0.0f);
        const wem::ProfileId selected =
            session ? panel_.Selected(*session) : wem::ProfileId::Count;
        const edit::ProfileRefusal activate =
            document ? edit::CanActivateProfile(*document, selected, session->Profile())
                     : edit::ProfileRefusal::NotCarried;
        if (ui::RibbonSmallButton("##profile.activate", ui::Icon::Edit, i18n::tr("profiles.activate"),
                                  activate == edit::ProfileRefusal::None, false, w))
            ctx_.app.Edit().ActivateProfile(selected);
        why(activate, "profiles.activate.tip");
        const edit::ProfileRefusal remove =
            document ? edit::CanRemoveProfile(*document, selected, session->Profile())
                     : edit::ProfileRefusal::NotCarried;
        if (ui::RibbonSmallButton("##profile.delete", ui::Icon::Delete, i18n::tr("profiles.delete"),
                                  remove == edit::ProfileRefusal::None, false, w))
            ctx_.app.Edit().RemoveProfile(selected);
        why(remove, "profiles.delete.tip");
        ui::EndRibbonRows();
    });
}

} // namespace whiteout::flakes

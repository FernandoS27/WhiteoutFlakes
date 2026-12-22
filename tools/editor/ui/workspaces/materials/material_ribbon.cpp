// The Materials workspace's ribbon groups (EDIT_MODE_MATERIALS_DESIGN.md §2.3):
// the Library, on whichever list the panel shows, and the preview's options.

#include "ui/workspaces/materials/materials_workspace.h"

#include "app/viewer_app.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/material_edits.h"
#include "edit/material_preview.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "ui/hotkeys.h"
#include "ui/ribbon_kit.h"
#include "ui/texture_view.h"
#include "ui/ui_metrics.h"
#include "ui/widgets.h"
#include "ui/workspaces/materials/material_panel.h"
#include "whiteout/flakes/enums.h"

#include <imgui.h>

#include <array>
#include <cstdio>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

/// The preview's channel views (§9.4), each with the viewport menu's label for
/// it in the PBR and the legacy family. A family lists what DebugViewInFamily
/// lets it: Opacity is legacy only, the ORM channels and the team mask PBR only.
struct PreviewView {
    DebugView view;
    const char* pbrKey;
    const char* legacyKey;
};
constexpr std::array<PreviewView, 9> kPreviewViews = {{
    {DebugView::Off, "preview.view.shaded", "preview.view.shaded"},
    {DebugView::Albedo, "debugvis.albedo", "debugvis.diffuse"},
    {DebugView::Normal, "debugvis.world_normal", "debugvis.normal_mapped"},
    {DebugView::Opacity, "debugvis.opacity", "debugvis.opacity"},
    {DebugView::Emissive, "debugvis.emissive", "debugvis.emissive"},
    {DebugView::Roughness, "debugvis.roughness", "debugvis.roughness"},
    {DebugView::Metalness, "debugvis.metalness", "debugvis.metalness"},
    {DebugView::MaterialAo, "debugvis.material_ao", "debugvis.material_ao"},
    {DebugView::TeamMask, "debugvis.team_mask", "debugvis.team_mask"},
}};
constexpr std::array<u32, 3> kPreviewTilings = {1, 2, 4};

using hotkeys::Hotkey;
using ribbon_kit::ColumnWidth;
using ribbon_kit::RowLabelWidth;
using ribbon_kit::Tip;

} // namespace

void MaterialsWorkspace::Ribbon(UiFrame&) {
    BuildLibraryGroup();
    BuildPreviewGroup();
}

// New is the command the group is for, so it is the large one; Copy and Delete
// act on the selected row and sit beside it, Rename and Purge after them. The
// captions follow the panel's tab: the group acts on the list that is up, and
// a bare "New" over a texture list is a button that has to be tried to be
// understood.
void MaterialsWorkspace::BuildLibraryGroup() {
    const bool textures = panel_.ActiveTab() == MaterialPanel::Tab::Textures;
    const MaterialPanel::LibraryState library = panel_.Library();
    const char* const copyKeys[] = {textures ? "tex.copy" : "mat.copy",
                                    textures ? "tex.delete" : "mat.delete"};
    const char* const renameKeys[] = {textures ? "tex.rename" : "mat.rename",
                                      textures ? "tex.purge" : "mat.purge"};
    ui::RibbonGroup(i18n::tr("ribbon.group.library"), ui::Icon::Material, [&] {
        const bool pressedNew =
            ui::RibbonButton("##libnew", textures ? ui::Icon::Texture : ui::Icon::Material,
                             i18n::tr(textures ? "tex.new" : "mat.new"), library.canNew);
        const ui::PopupAnchor newAnchor = ui::ItemPopupAnchor();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", i18n::tr(library.newRefusalKey ? library.newRefusalKey
                                             : textures            ? "tex.new.tip"
                                             : library.kinds       ? "mat.new.m3.tip"
                                                                   : "mat.new.tip"));
        if (pressedNew) {
            // A texture comes from somewhere, so its New is the three places
            // it can come from (§5.1); a material's is one click, but for a
            // StarCraft model, whose New picks one of the Art Tools' kinds.
            if (textures)
                ImGui::OpenPopup("##texturenew");
            else if (library.kinds)
                ImGui::OpenPopup("##materialnew");
            else
                panel_.NewMaterial();
        }
        if (ShotHolds("##materialnew"))
            ImGui::OpenPopup("##materialnew", ImGuiPopupFlags_NoReopen);
        ui::SetNextPopupUnder(newAnchor);
        if (ImGui::BeginPopup("##materialnew")) {
            for (const edit::M3NewKind& kind : edit::M3NewKinds()) {
                const bool refused = kind.needsTexture && !library.texture;
                if (ImGui::MenuItem(i18n::tr(kind.key), nullptr, false, !refused))
                    panel_.NewM3Material(kind.kind);
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                    if (refused)
                        ImGui::SetTooltip("%s", i18n::tr("mat.new.no_texture"));
                    else
                        ImGui::SetTooltip("%s\n\n%s", i18n::tr(kind.tip), i18n::tr(kind.made));
                }
            }
            ImGui::EndPopup();
        }
        if (ShotHolds("##texturenew"))
            ImGui::OpenPopup("##texturenew", ImGuiPopupFlags_NoReopen);
        ui::SetNextPopupUnder(newAnchor);
        if (ImGui::BeginPopup("##texturenew")) {
            if (ImGui::MenuItem(i18n::tr("tex.new.storage")))
                panel_.NewTextureFromStorage();
            const char* diskRefusal = panel_.DiskPickRefusalKey();
            if (ImGui::MenuItem(i18n::tr("tex.new.disk"), nullptr, false, diskRefusal == nullptr))
                panel_.NewTextureFromDisk();
            if (diskRefusal && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s", i18n::tr(diskRefusal));
            if (ImGui::BeginMenu(i18n::tr("tex.new.replaceable"))) {
                for (const ReplaceableTexture& choice : KnownReplaceables()) {
                    if (ImGui::MenuItem(i18n::tr(choice.key))) {
                        wem::TextureRef texture;
                        texture.replaceableId = choice.id;
                        // An empty word is clamp, not "no opinion" (§5.1).
                        texture.flags = 0x3u;
                        panel_.AddTextureFrom(texture);
                    }
                }
                ImGui::EndMenu();
            }
            ImGui::EndPopup();
        }

        const f32 w = ColumnWidth(copyKeys, 2);
        ui::BeginRibbonRows(2, 0.0f);
        if (ui::RibbonSmallButton("##libcopy", ui::Icon::Duplicate, i18n::tr(copyKeys[0]),
                                  library.canCopy, false, w))
            panel_.Copy();
        Tip(textures ? "tex.copy.tip" : "mat.copy.tip");
        if (ui::RibbonSmallButton("##libdelete", ui::Icon::Delete, i18n::tr(copyKeys[1]),
                                  library.canDelete, false, w))
            panel_.RequestDelete();
        Tip(textures ? "tex.delete.tip" : "mat.delete.tip", Hotkey::Delete);
        ui::EndRibbonRows();

        const f32 w2 = ColumnWidth(renameKeys, 2);
        ui::BeginRibbonRows(2, 0.0f);
        if (ui::RibbonSmallButton("##librename", ui::Icon::File, i18n::tr(renameKeys[0]),
                                  library.canRename, false, w2))
            panel_.BeginRename();
        Tip(textures ? "tex.rename.tip" : "mat.rename.tip", Hotkey::Rename);
        if (ui::RibbonSmallButton("##libpurge", ui::Icon::Purge, i18n::tr(renameKeys[1]),
                                  library.unused != 0, false, w2))
            panel_.RequestPurge();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            char tip[192];
            std::snprintf(tip, sizeof(tip), i18n::tr(textures ? "tex.purge.tip" : "mat.purge.tip"),
                          static_cast<int>(library.unused));
            ImGui::SetTooltip("%s", tip);
        }
        ui::EndRibbonRows();
    });
}

// The sample's options, per session: how the preview looks, not what it shows.
void MaterialsWorkspace::BuildPreviewGroup() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    static constexpr std::array<const char*, 2> kLeftKeys = {"preview.shape", "preview.backdrop"};
    static constexpr std::array<const char*, 2> kRightKeys = {"preview.tiling", "preview.view"};
    static constexpr std::array<const char*, 4> kShapeKeys = {
        "preview.shape.sphere", "preview.shape.box", "preview.shape.cylinder", "preview.shape.plane"};
    static constexpr std::array<const char*, 4> kBackdropKeys = {
        "preview.backdrop.checker", "preview.backdrop.scene", "preview.backdrop.black",
        "preview.backdrop.white"};
    ui::RibbonGroup(i18n::tr("ribbon.group.preview"), ui::Icon::Material, [&] {
        edit::MaterialPreviewOptions fallback;
        edit::MaterialPreviewOptions& options = session ? session->PreviewOptions() : fallback;
        ImGui::BeginDisabled(!session);

        ui::BeginRibbonRows(2, RowLabelWidth(kLeftKeys.data(), static_cast<i32>(kLeftKeys.size())));
        ui::RibbonRow(i18n::tr("preview.shape"));
        i32 shape = static_cast<i32>(options.shape);
        ImGui::SetNextItemWidth(ui::kEditSpaceComboWidth);
        if (ui::KeyCombo("##previewshape", shape, kShapeKeys))
            options.shape = static_cast<edit::PreviewShape>(shape);
        ui::RibbonRow(i18n::tr("preview.backdrop"));
        i32 backdrop = static_cast<i32>(options.backdrop);
        ImGui::SetNextItemWidth(ui::kEditSpaceComboWidth);
        if (ui::KeyCombo("##previewbackdrop", backdrop, kBackdropKeys))
            options.backdrop = static_cast<edit::PreviewBackdrop>(backdrop);
        ui::EndRibbonRows();

        ui::BeginRibbonRows(2,
                            RowLabelWidth(kRightKeys.data(), static_cast<i32>(kRightKeys.size())));
        ui::RibbonRow(i18n::tr("preview.tiling"));
        char tiling[16];
        std::snprintf(tiling, sizeof(tiling), "%ux", options.tiling);
        ImGui::SetNextItemWidth(ui::kEditSnapStepWidth);
        if (ImGui::BeginCombo("##previewtiling", tiling)) {
            for (const u32 each : kPreviewTilings) {
                std::snprintf(tiling, sizeof(tiling), "%ux", each);
                if (ImGui::Selectable(tiling, each == options.tiling))
                    options.tiling = each;
            }
            ImGui::EndCombo();
        }
        Tip("preview.tiling.tip");
        ui::RibbonRow(i18n::tr("preview.view"));
        // The edited profile's family; the pane falls back to shaded when it
        // shows the other profile and the view is not that family's.
        const DebugViewFamily family =
            edit::PreviewFamilyOf(session ? session->DrawnProfile() : wem::ProfileId::Wc3Classic);
        const auto labelOf = [family](const PreviewView& item) {
            return i18n::tr(family == DebugViewFamily::Pbr ? item.pbrKey : item.legacyKey);
        };
        const char* current = labelOf(kPreviewViews[0]);
        for (const PreviewView& item : kPreviewViews)
            if (item.view == options.view && DebugViewInFamily(item.view, family))
                current = labelOf(item);
        ImGui::SetNextItemWidth(ui::kEditSpaceComboWidth);
        if (ImGui::BeginCombo("##previewview", current)) {
            for (const PreviewView& item : kPreviewViews) {
                if (!DebugViewInFamily(item.view, family))
                    continue;
                if (ImGui::Selectable(labelOf(item), item.view == options.view))
                    options.view = item.view;
            }
            ImGui::EndCombo();
        }
        // The legacy names outrun the combo, which stays the ribbon's width;
        // the full name is a hover away.
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", current);
        ui::EndRibbonRows();

        if (ui::RibbonButton("##previewanimate", ui::Icon::Play, i18n::tr("preview.animate"), true,
                             options.animate))
            options.animate = !options.animate;
        Tip("preview.animate.tip");
        if (ui::RibbonButton("##previewwindow", ui::Icon::PopOut, i18n::tr("preview.window"), true,
                             panel_.PreviewWindowOpen()))
            panel_.TogglePreviewWindow();
        Tip("preview.window.tip");
        ImGui::EndDisabled();
    });
}

} // namespace whiteout::flakes

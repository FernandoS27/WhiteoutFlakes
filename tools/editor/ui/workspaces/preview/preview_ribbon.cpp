// The Preview workspace's Look group: the team colour and the lighting, and
// each game's own look -- Warcraft III's pipeline, art and tileset, a World of
// Warcraft model's skin, customization and doodad sets, a Diablo III
// character's equipment, a Diablo IV player's wardrobe.

#include "ui/workspaces/preview/ow_parts_popup.h"
#include "ui/workspaces/preview/preview_workspace.h"

#include "app/viewer_app.h"
#include "color_pack.h"
#include "documents/d4_wardrobe_state.h"
#include "documents/document_loader.h"
#include "documents/document_manager.h"
#include "documents/model_formats.h"
#include "documents/playback_controller.h"
#include "features/d2r_parts.h"
#include "features/d3_wardrobe.h"
#include "features/d4_actor.h"
#include "features/game_features.h"
#include "features/ow_parts.h"
#include "features/wow_appearance.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "number_fields.h"
#include "renderer/assets/replaceable_texture_manager.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_service.h"
#include "ui/hotkeys.h"
#include "ui/ribbon_kit.h"
#include "ui/ui_metrics.h"
#include "ui/widgets.h"
#include "whiteout/flakes/util/replaceable_paths.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <optional>
#include <string>

namespace whiteout::flakes {

namespace {

constexpr std::array<const char*, 3> kLightingKeys = {"lighting.ingame", "lighting.glue", "lighting.dynamic"};

using ribbon_kit::RowLabelWidth;
using ribbon_kit::Tip;

} // namespace

void PreviewWorkspace::Ribbon(UiFrame&) {
    auto& settings = ctx_.app.Service().Settings();
    WowAppearance* wow = ctx_.app.Features().Wow();
    const bool hasSkins = wow && !wow->SkinNames().empty();
    static constexpr std::array<const char*, 3> kRowKeys = {"toolbar.team", "toolbar.lighting", "toolbar.skin"};

    ui::RibbonGroup(i18n::tr("ribbon.group.look"), ui::Icon::Person, [&] {
        ui::BeginRibbonRows(hasSkins ? 3 : 2, RowLabelWidth(kRowKeys.data(), static_cast<i32>(kRowKeys.size())));

        renderer::model::Actor* focus = ctx_.app.Playback().FocusActor();
        // Red when nothing is loaded, which is what a fresh actor wears.
        tools::Rgb8 team = tools::UnpackBgr(focus ? focus->teamColor : 0x000000FFu);
        ui::RibbonRow(i18n::tr("toolbar.team"));
        if (ui::ColorEditRgb8("##team", team, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel) && focus)
            focus->SetTeamColor(team.r, team.g, team.b);

        i32 lighting = static_cast<i32>(settings.GetLightingMode());
        ui::RibbonRow(i18n::tr("toolbar.lighting"));
        ImGui::SetNextItemWidth(ui::kLightingComboWidth);
        if (ui::KeyCombo("##lighting", lighting, kLightingKeys)) {
            settings.SetLightingMode(static_cast<LightingMode>(lighting));
            ctx_.MarkSettingsDirty();
        }

        if (hasSkins)
            BuildWowControls(*wow);

        ui::EndRibbonRows();

        // ---- Character customisation ----
        // A dozen options behind one button rather than a dozen combos: a character
        // offers skin, face, hair, beard, eyes and more, and no strip has room for
        // that.
        if (wow && !wow->CharacterOptions().empty()) {
            const auto options = wow->CharacterOptions();
            const bool openCustomize =
                ui::RibbonButton("##customizebtn", ui::Icon::Person, i18n::tr("toolbar.customize"));
            const ui::PopupAnchor anchor = ui::ItemPopupAnchor();
            if (openCustomize)
                ImGui::OpenPopup("##customize");
            if (ShotHolds("##customize"))
                ImGui::OpenPopup("##customize", ImGuiPopupFlags_NoReopen);
            ui::SetNextPopupUnder(anchor);
            if (ImGui::BeginPopup("##customize")) {
                for (const auto& opt : options) {
                    if (opt.choiceCount == 0)
                        continue;
                    char label[128];
                    std::snprintf(label, sizeof(label), "%s##opt%u", opt.name.c_str(), opt.optionId);
                    i32 sel = static_cast<i32>(opt.selected);
                    ImGui::SetNextItemWidth(ui::kCustomizeSliderWidth);
                    // Mostly unnamed — a skin swatch has a colour, not a name — so
                    // the choices are numbered rather than labelled.
                    if (ui::SliderInt(label, &sel, 0, static_cast<i32>(opt.choiceCount) - 1,
                                      "%d", ImGuiSliderFlags_AlwaysClamp))
                        wow->SetCharacterChoice(opt.optionId, static_cast<u32>(sel));
                }
                ImGui::EndPopup();
            }
        }
        if (wow)
            BuildWmoDoodadSets(*wow);
        BuildD3Equip();
        BuildD2rParts();
        BuildOwParts();
        BuildD4Wardrobe();
        BuildD4Clip();
        BuildD4Effects();
        BuildWc3Look();
    });
}

// Warcraft III's own look: which pipeline draws it, which of the game's three
// art overlays its files resolve through, and the tileset its replaceable
// textures wear. For a model shown as Warcraft III, as Skin is for a WoW one
// and Equip for a Diablo III one; absent for any other, and with nothing open.
void PreviewWorkspace::BuildWc3Look() {
    namespace wem = ::whiteout::models::wem;
    ViewerApp& app = ctx_.app;
    const DocumentState& state = app.Documents().ActiveState();
    // By the profile it is shown as, or by its format for a native file.
    const wem::ProfileId shown = state.ShownProfile();
    const bool wc3 = shown != wem::ProfileId::Count ? wem::IsWc3(shown)
                                                    : IsModelKind(state.modelPath, ModelKind::Wc3Model);
    if (!wc3)
        return;
    const bool open = ui::RibbonButton("##wc3lookbtn", ui::Icon::Settings, i18n::tr("toolbar.wc3"));
    const ui::PopupAnchor anchor = ui::ItemPopupAnchor();
    if (open)
        ImGui::OpenPopup("##wc3look");
    if (ShotHolds("##wc3look"))
        ImGui::OpenPopup("##wc3look", ImGuiPopupFlags_NoReopen);
    Tip("toolbar.wc3.tip");
    ui::SetNextPopupUnder(anchor);
    if (!ImGui::BeginPopup("##wc3look"))
        return;
    ImGui::PushItemFlag(ImGuiItemFlags_AutoClosePopups, false);
    // Both reload the file, which an edit session's buffer is not: there the
    // session's profile decides the pipeline.
    const bool editing = state.mode == ViewerMode::Edit;
    ImGui::BeginDisabled(editing);
    // "Reforged Graphics": the HD pipeline for every model.
    bool reforged = app.Loader().ForceHd();
    if (ImGui::MenuItem(i18n::tr("menu.view.reforged"), nullptr, &reforged)) {
        app.Loader().SetForceHd(reforged);
        ctx_.MarkSettingsDirty();
    }
    // Which of Warcraft III's three CASC overlays a read resolves through.
    // Separate from the render mode because 3.0.0 made them separate questions:
    // Reforged and Definitive are different files drawn the same way. "Follow
    // Render Mode" is the pre-3.0.0 behaviour (SD ⇒ Classic, HD ⇒ Reforged), and
    // a storage browse still overrides it per model.
    ImGui::SeparatorText(i18n::tr("menu.view.art_tier"));
    struct ArtTierChoice {
        const char* key;
        std::optional<Wc3ArtTier> tier;
    };
    static const ArtTierChoice kArtTiers[] = {
        {"menu.view.art_tier_auto", std::nullopt},
        {"menu.view.art_tier_classic", Wc3ArtTier::Classic},
        {"menu.view.art_tier_reforged", Wc3ArtTier::Reforged},
        {"menu.view.art_tier_definitive", Wc3ArtTier::Definitive},
    };
    const std::optional<Wc3ArtTier> tier = app.Service().Settings().GetArtTier();
    for (const ArtTierChoice& choice : kArtTiers)
        if (ImGui::MenuItem(i18n::tr(choice.key), nullptr, tier == choice.tier) && tier != choice.tier) {
            app.Loader().SetArtTier(choice.tier);
            ctx_.MarkSettingsDirty();
        }
    ImGui::EndDisabled();
    if (editing && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", i18n::tr("toolbar.wc3.editing"));
    // The tileset reloads nothing, so it stays live while editing.
    if (ImGui::BeginMenu(i18n::tr("menu.view.tileset"))) {
        const i32 count = static_cast<i32>(io::Tileset::Count);
        const i32 current = static_cast<i32>(io::GetCurrentTileset());
        for (i32 i = 0; i < count; ++i)
            if (ImGui::MenuItem(io::TilesetName(static_cast<io::Tileset>(i)), nullptr, i == current)) {
                app.Service().Replaceables().SetTileset(static_cast<io::Tileset>(i));
                ctx_.MarkSettingsDirty();
            }
        ImGui::EndMenu();
    }
    ImGui::PopItemFlag();
    ImGui::EndPopup();
}

// A world map object's furniture comes in MODS sets that the placement turns
// on; set 0 is always there. Absent for every other model.
void PreviewWorkspace::BuildWmoDoodadSets(WowAppearance& wow) {
    const auto sets = wow.DoodadSets();
    if (sets.empty())
        return;
    const bool open = ui::RibbonButton("##doodadsbtn", ui::Icon::Cube, i18n::tr("toolbar.doodads"));
    const ui::PopupAnchor anchor = ui::ItemPopupAnchor();
    if (open)
        ImGui::OpenPopup("##doodads");
    if (ShotHolds("##doodads"))
        ImGui::OpenPopup("##doodads", ImGuiPopupFlags_NoReopen);
    Tip("toolbar.doodads.tip");
    ui::SetNextPopupUnder(anchor);
    if (ImGui::BeginPopup("##doodads")) {
        for (u32 i = 0; i < static_cast<u32>(sets.size()); ++i) {
            ImGui::PushID(static_cast<i32>(i));
            bool on = sets[i].active;
            ImGui::BeginDisabled(i == 0);
            const std::string label = sets[i].name.empty() ? std::string("##set") : sets[i].name;
            if (ImGui::Checkbox(label.c_str(), &on))
                wow.SetDoodadSetActive(i, on);
            ImGui::EndDisabled();
            ImGui::PopID();
        }
        ImGui::EndPopup();
    }
}

// A creature model leaves its skin blank for the game to fill; this is which
// fill. Absent for every other model, which is most of them.
void PreviewWorkspace::BuildWowControls(WowAppearance& wow) {
    const auto skins = wow.SkinNames();
    const u32 sel = wow.Skin() % static_cast<u32>(skins.size());
    ui::RibbonRow(i18n::tr("toolbar.skin"));
    ImGui::SetNextItemWidth(ui::kSkinComboWidth);
    if (ImGui::BeginCombo("##skin", skins[sel].c_str())) {
        for (u32 i = 0; i < static_cast<u32>(skins.size()); ++i) {
            const bool isSel = (i == sel);
            if (ImGui::Selectable(skins[i].c_str(), isSel))
                wow.SetSkin(i);
            if (isSel)
                ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
}

// The Diablo III half of the same idea, and the opposite problem: a `.m2`
// character leaves its geosets blank for the game to fill, while a `.app` ships
// every armour variant at once for the game to pick between. Absent for every
// model that is not a player character.
void PreviewWorkspace::BuildD3Equip() {
    D3Wardrobe* d3 = ctx_.app.Features().D3();
    if (!d3)
        return;
    const auto slots = d3->CharacterSlots();
    if (slots.empty())
        return;
    // The registry build starts as soon as a character is on screen, so it runs
    // while the user is still looking at the model and the popup usually opens
    // ready instead of onto its progress bar.
    d3->EnsureItemRegistry();
    const bool openEquip = ui::RibbonButton("##equipbtn", ui::Icon::Person, i18n::tr("toolbar.equip"));
    const ui::PopupAnchor anchor = ui::ItemPopupAnchor();
    if (openEquip)
        ImGui::OpenPopup("##d3equip");
    if (ShotHolds("##d3equip"))
        ImGui::OpenPopup("##d3equip", ImGuiPopupFlags_NoReopen);
    Tip("toolbar.equip.tip");
    ui::SetNextPopupUnder(anchor);
    if (ImGui::BeginPopup("##d3equip")) {
        d3Equip_.Build(*d3, slots);
        ImGui::EndPopup();
    }
}

// Diablo II Resurrected's: a unit ships every variant of every part slot, and
// a player carries what is chosen for it. Absent for anything but a unit.
void PreviewWorkspace::BuildD2rParts() {
    D2rParts* d2r = ctx_.app.Features().D2r();
    if (!d2r)
        return;
    d2r->SyncGroupLabels(i18n::tr("toolbar.d2r_parts.other_clips"), i18n::tr("toolbar.d2r_parts.layers"));
    const auto slots = d2r->Slots();
    const auto animation = d2r->Animation();
    if (slots.empty() && !animation)
        return;
    const bool openParts = ui::RibbonButton("##d2rpartsbtn", ui::Icon::Person, i18n::tr("toolbar.d2r_parts"));
    const ui::PopupAnchor anchor = ui::ItemPopupAnchor();
    if (openParts)
        ImGui::OpenPopup("##d2rparts");
    if (ShotHolds("##d2rparts"))
        ImGui::OpenPopup("##d2rparts", ImGuiPopupFlags_NoReopen);
    Tip("toolbar.d2r_parts.tip");
    ui::SetNextPopupUnder(anchor);
    if (ImGui::BeginPopup("##d2rparts")) {
        d2rParts_.Build(*d2r, slots, animation);
        ImGui::EndPopup();
    }
}

// Overwatch's: what the model carries, and the part groups of its own mesh.
// Absent for a model that is all one thing.
void PreviewWorkspace::BuildOwParts() {
    OwParts* ow = ctx_.app.Features().Ow();
    const OwParts::Rows rows = ow ? ow->List() : OwParts::Rows{};
    if (rows.carried.empty() && rows.groups.empty())
        return;
    const bool openParts = ui::RibbonButton("##owpartsbtn", ui::Icon::Person, i18n::tr("toolbar.d2r_parts"));
    const ui::PopupAnchor anchor = ui::ItemPopupAnchor();
    if (openParts)
        ImGui::OpenPopup("##owparts");
    if (ShotHolds("##owparts"))
        ImGui::OpenPopup("##owparts", ImGuiPopupFlags_NoReopen);
    Tip("toolbar.ow_parts.tip");
    ui::SetNextPopupUnder(anchor);
    if (ImGui::BeginPopup("##owparts")) {
        BuildOwPartsPopup(*ow, rows);
        ImGui::EndPopup();
    }
}

// Diablo IV's wardrobe, whose two panels its button opens: a player is built
// of parts, an item's style picking which, and a mount wears barding. An NPC
// of components has generated looks to pick from instead. Absent for anything
// else.
void PreviewWorkspace::BuildD4Wardrobe() {
    D4Wardrobe* d4 = ctx_.app.Features().D4Outfit();
    const D4Wardrobe::Kind who = d4 ? d4->Who() : D4Wardrobe::Kind::None;
    if (who == D4Wardrobe::Kind::Npc)
        BuildD4NpcLooks(*d4);
    if (who != D4Wardrobe::Kind::Player && who != D4Wardrobe::Kind::Mount)
        return;
    if (ui::RibbonButton("##d4equipbtn", ui::Icon::Person, i18n::tr("d4_wardrobe.title"), true,
                         ctx_.app.Documents().ActiveState().d4Wardrobe->open))
        ToggleD4Wardrobe(*d4);
    Tip("d4_wardrobe.title.tip", hotkeys::Hotkey::Wardrobe);
}

void PreviewWorkspace::BuildD4NpcLooks(D4Wardrobe& wardrobe) {
    const i32 count = static_cast<i32>(wardrobe.NpcLookCount());
    if (count < 2)
        return;
    const bool open = ui::RibbonButton("##d4npcbtn", ui::Icon::Person, i18n::tr("d4_wardrobe.npc_look"));
    const ui::PopupAnchor anchor = ui::ItemPopupAnchor();
    if (open)
        ImGui::OpenPopup("##d4npc");
    if (ShotHolds("##d4npc"))
        ImGui::OpenPopup("##d4npc", ImGuiPopupFlags_NoReopen);
    Tip("d4_wardrobe.npc_look.tip");
    ui::SetNextPopupUnder(anchor);
    if (!ImGui::BeginPopup("##d4npc"))
        return;
    // Numbered from 1: the game keeps their names as hashes.
    const i32 now = wardrobe.NpcLook();
    for (i32 l = 0; l < count; ++l)
        if (ImGui::Selectable(std::to_string(l + 1).c_str(), l == now, ImGuiSelectableFlags_NoAutoClosePopups) &&
            l != now)
            wardrobe.SetNpcLook(l);
    ImGui::EndPopup();
}

// Diablo IV's: which permutation of the playing clip plays, and whether the
// actor travels with its root motion. Absent for anything with nothing to play.
void PreviewWorkspace::BuildD4Clip() {
    D4Actor* d4 = ctx_.app.Features().D4();
    const auto row = d4 ? d4->Animation() : std::nullopt;
    if (!row)
        return;
    const bool open = ui::RibbonButton("##d4clipbtn", ui::Icon::Animation, i18n::tr("toolbar.d4_clip"));
    const ui::PopupAnchor anchor = ui::ItemPopupAnchor();
    if (open)
        ImGui::OpenPopup("##d4clip");
    if (ShotHolds("##d4clip"))
        ImGui::OpenPopup("##d4clip", ImGuiPopupFlags_NoReopen);
    Tip("toolbar.d4_clip.tip");
    ui::SetNextPopupUnder(anchor);
    if (!ImGui::BeginPopup("##d4clip"))
        return;
    // Permutations have no names: numbered from 1.
    if (row->variants > 1) {
        char id[96];
        std::snprintf(id, sizeof(id), "%s##d4variant", i18n::tr("toolbar.d4_clip.variant"));
        const i32 sel = std::clamp(row->variant, 0, row->variants - 1);
        ImGui::SetNextItemWidth(ui::kWardrobeItemComboWidth);
        if (ImGui::BeginCombo(id, std::to_string(sel + 1).c_str())) {
            for (i32 v = 0; v < row->variants; ++v) {
                const bool isSel = v == sel;
                if (ImGui::Selectable(std::to_string(v + 1).c_str(), isSel))
                    d4->SetVariant(v);
                if (isSel)
                    ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", i18n::tr("toolbar.d4_clip.variant.tip"));
    }
    bool travels = row->travels;
    if (ImGui::Checkbox(i18n::tr("toolbar.d4_clip.travel"), &travels))
        d4->SetTravels(travels);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", i18n::tr("toolbar.d4_clip.travel.tip"));
    ImGui::EndPopup();
}

// Diablo IV's messages: each key the actor answers with effects, played by
// hand. The game names none of them, so each goes by its number.
void PreviewWorkspace::BuildD4Effects() {
    D4Actor* d4 = ctx_.app.Features().D4();
    const std::vector<i32> keys = d4 ? d4->MessageKeys() : std::vector<i32>{};
    if (keys.empty())
        return;
    const bool open = ui::RibbonButton("##d4effectsbtn", ui::Icon::Play, i18n::tr("toolbar.d4_effects"));
    const ui::PopupAnchor anchor = ui::ItemPopupAnchor();
    if (open)
        ImGui::OpenPopup("##d4effects");
    if (ShotHolds("##d4effects"))
        ImGui::OpenPopup("##d4effects", ImGuiPopupFlags_NoReopen);
    Tip("toolbar.d4_effects.tip");
    ui::SetNextPopupUnder(anchor);
    if (!ImGui::BeginPopup("##d4effects"))
        return;
    ImGui::PushItemFlag(ImGuiItemFlags_AutoClosePopups, false);
    for (const i32 key : keys) {
        char label[96];
        std::snprintf(label, sizeof(label), i18n::tr("toolbar.d4_effects.message"), key);
        char id[128];
        std::snprintf(id, sizeof(id), "%s##d4msg%d", label, key);
        if (ImGui::Button(id))
            d4->PlayMessage(key);
    }
    ImGui::PopItemFlag();
    ImGui::EndPopup();
}

} // namespace whiteout::flakes

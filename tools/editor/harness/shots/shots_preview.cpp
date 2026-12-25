// The Preview workspace's shot scenarios: the Look group's popups, over the
// model as the viewer shows it outside Edit Mode. A friend of its module.

#include "harness/shots/shot_host.h"
#include "harness/shots/shot_table.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/wardrobe_state.h"
#include "features/d2r_parts.h"
#include "features/d3_wardrobe.h"
#include "features/d4_actor.h"
#include "features/game_features.h"
#include "features/ow_parts.h"
#include "features/wow_appearance.h"
#include "ui/workspaces/preview/preview_workspace.h"

namespace whiteout::flakes {

namespace shots {

/// What PreviewWorkspace names a friend.
struct PreviewShots {
    static bool Open(const ShotHost& host, std::string_view panel);
};

} // namespace shots

// The Look group's Warcraft III rows, which the viewport menu held before
// (VIEWPORT_MENU_REDESIGN.md §9.1); Diablo II Resurrected's
// and Overwatch's Parts, Diablo IV's Clip, World of Warcraft's Customize and a world map
// object's doodad sets, where the model has them.
bool shots::PreviewShots::Open(const ShotHost& host, std::string_view panel) {
    ViewerApp& app = host.app;
    PreviewWorkspace& workspace = static_cast<PreviewWorkspace&>(host.Module(Workspace::Preview));
    if (panel == "wc3-look") {
        workspace.shotPopup_ = "##wc3look";
        return true;
    }
    if (panel == "d2r-parts") {
        workspace.shotPopup_ = "##d2rparts";
        const D2rParts* d2r = app.Features().D2r();
        return d2r && !d2r->Slots().empty();
    }
    if (panel == "ow-parts") {
        workspace.shotPopup_ = "##owparts";
        const OwParts* ow = app.Features().Ow();
        return ow && !ow->List().carried.empty();
    }
    // `<game>-wardrobe`, `-weapons` for its weapons, `-wings` for the last tab
    // and `-sets` for the list of sets.
    if (panel.starts_with("d2r-wardrobe") || panel.starts_with("d3-wardrobe") || panel.starts_with("d4-wardrobe") ||
        panel.starts_with("wow-wardrobe")) {
        Wardrobe* wardrobe = panel.starts_with("d2r")   ? static_cast<Wardrobe*>(app.Features().D2rOutfit())
                             : panel.starts_with("d3")  ? static_cast<Wardrobe*>(app.Features().D3())
                             : panel.starts_with("wow") ? static_cast<Wardrobe*>(app.Features().WowOutfit())
                                                        : static_cast<Wardrobe*>(app.Features().D4Outfit());
        if (!wardrobe || wardrobe->Slots().empty() || !wardrobe->ReadNow())
            return false;
        WardrobeView& state = *app.Documents().ActiveState().wardrobe;
        state.open = true;
        state.sets = panel.ends_with("-sets");
        const bool weapons = panel.ends_with("-weapons");
        if (weapons || panel.ends_with("-wings"))
            for (const Wardrobe::Slot& slot : wardrobe->Slots())
                if (weapons ? slot.weapon : slot.tab == 2) {
                    state.slot = slot.id;
                    break;
                }
        wardrobe->Stand();
        return true;
    }
    if (panel == "d4-npc") {
        workspace.shotPopup_ = "##d4npc";
        const D4Wardrobe* d4 = app.Features().D4Outfit();
        return d4 && d4->NpcLookCount() >= 2;
    }
    if (panel == "d4-clip") {
        workspace.shotPopup_ = "##d4clip";
        const D4Actor* d4 = app.Features().D4();
        return d4 && d4->Animation();
    }
    if (panel == "wmo-doodads") {
        workspace.shotPopup_ = "##doodads";
        const WowAppearance* wow = app.Features().Wow();
        return wow && !wow->DoodadSets().empty();
    }
    return false;
}

namespace shots {

namespace {

// The shots this file takes, as scripts/ui-shots.ps1 runs them (shot_table.h).
constexpr ShotInstance kRows[] = {
    {.name = "wc3-look"},

    // A Diablo III character's wardrobe, from the install's storage: bare, in
    // both interfaces, at her weapons and at his wings.
    {.name = "d3-wardrobe",
     .args = "--ui-shot-width 1600 --ui-shot-scene",
     .model = "Base/Appearance/Barbarian_Male.app"},
    {.id = "d3-wardrobe-light",
     .name = "d3-wardrobe",
     .args = "--ui-shot-width 1600 --ui-shot-scene --ui-shot-interface light",
     .model = "Base/Appearance/Barbarian_Male.app"},
    {.id = "d3-wardrobe-weapons",
     .name = "d3-wardrobe-weapons",
     .args = "--ui-shot-width 1600 --ui-shot-scene",
     .model = "Base/Appearance/X1_Crusader_Female.app"},
    {.name = "d3-wardrobe-wings",
     .args = "--ui-shot-width 1600 --ui-shot-scene --outfit wings:cos_wings_bat_08,pennant:hero_cos_pennant_03",
     .model = "Base/Appearance/Barbarian_Male.app"},

    // A Diablo II Resurrected character's wardrobe, from its unit file in the
    // install's storage: bare, in both interfaces, and at his weapons.
    {.name = "d2r-wardrobe",
     .args = "--ui-shot-width 1600 --ui-shot-scene",
     .model = "data/hd/character/player/barbarian.json"},
    {.id = "d2r-wardrobe-light",
     .name = "d2r-wardrobe",
     .args = "--ui-shot-width 1600 --ui-shot-scene --ui-shot-interface light",
     .model = "data/hd/character/player/barbarian.json"},
    {.id = "d2r-wardrobe-weapons",
     .name = "d2r-wardrobe-weapons",
     .args = "--ui-shot-width 1600 --ui-shot-scene",
     .model = "data/hd/character/player/barbarian.json"},

    // A monster's Parts, in both interfaces: the Fallen's, whose weapon and
    // shield slots may also carry nothing.
    {.name = "d2r-parts",
     .args = "--ui-shot-width 1600 --ui-shot-scene",
     .model = "data/hd/character/enemy/fallen1.json"},
    {.id = "d2r-parts-light",
     .name = "d2r-parts",
     .args = "--ui-shot-width 1600 --ui-shot-scene --ui-shot-interface light",
     .model = "data/hd/character/enemy/fallen1.json"},

    // Lifeweaver's Parts: what he carries and the groups of his own mesh.
    {.name = "ow-parts",
     .args = "--ui-shot-width 1600 --ui-shot-scene",
     .model = "contentmanifestfiles/windows-rdev/02e0000000000291.stu"},

    // A Diablo IV player's wardrobe: the Barbarian bare, from the install's
    // storage, in both interfaces, narrow, and at his weapons;
    // and a mount's, which has no body to choose.
    {.name = "d4-wardrobe",
     .args = "--ui-shot-width 1920 --ui-shot-height 1080 --ui-shot-scene",
     .model = "base:meta\\Actor\\barbarianM.acr"},
    {.id = "d4-wardrobe-light",
     .name = "d4-wardrobe",
     .args = "--ui-shot-width 1920 --ui-shot-height 1080 --ui-shot-scene --ui-shot-interface light",
     .model = "base:meta\\Actor\\barbarianM.acr"},
    {.id = "d4-wardrobe-narrow",
     .name = "d4-wardrobe",
     .args = "--ui-shot-width 1280 --ui-shot-scene",
     .model = "base:meta\\Actor\\sorcererF.acr"},
    {.name = "d4-wardrobe-weapons",
     .args = "--ui-shot-width 1920 --ui-shot-height 1080 --ui-shot-scene",
     .model = "base:meta\\Actor\\barbarianM.acr"},
    {.id = "d4-wardrobe-mount",
     .name = "d4-wardrobe",
     .args = "--ui-shot-width 1600 --ui-shot-scene",
     .model = "base:meta\\Actor\\Mount_White_Horse.acr"},

    // A Diablo IV clip's Clip: the Fallen Shaman's knockback alone, opened as a
    // bare `.ani`, whose permutations are its variants; in both interfaces.
    {.name = "d4-clip",
     .args = "--ui-shot-width 1600 --ui-shot-scene",
     .model = "base:meta\\Animation\\fallen_shaman_knockback.ani"},
    {.id = "d4-clip-light",
     .name = "d4-clip",
     .args = "--ui-shot-width 1600 --ui-shot-scene --ui-shot-interface light",
     .model = "base:meta\\Animation\\fallen_shaman_knockback.ani"},

    // World of Warcraft's, from the install's storage through the settings' listfile:
    // a character's wardrobe at each of its tabs, and an inn with two doodad sets
    // or more.
    {.name = "wow-wardrobe",
     .args = "--ui-shot-width 1920 --ui-shot-scene --outfit class:druid,set:5426",
     .model = "character/nightelf/female/nightelffemale_hd.m2"},
    {.id = "wow-wardrobe-light",
     .name = "wow-wardrobe",
     .args = "--ui-shot-width 1600 --ui-shot-scene --ui-shot-interface light",
     .model = "character/human/male/humanmale_hd.m2"},
    {.name = "wow-wardrobe-weapons",
     .args = "--ui-shot-width 1920 --ui-shot-scene --outfit class:warrior,mainhand:i28773",
     .model = "character/orc/male/orcmale_hd.m2"},
    {.name = "wow-wardrobe-sets",
     .args = "--ui-shot-width 1920 --ui-shot-scene",
     .model = "character/human/female/humanfemale_hd.m2"},
    {.name = "wmo-doodads",
     .args = "--ui-shot-width 1920",
     .model = "world/wmo/azeroth/buildings/goldshireinn/goldshireinn.wmo"},
};

} // namespace

const ShotScenario kPreviewShots{"preview", kRows, &PreviewShots::Open};

} // namespace shots

} // namespace whiteout::flakes

#include "io/d3/d3_cosmetics.h"

#include "io/d3/d3_sno_cache.h"

#include <whiteout/sno/d3/native/d3_native.h>

#include <bit>

namespace whiteout::flakes::io {

namespace {

constexpr i32 kWings = kD3WingsSlot, kPennant = kD3PennantSlot;

constexpr D3Cosmetic kCosmetics[] = {
    {kWings, "hero_angelWings", "AngelWings_Blue", "Item_AngelWings_Blue"},
    {kWings, "hero_redWings", "AngelWings_Red", {}},
    {kWings, "hero_angelWings_Imperius", "Cosmetic_Wings_Imperius", "Item_ImperiusWings"},
    {kWings, "cos_wings_angel_flame_cyan", "Cosmetic_Wings_angel_flame_cyan", {}},
    {kWings, "cos_wings_angel_flame_orange", "Cosmetic_Wings_angel_flame_orange", {}},
    {kWings, "cos_wings_angel_twoTone_blue", "Cosmetic_Wings_angel_twoTone_blue", {}},
    {kWings, "cos_wings_angel_twoTone_gold", "Cosmetic_Wings_angel_twoTone_gold", {}},
    {kWings, "cos_wings_angel_twoTone_greyscale", "Cosmetic_Wings_angel_twoTone_greyscale", {}},
    {kWings, "cos_wings_angel_twoTone_purple", "Cosmetic_Wings_angel_twoTone_purple", {}},
    {kWings, "cos_wings_demonic_blackBlue", "Cosmetic_Wings_demonic_blackBlue", {}},
    {kWings, "cos_wings_demonic_blackCyan", "Cosmetic_Wings_demonic_blackCyan", {}},
    {kWings, "cos_wings_demonic_blackRed", "Cosmetic_Wings_demonic_blackRed", {}},
    {kWings, "cos_wings_demonic_blackYellow", "Cosmetic_Wings_demonic_blackYellow", {}},
    {kWings, "cos_wings_setDngn_02", "Cosmetic_Wings_SetDngn_Basic", "cosmetic_Wings_SetDngn_Basic"},
    {kWings, "cos_wings_setDngn_01", "Cosmetic_Wings_SetDngn_Mastery", "cosmetic_Wings_SetDngn_Mastery"},
    {kWings, "p7_cos_wings_promo_01", "P7_Cosmetic_Wings_Promo", "p7_wing_promo_01"},
    {kWings, "p75_cos_wings_Inarius", "p75_Cosmetic_Wings_Inarius", "p75_cos_wings_Inarius_Icon_01"},
    {kWings, "cos_wings_promo_01", "Cosmetic_Wings_Mercy", "cosmetic_wings_mercy"},
    {kWings, "cos_wings_Seraph_01", "Cosmetic_Wings_Seraphim_01", "wings_seraphim_01_icon"},
    {kWings, "cos_wings_Seraph_Galaxy", "Cosmetic_Wings_Seraphim_02", {}},
    {kWings, "cos_wings_Shiva_01", "Cosmetic_Wings_Shiva_01", {}},
    {kWings, "cos_wings_Bird_01", "Cosmetic_Wings_bird", "cos_wings_bird_01_icon"},
    {kWings, "cos_wings_Bird_Galaxy", "Cosmetic_Wings_bird_02", {}},
    {kWings, "cos_wings_bfly_01", "Cosmetic_Wings_bfly_01", "cos_wings_bfly_01_icon"},
    {kWings, "cos_wings_bfly_02", "Cosmetic_Wings_bfly_02", {}},
    {kWings, "cos_wings_bfly_03", "Cosmetic_Wings_bfly_03", "cos_wings_bfly_03_icon"},
    {kWings, "cos_wings_bfly_04", "Cosmetic_Wings_bfly_04", "wings_bfly_04_icon"},
    {kWings, "cos_wings_bfly_05", "Cosmetic_Wings_bfly_05", {}},
    {kWings, "cos_wings_bfly_06", "Cosmetic_Wings_bfly_06", {}},
    {kWings, "cos_wings_bfly_Galaxy", "Cosmetic_Wings_bfly_07", "cos_wings_bfly_galaxy_icon"},
    {kWings, "hero_bugWings", "BugWings", "Item_BoneWings_Black"},
    {kWings, "hero_ghostWings", "P6_Cosmetic_Wings_GhostKerrigan", {}},
    {kWings, "cos_wings_bat", "Cosmetic_Wings_bat", {}},
    {kWings, "cos_wings_bat_02", "Cosmetic_Wings_bat_02", {}},
    {kWings, "cos_wings_bat_03", "Cosmetic_Wings_bat_03", {}},
    {kWings, "cos_wings_bat_04", "Cosmetic_Wings_bat_04", "cos_wings_bat_04_icon"},
    {kWings, "cos_wings_bat_05", "Cosmetic_Wings_bat_05", {}},
    {kWings, "cos_wings_bat_06", "Cosmetic_Wings_bat_06", {}},
    {kWings, "cos_wings_bat_07", "Cosmetic_Wings_bat_07", "cos_wings_bat_07_icon"},
    {kWings, "cos_wings_bat_08", "Cosmetic_Wings_Illidan", {}},
    {kWings, "p7_cos_wings_Cosmic_Bat_01", "p7_Cosmetic_Wings_Galactic", "p7_wing_Cosmic_Bat_01"},
    {kWings, "cos_wings_Necromancer_01", "P6_Cosmetic_Wings_Necro", "cos_wings_bat_04_icon"},
    {kWings, "cos_wings_Necromancer_02", "P6_Cosmetic_Wings_NecroAchievement", "wings_bat_08_icon"},
    {kWings, "cos_wings_Andariel_01", "Cosmetic_Wings_Andariel_01", "wings_andariel_01_icon"},
    {kWings, "cos_wings_Baal_01", "p7_Cosmetic_Wings_Baal", "p7_cos_wings_baal"},
    {kWings, "p7_cos_wings_Diablo", "p7_Cosmetic_Wings_Diablo", "p7_cos_wings_Diablo"},
    {kWings, "p81_cos_wings_Mephisto", "p81_Cosmetic_Wings_Mephisto", "p81_cos_wings_Mephisto_Icon"},
    {kWings, "p67_lilith_wings_batDragon_01", "p67_Cosmetic_Wings_Lilith", "p67_wings_lilith_icon"},
    {kWings, "p73_cos_wings_Countess", "p73_Cosmetic_Wings_Countess", "p73_cos_wings_Countess_Icon_01"},
    {kWings, "p8_cos_wings_wanderer", "p8_Cosmetic_Wings_Wanderer", "p8_cos_wings_Wanderer_Icon"},

    {kPennant, "hero_cos_pennant_01", "cos_pennant_01", {}},
    {kPennant, "hero_cos_pennant_02", "cos_pennant_02", {}},
    {kPennant, "hero_cos_pennant_05", "cos_pennant_05", {}},
    {kPennant, "hero_cos_pennant_03", "cos_pennant_03", {}},
    {kPennant, "hero_cos_pennant_04", "cos_pennant_04", {}},
    {kPennant, "hero_cos_pennant_p3_BarbSigil_01", "cos_pennant_barbSigil_01", "p4_Classes_Barb_SetDungeons_Mastery"},
    {kPennant, "hero_cos_pennant_cdrSigil_01", "cos_pennant_cdrSigil_01", "p4_Classes_Crusader_SetDungeons_Mastery"},
    {kPennant, "hero_cos_pennant_p3_DHSigil_01", "cos_pennant_dhSigil_01", "p4_Classes_DH_SetDungeons_Mastery"},
    {kPennant, "hero_cos_pennant_p3_MonkSigil_01", "cos_pennant_monkSigil_01", "p4_Classes_Monk_SetDungeons_Mastery"},
    {kPennant, "hero_cos_pennant_NecroSigil_01", "cos_pennant_NecroSigil_01", "pennant_necro_01_icon"},
    {kPennant, "hero_cos_pennant_p2_WitchDoctorSigil", "cos_pennant_wdSigil_01", "p4_Classes_WD_SetDungeons_Mastery"},
    {kPennant, "hero_cos_pennant_wizSigil_01", "cos_pennant_wizSigil_01", "p4_Classes_Wiz_SetDungeons_Mastery"},
    {kPennant, "hero_cos_pennant_p4_setDngn_01", "cos_pennant_p4_setDngn_barb", "p4_Classes_Barb_SetDungeons_Base"},
    {kPennant, "hero_cos_pennant_p4_setDngn_06", "cos_pennant_p4_setDngn_cdr", "p4_Classes_Crusader_SetDungeons_Base"},
    {kPennant, "hero_cos_pennant_p4_setDngn_05", "cos_pennant_p4_setDngn_dh", "p4_Classes_DH_SetDungeons_Base"},
    {kPennant, "hero_cos_pennant_p4_setDngn_04", "cos_pennant_p4_setDngn_monk", "p4_Classes_Monk_SetDungeons_Base"},
    {kPennant, "hero_cos_pennant_p4_setDngn_03", "cos_pennant_p4_setDngn_wd", "p4_Classes_WD_SetDungeons_Base"},
    {kPennant, "hero_cos_pennant_p4_setDngn_02", "cos_pennant_p4_setDngn_wiz", "p4_Classes_Wiz_SetDungeons_Base"},
    {kPennant, "hero_cos_pennant_p4_setDngn_07", "cos_pennant_p6_setDngn_necro", "p4_Classes_NM_SetDungeons_Base"},
    {kPennant, "hero_cos_pennant_NecroSigil_02", "cos_pennant_p6_necro", "pennant_necro_02_icon"},
    {kPennant, "cos_pennant_Zodiac_Rat", "cos_pennant_p4_ZodiacRat_01", {}},
    {kPennant, "cos_pennant_Zodiac_Ox", "cos_pennant_p4_ZodiacOx_01", {}},
    {kPennant, "cos_pennant_Zodiac_Tiger", "cos_pennant_p4_ZodiacTiger_01", {}},
    {kPennant, "cos_pennant_Zodiac_Rabbit", "cos_pennant_p4_ZodiacRabbit_01", {}},
    {kPennant, "cos_pennant_Zodiac_Dragon", "cos_pennant_p4_ZodiacDragon_01", {}},
    {kPennant, "cos_pennant_Zodiac_Snake", "cos_pennant_p4_ZodiacSnake_01", {}},
    {kPennant, "cos_pennant_Zodiac_Horse", "cos_pennant_p4_ZodiacHorse_01", {}},
    {kPennant, "cos_pennant_Zodiac_Sheep", "cos_pennant_p4_ZodiacGoat_01", {}},
    {kPennant, "cos_pennant_Zodiac_Monkey", "cos_pennant_p4_ZodiacMonkey_01", {}},
    {kPennant, "cos_pennant_Zodiac_Rooster", "cos_pennant_p4_ZodiacRooster_01", {}},
    {kPennant, "cos_pennant_Zodiac_Dog", "cos_pennant_p4_ZodiacDog_01", {}},
    {kPennant, "cos_pennant_Zodiac_Pig", "cos_pennant_p4_ZodiacPig_01", {}},
    {kPennant, "cos_pennant_p4_BookOfCain_01", "cos_pennant_p4_bookofCain_01", "pennant_bookofCain_icon"},
    {kPennant, "cos_pennant_p4_BookOfTyrael_01", "cos_pennant_p4_BookOfTyrael_01", "pennant_bookofTyrael_icon"},
    {kPennant, "hero_cos_pennant_harvest_01", "cos_pennant_harvest_01", "cos_pennant_harvest_icon"},
    {kPennant, "hero_cos_pennant_p4_Holloween_01", "cos_pennant_holloween_01", "pennant_Halloween_icon"},
    {kPennant, "hero_cos_pennant_p2_Anniversary_01", "cos_pennant_p2_Anniversary", "Item_p2_AnniversaryPennant_01_icon"},
    {kPennant, "hero_cos_pennant_p2_Heroes_01", "cos_pennant_p2_Heroes", "Item_p2_HeroesPennant_01_icon"},
    {kPennant, "hero_cos_pennant_Blizzcon2015", "cos_pennant_bcon_2015", {}},
    {kPennant, "hero_WoDFlag", "WoDFlag", "Item_WoDFlag_icon"},
};

// `EffectGroup_Play`'s two of the character playing it (retail 0x84AAD0 and
// 0x84ACF0): the item of its class, `PlayerClass` as it stands, and of its
// gender, the man's first.
constexpr i32 kSelectByClass = 16, kSelectByGender = 13;
constexpr i32 kGroupActor = 1, kGroupEffectGroup = 14, kGroupParticle = 27;
constexpr u32 kTagActorScale = 65543;
/// A class's and a gender's group, and room for one more.
constexpr i32 kDeepest = 4;

} // namespace

std::span<const D3Cosmetic> D3Cosmetics() {
    return kCosmetics;
}

std::string D3CosmeticPath(const D3Cosmetic& cosmetic) {
    return "Base/EffectGroup/" + std::string(cosmetic.group) + "_master.efg";
}

std::optional<D3CosmeticModel> ResolveD3Cosmetic(i32 effectGroup, d3n::PlayerClass cls, d3n::Gender gender,
                                                 D3SnoCache& cache) {
    for (i32 depth = 0; depth < kDeepest; ++depth) {
        const auto group = cache.EffectGroup(effectGroup);
        if (!group)
            return std::nullopt;
        const usize at = group->eSelectMode == kSelectByClass    ? static_cast<usize>(cls)
                         : group->eSelectMode == kSelectByGender ? (gender == d3n::Gender::Male ? 0u : 1u)
                                                                 : 0u;
        if (at >= group->arEffectItems.size())
            return std::nullopt;
        const d3n::TriggerEvent& event = group->arEffectItems[at].tEvent.tEvent;
        if (event.tPayload.eSnoGroup == kGroupEffectGroup) {
            effectGroup = event.tPayload.dwNameHandle;
            continue;
        }
        D3CosmeticModel out;
        out.hardpoint = event.tHardpoint0.szName;
        if (event.tPayload.eSnoGroup == kGroupActor)
            out.snoActor = event.tPayload.dwNameHandle;
        else if (event.tPayload.eSnoGroup == kGroupParticle)
            if (const auto system = cache.Particle(event.tPayload.dwNameHandle))
                out.snoActor = system->snoActor.id;
        const auto actor = out.snoActor > 0 ? cache.Actor(out.snoActor) : nullptr;
        if (!actor)
            return std::nullopt;
        // Its size on the system's particle, whose own is 1 in every one.
        if (const auto scale = d3n::tagMapValue(actor->arTagMap, kTagActorScale))
            out.scale = std::bit_cast<f32>(*scale);
        return out;
    }
    return std::nullopt;
}

} // namespace whiteout::flakes::io

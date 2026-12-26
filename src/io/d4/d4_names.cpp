#include "io/d4/d4_names.h"

#include <whiteout/sno/d4/common.h>

#include <algorithm>
#include <cctype>
#include <unordered_map>
#include <vector>

namespace whiteout::flakes::io {

namespace {

/// The names the game's executable holds, then those found by their hash.
constexpr const char* kHardpoints[] = {
    "default",
    "HP_2HScytheSheath", "HP_2hSwordSheath", "HP_attach", "HP_attached", "HP_back", "HP_beam", "HP_beamLeft",
    "HP_beamRight", "HP_bladeBase", "HP_bladeCenter", "HP_bladeTip", "HP_center", "HP_centroid", "HP_chest",
    "HP_chestBack", "HP_chestFront", "HP_conversation", "HP_damageText", "HP_emitter", "HP_emitterFloor",
    "HP_explosion", "HP_fire_01", "HP_fire_02", "HP_fire_03", "HP_Follower", "HP_Follower_Invulnerable",
    "HP_handleBase", "HP_handleCenter", "HP_handleTip", "HP_head", "HP_health", "HP_helm", "HP_interact",
    "HP_Invulnerable", "HP_left_Shoulder", "HP_left_Weapon", "HP_leftAnkle", "HP_leftArm", "HP_leftBackSheath",
    "HP_leftBeam", "HP_leftEar", "HP_leftElbow", "HP_leftEye", "HP_leftFist", "HP_leftFoot", "HP_leftHand",
    "HP_leftHipSheath", "HP_leftHipSheath_alt", "HP_leftHorn", "HP_leftKnee", "HP_leftScabbard",
    "HP_leftShield", "HP_leftShoulder", "HP_leftShoulderPad", "HP_leftWeapon", "HP_leftWeapon_FX",
    "HP_leftWeaponTip", "HP_light", "HP_light1", "HP_light10", "HP_light11", "HP_light2", "HP_light3",
    "HP_light4", "HP_light5", "HP_light6", "HP_light7", "HP_light8", "HP_light9", "HP_lookAt", "HP_manaGather",
    "HP_mouth", "HP_mouthLeft", "HP_mouthRight", "HP_nose", "HP_payloadImpact", "HP_pelvis", "HP_physics1",
    "HP_physics2", "HP_playerLight", "HP_poleSheath", "HP_portrait", "HP_projectileImpact", "HP_prop01",
    "HP_prop02", "HP_Quiver", "HP_relic", "HP_right_Shoulder", "HP_rightAnkle", "HP_rightArm",
    "HP_rightBackSheath", "HP_rightBeam", "HP_rightEar", "HP_rightElbow", "HP_rightEye", "HP_rightFist",
    "HP_rightFoot", "HP_rightHand", "HP_rightHipSheath", "HP_rightHorn", "HP_rightKnee", "HP_rightScabbard",
    "HP_rightShield", "HP_rightShoulder", "HP_rightShoulderPad", "HP_rightWeapon", "HP_rightWeapon_fx",
    "HP_saddle", "HP_sheath", "HP_shield", "HP_shieldSheath", "HP_skull", "HP_spineMid", "HP_staffSheath",
    "HP_state", "HP_tail", "HP_tailTip", "HP_throat", "HP_top", "HP_trail1", "HP_trail2", "HP_trail_L",
    "HP_trail_R", "HP_trophy1", "HP_trophy2", "HP_trophy3", "HP_UI", "HP_UIAnimated", "HP_Unique",
    "HP_Unique_Invulnerable", "HP_uniqueFX", "HP_vfx", "HP_weaponTip",
};

std::string Lower(std::string_view text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

} // namespace

std::string_view D4HardpointName(u32 hash) {
    static const std::unordered_map<u32, std::string_view> byHash = [] {
        std::unordered_map<u32, std::string_view> out;
        for (const char* name : kHardpoints)
            out.emplace(::whiteout::sno::d4::hashLowerColon(name), name);
        return out;
    }();
    const auto found = byHash.find(hash);
    return found != byHash.end() ? found->second : std::string_view{};
}

std::string D4HardpointWords(std::string_view name) {
    if (name == "default")
        return "Origin Ref";
    if (!name.starts_with("HP_") || name.size() < 4)
        return {};
    // `leftHipSheath_alt`: a word starts at a capital, a digit or after a rule.
    std::vector<std::string> words(1);
    char before = 'A';
    for (const char c : name.substr(3)) {
        const auto is = [](int (*test)(int), char ch) { return test(static_cast<unsigned char>(ch)) != 0; };
        const bool starts = (is(std::isupper, c) && !is(std::isupper, before)) ||
                            (is(std::isdigit, c) && !is(std::isdigit, before));
        if ((starts || c == '_') && !words.back().empty())
            words.emplace_back();
        if (c != '_')
            words.back() += words.back().empty() ? static_cast<char>(std::toupper(static_cast<unsigned char>(c))) : c;
        before = c;
    }
    if (words.back().empty())
        words.pop_back();
    // Warcraft III puts the side last, and a second one of a kind after it.
    if (words.size() > 1 && (words[0] == "Left" || words[0] == "Right"))
        std::rotate(words.begin(), words.begin() + 1,
                    words.end() - (Lower(words.back()) == "alt" && words.size() > 2 ? 1 : 0));
    std::string out;
    for (const std::string& word : words)
        out += (Lower(word) == "alt" ? std::string("Alternate") : word) + " ";
    return out + "Ref";
}

DiabloClipIntent D4ClipIntentOf(std::string_view name) {
    using Intent = DiabloClipIntent;
    static const std::unordered_map<std::string_view, Intent> kByName = {
        {"AnimKey_Neutral", Intent::Stand},  {"AnimKey_Walk", Intent::Walk},
        {"AnimKey_Run", Intent::Run},        {"Death", Intent::Death},
        {"AnimKey_Dead", Intent::Dead},      {"AnimKey_Dead_Pose", Intent::Dead},
        {"GetHit", Intent::StandHit},        {"GetHit_Left", Intent::StandHit},
        {"GetHit_Right", Intent::StandHit},  {"GetHit_Back", Intent::StandHit},
        {"AnimKey_MonsterAffix_Cast", Intent::Spell},
    };
    if (const auto found = kByName.find(name); found != kByName.end())
        return found->second;
    if (IsD4AnimKey(name) || name.find('(') != std::string_view::npos)
        return Intent::None;
    if (name.starts_with("Summoned_Animating"))
        return Intent::Birth;
    const std::string lower = Lower(name);
    const auto says = [&](std::string_view word) { return lower.find(word) != std::string::npos; };
    if (says("taunt") || says("death") || says("stagger"))
        return Intent::None;
    if (says("attack") || says("attk"))
        return Intent::Attack;
    return says("_cast") && !says("caster") ? Intent::Spell : Intent::None;
}

bool IsD4AnimKey(std::string_view name) {
    return name.starts_with("AnimKey_");
}

} // namespace whiteout::flakes::io

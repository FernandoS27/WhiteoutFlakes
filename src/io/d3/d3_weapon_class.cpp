#include "io/d3/d3_weapon_class.h"

namespace whiteout::flakes::io {

namespace {

using ::whiteout::sno::d3::native::PlayerClass;

// The maps' numbers.
enum : i32 {
    kNone = -1,
    k1HSwing = 1,
    k1HThrust = 2,
    k2HSwing = 3,
    k2HThrust = 4,
    kStaff = 5,
    kWand = 8,
    kDual = 9,
    kHthOrb = 10,
    k1HSwingOrb = 11,
    k1HThrustOrb = 12,
    kDualSwordFist = 13,
    kDualFistFist = 14,
    k1HFist = 15,
    kHandCrossbow = 17,
    kWandOrb = 18,
    k1HSwingShield = 19,
    k1HThrustShield = 20,
    kHthShield = 21,
    k2HSwingShield = 22,
    k2HThrustShield = 23,
    kStaffShield = 24,
    k2HFlail = 25,
    k2HFlailShield = 26,
};

// ItemType flags 52, 92 and 134, and 26 and 119: the types' records are the
// server's in 2.8, so they go by name.
bool IsOrb(const D3Held& h) {
    return h.any && (h.type == "Orb" || h.type == "Mojo");
}
bool IsShield(const D3Held& h) {
    return h.any && (h.type == "Shield" || h.type == "CrusaderShield");
}

bool IsOneHanded(i32 cls) {
    return cls == k1HSwing || cls == k1HThrust || cls == k1HFist || cls == kHandCrossbow;
}

} // namespace

i32 D3WeaponClassFor(PlayerClass cls, const D3Held& right, const D3Held& left) {
    // 0xAEE7A0: the right hand's, and the left's only where the right is empty.
    const i32 rightClass = right.any ? right.holdType : kNone;
    const i32 leftClass = left.any ? left.holdType : kNone;
    const i32 held = right.any ? rightClass : leftClass;
    const bool orb = IsOrb(right) || IsOrb(left) || (left.any && left.type == "NecromancerOffhand");
    const bool shield = IsShield(right) || IsShield(left);
    if (held == kNone)
        return orb ? kHthOrb : shield ? kHthShield : kNone;

    // 0xABFD10: the classes that fight with two weapons.
    const bool two = (cls == PlayerClass::DemonHunter || cls == PlayerClass::Barbarian || cls == PlayerClass::Monk) &&
                     IsOneHanded(rightClass) && IsOneHanded(leftClass);
    if (two && held != kDual) {
        if (cls != PlayerClass::Monk)
            return kDual;
        const bool rightFist = rightClass == k1HFist, leftFist = leftClass == k1HFist;
        return rightFist && leftFist ? kDualFistFist : rightFist || leftFist ? kDualSwordFist : kDual;
    }
    if (orb)
        return held == k1HSwing ? k1HSwingOrb : held == k1HThrust ? k1HThrustOrb : held == kWand ? kWandOrb : kHthOrb;
    if (shield && (cls == PlayerClass::Crusader || cls == PlayerClass::Necromancer)) {
        switch (held) {
        case k1HSwing:
            return k1HSwingShield;
        case k1HThrust:
            return k1HThrustShield;
        case k2HSwing:
            return k2HSwingShield;
        case k2HThrust:
            return k2HThrustShield;
        case kStaff:
            return kStaffShield;
        case k2HFlail:
            return k2HFlailShield;
        default:
            return kHthShield;
        }
    }
    return held;
}

} // namespace whiteout::flakes::io

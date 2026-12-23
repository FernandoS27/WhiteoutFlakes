#pragma once

// The rig record's values as the node wheel's `Rig ▸` and the Nodes panel's Rig
// section list them: the catalog key of each, and what it writes.

#include "localization.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/rigging/record.h>

#include <iterator>
#include <string>

namespace whiteout::flakes::rig_words {

/// Left before right, as the figure's sides are read; `kSideOf` is what each is.
inline constexpr const char* kSides[] = {"rig.side.left", "rig.side.centre", "rig.side.right"};
inline constexpr ::whiteout::models::wem::RigSide kSideOf[] = {::whiteout::models::wem::RigSide::Left,
                                                               ::whiteout::models::wem::RigSide::Centre,
                                                               ::whiteout::models::wem::RigSide::Right};
/// In the enum's order: Goal and Pole, an IK stage's controls which no file is
/// written with (EDIT_MODE_ANIMATION_NEXT_PLAN.md K2), then Digit, appended
/// after them (EDIT_MODE_TPOSE_NEXT_PLAN.md N1).
inline constexpr const char* kRoles[] = {
    "rig.role.none",  "rig.role.body", "rig.role.spine", "rig.role.neck", "rig.role.head", "rig.role.clavicle",
    "rig.role.upper", "rig.role.lower", "rig.role.hock",  "rig.role.end",  "rig.role.toe",  "rig.role.twist",
    "rig.role.pad",   "rig.role.prop", "rig.role.goal",  "rig.role.pole", "rig.role.digit"};
/// Both in their enum's order.
inline constexpr const char* kLimbs[] = {"rig.limb.other", "rig.limb.arm", "rig.limb.leg"};
inline constexpr const char* kPlants[] = {"rig.plant.by_role", "rig.plant.on_ground", "rig.plant.always",
                                          "rig.plant.free"};
/// A Twist bone's share of its End's turn, and what each writes to
/// `NodeRig::twistShare`.
inline constexpr const char* kTwists[] = {"rig.twist.animations", "rig.twist.none", "rig.twist.25",
                                          "rig.twist.50",         "rig.twist.75",   "rig.twist.100"};
inline constexpr f32 kTwistShareOf[] = {0.0f, -1.0f, 0.25f, 0.5f, 0.75f, 1.0f};
static_assert(std::size(kTwistShareOf) == std::size(kTwists));

/// What told the rig its parts.
inline std::string Source(::whiteout::models::wem::RigSource source) {
    return i18n::tr((std::string("rig.source.") + ::whiteout::models::wem::ToString(source)).c_str());
}

} // namespace whiteout::flakes::rig_words

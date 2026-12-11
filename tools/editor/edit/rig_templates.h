#pragma once

// ============================================================================
// Rig templates (MCP_SERVER_PLAN.md M3.3): a biped, a quadruped, a bird and a
// chain, fitted to the landmarks an agent gives and to the meshes' bounds for
// the ones it leaves out. Named as Warcraft III's HD rigs are
// (`pelvis_bind_jnt`, `L_upr_arm_bind_jnt`, `bone_hand_left`), so the rig
// detection reads every bone as the template means it, and given the
// attachment points of the game being edited. The left side is +Y; the right
// is its mirror.
//
// Device-free: a plan of joints, which a command adds to the tree.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/nodes/node.h>

#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

enum class RigTemplate : u8 { Biped, Quadruped, Bird, Chain };

/// One joint of a plan, and what the detection should call it.
struct TemplateJoint {
    std::string name;
    u32 parent = wem::kInvalidIndex; ///< Into the plan's joints; invalid for a top.
    Vector3f at{0, 0, 0};            ///< Document space.
    wem::NodeKind kind = wem::NodeKind::Bone;
    wem::RigRole role = wem::RigRole::None;
    wem::RigSide side = wem::RigSide::Centre;
    wem::RigLimb limb = wem::RigLimb::Other;
};

struct RigPlan {
    std::vector<TemplateJoint> joints;
    /// The landmarks a caller gave that the template read, and the ones it
    /// measured from the bounds instead.
    std::vector<std::string> given;
    std::vector<std::string> measured;
    /// Landmark names it does not know: a typo is said, not ignored.
    std::vector<std::string> unknown;
};

/// The landmarks @p kind reads, each a point on the LEFT side (+Y) or the
/// centre line; a right-side point given is mirrored.
std::span<const char* const> TemplateLandmarks(RigTemplate kind);

struct RigPlanOptions {
    /// The meshes' bounds, document space: what an absent landmark is measured
    /// from. A box 100 tall at the origin when there are no meshes.
    Vector3f lo{-25, -25, 0};
    Vector3f hi{25, 25, 100};
    /// A Warcraft III unit in the document's: the least size a figure is
    /// taken to have, so a flat or empty box still makes one.
    f32 unit = 1.0f;
    bool attachments = true;
    /// Put in front of every joint name: a second figure's rig.
    std::string prefix;
    /// The attachment points as StarCraft II spells them (`Ref_Origin`,
    /// `Ref_Hand Left`) rather than Warcraft III (`Origin Ref`): each game
    /// finds a point by its own name.
    bool starcraftNames = false;
    /// A chain's joints (2 to 64), from `start` to `end`.
    u32 count = 4;
    /// The meshes' vertices, document space, when there are any: what tells
    /// arms held out (a T-pose) from arms hanging beside a held weapon, which
    /// the bounds alone cannot.
    std::vector<Vector3f> points;
};

RigPlan PlanRig(RigTemplate kind, const std::unordered_map<std::string, Vector3f>& landmarks,
                const RigPlanOptions& options);

} // namespace whiteout::flakes::edit

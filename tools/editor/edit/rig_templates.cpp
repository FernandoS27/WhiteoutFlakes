#include "edit/rig_templates.h"

#include <algorithm>
#include <cmath>
#include <string_view>

namespace whiteout::flakes::edit {

namespace {

using Role = wem::RigRole;
using Side = wem::RigSide;
using Limb = wem::RigLimb;

constexpr const char* kBiped[] = {"pelvis", "chest", "neck", "head", "head_top", "shoulder",
                                  "elbow",  "wrist", "hip",  "knee", "ankle",    "toe"};
constexpr const char* kQuadruped[] = {"pelvis",       "chest",      "neck",       "head",       "head_top",
                                      "tail_base",    "tail_tip",   "front_hip",  "front_knee", "front_hock",
                                      "front_foot",   "hip",        "knee",       "hock",       "foot"};
constexpr const char* kBird[] = {"pelvis",   "chest",   "neck", "head", "head_top", "wing_root", "wing_mid",
                                 "wing_tip", "hip",     "knee", "ankle", "toe",     "tail"};
constexpr const char* kChain[] = {"start", "end"};

Vector3f Lerp(const Vector3f& a, const Vector3f& b, f32 t) {
    return a + (b - a) * t;
}

/// Whether a biped's arms are held out along Y: the shoulders' band reaches
/// far from the centre line, and further than the hips' band does -- a
/// shield or a sword at the side widens the bounds, never only up there.
bool ArmsSpread(const RigPlanOptions& o, f32 h, f32 halfWidth) {
    if (o.points.empty())
        return halfWidth > 0.35f * h;
    f32 shoulders = 0.0f;
    f32 hips = 0.0f;
    for (const Vector3f& p : o.points) {
        const f32 z = (p.z - o.lo.z) / h;
        if (z >= 0.74f && z <= 0.88f)
            shoulders = (std::max)(shoulders, std::abs(p.y));
        else if (z >= 0.35f && z <= 0.65f)
            hips = (std::max)(hips, std::abs(p.y));
    }
    return shoulders > 0.35f * h && shoulders > 1.3f * hips;
}

/// The landmarks as given, or measured from the bounds; a point on the right
/// is taken to the left, where the template builds.
class Landmarks {
public:
    Landmarks(const std::unordered_map<std::string, Vector3f>& given, std::span<const char* const> names,
              RigPlan& plan)
        : given_(given), plan_(plan) {
        for (const auto& [name, at] : given) {
            if (std::find_if(names.begin(), names.end(), [&](const char* n) { return name == n; }) == names.end())
                plan.unknown.push_back(name);
        }
    }
    Vector3f operator()(const char* name, const Vector3f& measured) {
        const auto found = given_.find(name);
        if (found == given_.end()) {
            plan_.measured.push_back(name);
            return measured;
        }
        plan_.given.push_back(name);
        return Vector3f{found->second.x, std::abs(found->second.y), found->second.z};
    }

private:
    const std::unordered_map<std::string, Vector3f>& given_;
    RigPlan& plan_;
};

struct Builder {
    RigPlan& plan;
    const std::string& prefix;
    bool starcraft = false;

    u32 Add(std::string name, u32 parent, const Vector3f& at, Role role, Side side = Side::Centre,
            Limb limb = Limb::Other, wem::NodeKind kind = wem::NodeKind::Bone) {
        TemplateJoint joint;
        joint.name = kind == wem::NodeKind::Attachment ? std::move(name) : prefix + name;
        joint.parent = parent;
        joint.at = at;
        joint.kind = kind;
        joint.role = role;
        joint.side = side;
        joint.limb = limb;
        plan.joints.push_back(std::move(joint));
        return static_cast<u32>(plan.joints.size() - 1);
    }
    /// @p name as Warcraft III spells it; StarCraft II's puts the same
    /// keywords after `Ref_`, so `Hand Left Ref` is `Ref_Hand Left`.
    u32 Attach(std::string_view name, u32 parent, const Vector3f& at) {
        constexpr std::string_view kSuffix = " Ref";
        std::string spelled(name);
        if (starcraft && name.ends_with(kSuffix))
            spelled = "Ref_" + std::string(name.substr(0, name.size() - kSuffix.size()));
        return Add(std::move(spelled), parent, at, Role::None, Side::Centre, Limb::Other, wem::NodeKind::Attachment);
    }
    /// A left-side chain added again on the right: `L_` to `R_`, `left` to
    /// `right`, y mirrored, and each parent the right-side copy of its own
    /// when it has one.
    void MirrorFrom(u32 first) {
        const u32 last = static_cast<u32>(plan.joints.size());
        std::vector<u32> copyOf(last, wem::kInvalidIndex);
        for (u32 i = first; i < last; ++i) {
            TemplateJoint joint = plan.joints[i];
            std::string& name = joint.name;
            if (const usize at = name.find("L_"); at != std::string::npos)
                name.replace(at, 2, "R_");
            if (const usize at = name.find("left"); at != std::string::npos)
                name.replace(at, 4, "right");
            if (const usize at = name.find("Left"); at != std::string::npos)
                name.replace(at, 4, "Right");
            joint.at.y = -joint.at.y;
            if (joint.side == Side::Left)
                joint.side = Side::Right;
            if (joint.parent != wem::kInvalidIndex && joint.parent >= first && joint.parent < last)
                joint.parent = copyOf[joint.parent];
            plan.joints.push_back(std::move(joint));
            copyOf[i] = static_cast<u32>(plan.joints.size() - 1);
        }
    }
};

void Biped(Builder& b, Landmarks& land, const RigPlanOptions& o) {
    const f32 h = (std::max)(o.hi.z - o.lo.z, o.unit);
    const f32 halfWidth = (std::max)(std::abs(o.lo.y), std::abs(o.hi.y));
    const f32 cx = 0.5f * (o.lo.x + o.hi.x);
    const f32 z0 = o.lo.z;
    // Arms out along Y (a T or A pose) when the shoulders reach that far.
    const bool spread = ArmsSpread(o, h, halfWidth);
    const f32 reach = (std::max)(0.9f * halfWidth - 0.13f * h, 0.1f * h);
    const Vector3f pelvis = land("pelvis", {cx, 0, z0 + 0.53f * h});
    const Vector3f chest = land("chest", {cx, 0, z0 + 0.72f * h});
    const Vector3f neck = land("neck", {cx, 0, z0 + 0.84f * h});
    const Vector3f head = land("head", {cx, 0, z0 + 0.89f * h});
    const Vector3f top = land("head_top", {cx, 0, z0 + h});
    const Vector3f shoulder = land("shoulder", {cx, 0.13f * h, z0 + 0.81f * h});
    const Vector3f elbow = land("elbow", spread ? Vector3f{cx, 0.13f * h + 0.5f * reach, z0 + 0.81f * h}
                                                : Vector3f{cx, 0.16f * h, z0 + 0.64f * h});
    const Vector3f wrist = land("wrist", spread ? Vector3f{cx, 0.13f * h + 0.9f * reach, z0 + 0.81f * h}
                                                : Vector3f{cx, 0.17f * h, z0 + 0.49f * h});
    const Vector3f hip = land("hip", {cx, 0.09f * h, z0 + 0.50f * h});
    const Vector3f knee = land("knee", {cx + 0.01f * h, 0.09f * h, z0 + 0.28f * h});
    const Vector3f ankle = land("ankle", {cx, 0.09f * h, z0 + 0.05f * h});
    const Vector3f toe = land("toe", {cx + 0.07f * h, 0.09f * h, z0 + 0.01f * h});

    const u32 root = b.Add("pelvis_bind_jnt", wem::kInvalidIndex, pelvis, Role::Body);
    const u32 spine = b.Add("spine_01_bind_jnt", root, Lerp(pelvis, chest, 0.5f), Role::Spine);
    const u32 ribs = b.Add("chest_bind_jnt", spine, chest, Role::Spine);
    const u32 collar = b.Add("neck_bind_jnt", ribs, neck, Role::Neck);
    const u32 skull = b.Add("head_bind_jnt", collar, head, Role::Head);
    const u32 first = static_cast<u32>(b.plan.joints.size());
    const Vector3f clavicle{chest.x, shoulder.y * 0.35f, chest.z + (shoulder.z - chest.z) * 0.8f};
    const u32 shoulderJoint = b.Add("L_shoulder_bind_jnt", ribs, clavicle, Role::Clavicle, Side::Left, Limb::Arm);
    const u32 upper = b.Add("L_upr_arm_bind_jnt", shoulderJoint, shoulder, Role::Upper, Side::Left, Limb::Arm);
    const u32 lower = b.Add("L_lwr_arm_bind_jnt", upper, elbow, Role::Lower, Side::Left, Limb::Arm);
    const u32 hand = b.Add("bone_hand_left", lower, wrist, Role::End, Side::Left, Limb::Arm);
    const u32 thigh = b.Add("L_leg_01_bind_jnt", root, hip, Role::Upper, Side::Left, Limb::Leg);
    const u32 shin = b.Add("L_leg_02_bind_jnt", thigh, knee, Role::Lower, Side::Left, Limb::Leg);
    const u32 foot = b.Add("bone_leg_left", shin, ankle, Role::End, Side::Left, Limb::Leg);
    b.Add("L_toe_bind_jnt", foot, toe, Role::Toe, Side::Left, Limb::Leg);
    if (o.attachments) {
        b.Attach("Hand Left Ref", hand, wrist);
        b.Attach("Foot Left Ref", foot, ankle);
    }
    b.MirrorFrom(first);
    if (o.attachments) {
        b.Attach("Origin Ref", root, Vector3f{pelvis.x, 0, z0});
        b.Attach("Chest Ref", ribs, chest);
        b.Attach("Head Ref", skull, head);
        b.Attach("Overhead Ref", skull, top + Vector3f{0, 0, 0.05f * h});
    }
}

void Quadruped(Builder& b, Landmarks& land, const RigPlanOptions& o) {
    const f32 h = (std::max)(o.hi.z - o.lo.z, o.unit);
    const f32 d = (std::max)(o.hi.x - o.lo.x, o.unit);
    const f32 w = (std::max)((std::max)(std::abs(o.lo.y), std::abs(o.hi.y)), 0.05f * d);
    const f32 x0 = o.lo.x;
    const f32 z0 = o.lo.z;
    const Vector3f pelvis = land("pelvis", {x0 + 0.25f * d, 0, z0 + 0.60f * h});
    const Vector3f chest = land("chest", {x0 + 0.65f * d, 0, z0 + 0.62f * h});
    const Vector3f neck = land("neck", {x0 + 0.80f * d, 0, z0 + 0.75f * h});
    const Vector3f head = land("head", {x0 + 0.92f * d, 0, z0 + 0.85f * h});
    const Vector3f top = land("head_top", {x0 + 0.92f * d, 0, z0 + h});
    const Vector3f tailBase = land("tail_base", {x0 + 0.12f * d, 0, z0 + 0.62f * h});
    const Vector3f tailTip = land("tail_tip", {x0, 0, z0 + 0.50f * h});
    const f32 side = 0.45f * w;
    const Vector3f fhip = land("front_hip", {chest.x, side, z0 + 0.55f * h});
    const Vector3f fknee = land("front_knee", {chest.x, side, z0 + 0.30f * h});
    const Vector3f fhock = land("front_hock", {chest.x, side, z0 + 0.10f * h});
    const Vector3f ffoot = land("front_foot", {chest.x + 0.03f * d, side, z0});
    const Vector3f hip = land("hip", {pelvis.x, side, z0 + 0.55f * h});
    const Vector3f knee = land("knee", {pelvis.x + 0.05f * d, side, z0 + 0.32f * h});
    const Vector3f hock = land("hock", {pelvis.x - 0.03f * d, side, z0 + 0.12f * h});
    const Vector3f foot = land("foot", {pelvis.x, side, z0});

    const u32 root = b.Add("pelvis_bind_jnt", wem::kInvalidIndex, pelvis, Role::Body);
    const u32 spine = b.Add("spine_01_bind_jnt", root, Lerp(pelvis, chest, 0.5f), Role::Spine);
    const u32 ribs = b.Add("chest_bind_jnt", spine, chest, Role::Spine);
    const u32 collar = b.Add("neck_bind_jnt", ribs, neck, Role::Neck);
    const u32 skull = b.Add("head_bind_jnt", collar, head, Role::Head);
    const u32 tail = b.Add("tail_01_bind_jnt", root, tailBase, Role::None);
    b.Add("tail_02_bind_jnt", tail, tailTip, Role::None);
    const u32 first = static_cast<u32>(b.plan.joints.size());
    const u32 f1 = b.Add("L_foreleg_01_bind_jnt", ribs, fhip, Role::Upper, Side::Left, Limb::Leg);
    const u32 f2 = b.Add("L_foreleg_02_bind_jnt", f1, fknee, Role::Lower, Side::Left, Limb::Leg);
    const u32 f3 = b.Add("L_foreleg_03_bind_jnt", f2, fhock, Role::Hock, Side::Left, Limb::Leg);
    const u32 fend = b.Add("L_front_foot_bind_jnt", f3, ffoot, Role::End, Side::Left, Limb::Leg);
    const u32 h1 = b.Add("L_hindleg_01_bind_jnt", root, hip, Role::Upper, Side::Left, Limb::Leg);
    const u32 h2 = b.Add("L_hindleg_02_bind_jnt", h1, knee, Role::Lower, Side::Left, Limb::Leg);
    const u32 h3 = b.Add("L_hindleg_03_bind_jnt", h2, hock, Role::Hock, Side::Left, Limb::Leg);
    b.Add("L_hind_foot_bind_jnt", h3, foot, Role::End, Side::Left, Limb::Leg);
    if (o.attachments)
        b.Attach("Foot Left Ref", fend, ffoot);
    b.MirrorFrom(first);
    if (o.attachments) {
        b.Attach("Origin Ref", root, Vector3f{0.5f * (o.lo.x + o.hi.x), 0, z0});
        b.Attach("Chest Ref", ribs, chest);
        b.Attach("Head Ref", skull, head);
        b.Attach("Overhead Ref", skull, top + Vector3f{0, 0, 0.05f * h});
    }
}

void Bird(Builder& b, Landmarks& land, const RigPlanOptions& o) {
    const f32 h = (std::max)(o.hi.z - o.lo.z, o.unit);
    const f32 d = (std::max)(o.hi.x - o.lo.x, o.unit);
    const f32 span = (std::max)((std::max)(std::abs(o.lo.y), std::abs(o.hi.y)), 0.2f * h);
    const f32 cx = 0.5f * (o.lo.x + o.hi.x);
    const f32 z0 = o.lo.z;
    const Vector3f pelvis = land("pelvis", {cx, 0, z0 + 0.45f * h});
    const Vector3f chest = land("chest", {cx + 0.10f * d, 0, z0 + 0.58f * h});
    const Vector3f neck = land("neck", {cx + 0.20f * d, 0, z0 + 0.75f * h});
    const Vector3f head = land("head", {cx + 0.25f * d, 0, z0 + 0.86f * h});
    const Vector3f top = land("head_top", {cx + 0.25f * d, 0, z0 + h});
    const Vector3f wingRoot = land("wing_root", {chest.x, 0.15f * span, chest.z + 0.05f * h});
    const Vector3f wingMid = land("wing_mid", {chest.x - 0.05f * d, 0.55f * span, chest.z + 0.08f * h});
    const Vector3f wingTip = land("wing_tip", {chest.x - 0.10f * d, 0.95f * span, chest.z + 0.05f * h});
    const Vector3f hip = land("hip", {pelvis.x, 0.08f * h, z0 + 0.40f * h});
    const Vector3f knee = land("knee", {pelvis.x + 0.03f * d, 0.08f * h, z0 + 0.22f * h});
    const Vector3f ankle = land("ankle", {pelvis.x, 0.08f * h, z0 + 0.04f * h});
    const Vector3f toe = land("toe", {pelvis.x + 0.08f * d, 0.08f * h, z0});
    const Vector3f tailAt = land("tail", {o.lo.x + 0.05f * d, 0, pelvis.z});

    const u32 root = b.Add("pelvis_bind_jnt", wem::kInvalidIndex, pelvis, Role::Body);
    const u32 ribs = b.Add("chest_bind_jnt", root, chest, Role::Spine);
    const u32 collar = b.Add("neck_bind_jnt", ribs, neck, Role::Neck);
    const u32 skull = b.Add("head_bind_jnt", collar, head, Role::Head);
    b.Add("tail_01_bind_jnt", root, tailAt, Role::None);
    const u32 first = static_cast<u32>(b.plan.joints.size());
    // `wing` is a word the detection leaves alone: a wing is no arm to it.
    const u32 w1 = b.Add("L_wing_01_bind_jnt", ribs, wingRoot, Role::None, Side::Centre);
    const u32 w2 = b.Add("L_wing_02_bind_jnt", w1, wingMid, Role::None, Side::Centre);
    b.Add("L_wing_03_bind_jnt", w2, wingTip, Role::None, Side::Centre);
    const u32 thigh = b.Add("L_leg_01_bind_jnt", root, hip, Role::Upper, Side::Left, Limb::Leg);
    const u32 shin = b.Add("L_leg_02_bind_jnt", thigh, knee, Role::Lower, Side::Left, Limb::Leg);
    const u32 foot = b.Add("bone_leg_left", shin, ankle, Role::End, Side::Left, Limb::Leg);
    b.Add("L_toe_bind_jnt", foot, toe, Role::Toe, Side::Left, Limb::Leg);
    if (o.attachments)
        b.Attach("Foot Left Ref", foot, ankle);
    b.MirrorFrom(first);
    if (o.attachments) {
        b.Attach("Origin Ref", root, Vector3f{pelvis.x, 0, z0});
        b.Attach("Chest Ref", ribs, chest);
        b.Attach("Head Ref", skull, head);
        b.Attach("Overhead Ref", skull, top + Vector3f{0, 0, 0.05f * h});
    }
}

void Chain(Builder& b, Landmarks& land, const RigPlanOptions& o) {
    const f32 cx = 0.5f * (o.lo.x + o.hi.x);
    const f32 cy = 0.5f * (o.lo.y + o.hi.y);
    const Vector3f start = land("start", {cx, cy, o.lo.z});
    const Vector3f end = land("end", {cx, cy, o.hi.z});
    const u32 count = std::clamp(o.count, 2u, 64u);
    u32 parent = wem::kInvalidIndex;
    for (u32 i = 0; i < count; ++i) {
        char name[32];
        std::snprintf(name, sizeof(name), "chain_%02u_bind_jnt", i + 1);
        parent = b.Add(name, parent, Lerp(start, end, static_cast<f32>(i) / static_cast<f32>(count - 1)), Role::None);
    }
}

} // namespace

std::span<const char* const> TemplateLandmarks(RigTemplate kind) {
    switch (kind) {
    case RigTemplate::Biped:
        return kBiped;
    case RigTemplate::Quadruped:
        return kQuadruped;
    case RigTemplate::Bird:
        return kBird;
    case RigTemplate::Chain:
        break;
    }
    return kChain;
}

RigPlan PlanRig(RigTemplate kind, const std::unordered_map<std::string, Vector3f>& landmarks,
                const RigPlanOptions& options) {
    RigPlan plan;
    Landmarks land(landmarks, TemplateLandmarks(kind), plan);
    Builder builder{plan, options.prefix, options.starcraftNames};
    switch (kind) {
    case RigTemplate::Biped:
        Biped(builder, land, options);
        break;
    case RigTemplate::Quadruped:
        Quadruped(builder, land, options);
        break;
    case RigTemplate::Bird:
        Bird(builder, land, options);
        break;
    case RigTemplate::Chain:
        Chain(builder, land, options);
        break;
    }
    return plan;
}

} // namespace whiteout::flakes::edit

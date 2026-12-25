#include "io/m3/m3_pose_solvers.h"

#include "io/m3/m3_billboard.h"

#include <algorithm>
#include <cmath>
#include <tuple>

namespace whiteout::flakes::io {

using renderer::animation::PoseStageContext;
using renderer::model::FrameState;

namespace {

Vector3f TranslationOf(const Matrix44f& m) {
    return {m.data[3][0], m.data[3][1], m.data[3][2]};
}

f32 Dot(const Vector3f& a, const Vector3f& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
Vector3f Cross(const Vector3f& a, const Vector3f& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
Vector3f Sub(const Vector3f& a, const Vector3f& b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}
Vector3f Add(const Vector3f& a, const Vector3f& b) {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}
f32 Length(const Vector3f& v) {
    return std::sqrt(Dot(v, v));
}
Vector3f Normalize(const Vector3f& v, const Vector3f& fallback = {0.0f, 0.0f, 1.0f}) {
    const f32 l = Length(v);
    return (l > 1e-6f) ? Vector3f{v.x / l, v.y / l, v.z / l} : fallback;
}

/// @brief Rotate a bone's world matrix about @p axis through @p pivot.
///
/// The delta is applied to the *world* matrix rather than by rebuilding the
/// local TRS and re-stripping the parent, which is what `ApplyChainToBones`
/// does. Same result for the pose, and it keeps this stage independent of how
/// a format composed its locals — the reason it can be tested without a model.
Matrix44f RotateAbout(const Matrix44f& m, const Vector3f& pivot, const Vector3f& axis,
                      f32 radians) {
    const f32 c = std::cos(radians), s = std::sin(radians), t = 1.0f - c;
    const Vector3f a = Normalize(axis);
    // Row-vector rotation, matching the convention the rest of the pose uses.
    Matrix44f r = Matrix44f::identity();
    r.data[0][0] = t * a.x * a.x + c;
    r.data[0][1] = t * a.x * a.y + s * a.z;
    r.data[0][2] = t * a.x * a.z - s * a.y;
    r.data[1][0] = t * a.x * a.y - s * a.z;
    r.data[1][1] = t * a.y * a.y + c;
    r.data[1][2] = t * a.y * a.z + s * a.x;
    r.data[2][0] = t * a.x * a.z + s * a.y;
    r.data[2][1] = t * a.y * a.z - s * a.x;
    r.data[2][2] = t * a.z * a.z + c;

    Matrix44f out = m;
    // Rotate the basis rows...
    for (i32 row = 0; row < 3; ++row) {
        const Vector3f b{m.data[row][0], m.data[row][1], m.data[row][2]};
        out.data[row][0] = b.x * r.data[0][0] + b.y * r.data[1][0] + b.z * r.data[2][0];
        out.data[row][1] = b.x * r.data[0][1] + b.y * r.data[1][1] + b.z * r.data[2][1];
        out.data[row][2] = b.x * r.data[0][2] + b.y * r.data[1][2] + b.z * r.data[2][2];
    }
    // ...and orbit the translation about the pivot.
    const Vector3f p = Sub(TranslationOf(m), pivot);
    const Vector3f q{p.x * r.data[0][0] + p.y * r.data[1][0] + p.z * r.data[2][0],
                     p.x * r.data[0][1] + p.y * r.data[1][1] + p.z * r.data[2][1],
                     p.x * r.data[0][2] + p.y * r.data[1][2] + p.z * r.data[2][2]};
    const Vector3f moved = Add(pivot, q);
    out.data[3][0] = moved.x;
    out.data[3][1] = moved.y;
    out.data[3][2] = moved.z;
    return out;
}

Vector3f Scaled(const Vector3f& v, f32 k) {
    return {v.x * k, v.y * k, v.z * k};
}

/// A row-vector rotation matrix whose rows are the images of x, y and z.
Matrix44f Rows(const Vector3f& x, const Vector3f& y, const Vector3f& z) {
    Matrix44f m = Matrix44f::identity();
    const Vector3f rows[3] = {x, y, z};
    for (i32 r = 0; r < 3; ++r) {
        m.data[r][0] = rows[r].x;
        m.data[r][1] = rows[r].y;
        m.data[r][2] = rows[r].z;
    }
    return m;
}

/// `sub_10055AC20` over a projection: @p d with its share along @p normal
/// taken off, then @p weight of it given back — 0 keeps none of that turn,
/// 1 all of it (`CTurretSolver`'s first helper, `0x102A31F50`).
Vector3f Weigh(const Vector3f& d, const Vector3f& normal, f32 weight) {
    const Vector3f flat = Sub(d, Scaled(normal, Dot(d, normal)));
    if (Length(flat) <= 1e-6f)
        return d;
    const Vector3f off = Normalize(flat);
    return Normalize(Add(off, Scaled(Sub(d, off), weight)), d);
}

} // namespace

void M3CarryDescendants(FrameState& fs, std::span<const i32> parents,
                        std::span<const std::pair<i32, Matrix44f>> moved) {
    if (moved.empty())
        return;
    const std::size_t count = std::min(fs.boneWorldMatrices.size(), parents.size());
    const auto movedAt = [&](i32 bone) -> const std::pair<i32, Matrix44f>* {
        for (const auto& entry : moved)
            if (entry.first == bone)
                return &entry;
        return nullptr;
    };
    for (std::size_t b = 0; b < count; ++b) {
        if (movedAt(static_cast<i32>(b)))
            continue;
        // The nearest ancestor this stage moved: a bone's world is its local
        // chain times that ancestor's, so it takes the ancestor's change.
        i32 p = parents[b];
        for (std::size_t guard = 0; p >= 0 && static_cast<std::size_t>(p) < count && guard <= count; ++guard) {
            if (const auto* ancestor = movedAt(p)) {
                fs.boneWorldMatrices[b] = fs.boneWorldMatrices[b] * Matrix44f::inverse(ancestor->second) *
                                          fs.boneWorldMatrices[static_cast<std::size_t>(p)];
                break;
            }
            p = parents[static_cast<std::size_t>(p)];
        }
    }
}

f32 M3TurretEase(f32 t) {
    t = (t < 0.0f) ? 0.0f : ((t > 1.0f) ? 1.0f : t);
    return t * t * (3.0f - 2.0f * t);
}

Vector3f M3RotateAboutAxis(const Vector3f& v, const Vector3f& axis, f32 radians) {
    const Vector3f a = Normalize(axis);
    const f32 c = std::cos(radians), s = std::sin(radians);
    const Vector3f term1{v.x * c, v.y * c, v.z * c};
    const Vector3f cr = Cross(a, v);
    const Vector3f term2{cr.x * s, cr.y * s, cr.z * s};
    const f32 d = Dot(a, v) * (1.0f - c);
    return {term1.x + term2.x + a.x * d, term1.y + term2.y + a.y * d,
            term1.z + term2.z + a.z * d};
}

// ---------------------------------------------------------------------------
// IKJT
// ---------------------------------------------------------------------------

void M3JtIkStage::Run(FrameState& fs, const PoseStageContext& ctx) {
    if (chain_.size() < 2 || !ctx.queryGround)
        return;
    const auto& bones = fs.boneWorldMatrices;
    for (i32 b : chain_)
        if (b < 0 || static_cast<std::size_t>(b) >= bones.size())
            return;

    const i32 effector = chain_.back();
    const Vector3f effPos = TranslationOf(bones[effector]);
    const Vector3f parPos = TranslationOf(bones[chain_[chain_.size() - 2]]);

    // ---- goal (CJTIKSolver_ComputeGroundGoal, SC2 0x10281C230) -----------
    // `searchDown_` is the chunk's SIGNED offset — every shipped joint stores
    // -4 or -3. The surface window is `[ref + searchDown, ref + searchUp]`;
    // the query takes "down" as a positive reach, hence the negation, which
    // is the binary's own sign flip on the way into CWorld_QueryGroundAt. A
    // miss falls back to `ref + searchDown` with the value unnegated. Passing
    // the raw negative as the reach is what put the Colossus underground:
    // nothing ever hit, and the fallback sat four units under every foot.
    const f32 downReach = -searchDown_;
    f32 z0 = 0.0f, z1 = 0.0f;
    if (!ctx.queryGround(effPos, searchUp_, downReach, z0))
        z0 = effPos.z + searchDown_;
    // Second probe: the effector mirrored through its parent (for a toe bone,
    // roughly the heel), referenced to the PARENT's height. `fmaxf` of the
    // two, so a foot straddling a ledge rests on the higher surface.
    const Vector3f probe2{2.0f * parPos.x - effPos.x, 2.0f * parPos.y - effPos.y, parPos.z};
    if (!ctx.queryGround(probe2, searchUp_, downReach, z1))
        z1 = parPos.z + searchDown_;

    // When the heel-side surface is above the parent, the goal slides to the
    // midpoint between parent and effector; otherwise it stays under the
    // effector.
    Vector3f goal = (z1 > parPos.z)
                        ? Vector3f{0.5f * (parPos.x + effPos.x), 0.5f * (parPos.y + effPos.y), 0.0f}
                        : Vector3f{effPos.x, effPos.y, 0.0f};
    // The goal keeps the foot's animated height ABOVE THE MODEL: retail adds
    // `effector.z - modelNode.z`, so terrain IK lifts a foot by the terrain's
    // deviation from the unit's own base and has nothing to do on a flat
    // plane at that base. A FrameState is model space, where the model node
    // is the origin, so the term is the effector's z itself.
    f32 goalZ = std::max(z0, z1) + effPos.z;

    // Rate limit, in *real* time: the goal may move at most
    // `dtMs * (maxSpeedPerFrame30 * 0.03)`, with the delta capped at 1000 ms
    // and a non-positive delta counting as one. This is what stops feet
    // popping when a unit crosses a cliff edge, and it is why the stage keeps
    // state. (Retail also waives the clamp when the model node itself moved
    // by more than the limit; the node is the origin here, so never.)
    if (haveGoal_ && maxSpeedPerFrame30_ > 0.0f) {
        const f32 dt =
            ctx.frameDtMs > 0 ? static_cast<f32>(std::min(ctx.frameDtMs, 1000)) : 1.0f;
        const f32 maxDelta = dt * (maxSpeedPerFrame30_ * 0.03f);
        goalZ = std::clamp(goalZ, goalZ_ - maxDelta, goalZ_ + maxDelta);
    }
    goalZ_ = goalZ;
    haveGoal_ = true;
    goal.z = goalZ;

    // Already close enough — the full 3-D distance, since the goal can move
    // sideways too: skip the whole solve, pose untouched. Faithful to
    // `ComputeGroundGoal` returning false, and the reason a flat-ground actor
    // costs nothing.
    const Vector3f off = Sub(goal, effPos);
    if (Dot(off, off) <= tolerance_ * tolerance_)
        return;

    // ---- solve plane -----------------------------------------------------
    // Through root, mid and effector. Degenerate (a straight chain) has no
    // usable normal, so fall back to the plane containing the chain and the
    // goal displacement — a straight leg still has to be able to bend.
    const Vector3f root = TranslationOf(bones[chain_.front()]);
    const Vector3f mid = TranslationOf(bones[chain_[chain_.size() / 2]]);
    Vector3f normal = Cross(Sub(mid, root), Sub(effPos, root));
    if (Length(normal) <= 1e-6f)
        normal = Cross(Sub(effPos, root), Sub(goal, effPos));
    if (Length(normal) <= 1e-6f)
        return;
    normal = Normalize(normal);

    // ---- CCD -------------------------------------------------------------
    // Bounded iterations with a small gain, walking the chain from the tip
    // back toward the root each pass. Every rotation is about the plane
    // normal, so the chain stays in its plane exactly as the 2-D projection
    // in the binary guarantees.
    std::vector<Matrix44f> work(chain_.size());
    for (std::size_t i = 0; i < chain_.size(); ++i)
        work[i] = bones[chain_[i]];

    const f32 tol2 = tolerance_ * tolerance_;
    for (i32 iter = 0; iter < kMaxIterations; ++iter) {
        const Vector3f tip = TranslationOf(work.back());
        const Vector3f err = Sub(goal, tip);
        if (Dot(err, err) <= tol2)
            break;
        for (std::size_t j = chain_.size() - 1; j-- > 0;) {
            const Vector3f pivot = TranslationOf(work[j]);
            const Vector3f toTip = Sub(TranslationOf(work.back()), pivot);
            const Vector3f toGoal = Sub(goal, pivot);
            const f32 lt = Length(toTip), lg = Length(toGoal);
            if (lt <= 1e-6f || lg <= 1e-6f)
                continue;
            // Signed angle between the two, about the plane normal.
            const f32 cosA = std::clamp(Dot(toTip, toGoal) / (lt * lg), -1.0f, 1.0f);
            f32 angle = std::acos(cosA);
            if (Dot(Cross(toTip, toGoal), normal) < 0.0f)
                angle = -angle;
            // Damped, not the full angle: a joint that snaps its tip onto the
            // goal every pass produces a chain that folds hard at whichever
            // joint got there first. Damping spreads the correction along the
            // chain, which is what makes a knee look like a knee.
            const f32 step = angle * kStepDamping;
            if (std::fabs(step) < 1e-7f)
                continue;
            for (std::size_t k = j; k < work.size(); ++k)
                work[k] = RotateAbout(work[k], pivot, normal, step);
        }
    }

    // ---- write back ------------------------------------------------------
    // Every bone of the chain, then everything hanging off it — a toe, an
    // armour plate on the knee — which StarCraft II re-composes from the
    // chain's new locals.
    std::vector<std::pair<i32, Matrix44f>> moved;
    for (std::size_t i = 0; i < chain_.size(); ++i) {
        moved.emplace_back(chain_[i], fs.boneWorldMatrices[chain_[i]]);
        fs.boneWorldMatrices[chain_[i]] = work[i];
    }
    M3CarryDescendants(fs, ctx.nodeParents, moved);
}

// ---------------------------------------------------------------------------
// PATU
// ---------------------------------------------------------------------------

M3TurretStage::M3TurretStage(i32 bone, const ::whiteout::m3::TurretBehavior& record, f32 turnRatePerSec)
    : bone_(bone), turnRate_(turnRatePerSec) {
    const Matrix44f& m = record.transform;
    const Vector3f row0{m.data[0][0], m.data[0][1], m.data[0][2]};
    const Vector3f row1{m.data[1][0], m.data[1][1], m.data[1][2]};
    const Vector3f row2{m.data[2][0], m.data[2][1], m.data[2][2]};
    forward_ = Normalize(row0, {1.0f, 0.0f, 0.0f});
    side_ = Normalize(Sub(row1, Scaled(forward_, Dot(row1, forward_))), {0.0f, 1.0f, 0.0f});
    // Up as the record has it, square to the other two.
    const Vector3f cross = Cross(forward_, side_);
    up_ = Dot(cross, row2) < 0.0f ? Scaled(cross, -1.0f) : cross;
    yawLimited_ = (record.yawLimited & 2u) != 0;
    yawMin_ = record.yawMin;
    yawMax_ = record.yawMax;
    yawWeight_ = record.yawWeight;
    pitchLimited_ = (record.pitchLimited & 2u) != 0;
    pitchMin_ = record.pitchMin;
    pitchMax_ = record.pitchMax;
    pitchWeight_ = record.pitchWeight;
}

std::pair<f32, f32> M3TurretStage::Demand(const Vector3f& direction) const {
    // In the turret's own frame: x forward, y side, z up.
    Vector3f d = Normalize({Dot(direction, forward_), Dot(direction, side_), Dot(direction, up_)},
                           {1.0f, 0.0f, 0.0f});
    // How much of the pitch and of the yaw is taken, in that order.
    d = Weigh(d, {0.0f, 0.0f, 1.0f}, pitchWeight_);
    d = Weigh(d, {0.0f, 1.0f, 0.0f}, yawWeight_);

    // The limits (`0x102A32330`): four planes through the turret, each
    // keeping the aim on its side, a thousandth of a radian past the limit.
    // An aim past one is moved to where the chord from forward to it crosses
    // the first plane that keeps the result inside the others.
    struct Plane {
        Vector3f normal;
        bool on;
    };
    const f32 yMax = yawMax_ + 0.001f, yMin = yawMin_ - 0.001f;
    const f32 pMax = pitchMax_ + 0.001f, pMin = pitchMin_ - 0.001f;
    const Plane planes[4] = {
        {{std::sin(yMax), -std::cos(yMax), 0.0f}, yawLimited_},
        {{-std::sin(yMin), std::cos(yMin), 0.0f}, yawLimited_},
        {{std::sin(pMax), 0.0f, -std::cos(pMax)}, pitchLimited_},
        {{-std::sin(pMin), 0.0f, std::cos(pMin)}, pitchLimited_},
    };
    constexpr f32 kInside = -1e-4f;
    const Vector3f origin{1.0f, 0.0f, 0.0f};
    const Vector3f chord = Sub(d, origin);
    const f32 reach = Length(chord);
    const bool both = yawLimited_ && pitchLimited_;
    if (reach > 1e-6f) {
        const Vector3f along = Scaled(chord, 1.0f / reach);
        for (i32 k = 0; k < 4; ++k) {
            if (!planes[k].on)
                continue;
            const f32 facing = Dot(planes[k].normal, along);
            if (std::fabs(facing) <= 1e-7f)
                continue;
            const f32 t = -Dot(planes[k].normal, origin) / facing;
            if (t < 0.0f || t > reach)
                continue;
            const Vector3f hit = Normalize(Add(origin, Scaled(along, t)), d);
            bool inside = true;
            for (i32 j = 0; both && j < 4; ++j)
                inside = inside && (j == k || Dot(planes[j].normal, hit) >= kInside);
            if (inside) {
                d = hit;
                break;
            }
        }
    }
    return {std::atan2(d.y, d.x), std::atan2(d.z, std::sqrt(d.x * d.x + d.y * d.y))};
}

void M3TurretStage::Run(FrameState& fs, const PoseStageContext& ctx) {
    if (bone_ < 0 || static_cast<std::size_t>(bone_) >= fs.boneWorldMatrices.size())
        return;

    // The demand, from the animated pose every frame: the aim composes onto
    // the animation, so when the animation swings the mount the aim swings
    // with it and only the residual turn is ours. No target is a demand of
    // zero — the animated rotation, which the turret drifts back to.
    const Matrix44f animated = fs.boneWorldMatrices[bone_];
    f32 yawDemand = 0.0f, pitchDemand = 0.0f;
    if (ctx.aimTarget) {
        const Vector3f local = transform_point(*ctx.aimTarget, Matrix44f::inverse(animated));
        if (Length(local) > 1e-6f)
            std::tie(yawDemand, pitchDemand) = Demand(Normalize(local));
    }

    if (!haveAngle_ || ctx.frameDtMs <= 0 || turnRate_ <= 0.0f) {
        yaw_ = yawDemand;
        pitch_ = pitchDemand;
        haveAngle_ = true;
    } else {
        // Duration is angle / turnRate, shaped by the easing curve — a
        // smoothstep where the binary has a 1024-entry table.
        const f32 span = std::max(std::fabs(yawDemand - yaw_), std::fabs(pitchDemand - pitch_));
        if (span > 1e-6f) {
            const f32 seconds = static_cast<f32>(ctx.frameDtMs) / 1000.0f;
            const f32 eased = M3TurretEase(std::min(1.0f, (seconds * turnRate_) / span));
            yaw_ += (yawDemand - yaw_) * eased;
            pitch_ += (pitchDemand - pitch_) * eased;
        }
    }
    if (std::fabs(yaw_) < 1e-7f && std::fabs(pitch_) < 1e-7f)
        return; // exactly the animated pose; do not touch the matrix at all

    // Yaw about up, then pitch about the turned side: forward goes to the aim
    // and up stays in the plane of the aim and the old up, with no roll.
    const f32 cy = std::cos(yaw_), sy = std::sin(yaw_), cp = std::cos(pitch_), sp = std::sin(pitch_);
    const auto inFrame = [&](f32 x, f32 y, f32 z) {
        return Add(Add(Scaled(forward_, x), Scaled(side_, y)), Scaled(up_, z));
    };
    const Matrix44f frame = Rows(forward_, side_, up_);
    Matrix44f frameT = Matrix44f::identity();
    for (i32 r = 0; r < 3; ++r)
        for (i32 c = 0; c < 3; ++c)
            frameT.data[r][c] = frame.data[c][r];
    const Matrix44f turned = Rows(inFrame(cy * cp, sy * cp, sp), inFrame(-sy, cy, 0.0f),
                                  inFrame(-cy * sp, -sy * sp, cp));
    // Rows' images: forward -> the aim, side -> the turned side, up -> the
    // pitched up; turning in the bone's frame, ahead of its world.
    fs.boneWorldMatrices[bone_] = frameT * turned * animated;
    const std::pair<i32, Matrix44f> moved{bone_, animated};
    M3CarryDescendants(fs, ctx.nodeParents, std::span(&moved, 1));
}

// ---------------------------------------------------------------------------
// BBSC after the solvers
// ---------------------------------------------------------------------------

void M3BillboardStage::Run(FrameState& fs, const PoseStageContext& ctx) {
    const M3CameraFrame cam = M3BuildCameraFrame(ctx.world, ctx.view, ctx.billboardEye);
    for (const Entry& entry : entries_) {
        const std::size_t bone = static_cast<std::size_t>(entry.bone);
        const std::size_t parent = static_cast<std::size_t>(entry.parent);
        if (entry.bone < 0 || entry.parent < 0 || bone >= fs.boneWorldMatrices.size() ||
            parent >= fs.boneWorldMatrices.size())
            continue;
        // Its local, as the parent now carries it: the billboard divides back
        // through the parent and multiplies by the local scale, signed — a
        // mirrored bone keeps its mirror on x.
        const Matrix44f before = fs.boneWorldMatrices[bone];
        const Matrix44f local = before * Matrix44f::inverse(fs.boneWorldMatrices[parent]);
        const Vector3f x{local.data[0][0], local.data[0][1], local.data[0][2]};
        const Vector3f y{local.data[1][0], local.data[1][1], local.data[1][2]};
        const Vector3f z{local.data[2][0], local.data[2][1], local.data[2][2]};
        const f32 mirror = Dot(Cross(x, y), z) < 0.0f ? -1.0f : 1.0f;
        const Vector3f scale{Length(x) * mirror, Length(y), Length(z)};
        if (!M3ApplyBillboard(entry.record, cam, nullptr, scale, &fs.boneWorldMatrices[parent],
                              fs.boneWorldMatrices[bone]))
            continue;
        const std::pair<i32, Matrix44f> moved{entry.bone, before};
        M3CarryDescendants(fs, ctx.nodeParents, std::span(&moved, 1));
    }
}

} // namespace whiteout::flakes::io

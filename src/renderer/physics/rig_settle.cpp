#include "renderer/physics/rig_settle.h"

#include "snowball/distance.h"
#include "snowball/joint.h"

#include <algorithm>

namespace whiteout::flakes::renderer::physics {
namespace {

namespace sb = ::snowball;

/// Closer than this counts as overlapping: bodies that merely touch in the seed pose fight
/// the same way once the rig sags onto them.
constexpr f32 kOverlap = 0.01f;

/// @name The settle ramp
/// The rig falls with its authored damping, then this ramps in and sleep takes over.
/// @{
constexpr f32 kSettleDelay = 3.0f;
constexpr f32 kSettleRamp = 2.0f;
constexpr f32 kSettleDamping = 4.0f;
/// @}

bool Overlap(const sb::Scene& scene, const sb::ShapeStore& shapes, const sb::Body& a,
             const sb::Body& b) {
    for (sb::FixtureId fa = a.fixtureHead; fa >= 0; fa = scene.GetFixture(fa).next) {
        for (sb::FixtureId fb = b.fixtureHead; fb >= 0; fb = scene.GetFixture(fb).next) {
            sb::DistanceInput in;
            in.proxyA = sb::SupportProxy(shapes.Get(scene.GetFixture(fa).def.shape));
            in.proxyB = sb::SupportProxy(shapes.Get(scene.GetFixture(fb).def.shape));
            in.xfA = a.transform;
            in.xfB = b.transform;
            in.useRadii = true;
            sb::GjkCache cache;
            if (sb::Distance(in, cache).distance < kOverlap) {
                return true;
            }
        }
    }
    return false;
}

bool Joined(const sb::Scene& scene, sb::BodyId a, sb::BodyId b) {
    for (sb::JointId k = 0; k < scene.JointCount(); ++k) {
        const sb::Joint& j = scene.GetJoint(k);
        if ((j.bodyA == a && j.bodyB == b) || (j.bodyA == b && j.bodyB == a)) {
            return true;
        }
    }
    return false;
}

} // namespace

int ExcludeSeedOverlaps(sb::Scene& scene, const sb::ShapeStore& shapes,
                        std::span<const sb::BodyId> bodies, std::span<const u8> movable) {
    int added = 0;
    for (std::size_t i = 0; i < bodies.size(); ++i) {
        for (std::size_t j = i + 1; j < bodies.size(); ++j) {
            if ((movable[i] == 0 && movable[j] == 0) || Joined(scene, bodies[i], bodies[j]) ||
                !Overlap(scene, shapes, scene.Get(bodies[i]), scene.Get(bodies[j]))) {
                continue;
            }
            sb::JointDef def;
            def.kind = sb::JointKind::Empty;
            def.bodyA = bodies[i];
            def.bodyB = bodies[j];
            def.collideConnected = false;
            if (scene.AddJoint(def) >= 0) {
                ++added;
            }
        }
    }
    return added;
}

void SettleRamp::Build(std::size_t count,
                       std::span<const std::pair<std::size_t, std::size_t>> pairs) {
    group_.resize(count);
    for (std::size_t i = 0; i < count; ++i) {
        group_[i] = i;
    }
    const auto root = [this](std::size_t i) {
        while (group_[i] != i) {
            i = group_[i];
        }
        return i;
    };
    for (const auto& [a, b] : pairs) {
        if (a < count && b < count) {
            group_[root(a)] = root(b);
        }
    }
    for (std::size_t i = 0; i < count; ++i) {
        group_[i] = root(i);
    }
    time_.assign(count, 0.0f);
    free_.assign(count, 0);
}

void SettleRamp::Apply(sb::Scene& scene, std::span<const sb::BodyId> bodies,
                       std::span<const u8> dynamic, f32 h) {
    std::fill(free_.begin(), free_.end(), u8{1});
    for (std::size_t i = 0; i < group_.size(); ++i) {
        if (dynamic[i] == 0) {
            free_[group_[i]] = 0;
        }
    }
    for (std::size_t g = 0; g < time_.size(); ++g) {
        time_[g] = free_[g] != 0 ? time_[g] + h : 0.0f;
    }
    for (std::size_t i = 0; i < group_.size(); ++i) {
        const f32 u = std::clamp((time_[group_[i]] - kSettleDelay) / kSettleRamp, 0.0f, 1.0f);
        const sb::Body& b = scene.Get(bodies[i]);
        if (u <= 0.0f || b.sleeping) {
            continue;
        }
        // The engine's own damping, `v / (1 + h c)`, applied ahead of the step.
        const f32 f = 1.0f / (1.0f + h * kSettleDamping * u);
        scene.SetLinearVelocity(bodies[i], b.linearVelocity * f);
        scene.SetAngularVelocity(bodies[i], b.angularVelocity * f);
    }
}

} // namespace whiteout::flakes::renderer::physics

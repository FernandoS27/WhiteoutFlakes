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

/// Cores closer than this overlap: GJK's distance is 0 once they do.
constexpr f32 kCoreOverlap = 1e-4f;

/// With @p cores, the shapes without their margins, which overlap only when
/// the bodies truly interpenetrate.
bool Overlap(const sb::Scene& scene, const sb::ShapeStore& shapes, const sb::Body& a,
             const sb::Body& b, bool cores = false) {
    for (sb::FixtureId fa = a.fixtureHead; fa >= 0; fa = scene.GetFixture(fa).next) {
        for (sb::FixtureId fb = b.fixtureHead; fb >= 0; fb = scene.GetFixture(fb).next) {
            sb::DistanceInput in;
            in.proxyA = sb::SupportProxy(shapes.Get(scene.GetFixture(fa).def.shape));
            in.proxyB = sb::SupportProxy(shapes.Get(scene.GetFixture(fb).def.shape));
            in.xfA = a.transform;
            in.xfB = b.transform;
            in.useRadii = !cores;
            sb::GjkCache cache;
            if (sb::Distance(in, cache).distance < (cores ? kCoreOverlap : kOverlap)) {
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

bool ExcludeIfOverlapping(sb::Scene& scene, const sb::ShapeStore& shapes, sb::BodyId a, sb::BodyId b) {
    if (Joined(scene, a, b) || !Overlap(scene, shapes, scene.Get(a), scene.Get(b))) {
        return false;
    }
    sb::JointDef def;
    def.kind = sb::JointKind::Empty;
    def.bodyA = a;
    def.bodyB = b;
    def.collideConnected = false;
    return scene.AddJoint(def) >= 0;
}

bool ExcludeIfCoresOverlap(sb::Scene& scene, const sb::ShapeStore& shapes, sb::BodyId a, sb::BodyId b) {
    if (Joined(scene, a, b) || !Overlap(scene, shapes, scene.Get(a), scene.Get(b), true)) {
        return false;
    }
    sb::JointDef def;
    def.kind = sb::JointKind::Empty;
    def.bodyA = a;
    def.bodyB = b;
    def.collideConnected = false;
    return scene.AddJoint(def) >= 0;
}

int ExcludeCoreOverlaps(sb::Scene& scene, const sb::ShapeStore& shapes,
                        std::span<const sb::BodyId> bodies, std::span<const u8> movable) {
    int added = 0;
    for (std::size_t i = 0; i < bodies.size(); ++i) {
        for (std::size_t j = i + 1; j < bodies.size(); ++j) {
            if (movable[i] == 0 && movable[j] == 0) {
                continue;
            }
            if (ExcludeIfCoresOverlap(scene, shapes, bodies[i], bodies[j])) {
                ++added;
            }
        }
    }
    return added;
}

int ExcludeSeedOverlaps(sb::Scene& scene, const sb::ShapeStore& shapes,
                        std::span<const sb::BodyId> bodies, std::span<const u8> movable) {
    int added = 0;
    for (std::size_t i = 0; i < bodies.size(); ++i) {
        for (std::size_t j = i + 1; j < bodies.size(); ++j) {
            if (movable[i] == 0 && movable[j] == 0) {
                continue;
            }
            if (ExcludeIfOverlapping(scene, shapes, bodies[i], bodies[j])) {
                ++added;
            }
        }
    }
    return added;
}

void LiftLightBodies(const sb::ShapeStore& shapes, std::span<sb::BodyDef> bodies,
                     std::span<std::vector<sb::FixtureDef>> fixtures,
                     std::span<const std::pair<std::size_t, std::size_t>> pairs) {
    const std::size_t n = bodies.size();
    std::vector<f32> mass(n, 0.0f), inertia(n, 0.0f);
    for (std::size_t i = 0; i < n; ++i) {
        sb::Vec4 moment{};
        for (const sb::FixtureDef& fd : fixtures[i]) {
            const sb::Shape& shape = shapes.Get(fd.shape);
            const f32 m = sb::MassVolume(shape) * fd.density;
            mass[i] += m;
            moment = moment + sb::ShapeCentroid(shape) * m;
        }
        const sb::Vec4 centre = mass[i] > 0.0f ? moment * (1.0f / mass[i]) : sb::Vec4{};
        for (const sb::FixtureDef& fd : fixtures[i]) {
            const sb::Mtx t = sb::ComputeMass(shapes.Get(fd.shape), fd.density, centre).inertia;
            inertia[i] += (t.c[0].x + t.c[1].y + t.c[2].z) * (1.0f / 3.0f);
        }
        inertia[i] *= bodies[i].inertiaScale;
    }

    std::vector<f32> densityScale(n, 1.0f), inertiaScale(n, 1.0f);
    for (std::size_t pass = 0; pass <= n; ++pass) {
        bool lifted = false;
        for (const auto& [a, b] : pairs) {
            if (a >= n || b >= n) {
                continue;
            }
            for (const auto& [light, heavy] : {std::pair{a, b}, std::pair{b, a}}) {
                const f32 massFloor = mass[heavy] / kMaxJointMassRatio;
                if (mass[light] > 0.0f && mass[light] < massFloor) {
                    const f32 k = massFloor / mass[light];
                    densityScale[light] *= k;
                    inertia[light] *= k;
                    mass[light] = massFloor;
                    lifted = true;
                }
                const f32 inertiaFloor = inertia[heavy] / kMaxJointMassRatio;
                if (inertia[light] > 0.0f && inertia[light] < inertiaFloor) {
                    inertiaScale[light] *= inertiaFloor / inertia[light];
                    inertia[light] = inertiaFloor;
                    lifted = true;
                }
            }
        }
        if (!lifted) {
            break;
        }
    }
    for (std::size_t i = 0; i < n; ++i) {
        for (sb::FixtureDef& fd : fixtures[i]) {
            fd.density *= densityScale[i];
        }
        bodies[i].inertiaScale *= inertiaScale[i];
    }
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

#include "snowball/forces.h"

#include <cmath>

#include "snowball/scene.h"
#include "snowball/alloc.h"

namespace snowball {
namespace {

Vec4 Up(const Scene& scene) {
    const Vec4 g = scene.Gravity();
    const f32 lengthSquared = LengthSquared3(g);
    if (lengthSquared > 0.0f) {
        return g * (-1.0f / std::sqrt(lengthSquared));
    }
    return Vec4{0.0f, 1.0f, 0.0f, 0.0f};
}

bool Pushable(const Body& body) {
    return body.type == BodyType::Dynamic && body.active && !body.sleeping;
}

}  // namespace

void ApplyExplosion(Scene& scene, const Vec4& centre, f32 radius, f32 strength) {
    if (!(radius > 0.0f)) {
        return;
    }
    // Every fixture whose fat proxy meets the blast's box, trees in QueryAabb's order but with
    // no filter, as wind has none: a fixture's `explosion` factor is how a host exempts it.
    const Vec4 reach = Vec4::Splat(radius);
    const Aabb blast{centre - reach, centre + reach};
    Vector<FixtureId> found;
    for (i32 t = 0; t < kProxyTreeCount; ++t) {
        const AabbTree& tree = scene.GetBroadPhase().Tree(static_cast<ProxyTree>(t));
        tree.Query(blast, [&](i32 node) {
            found.push_back(static_cast<FixtureId>(tree.UserData(node)));
        });
    }
    const Vec4 up = Up(scene);
    for (const FixtureId id : found) {
        const Fixture& fixture = scene.GetFixture(id);
        if (!Pushable(scene.Get(fixture.body))) {
            continue;
        }
        const Vec4 at = scene.FixtureCentre(id);
        const Vec4 away = at - centre;
        const f32 distance = std::sqrt(LengthSquared3(away));
        if (distance >= radius) {
            continue;
        }
        const f32 falloff = (1.0f - distance / radius) * strength;
        const Vec4 direction = distance > 0.0f ? away * (1.0f / distance) : up;
        const ForceFactors& k = fixture.def.forces;
        const Vec4 impulse = direction * (falloff * k.explosion) + up * (falloff * k.explosionLift);
        scene.ApplyLinearImpulse(fixture.body, impulse, at);
    }
}

void ApplyWind(Scene& scene, const Vec4& windVelocity) {
    const Vec4 up = Up(scene);
    for (FixtureId id = 0; id < scene.FixtureCount(); ++id) {
        const Fixture& fixture = scene.GetFixture(id);
        const Body& body = scene.Get(fixture.body);
        if (!Pushable(body)) {
            continue;
        }
        const ForceFactors& k = fixture.def.forces;
        const Vec4 at = scene.FixtureCentre(id);
        const Vec4 v = Cross3(body.angularVelocity, at - body.worldCentre) + body.linearVelocity;
        Vec4 force = windVelocity * k.wind + (windVelocity - v) * k.drag;
        force = force + up * ((k.lift - 1.0f) * Dot3(force, up));
        scene.ApplyForceAtPoint(fixture.body, force, at);
    }
}

}  // namespace snowball

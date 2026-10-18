// EDIT_MODE_SC2_EFFECTS_PLAN.md X1: StarCraft II effects' form tables, held
// against the payloads' own reflection: every field in exactly one row, the
// rows that hide hidden when their choice says so, the units both ways, and
// every wave row on a field of its own table.

#include "edit/sc2_effect_fields.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <map>
#include <string>

namespace edit = whiteout::flakes::edit;
namespace wem = ::whiteout::models::wem;
using whiteout::flakes::f32;
using whiteout::flakes::i32;
using Catch::Approx;

namespace {

template <class Payload>
void EveryFieldOnce(std::span<const edit::Sc2FormRow<Payload>> rows) {
    Payload payload;
    edit::Sc2FieldNames names;
    payload.reflect(names);
    std::map<std::string, int> seen;
    for (const auto& row : rows)
        ++seen[row.field];
    for (const std::string_view name : names.names) {
        INFO("field " << std::string(name));
        CHECK(seen[std::string(name)] == 1);
    }
    // And no row names a field the payload does not have.
    for (const auto& [field, count] : seen) {
        INFO("row " << field);
        CHECK(std::find(names.names.begin(), names.names.end(), field) != names.names.end());
    }
}

template <class Payload>
const edit::Sc2FormRow<Payload>& RowOf(std::span<const edit::Sc2FormRow<Payload>> rows, std::string_view field) {
    for (const auto& row : rows)
        if (field == row.field)
            return row;
    FAIL("no row " << std::string(field));
    return rows.front();
}

template <class Payload>
void WavesDriveTheirOwnRows(std::span<const edit::Sc2FormRow<Payload>> rows) {
    for (const auto& row : rows) {
        if (row.kind != edit::Sc2RowKind::Wave || !row.drives)
            continue;
        INFO("wave " << row.field << " drives " << row.drives);
        const auto& target = RowOf(rows, row.drives);
        CHECK(target.kind == edit::Sc2RowKind::Field);
        // The variation group is a field the payload holds.
        Payload payload;
        CHECK(edit::Sc2Field<wem::Sc2Variation>(payload, row.field) != nullptr);
    }
}

} // namespace

TEST_CASE("X1: every reflected field of the three payloads sits in exactly one row", "[effects][x1]") {
    EveryFieldOnce(edit::Sc2ParticleRows());
    EveryFieldOnce(edit::Sc2RibbonRows());
    EveryFieldOnce(edit::Sc2SplinePointRows());
}

TEST_CASE("X1: the hiding rules hold", "[effects][x1]") {
    const auto particles = edit::Sc2ParticleRows();
    wem::Sc2ParticleEmitterPayload p;
    const auto shown = [&](std::string_view field) { return edit::Sc2RowShown(RowOf(particles, field), p); };

    p.emitterShape = wem::Sc2EmitterShape::Sphere;
    CHECK(shown("outerRadius"));
    CHECK_FALSE(shown("shapeOuter"));
    CHECK_FALSE(shown("innerRadius")); // no cutout
    p.flags |= 0x10u;
    CHECK(shown("innerRadius"));
    p.emitterShape = wem::Sc2EmitterShape::Box;
    CHECK(shown("shapeOuter"));
    CHECK(shown("shapeInner"));
    CHECK_FALSE(shown("outerRadius"));
    CHECK_FALSE(shown("shapeSections"));
    p.emitterShape = wem::Sc2EmitterShape::Mesh;
    CHECK(shown("shapeSections"));
    p.emitterShape = wem::Sc2EmitterShape::Spline;
    CHECK(shown("splinePoints"));
    CHECK(shown("lowerBound"));

    // The cone's angles only under the cone.
    CHECK(shown("initialHorizontal"));
    p.velocityType = wem::Sc2VelocityType::Radial;
    CHECK_FALSE(shown("initialHorizontal"));
    CHECK_FALSE(shown("initialYaw"));
    CHECK(shown("initialSpeed"));

    // Instance rows by type.
    p.instanceType = wem::Sc2ParticleInstance::Billboard;
    CHECK_FALSE(shown("tailLength"));
    CHECK_FALSE(shown("instanceAngle"));
    p.instanceType = wem::Sc2ParticleInstance::Tail;
    CHECK(shown("tailLength"));
    p.instanceType = wem::Sc2ParticleInstance::FaceWorldDir;
    CHECK(shown("instanceAngle"));
    p.instanceType = wem::Sc2ParticleInstance::Pinned;
    CHECK(shown("instanceDistance"));

    // A random curve only with its Randomise on.
    CHECK_FALSE(shown("sizeRandomAnimation"));
    p.sizeRandomEnable = 1;
    CHECK(shown("sizeRandomAnimation"));
    CHECK_FALSE(shown("colorStartRandom"));

    // A ribbon's: the section's, the end's.
    const auto ribbons = edit::Sc2RibbonRows();
    wem::Sc2RibbonEmitterPayload r;
    const auto ribbonShown = [&](std::string_view field) { return edit::Sc2RowShown(RowOf(ribbons, field), r); };
    CHECK_FALSE(ribbonShown("edges"));
    r.crossSection = wem::Sc2RibbonType::Cylinder;
    CHECK(ribbonShown("edges"));
    CHECK_FALSE(ribbonShown("innerRadius"));
    r.crossSection = wem::Sc2RibbonType::Star;
    CHECK(ribbonShown("innerRadius"));
    CHECK_FALSE(ribbonShown("maxLength"));
    r.cullMethod = wem::Sc2RibbonCull::Length;
    CHECK(ribbonShown("maxLength"));
    // A spline lives while its emitter does: Length is Infinite, no length.
    r.splinePoints.emplace_back();
    CHECK_FALSE(ribbonShown("maxLength"));
    CHECK(ribbonShown("splinePoints"));
    CHECK(edit::Sc2SplineUnread("rotationAnimation"));
    CHECK(edit::Sc2SplineUnread("rotationMidTime"));
    CHECK_FALSE(edit::Sc2SplineUnread("sizeAnimation"));

    // What a ribbon never reads is marked so.
    CHECK(RowOf(ribbons, "killRadius").neverRead);
    CHECK(RowOf(ribbons, "initialHorizontal").rollout == edit::Sc2Rollout::Advanced);
}

TEST_CASE("X1: the units round-trip, degrees over radians and bytes over 0 to 1", "[effects][x1]") {
    for (const f32 radians : {0.0f, 0.25f, 1.5707963f, -0.7f}) {
        const f32 degrees = edit::ToShown(edit::Sc2Unit::Degrees, radians);
        CHECK(edit::ToStored(edit::Sc2Unit::Degrees, degrees) == Approx(radians).margin(1e-6));
    }
    CHECK(edit::ToShown(edit::Sc2Unit::Degrees, 1.5707963f) == Approx(90.0f));
    CHECK(edit::ToShown(edit::Sc2Unit::Plain, 3.0f) == 3.0f);
    for (const f32 unit : {0.0f, 0.5f, 1.0f})
        CHECK(edit::FromByte(edit::ToByte(unit)) == Approx(unit));
    CHECK(edit::ToByte(1.0f) == Approx(255.0f));
    // The spreads are the rows that convert.
    CHECK(RowOf(edit::Sc2ParticleRows(), "initialHorizontal").unit == edit::Sc2Unit::Degrees);
    CHECK(RowOf(edit::Sc2ParticleRows(), "initialYaw").unit == edit::Sc2Unit::Plain);
}

TEST_CASE("X1: every wave row drives a field row of its own table, as the design's 9.1 maps them", "[effects][x1]") {
    WavesDriveTheirOwnRows(edit::Sc2ParticleRows());
    WavesDriveTheirOwnRows(edit::Sc2RibbonRows());
    WavesDriveTheirOwnRows(edit::Sc2SplinePointRows());
    // The particle record's `pitch` group drives yaw.
    CHECK(std::string(RowOf(edit::Sc2ParticleRows(), "pitch").drives) == "initialYaw");
    CHECK(std::string(RowOf(edit::Sc2RibbonRows(), "pitch").drives) == "initialPitch");
    // The colour wave is never sampled.
    CHECK(RowOf(edit::Sc2ParticleRows(), "color").neverRead);
}

TEST_CASE("X1: a row's field is found by its name, typed", "[effects][x1]") {
    wem::Sc2ParticleEmitterPayload p;
    CHECK(edit::Sc2Field<wem::Sc2Property<f32>>(p, "initialSpeed") == &p.initialSpeed);
    CHECK(edit::Sc2Field<f32>(p, "initialSpeed") == nullptr);
    CHECK(edit::Sc2Field<i32>(p, "modelOrientationVariant") == &p.modelOrientationVariant);
    wem::Sc2RibbonEmitterPayload r;
    CHECK(edit::Sc2Field<wem::Sc2RibbonCull>(r, "cullMethod") == &r.cullMethod);
}

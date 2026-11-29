// EDIT_MODE_SC2_EFFECTS_PLAN.md X1: StarCraft II effects' form tables, held
// against the payloads' own reflection: every field in exactly one row, the
// rows that hide hidden when their choice says so, the units both ways, and
// every wave row on a field of its own table.

#include "edit/sc2_effect_fields.h"

#include "edit/anim_channels.h"
#include "edit/anim_key_write.h"
#include "edit/anim_sample.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace edit = whiteout::flakes::edit;
namespace wem = ::whiteout::models::wem;
using whiteout::flakes::f32;
using whiteout::flakes::i32;
using whiteout::flakes::u32;
using whiteout::flakes::u8;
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
    // It reads its lifespan only when Time based, and never the inherited
    // velocity; its Speed is its start tangent's, drawn in that row.
    CHECK_FALSE(ribbonShown("lifetime"));
    r.cullMethod = wem::Sc2RibbonCull::Time;
    CHECK(ribbonShown("lifetime"));
    CHECK(edit::Sc2SplineUnread("particleVelocity"));
    CHECK_FALSE(edit::Sc2SplineUnread("initialSpeed"));
    // The end point, its yaw and pitch are the End point section's alone.
    const wem::Sc2RibbonSplinePoint point;
    CHECK_FALSE(edit::Sc2RowShown(RowOf(edit::Sc2SplinePointRows(), "node"), point));
    CHECK_FALSE(edit::Sc2RowShown(RowOf(edit::Sc2SplinePointRows(), "yaw"), point));
    CHECK(edit::Sc2RowShown(RowOf(edit::Sc2SplinePointRows(), "endTangent"), point));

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
    // A spline's end speed wave slides C2, by the end factor (RIBBON_RE §3.4).
    CHECK(std::string(RowOf(edit::Sc2SplinePointRows(), "velocityVariation").drives) == "velocityEndFactor");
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

namespace {

/// A spline-shaped system with two points and a spline ribbon with one, in
/// one StarCraft II animation.
wem::Document Sc2Effects() {
    wem::Document document;
    document.profiles = {wem::ProfileId::Sc2};
    document.defaultProfile = wem::ProfileId::Sc2;
    document.models.emplace_back();
    wem::Model& model = document.models.back();
    wem::Node particle;
    particle.kind = wem::NodeKind::Sc2ParticleEmitter;
    wem::Sc2ParticleEmitterPayload p;
    p.emitterShape = wem::Sc2EmitterShape::Spline;
    p.splinePoints.resize(2);
    p.emissionRate.initValue = 25.0f;
    particle.payload = p;
    model.nodes.add(particle);
    wem::Node ribbon;
    ribbon.kind = wem::NodeKind::Sc2RibbonEmitter;
    wem::Sc2RibbonEmitterPayload r;
    r.splinePoints.resize(1);
    ribbon.payload = r;
    model.nodes.add(ribbon);
    wem::Clip clip;
    clip.name = "Stand";
    clip.model = 0;
    clip.duration = 1.0f;
    clip.looping = true;
    clip.readRule = wem::ReadRule::Sc2;
    document.clips.push_back(clip);
    return document;
}

f32 FloatOf(const std::vector<u8>& bytes) {
    f32 value = 0.0f;
    if (bytes.size() >= sizeof(f32))
        std::memcpy(&value, bytes.data(), sizeof(f32));
    return value;
}

} // namespace

TEST_CASE("X1: every AnimRef a system's runtime samples is a track row, each section in one run", "[effects][x1]") {
    const wem::Document document = Sc2Effects();
    const auto subsOf = [&](u32 node) {
        std::set<u32> subs;
        for (const edit::TrackRow& row : edit::NodeTracks(document, 0, node))
            if (row.target.channel == wem::Channel::EmitterProperty)
                subs.insert(row.target.sub);
        return subs;
    };
    using PP = wem::Sc2ParticleProperty;
    std::set<u32> particle;
    for (u32 p = 0; p < static_cast<u32>(PP::Count); ++p) {
        const auto property = static_cast<PP>(p);
        // The colour wave is never sampled; a spline point is a row a point.
        if (property == PP::ColorAmplitude || property == PP::ColorFrequency)
            continue;
        if (property == PP::SplinePoint) {
            particle.insert(wem::EmitterPropertySub(p, 0));
            particle.insert(wem::EmitterPropertySub(p, 1));
            continue;
        }
        particle.insert(wem::EmitterPropertySub(p));
    }
    CHECK(subsOf(0) == particle);
    using RP = wem::Sc2RibbonProperty;
    std::set<u32> ribbon;
    for (u32 p = 0; p < static_cast<u32>(RP::Count); ++p)
        // Retired at `S2RS` v2: no file keys it.
        if (static_cast<RP>(p) != RP::SplineVelocity)
            ribbon.insert(wem::EmitterPropertySub(p));
    CHECK(subsOf(1) == ribbon);

    // The panel heads a section once per run.
    for (const u32 node : {0u, 1u}) {
        std::vector<std::string> runs;
        for (const edit::TrackRow& row : edit::NodeTracks(document, 0, node))
            if (runs.empty() || runs.back() != row.sectionKey)
                runs.push_back(row.sectionKey);
        CHECK(std::set<std::string>(runs.begin(), runs.end()).size() == runs.size());
    }

    // A wave's rows are named by the field its chip sits beside: the particle's
    // `pitch` group drives yaw.
    for (const edit::TrackRow& row : edit::NodeTracks(document, 0, 0)) {
        const u32 property = wem::EmitterPropertyOf(row.target.sub);
        if (row.target.channel != wem::Channel::EmitterProperty || property < static_cast<u32>(PP::PitchAmplitude) ||
            property > static_cast<u32>(PP::VerticalFrequency))
            continue;
        INFO("property " << property);
        CHECK(*row.ofKey != '\0');
        if (property == static_cast<u32>(PP::PitchAmplitude))
            CHECK(std::string(row.ofKey) == "edit.field.yaw");
    }
}

TEST_CASE("X1: a StarCraft II property's first key starts from the system's own value", "[effects][x1]") {
    wem::Document document = Sc2Effects();
    const u32 rateSub = wem::EmitterPropertySub(static_cast<u32>(wem::Sc2ParticleProperty::EmissionRate));
    edit::TrackRow rate;
    for (const edit::TrackRow& row : edit::NodeTracks(document, 0, 0))
        if (row.target.channel == wem::Channel::EmitterProperty && row.target.sub == rateSub)
            rate = row;
    REQUIRE(rate.target.sub == rateSub);
    // Unkeyed, the row shows what the system emits at.
    const std::vector<u8> rest = edit::RestValue(document, 0, rate);
    CHECK(FloatOf(rest) == 25.0f);
    // Keyed half way through, the start holds that rate and not zero.
    const f32 fifty = 50.0f;
    std::vector<u8> value(sizeof(f32));
    std::memcpy(value.data(), &fifty, sizeof(f32));
    edit::WriteTrackKey(document, 0, 0, rate.target, rate.type, 500, value, rest);
    const wem::AnimChannel* channel = edit::FindChannel(document.models[0], rate.target);
    REQUIRE(channel != nullptr);
    CHECK(FloatOf(edit::SampleChannel(document, 0, *channel, edit::PoseTime{0, 0, 0})) == Approx(25.0f));
    CHECK(FloatOf(edit::SampleChannel(document, 0, *channel, edit::PoseTime{0, 500, 500})) == Approx(50.0f));
}

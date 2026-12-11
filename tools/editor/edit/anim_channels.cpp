#include "edit/anim_channels.h"

#include "edit/material_edits.h"
#include "edit/sc2_effect_fields.h"

#include <whiteout/models/wem/anim/ik_kinds.h>
#include <whiteout/models/wem/anim/rests.h>
#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/native/m3_native.h>
#include <whiteout/models/wem/native/mdx_native.h>
#include <whiteout/models/wem/nodes/fields.h>

#include <algorithm>
#include <span>
#include <string_view>
#include <variant>

namespace whiteout::flakes::edit {

namespace {

using Kind = wem::TrackTarget::Kind;
using wem::Channel;
using Type = wem::geom::AttrType;

wem::TrackTarget NodeTarget(u32 node, Channel channel, u32 sub = 0) {
    wem::TrackTarget target;
    target.kind = Kind::Node;
    target.node = node;
    target.channel = channel;
    target.sub = sub;
    return target;
}

wem::TrackTarget MaterialTarget(Kind kind, wem::ProfileId profile, u32 slot, u32 sub, Channel channel) {
    wem::TrackTarget target;
    target.kind = kind;
    target.material.profile = profile;
    target.material.slot = slot;
    target.material.look = 0;
    target.sub = sub;
    target.channel = channel;
    return target;
}

wem::TrackTarget SectionTarget(u32 mesh, Channel channel) {
    wem::TrackTarget target;
    target.kind = Kind::Section;
    target.mesh = mesh;
    target.sub = 0;
    target.channel = channel;
    return target;
}

wem::TrackTarget PhysicsTarget(u32 record, Channel channel) {
    wem::TrackTarget target;
    target.kind = Kind::Physics;
    target.sub = record;
    target.channel = channel;
    return target;
}

TrackRow Row(const wem::TrackTarget& target, Type type, const char* name, const char* section) {
    TrackRow row;
    row.target = target;
    row.type = type;
    row.nameKey = name;
    row.sectionKey = section;
    return row;
}

/// Each row joined to the channel that names it, if one does.
std::vector<TrackRow> Joined(const wem::Model& model, std::vector<TrackRow> rows) {
    for (TrackRow& row : rows)
        if (const wem::AnimChannel* channel = FindChannel(model, row.target))
            row.channel = channel->id;
    return rows;
}

void AddEmitterProperty(std::vector<TrackRow>& rows, u32 node, u32 property, const char* name,
                        const char* section) {
    rows.push_back(Row(NodeTarget(node, Channel::EmitterProperty, wem::EmitterPropertySub(property)), Type::F32,
                       name, section));
}

/// A StarCraft II property's row: named and grouped as its form field is, so a
/// keyed row and its field's chip are one; typed as the library declares it.
struct Sc2Row {
    u32 property;
    const char* name;
    const char* section;
};

constexpr Sc2Row kSc2ParticleRows[] = {
    {static_cast<u32>(wem::Sc2ParticleProperty::EmissionRate), "edit.field.emission_rate", "edit.section.emission"},
    {static_cast<u32>(wem::Sc2ParticleProperty::SquirtAmount), "edit.field.squirt_amount", "edit.section.emission"},
    {static_cast<u32>(wem::Sc2ParticleProperty::ShapeOuter), "edit.field.shape_outer", "edit.section.emission"},
    {static_cast<u32>(wem::Sc2ParticleProperty::ShapeInner), "edit.field.shape_inner", "edit.section.emission"},
    {static_cast<u32>(wem::Sc2ParticleProperty::OuterRadius), "edit.field.outer_radius", "edit.section.emission"},
    {static_cast<u32>(wem::Sc2ParticleProperty::InnerRadius), "edit.field.inner_radius", "edit.section.emission"},
    {static_cast<u32>(wem::Sc2ParticleProperty::InitialSpeed), "edit.field.speed", "edit.section.motion"},
    {static_cast<u32>(wem::Sc2ParticleProperty::InitialSpeedRandom), "edit.field.speed_random", "edit.section.motion"},
    {static_cast<u32>(wem::Sc2ParticleProperty::InitialYaw), "edit.field.yaw", "edit.section.motion"},
    {static_cast<u32>(wem::Sc2ParticleProperty::InitialPitch), "edit.field.pitch", "edit.section.motion"},
    {static_cast<u32>(wem::Sc2ParticleProperty::InitialHorizontal), "edit.field.spread_horizontal", "edit.section.motion"},
    {static_cast<u32>(wem::Sc2ParticleProperty::InitialVertical), "edit.field.spread_vertical", "edit.section.motion"},
    {static_cast<u32>(wem::Sc2ParticleProperty::ParticleVelocity), "edit.field.particle_velocity", "edit.section.motion"},
    {static_cast<u32>(wem::Sc2ParticleProperty::Lifetime), "edit.field.lifespan", "edit.section.lifetime"},
    {static_cast<u32>(wem::Sc2ParticleProperty::LifetimeRandom), "edit.field.lifespan_random", "edit.section.lifetime"},
    {static_cast<u32>(wem::Sc2ParticleProperty::SizeAnimation), "edit.field.size", "edit.section.size"},
    {static_cast<u32>(wem::Sc2ParticleProperty::SizeRandomAnimation), "edit.field.size_random", "edit.section.size"},
    {static_cast<u32>(wem::Sc2ParticleProperty::ColorStart), "edit.field.stage_start", "edit.section.colour"},
    {static_cast<u32>(wem::Sc2ParticleProperty::ColorMid), "edit.field.stage_middle", "edit.section.colour"},
    {static_cast<u32>(wem::Sc2ParticleProperty::ColorEnd), "edit.field.stage_end", "edit.section.colour"},
    {static_cast<u32>(wem::Sc2ParticleProperty::ColorStartRandom), "edit.field.random_start", "edit.section.colour"},
    {static_cast<u32>(wem::Sc2ParticleProperty::ColorMidRandom), "edit.field.random_middle", "edit.section.colour"},
    {static_cast<u32>(wem::Sc2ParticleProperty::ColorEndRandom), "edit.field.random_end", "edit.section.colour"},
    {static_cast<u32>(wem::Sc2ParticleProperty::AlphaThreshold), "edit.field.alpha_threshold", "edit.section.colour"},
    {static_cast<u32>(wem::Sc2ParticleProperty::RotationAnimation), "edit.panel.rotation", "edit.section.rotation"},
    {static_cast<u32>(wem::Sc2ParticleProperty::RotationRandomAnimation), "edit.field.rotation_random",
     "edit.section.rotation"},
    {static_cast<u32>(wem::Sc2ParticleProperty::UvOffset), "edit.field.uv_offset", "edit.section.instance"},
    {static_cast<u32>(wem::Sc2ParticleProperty::UvAngle), "edit.field.uv_angle", "edit.section.instance"},
    {static_cast<u32>(wem::Sc2ParticleProperty::UvTiling), "edit.field.uv_tiling", "edit.section.instance"},
    {static_cast<u32>(wem::Sc2ParticleProperty::TrailEmissionRate), "edit.field.trail_rate", "edit.section.trail"},
    {static_cast<u32>(wem::Sc2ParticleProperty::LowerBound), "edit.field.lower_bound", "edit.section.other"},
    {static_cast<u32>(wem::Sc2ParticleProperty::UpperBound), "edit.field.upper_bound", "edit.section.other"},
    {static_cast<u32>(wem::Sc2ParticleProperty::PhaseShift), "edit.field.phase_shift", "edit.section.other"},
};

constexpr Sc2Row kSc2RibbonRows[] = {
    {static_cast<u32>(wem::Sc2RibbonProperty::Active), "edit.field.active", "edit.section.shape"},
    {static_cast<u32>(wem::Sc2RibbonProperty::MaxLength), "edit.field.max_length", "edit.section.shape"},
    {static_cast<u32>(wem::Sc2RibbonProperty::InitialSpeed), "edit.field.speed", "edit.section.motion"},
    {static_cast<u32>(wem::Sc2RibbonProperty::InitialSpeedRandom), "edit.field.speed_random", "edit.section.motion"},
    {static_cast<u32>(wem::Sc2RibbonProperty::InitialYaw), "edit.field.yaw", "edit.section.motion"},
    {static_cast<u32>(wem::Sc2RibbonProperty::InitialPitch), "edit.field.pitch", "edit.section.motion"},
    {static_cast<u32>(wem::Sc2RibbonProperty::InitialHorizontal), "edit.field.spread_horizontal", "edit.section.motion"},
    {static_cast<u32>(wem::Sc2RibbonProperty::InitialVertical), "edit.field.spread_vertical", "edit.section.motion"},
    {static_cast<u32>(wem::Sc2RibbonProperty::ParticleVelocity), "edit.field.particle_velocity", "edit.section.motion"},
    {static_cast<u32>(wem::Sc2RibbonProperty::Lifetime), "edit.field.lifespan", "edit.section.lifetime"},
    {static_cast<u32>(wem::Sc2RibbonProperty::LifetimeRandom), "edit.field.lifespan_random", "edit.section.lifetime"},
    {static_cast<u32>(wem::Sc2RibbonProperty::SizeAnimation), "edit.field.size", "edit.section.size"},
    {static_cast<u32>(wem::Sc2RibbonProperty::ColorStart), "edit.field.stage_start", "edit.section.colour"},
    {static_cast<u32>(wem::Sc2RibbonProperty::ColorMid), "edit.field.stage_middle", "edit.section.colour"},
    {static_cast<u32>(wem::Sc2RibbonProperty::ColorEnd), "edit.field.stage_end", "edit.section.colour"},
    // A ribbon's rotation is its twist, and its overlay the waves' phase: the form's words.
    {static_cast<u32>(wem::Sc2RibbonProperty::RotationAnimation), "edit.field.twist", "edit.section.rotation"},
    {static_cast<u32>(wem::Sc2RibbonProperty::Overlay), "edit.field.phase_shift", "edit.section.other"},
};

constexpr Sc2Row kWarpRows[] = {
    {static_cast<u32>(wem::VertexWarpProperty::Radius), "physics.force.radius", "edit.kind.sc2_warp"},
    {static_cast<u32>(wem::VertexWarpProperty::Height), "physics.force.height", "edit.kind.sc2_warp"},
    {static_cast<u32>(wem::VertexWarpProperty::Strength), "physics.force.strength", "edit.kind.sc2_warp"},
    {static_cast<u32>(wem::VertexWarpProperty::Angular), "edit.field.warp_angular", "edit.kind.sc2_warp"},
    {static_cast<u32>(wem::VertexWarpProperty::Axial), "edit.field.warp_axial", "edit.kind.sc2_warp"},
    {static_cast<u32>(wem::VertexWarpProperty::Radial), "edit.field.warp_radial", "edit.kind.sc2_warp"},
};

// The refs shipped projectors key: the switch and the box.
constexpr Sc2Row kProjectorRows[] = {
    {static_cast<u32>(wem::ProjectorProperty::Active), "edit.panel.projector_active", "edit.kind.projector"},
    {static_cast<u32>(wem::ProjectorProperty::XLeft), "edit.panel.box_left", "edit.kind.projector"},
    {static_cast<u32>(wem::ProjectorProperty::XRight), "edit.panel.box_right", "edit.kind.projector"},
    {static_cast<u32>(wem::ProjectorProperty::YBack), "edit.panel.box_back", "edit.kind.projector"},
    {static_cast<u32>(wem::ProjectorProperty::YFront), "edit.panel.box_front", "edit.kind.projector"},
    {static_cast<u32>(wem::ProjectorProperty::ZBottom), "edit.panel.box_bottom", "edit.kind.projector"},
    {static_cast<u32>(wem::ProjectorProperty::ZTop), "edit.panel.box_top", "edit.kind.projector"},
};

void AddSc2Rows(std::vector<TrackRow>& rows, u32 node, wem::NodeKind kind, std::span<const Sc2Row> table,
                u32 element = 0, std::string label = {}) {
    for (const Sc2Row& entry : table) {
        const u32 sub = wem::EmitterPropertySub(entry.property, element);
        const wem::EmitterPropertyDesc* desc = wem::FindEmitterProperty(kind, sub);
        TrackRow row = Row(NodeTarget(node, Channel::EmitterProperty, sub), desc ? desc->type : Type::F32, entry.name,
                           entry.section);
        row.label = label;
        rows.push_back(std::move(row));
    }
}

/// A wave's amplitude and frequency (the property after it), named by the
/// field the wave drives, as the form's chip is (EDIT_MODE_SC2_EFFECTS_DESIGN.md
/// §9.2). `group` is the variation's reflected name. The particle's colour wave
/// is never sampled, so it has none.
struct Sc2WaveRow {
    const char* group;
    u32 amplitude;
    const char* section;
};

using PP = wem::Sc2ParticleProperty;
using RP = wem::Sc2RibbonProperty;

constexpr Sc2WaveRow kSc2ParticleWaves[] = {
    {"pitch", static_cast<u32>(PP::PitchAmplitude), "edit.section.motion"},
    {"yaw", static_cast<u32>(PP::YawAmplitude), "edit.section.motion"},
    {"horizontal", static_cast<u32>(PP::HorizontalAmplitude), "edit.section.motion"},
    {"vertical", static_cast<u32>(PP::VerticalAmplitude), "edit.section.motion"},
    {"speed", static_cast<u32>(PP::SpeedAmplitude), "edit.section.motion"},
    {"size", static_cast<u32>(PP::SizeAmplitude), "edit.section.size"},
    {"alpha", static_cast<u32>(PP::AlphaAmplitude), "edit.section.colour"},
    {"rotation", static_cast<u32>(PP::RotationAmplitude), "edit.section.rotation"},
};

constexpr Sc2WaveRow kSc2RibbonWaves[] = {
    {"yaw", static_cast<u32>(RP::YawAmplitude), "edit.section.motion"},
    {"pitch", static_cast<u32>(RP::PitchAmplitude), "edit.section.motion"},
    {"speed", static_cast<u32>(RP::SpeedAmplitude), "edit.section.motion"},
    {"size", static_cast<u32>(RP::SizeAmplitude), "edit.section.size"},
    {"alpha", static_cast<u32>(RP::AlphaAmplitude), "edit.section.colour"},
};

/// One `SRIB`'s, under the form's Curves rollout and in its words.
constexpr const char* kCurve = "edit.rollout.curve";
constexpr Sc2Row kSc2SplineRows[] = {
    {static_cast<u32>(RP::SplineVelocityBaseFactor), "edit.field.velocity_base", kCurve},
    {static_cast<u32>(RP::SplineVelocityEndFactor), "edit.field.velocity_end", kCurve},
    {static_cast<u32>(RP::SplineYaw), "edit.field.point_yaw", kCurve},
    {static_cast<u32>(RP::SplinePitch), "edit.field.point_pitch", kCurve},
};
constexpr Sc2WaveRow kSc2SplineWaves[] = {
    {"velocityVariation", static_cast<u32>(RP::SplineVelocityAmplitude), kCurve},
    {"yawVariation", static_cast<u32>(RP::SplineYawAmplitude), kCurve},
    {"pitchVariation", static_cast<u32>(RP::SplinePitchAmplitude), kCurve},
};

/// The key of @p rows' wave row for @p group: the field its chip sits beside.
template <class Payload>
const char* WaveField(std::span<const Sc2FormRow<Payload>> rows, std::string_view group) {
    for (const Sc2FormRow<Payload>& row : rows)
        if (row.kind == Sc2RowKind::Wave && group == row.field)
            return row.key;
    return "";
}

template <class Payload>
void AddSc2Waves(std::vector<TrackRow>& rows, u32 node, std::span<const Sc2WaveRow> waves,
                 std::span<const Sc2FormRow<Payload>> form, u32 element = 0, const std::string& label = {}) {
    for (const Sc2WaveRow& wave : waves) {
        const char* of = WaveField(form, wave.group);
        for (u32 i = 0; i < 2; ++i) {
            const u32 sub = wem::EmitterPropertySub(wave.amplitude + i, element);
            TrackRow row = Row(NodeTarget(node, Channel::EmitterProperty, sub), Type::F32,
                               i == 0 ? "edit.field.amplitude" : "edit.field.frequency", wave.section);
            row.ofKey = of;
            row.label = label;
            rows.push_back(std::move(row));
        }
    }
}

/// Rows from @p from on, each section's together and the sections in the
/// order they first appear: the panel heads a section once per run.
void GroupSections(std::vector<TrackRow>& rows, usize from) {
    std::vector<std::string_view> order;
    for (usize i = from; i < rows.size(); ++i)
        if (std::find(order.begin(), order.end(), rows[i].sectionKey) == order.end())
            order.push_back(rows[i].sectionKey);
    std::stable_sort(rows.begin() + static_cast<std::ptrdiff_t>(from), rows.end(),
                     [&](const TrackRow& a, const TrackRow& b) {
                         return std::find(order.begin(), order.end(), a.sectionKey) <
                                std::find(order.begin(), order.end(), b.sectionKey);
                     });
}

const wem::native::MdxLayer* NativeLayer(const wem::Material& material, u32 ordinal) {
    const auto* block = std::get_if<wem::native::MdxMaterial>(&material.Native());
    return block && ordinal < block->layers.size() ? &block->layers[ordinal] : nullptr;
}

} // namespace

bool SameTarget(const wem::TrackTarget& a, const wem::TrackTarget& b) {
    if (a.kind != b.kind || a.sub != b.sub || a.channel != b.channel)
        return false;
    switch (a.kind) {
    case Kind::Node:
        return a.node == b.node;
    case Kind::Section:
        return a.mesh == b.mesh;
    case Kind::MaterialLayer:
    case Kind::MaterialFeature:
        return a.material.profile == b.material.profile && a.material.slot == b.material.slot &&
               a.material.look == b.material.look;
    // The record is `sub`, compared above.
    case Kind::Physics:
        return true;
    default:
        return false;
    }
}

const wem::AnimChannel* FindChannel(const wem::Model& model, const wem::TrackTarget& target) {
    for (const wem::AnimChannel& channel : model.animChannels.channels)
        if (SameTarget(channel.target, target))
            return &channel;
    return nullptr;
}

std::vector<TrackRow> NodeTracks(const wem::Document& document, u32 model, u32 node) {
    std::vector<TrackRow> rows;
    if (model >= document.models.size() || node >= document.models[model].nodes.size())
        return rows;
    const wem::Model& source = document.models[model];
    const wem::NodeKind kind = source.nodes.nodes[node].kind;
    constexpr const char* kTransform = "animpanel.section.transform";
    constexpr const char* kVisibility = "animpanel.section.visibility";

    // A camera is not in the hierarchy: its translation keys add to its
    // position and its target keys to what it looks at, and in place of a
    // rotation and a scale it rolls about its line of sight (KCTR, KTTR, KCRL).
    // StarCraft II's looks down the bone it rides, and keys as that bone (V24).
    const bool starcraft = wem::IsStarCraft(document.defaultProfile);
    rows.push_back(Row(NodeTarget(node, Channel::Translation), Type::F32x3, "track.position", kTransform));
    if (kind == wem::NodeKind::Camera && !starcraft) {
        rows.push_back(Row(NodeTarget(node, Channel::Target), Type::F32x3, "track.target", kTransform));
        rows.push_back(Row(NodeTarget(node, Channel::Roll), Type::F32, "track.roll", kTransform));
    } else {
        rows.push_back(Row(NodeTarget(node, Channel::Rotation), Type::Quat, "track.rotation", kTransform));
        rows.push_back(Row(NodeTarget(node, Channel::Scale), Type::F32x3, "track.scale", kTransform));
    }
    const usize afterTransform = rows.size();

    switch (kind) {
    case wem::NodeKind::Attachment:
        rows.push_back(Row(NodeTarget(node, Channel::Visibility), Type::F32, "track.visibility", kVisibility));
        break;
    case wem::NodeKind::Camera: {
        constexpr const char* kDof = "edit.section.depth_of_field";
        rows.push_back(Row(NodeTarget(node, Channel::Visibility), Type::F32, "track.visibility", kVisibility));
        // StarCraft II's lens: every `CAM_` ref the game samples a frame.
        if (starcraft) {
            constexpr const char* kLens = "animpanel.section.lens";
            rows.push_back(Row(NodeTarget(node, Channel::FieldOfView), Type::F32, "edit.panel.fov", kLens));
            rows.push_back(Row(NodeTarget(node, Channel::NearClip), Type::F32, "edit.panel.near_clip", kLens));
            rows.push_back(Row(NodeTarget(node, Channel::FarClip), Type::F32, "edit.panel.far_clip", kLens));
            rows.push_back(Row(NodeTarget(node, Channel::ShadowClip), Type::F32, "edit.panel.shadow_clip", kLens));
            rows.push_back(Row(NodeTarget(node, Channel::FocalDepth), Type::F32, "edit.panel.focus_distance", kDof));
            rows.push_back(Row(NodeTarget(node, Channel::FalloffStart), Type::F32, "edit.panel.falloff_start", kDof));
            rows.push_back(Row(NodeTarget(node, Channel::FalloffEnd), Type::F32, "edit.panel.falloff_end", kDof));
            rows.push_back(
                Row(NodeTarget(node, Channel::FalloffStartNear), Type::F32, "edit.panel.near_falloff_start", kDof));
            rows.push_back(Row(NodeTarget(node, Channel::FalloffEndNear), Type::F32, "edit.panel.near_falloff_end", kDof));
            rows.push_back(Row(NodeTarget(node, Channel::DepthOfField), Type::F32, "edit.panel.dof_amount", kDof));
            rows.push_back(Row(NodeTarget(node, Channel::BokehFStop), Type::F32, "edit.panel.bokeh_f_stop", kDof));
            rows.push_back(Row(NodeTarget(node, Channel::BokehMaxCoC), Type::F32, "edit.panel.bokeh_max_coc", kDof));
            break;
        }
        rows.push_back(Row(NodeTarget(node, Channel::FocusDistance), Type::F32, "edit.panel.focus_distance", kDof));
        rows.push_back(Row(NodeTarget(node, Channel::FocalLength), Type::F32, "edit.panel.focal_length", kDof));
        rows.push_back(Row(NodeTarget(node, Channel::FStop), Type::F32, "edit.panel.f_stop", kDof));
        break;
    }
    case wem::NodeKind::Light: {
        constexpr const char* kLight = "animpanel.section.light";
        rows.push_back(Row(NodeTarget(node, Channel::Visibility), Type::F32, "track.visibility", kVisibility));
        rows.push_back(Row(NodeTarget(node, Channel::Color), Type::F32x3, "edit.panel.color", kLight));
        rows.push_back(Row(NodeTarget(node, Channel::Intensity), Type::F32, "edit.panel.intensity", kLight));
        rows.push_back(Row(NodeTarget(node, Channel::AttenuationStart), Type::F32, "edit.panel.atten_start", kLight));
        rows.push_back(Row(NodeTarget(node, Channel::AttenuationEnd), Type::F32, "edit.panel.atten_end", kLight));
        rows.push_back(Row(NodeTarget(node, Channel::Color, 1), Type::F32x3, "track.ambient_color", kLight));
        rows.push_back(Row(NodeTarget(node, Channel::Intensity, 1), Type::F32, "track.ambient_intensity", kLight));
        rows.push_back(Row(NodeTarget(node, Channel::ShadowCastingStart), Type::F32, "edit.panel.shadow_start", kLight));
        rows.push_back(Row(NodeTarget(node, Channel::ShadowCastingEnd), Type::F32, "edit.panel.shadow_end", kLight));
        rows.push_back(Row(NodeTarget(node, Channel::QuadraticFalloff), Type::F32, "edit.panel.quadratic_falloff", kLight));
        rows.push_back(Row(NodeTarget(node, Channel::LinearFalloff), Type::F32, "edit.panel.linear_falloff", kLight));
        rows.push_back(Row(NodeTarget(node, Channel::Damping), Type::F32, "edit.panel.damping", kLight));
        break;
    }
    case wem::NodeKind::Wc3ParticleEmitter1: {
        constexpr const char* kParticles = "animpanel.section.particles";
        using P = wem::Wc3Particle1Property;
        rows.push_back(Row(NodeTarget(node, Channel::Visibility), Type::F32, "track.visibility", kVisibility));
        AddEmitterProperty(rows, node, static_cast<u32>(P::EmissionRate), "edit.field.emission_rate", kParticles);
        AddEmitterProperty(rows, node, static_cast<u32>(P::Gravity), "edit.field.gravity", kParticles);
        AddEmitterProperty(rows, node, static_cast<u32>(P::Longitude), "edit.field.longitude", kParticles);
        AddEmitterProperty(rows, node, static_cast<u32>(P::Latitude), "edit.field.latitude", kParticles);
        AddEmitterProperty(rows, node, static_cast<u32>(P::Lifespan), "edit.field.lifespan", kParticles);
        AddEmitterProperty(rows, node, static_cast<u32>(P::Speed), "edit.field.speed", kParticles);
        break;
    }
    case wem::NodeKind::Wc3ParticleEmitter2: {
        constexpr const char* kParticles = "animpanel.section.particles";
        using P = wem::Wc3Particle2Property;
        rows.push_back(Row(NodeTarget(node, Channel::Visibility), Type::F32, "track.visibility", kVisibility));
        AddEmitterProperty(rows, node, static_cast<u32>(P::Speed), "edit.field.speed", kParticles);
        AddEmitterProperty(rows, node, static_cast<u32>(P::Variation), "edit.field.variation", kParticles);
        AddEmitterProperty(rows, node, static_cast<u32>(P::Latitude), "edit.field.latitude", kParticles);
        AddEmitterProperty(rows, node, static_cast<u32>(P::Gravity), "edit.field.gravity", kParticles);
        AddEmitterProperty(rows, node, static_cast<u32>(P::EmissionRate), "edit.field.emission_rate", kParticles);
        AddEmitterProperty(rows, node, static_cast<u32>(P::Width), "edit.field.width", kParticles);
        AddEmitterProperty(rows, node, static_cast<u32>(P::Length), "edit.field.length", kParticles);
        break;
    }
    case wem::NodeKind::Wc3RibbonEmitter: {
        constexpr const char* kRibbon = "animpanel.section.ribbon";
        using P = wem::Wc3RibbonProperty;
        rows.push_back(Row(NodeTarget(node, Channel::Visibility), Type::F32, "track.visibility", kVisibility));
        rows.push_back(Row(NodeTarget(node, Channel::Color), Type::F32x3, "edit.panel.color", kRibbon));
        rows.push_back(Row(NodeTarget(node, Channel::Alpha), Type::F32, "edit.field.alpha", kRibbon));
        rows.push_back(Row(NodeTarget(node, Channel::TextureIndex), Type::U32, "edit.field.texture_slot", kRibbon));
        AddEmitterProperty(rows, node, static_cast<u32>(P::HeightAbove), "edit.field.height_above", kRibbon);
        AddEmitterProperty(rows, node, static_cast<u32>(P::HeightBelow), "edit.field.height_below", kRibbon);
        break;
    }
    case wem::NodeKind::Wc3CornEmitter: {
        // Every one a multiplier on what the PopcornFX effect does itself. No
        // visibility row: the game never reads KPPV, and when the effect plays
        // is its animation-visibility guide, which the Nodes form edits.
        constexpr const char* kParticles = "animpanel.section.particles";
        using P = wem::Wc3CornProperty;
        rows.push_back(Row(NodeTarget(node, Channel::Color), Type::F32x3, "edit.panel.color", kParticles));
        rows.push_back(Row(NodeTarget(node, Channel::Alpha), Type::F32, "edit.field.alpha", kParticles));
        AddEmitterProperty(rows, node, static_cast<u32>(P::EmissionRate), "edit.field.emission_rate", kParticles);
        AddEmitterProperty(rows, node, static_cast<u32>(P::Lifespan), "edit.field.lifespan", kParticles);
        AddEmitterProperty(rows, node, static_cast<u32>(P::Speed), "edit.field.speed", kParticles);
        break;
    }
    // A `PARC` keys its own rate and squirt, and nothing else.
    case wem::NodeKind::Sc2ParticleEmitter: {
        const auto* particle = std::get_if<wem::Sc2ParticleEmitterPayload>(&source.nodes.nodes[node].payload);
        const std::span<const Sc2Row> all(kSc2ParticleRows);
        if (particle && particle->isCopy()) {
            AddSc2Rows(rows, node, kind, all.first(2));
            break;
        }
        const usize from = rows.size();
        AddSc2Rows(rows, node, kind, all);
        AddSc2Waves(rows, node, kSc2ParticleWaves, Sc2ParticleRows());
        // A spline shape's points, each its own track.
        const usize points = particle ? particle->splinePoints.size() : 0;
        for (u32 i = 0; i < points; ++i) {
            constexpr Sc2Row kPoint[] = {
                {static_cast<u32>(PP::SplinePoint), "edit.field.spline_points", "edit.section.emission"}};
            AddSc2Rows(rows, node, kind, kPoint, i, std::to_string(i + 1));
        }
        GroupSections(rows, from);
        break;
    }
    case wem::NodeKind::Sc2RibbonEmitter: {
        const auto* ribbon = std::get_if<wem::Sc2RibbonEmitterPayload>(&source.nodes.nodes[node].payload);
        const usize from = rows.size();
        AddSc2Rows(rows, node, kind, kSc2RibbonRows);
        AddSc2Waves(rows, node, kSc2RibbonWaves, Sc2RibbonRows());
        // A spline ribbon's points; named by number only where it has several.
        const usize points = ribbon ? ribbon->splinePoints.size() : 0;
        for (u32 i = 0; i < points; ++i) {
            const std::string label = points > 1 ? std::to_string(i + 1) : std::string();
            AddSc2Rows(rows, node, kind, kSc2SplineRows, i, label);
            AddSc2Waves(rows, node, kSc2SplineWaves, Sc2SplinePointRows(), i, label);
        }
        GroupSections(rows, from);
        break;
    }
    case wem::NodeKind::VertexWarp:
        AddSc2Rows(rows, node, kind, kWarpRows);
        break;
    case wem::NodeKind::Projector:
        AddSc2Rows(rows, node, kind, kProjectorRows);
        break;
    // What Simulate's strip keys (EDIT_MODE_PHYSICS_BAKE_DESIGN.md §4.6).
    case wem::NodeKind::ForceField: {
        constexpr const char* kForces = "physics.list.forces";
        using P = wem::ForceFieldProperty;
        AddEmitterProperty(rows, node, static_cast<u32>(P::Strength), "physics.force.strength", kForces);
        AddEmitterProperty(rows, node, static_cast<u32>(P::Width), "physics.force.width", kForces);
        AddEmitterProperty(rows, node, static_cast<u32>(P::Height), "physics.force.height", kForces);
        AddEmitterProperty(rows, node, static_cast<u32>(P::Length), "physics.force.length", kForces);
        break;
    }
    default:
        // A Warcraft III bone, a helper, an event and a collision shape have
        // their transform alone: a bone hides what it carries through its
        // geosets, and an event's firing times are no channel (`EventTrack`).
        break;
    }
    // StarCraft II's bone hides what hangs from it (BONE's visibility), and a
    // record keeps its bone's (`foldRecordBones`): every kind keys one.
    const auto visibility = [](const TrackRow& row) { return row.target.channel == Channel::Visibility; };
    if (starcraft && kind != wem::NodeKind::Wc3CornEmitter &&
        std::none_of(rows.begin() + static_cast<std::ptrdiff_t>(afterTransform), rows.end(), visibility))
        rows.insert(rows.begin() + static_cast<std::ptrdiff_t>(afterTransform),
                    Row(NodeTarget(node, Channel::Visibility), Type::F32, "track.visibility", kVisibility));

    // The constraints driving it, which every animation keys on its own.
    constexpr const char* kConstraints = "edit.constraints.section";
    for (const wem::PoseStage& stage : source.poseStages) {
        if (!wem::IsConstraint(stage.kind) || stage.driven.empty() || stage.driven.front() != node)
            continue;
        TrackRow weight = Row(NodeTarget(node, Channel::StageWeight, wem::StageSub(stage.id)), Type::F32,
                              "edit.constraints.weight", kConstraints);
        weight.label = stage.name;
        rows.push_back(std::move(weight));
        const bool link = stage.kind == wem::StageKind::Link;
        for (const wem::StageSource& from : stage.sources) {
            // A Link's world source has no node to name, so its key says it.
            const bool world = from.node >= source.nodes.size();
            TrackRow row = Row(NodeTarget(node, link ? Channel::StageSourceEnabled : Channel::StageSourceWeight,
                                          wem::StageSub(stage.id, from.id)),
                               Type::F32,
                               world  ? "edit.constraints.world_enabled"
                               : link ? "edit.constraints.enabled"
                                      : "edit.constraints.weight",
                               kConstraints);
            row.label = world ? stage.name : stage.name + " · " + source.nodes.nodes[from.node].name;
            rows.push_back(std::move(row));
        }
    }
    return Joined(source, std::move(rows));
}

namespace {

/// A material's tracks, as the `.m3` import declares them, each in the type it
/// keys (EDIT_MODE_SC2_PROFILE_PLAN.md S4.3): the material's own, named as its
/// kind's form names them, then each layer's; a composite's are its sections'
/// weights. A layer lists what its form shows, and whatever else is keyed.
std::vector<TrackRow> Sc2MaterialTracks(const wem::Model& source, const wem::Material& material,
                                        wem::ProfileId profile, u32 slot) {
    namespace native = wem::native;
    std::vector<TrackRow> rows;
    const auto at = [&](u32 sub, Channel channel) {
        return MaterialTarget(Kind::MaterialLayer, profile, slot, sub, channel);
    };
    const auto* block = std::get_if<native::M3Material>(&material.Native());
    if (const auto* composite = block ? std::get_if<native::M3Composite>(&block->body) : nullptr) {
        for (u32 k = 0; k < composite->sections.size(); ++k) {
            TrackRow row = Row(at(k, Channel::SectionWeight), Type::F32, "track.section_weight", "track.material");
            const u32 map = composite->sections[k].materialIndex;
            row.label = map < source.materialSlots.size() ? source.materialSlots[map] : std::to_string(k);
            rows.push_back(std::move(row));
        }
        return rows;
    }
    const auto own = [&](Channel channel, Type type, const char* name) {
        rows.push_back(Row(at(wem::kWholeMaterial, channel), type, name, "track.material"));
    };
    // With no block the export writes a standard material.
    if (!block || std::holds_alternative<native::M3Standard>(block->body)) {
        own(Channel::ParallaxHeight, Type::F32, "track.parallax");
        own(Channel::MotionBlur, Type::F32, "track.motion_blur");
        // The normal blend's factors: a mask's four where the form shows them
        // (its bits, on `MAT_` v19 and up), and any keyed.
        const auto* standard = block ? std::get_if<native::M3Standard>(&block->body) : nullptr;
        const u32 flags = standard ? static_cast<u32>(standard->flags) : 0u;
        const bool blendable = block && (block->recordVersions.empty() || block->recordVersions.front() >= 19);
        const u32 masks = !blendable || (flags & 0x4u) == 0 ? 0u : (flags & 0x08000000u) == 0 ? 1u : 2u;
        constexpr const char* kFactors[] = {"mat.m3.channels.red", "mat.m3.channels.green", "mat.m3.channels.blue",
                                            "mat.m3.channels.alpha"};
        for (u32 k = 0; k < 8u; ++k) {
            const wem::TrackTarget factor = at(k, Channel::NormalBlendFactor);
            if ((k / 4u >= masks || k >= standard->normalBlendFactors.size()) && !FindChannel(source, factor))
                continue;
            TrackRow row = Row(factor, Type::F32, kFactors[k % 4u], "track.material");
            row.ofKey = k < 4u ? "mat.m3.normal_blend.mask1" : "mat.m3.normal_blend.mask2";
            rows.push_back(std::move(row));
        }
    } else if (std::holds_alternative<native::M3Displacement>(block->body)) {
        own(Channel::DisplacementStrength, Type::F32, "mat.m3.dis.strength");
    } else if (std::holds_alternative<native::M3Reflection>(block->body)) {
        own(Channel::ReflectionStrength, Type::F32, "mat.m3.ref.strength");
        own(Channel::ReflectionOffset, Type::F32, "mat.m3.ref.offset");
        own(Channel::DisplacementStrength, Type::F32, "mat.m3.ref.displacement_strength");
        own(Channel::BlurAngle, Type::F32, "mat.m3.ref.blur_angle");
        own(Channel::BlurDistance, Type::F32, "mat.m3.ref.blur_distance");
    } else if (std::holds_alternative<native::M3Volume>(block->body)) {
        own(Channel::VolumeDensity, Type::F32, "mat.m3.volume.density");
    } else if (std::holds_alternative<native::M3VolumeNoise>(block->body)) {
        own(Channel::VolumeDensity, Type::F32, "mat.m3.volume.density");
        own(Channel::VolumeFalloff, Type::F32, "mat.m3.noise.falloff");
        own(Channel::VolumeNearPlane, Type::F32, "mat.m3.noise.near_plane");
        own(Channel::NoiseTranslate, Type::F32x3, "mat.m3.noise.translation");
        own(Channel::NoiseRotate, Type::F32x3, "mat.m3.noise.rotation");
        own(Channel::NoiseScale, Type::F32x3, "mat.m3.noise.scale");
        own(Channel::NoiseScroll, Type::F32x3, "mat.m3.noise.scroll");
    } else if (std::holds_alternative<native::M3LensFlare>(block->body)) {
        own(Channel::FlareHdrScale, Type::F32, "mat.m3.flare.hdr_scale");
        own(Channel::FlareIntensity, Type::F32, "mat.m3.flare.intensity");
        own(Channel::FlareColor, Type::F32x4, "mat.m3.flare.colour_tint");
        own(Channel::FlareSize, Type::F32, "mat.m3.flare.size_scale");
    }
    const wem::CommonMaterial& common = material.Common();
    // Each ordinal's layer, to list what its form shows: an SC2 Color's colour,
    // an SC2 Bitmap's frame, its W but under a tri-planar mapping, which reads
    // its own pair instead, and a video's switches. With no block every row
    // but the video's is offered.
    std::vector<const native::M3TextureLayer*> layers(common.ordinalCount(), nullptr);
    if (block) {
        const std::vector<u32> ordinals = wem::M3Converter::layerOrdinals(*block);
        for (u32 place = 0; place < ordinals.size(); ++place)
            if (ordinals[place] < layers.size())
                if (const std::optional<native::M3TextureLayer>* held = M3LayerAt(*block, place); held && *held)
                    layers[ordinals[place]] = &**held;
    }
    for (u32 ordinal = 0; ordinal < common.ordinalCount(); ++ordinal) {
        const auto layer = [&](Channel channel) { return at(ordinal, channel); };
        const native::M3TextureLayer* held = layers[ordinal];
        const bool colour = !held || IsM3ColourLayer(*held);
        const bool bitmap = !held || !IsM3ColourLayer(*held);
        const u32 mapping = held ? static_cast<u32>(held->uvMapping) : 0u;
        const bool mapped = held && mapping >= static_cast<u32>(native::M3UVMappingMode::TriPlanarLocal) &&
                            mapping <= static_cast<u32>(native::M3UVMappingMode::TriPlanarWorldLocalZ);
        const bool triplanar = !held || mapped;
        const bool video = held && (static_cast<u32>(held->flags) & 0x200u) != 0;
        // Shown, or keyed whatever the layer is now.
        const auto offer = [&](bool shown, Channel channel, Type type, const char* name) {
            if (shown || FindChannel(source, layer(channel)))
                rows.push_back(Row(layer(channel), type, name, "track.layer"));
        };
        offer(true, Channel::Alpha, Type::F32, "track.alpha");
        offer(colour, Channel::Color, Type::F32x4, "track.color");
        offer(true, Channel::Weight, Type::F32, "mat.m3.layer.rgb_multiply");
        offer(true, Channel::ColorAdd, Type::F32, "mat.m3.layer.rgb_add");
        // The flipbook cell drawn, a number: the layer's texture is one.
        offer(bitmap, Channel::TextureIndex, Type::U32, "mat.m3.layer.current_frame");
        offer(bitmap && !mapped, Channel::UvWTranslate, Type::F32, "track.uv_w_offset");
        offer(bitmap && !mapped, Channel::UvWScale, Type::F32, "track.uv_w_tiling");
        offer(bitmap && triplanar, Channel::TriplanarTranslate, Type::F32x3, "track.triplanar_offset");
        offer(bitmap && triplanar, Channel::TriplanarScale, Type::F32x3, "track.triplanar_scale");
        // Play keys a number as the Art Tools do; Restart is a flag.
        const auto videoRow = [&](Channel channel, Type type, const char* name) {
            if (!video && !FindChannel(source, layer(channel)))
                return;
            TrackRow row = Row(layer(channel), type, name, "track.layer");
            row.ofKey = "mat.m3.section.video";
            rows.push_back(std::move(row));
        };
        videoRow(Channel::VideoPlay, Type::U32, "mat.m3.video.play");
        videoRow(Channel::VideoRestart, Type::F32, "mat.m3.video.restart");
        for (const wem::MaterialFeature& feature : common.features) {
            if (feature.layer != ordinal || feature.kind() != wem::FeatureKind::UvAnimation)
                continue;
            const auto of = [&](Channel channel) {
                return MaterialTarget(Kind::MaterialFeature, profile, slot, feature.id, channel);
            };
            constexpr const char* kUv = "track.texture_animation";
            rows.push_back(Row(of(Channel::UvTranslate), Type::F32x2, "track.uv_translation", kUv));
            rows.push_back(Row(of(Channel::UvRotate), Type::F32x3, "track.uv_rotation", kUv));
            rows.push_back(Row(of(Channel::UvScale), Type::F32x2, "track.uv_scale", kUv));
        }
    }
    return rows;
}

} // namespace

std::vector<TrackRow> MaterialTracks(const wem::Document& document, u32 model, wem::ProfileId profile,
                                     u32 slot) {
    std::vector<TrackRow> rows;
    if (model >= document.models.size())
        return rows;
    const wem::Model& source = document.models[model];
    const wem::Material* material = wem::Resolve(source, slot, profile);
    if (!material)
        return rows;
    if (wem::IsStarCraft(profile))
        return Joined(source, Sc2MaterialTracks(source, *material, profile, slot));
    const wem::CommonMaterial& common = material->Common();
    // A layer track names the layer's position in the stack its profile keeps,
    // which is its index in the native block (`ImportMaterial`). The common
    // view's ordinals are not layers for a PBR body: they are its slots, and
    // one HD layer sets six of them.
    const auto* block = std::get_if<wem::native::MdxMaterial>(&material->Native());
    const u32 layers = block ? static_cast<u32>(block->layers.size()) : common.ordinalCount();
    for (u32 ordinal = 0; ordinal < layers; ++ordinal) {
        const auto layer = [&](Channel channel) {
            return MaterialTarget(Kind::MaterialLayer, profile, slot, ordinal, channel);
        };
        rows.push_back(Row(layer(Channel::Alpha), Type::F32, "track.alpha", "track.layer"));
        rows.push_back(Row(layer(Channel::TextureIndex), Type::U32, "track.texture", "track.layer"));
        const wem::native::MdxLayer* native = NativeLayer(*material, ordinal);
        // An HD layer's other maps, each a texture track of its own (MATERIALS
        // §7.6): where the layer has the slot, and wherever something keys it.
        // The game draws the map's own reflection over the environment slot, so
        // that one is listed only when a file brought it keyed.
        constexpr const char* kMapTextures[] = {"track.texture.normal", "track.texture.orm",
                                                "track.texture.emissive", "track.texture.team",
                                                "track.texture.environment"};
        for (u32 map = 1; map < wem::kLayerTextureSlots; ++map) {
            const Channel channel = wem::LayerTextureChannel(map);
            const bool offered = native && map < native->subTextures.size() && map + 1 < wem::kLayerTextureSlots;
            if (offered || FindChannel(source, layer(channel)))
                rows.push_back(Row(layer(channel), Type::U32, kMapTextures[map - 1], "track.layer"));
        }
        // Emissive gain where the layer's block holds one, as the Materials form
        // shows it (HD, Crystal and SD on HD) — and wherever something keys it.
        const bool reforged = native && (native->isHd || native->shaderType == wem::native::MdxShaderType::SDOnHD);
        if (reforged || FindChannel(source, layer(Channel::Emissive)))
            rows.push_back(Row(layer(Channel::Emissive), Type::F32, "track.emissive", "track.layer"));

        for (const wem::MaterialFeature& feature : common.features) {
            if (feature.layer != ordinal)
                continue;
            const auto of = [&](Channel channel) {
                return MaterialTarget(Kind::MaterialFeature, profile, slot, feature.id, channel);
            };
            if (feature.kind() == wem::FeatureKind::Fresnel) {
                rows.push_back(Row(of(Channel::Color), Type::F32x3, "track.fresnel_color", "track.fresnel"));
                rows.push_back(Row(of(Channel::Alpha), Type::F32, "track.fresnel_opacity", "track.fresnel"));
                rows.push_back(Row(of(Channel::Weight), Type::F32, "track.fresnel_team", "track.fresnel"));
            } else if (feature.kind() == wem::FeatureKind::UvAnimation) {
                constexpr const char* kUv = "track.texture_animation";
                rows.push_back(Row(of(Channel::UvTranslate), Type::F32x3, "track.uv_translation", kUv));
                rows.push_back(Row(of(Channel::UvRotate), Type::Quat, "track.uv_rotation", kUv));
                rows.push_back(Row(of(Channel::UvScale), Type::F32x3, "track.uv_scale", kUv));
            }
        }
    }
    return Joined(source, std::move(rows));
}

std::vector<TrackRow> GeosetTracks(const wem::Document& document, u32 model, u32 mesh) {
    std::vector<TrackRow> rows;
    if (model >= document.models.size() || mesh >= document.models[model].meshes.size())
        return rows;
    rows.push_back(Row(SectionTarget(mesh, Channel::Alpha), Type::F32, "track.alpha", "curves.group.geosets"));
    rows.push_back(Row(SectionTarget(mesh, Channel::Color), Type::F32x3, "track.color", "curves.group.geosets"));
    return Joined(document.models[model], std::move(rows));
}

std::vector<TrackRow> PhysicsTracks(const wem::Document& document, u32 model, u32 record) {
    if (model >= document.models.size())
        return {};
    const wem::PhysicsSet& physics = document.models[model].physics;
    constexpr const char* kSection = "ribbon.mode.physics";
    std::vector<TrackRow> rows;
    const auto owns = [&](const auto& records) {
        return std::any_of(records.begin(), records.end(), [&](const auto& each) { return each.id == record; });
    };
    if (physics.body(record) != nullptr) {
        rows.push_back(Row(PhysicsTarget(record, Channel::PhysicsDynamic), Type::F32, "physics.state.dynamic", kSection));
        rows.push_back(Row(PhysicsTarget(record, Channel::PhysicsBlend), Type::F32, "edit.blend", kSection));
    } else if (owns(physics.rigs)) {
        rows.push_back(
            Row(PhysicsTarget(record, Channel::PhysicsRagdoll), Type::F32, "physics.sim.span.ragdoll_now", kSection));
        rows.push_back(Row(PhysicsTarget(record, Channel::PhysicsBlend), Type::F32, "edit.blend", kSection));
    } else if (owns(physics.cloths)) {
        rows.push_back(Row(PhysicsTarget(record, Channel::ClothActive), Type::F32, "physics.cloth.active", kSection));
    }
    return Joined(document.models[model], std::move(rows));
}

namespace {

/// The IK stages @p node is a joint or a control of.
std::vector<const wem::PoseStage*> IkStagesAt(const wem::Model& source, u32 node) {
    std::vector<const wem::PoseStage*> out;
    for (const wem::PoseStage& stage : source.poseStages) {
        if (!wem::IkReady(source.nodes, stage))
            continue;
        const bool joint = std::find(stage.driven.begin(), stage.driven.end(), node) != stage.driven.end();
        const std::vector<u32> controls = wem::IkControlNodes(source.nodes, stage);
        if (joint || std::find(controls.begin(), controls.end(), node) != controls.end())
            out.push_back(&stage);
    }
    return out;
}

} // namespace

std::vector<TrackRow> IkTracks(const wem::Document& document, u32 model, u32 node) {
    std::vector<TrackRow> rows;
    if (model >= document.models.size() || node >= document.models[model].nodes.size())
        return rows;
    const wem::Model& source = document.models[model];
    constexpr const char* kIk = "ik.title";
    for (const wem::PoseStage* stage : IkStagesAt(source, node)) {
        // The weight's channel stands on the chain's top (`StageWeightChannel`).
        TrackRow weight = Row(NodeTarget(stage->driven.front(), Channel::StageWeight, wem::StageSub(stage->id)),
                              Type::F32, "edit.constraints.weight", kIk);
        weight.label = stage->name;
        rows.push_back(std::move(weight));
        const u32 goal = wem::IkGoalOf(source.nodes, *stage);
        const u32 pole = wem::IkPoleOf(source.nodes, *stage);
        if (goal != node) {
            TrackRow move = Row(NodeTarget(goal, Channel::Translation), Type::F32x3, "track.position", kIk);
            move.label = source.nodes.nodes[goal].name;
            TrackRow turn = Row(NodeTarget(goal, Channel::Rotation), Type::Quat, "track.rotation", kIk);
            turn.label = move.label;
            rows.push_back(std::move(move));
            rows.push_back(std::move(turn));
        }
        // A pole and a control that holds a joint are places alone.
        std::vector<u32> placed = wem::IkInnerOf(source.nodes, *stage);
        if (pole != wem::kInvalidNode)
            placed.insert(placed.begin(), pole);
        for (const u32 control : placed) {
            if (control == node)
                continue;
            TrackRow move = Row(NodeTarget(control, Channel::Translation), Type::F32x3, "track.position", kIk);
            move.label = source.nodes.nodes[control].name;
            rows.push_back(std::move(move));
        }
    }
    return Joined(source, std::move(rows));
}

std::vector<u32> IkGroupNodes(const wem::Document& document, u32 model, u32 node) {
    std::vector<u32> nodes;
    if (model >= document.models.size() || node >= document.models[model].nodes.size())
        return nodes;
    const wem::Model& source = document.models[model];
    for (const wem::PoseStage* stage : IkStagesAt(source, node))
        for (const u32 control : wem::IkControlNodes(source.nodes, *stage))
            if (control != node && std::find(nodes.begin(), nodes.end(), control) == nodes.end())
                nodes.push_back(control);
    return nodes;
}

std::vector<TrackRow> AllTracks(const wem::Document& document, u32 model) {
    std::vector<TrackRow> rows;
    if (model >= document.models.size())
        return rows;
    const wem::Model& source = document.models[model];
    const auto append = [&](std::vector<TrackRow> more) {
        rows.insert(rows.end(), more.begin(), more.end());
    };
    for (u32 node = 0; node < source.nodes.size(); ++node) {
        append(NodeTracks(document, model, node));
        // Each IK weight once, under the top it stands on.
        for (TrackRow& row : IkTracks(document, model, node))
            if (row.target.node == node && row.target.channel == Channel::StageWeight)
                rows.push_back(std::move(row));
    }
    for (const wem::ProfileMaterialSet& set : source.profileSets)
        for (u32 slot = 0; slot < source.materialSlots.size(); ++slot)
            append(MaterialTracks(document, model, set.profile, slot));
    for (u32 mesh = 0; mesh < source.meshes.size(); ++mesh)
        append(GeosetTracks(document, model, mesh));
    for (const wem::PhysicsBody& body : source.physics.bodies)
        append(PhysicsTracks(document, model, body.id));
    for (const wem::PhysicsRig& rig : source.physics.rigs)
        append(PhysicsTracks(document, model, rig.id));
    for (const wem::Cloth& cloth : source.physics.cloths)
        append(PhysicsTracks(document, model, cloth.id));
    return rows;
}

bool IsEventsTarget(const wem::TrackTarget& target) {
    return target.kind == Kind::Node && target.channel == kEventsChannel;
}

std::optional<TrackRow> EventTrack(const wem::Document& document, u32 model, u32 node) {
    if (model >= document.models.size() || node >= document.models[model].nodes.size())
        return std::nullopt;
    bool fires = document.models[model].nodes.nodes[node].kind == wem::NodeKind::Event;
    for (const wem::Clip& clip : document.clips)
        for (const wem::ClipEvent& event : clip.events)
            fires = fires || (clip.model == model && event.node == node);
    if (!fires)
        return std::nullopt;
    return Row(NodeTarget(node, kEventsChannel), Type::F32, "track.events", "animpanel.section.events");
}

std::vector<u32> UnlistedChannels(const wem::Document& document, u32 model) {
    std::vector<u32> unlisted;
    if (model >= document.models.size())
        return unlisted;
    const wem::Model& source = document.models[model];
    const std::vector<TrackRow> rows = AllTracks(document, model);
    for (const wem::AnimChannel& channel : source.animChannels.channels) {
        const bool claimed = std::any_of(rows.begin(), rows.end(), [&](const TrackRow& row) {
            return row.channel == channel.id && row.type == channel.valueType;
        });
        // A PopcornFX emitter's KPPV, which the game never reads: kept, so the
        // file round-trips, but not offered (`NodeTracks`).
        const wem::TrackTarget& t = channel.target;
        const bool cornVisibility = t.kind == Kind::Node && t.channel == Channel::Visibility &&
                                    t.node < source.nodes.size() &&
                                    source.nodes.nodes[t.node].kind == wem::NodeKind::Wc3CornEmitter;
        // What a removed layer or feature leaves behind (`wem::RemoveFeature`
        // points its channels at no slot): once no clip keys it, it holds
        // nothing to show.
        const bool dead = (t.kind == Kind::MaterialLayer || t.kind == Kind::MaterialFeature) &&
                          t.material.slot == wem::kInvalidIndex && !wem::KeyedAnywhere(document, model, channel.id);
        if (!claimed && !cornVisibility && !dead)
            unlisted.push_back(channel.id);
    }
    return unlisted;
}

std::optional<TrackRow> RowOf(const wem::Document& document, u32 model, const wem::TrackTarget& target) {
    if (IsEventsTarget(target))
        return EventTrack(document, model, target.node);
    std::vector<TrackRow> rows;
    switch (target.kind) {
    case Kind::Node: {
        rows = NodeTracks(document, model, target.node);
        // An IK weight is listed under its top's IK group, not its own rows.
        if (target.channel == Channel::StageWeight)
            for (TrackRow& row : IkTracks(document, model, target.node))
                rows.push_back(std::move(row));
        break;
    }
    case Kind::MaterialLayer:
    case Kind::MaterialFeature:
        rows = MaterialTracks(document, model, target.material.profile, target.material.slot);
        break;
    case Kind::Section:
        rows = GeosetTracks(document, model, target.mesh);
        break;
    case Kind::Physics:
        rows = PhysicsTracks(document, model, target.sub);
        break;
    default:
        break;
    }
    for (const TrackRow& row : rows)
        if (SameTarget(row.target, target))
            return row;
    return std::nullopt;
}

TrackRow RowOfChannel(const wem::Document& document, u32 model, const wem::AnimChannel& channel) {
    if (std::optional<TrackRow> row = RowOf(document, model, channel.target); row && row->type == channel.valueType) {
        row->channel = channel.id;
        return *row;
    }
    TrackRow other = Row(channel.target, channel.valueType, "", "curves.group.other");
    other.channel = channel.id;
    return other;
}

std::string DescribeTarget(const wem::TrackTarget& target) {
    std::string out = wem::ToString(target.kind);
    switch (target.kind) {
    case Kind::Node:
        out += " " + std::to_string(target.node);
        break;
    case Kind::Section:
        out += " " + std::to_string(target.mesh);
        break;
    case Kind::MaterialLayer:
    case Kind::MaterialFeature:
        out += std::string(" ") + wem::ToString(target.material.profile) + " slot " +
               std::to_string(target.material.slot);
        break;
    default:
        break;
    }
    out += " sub " + std::to_string(target.sub) + " " + wem::ToString(target.channel);
    return out;
}

u32 ChannelKeying::Keys() const {
    u32 keys = 0;
    for (const Clip& clip : animations)
        keys += clip.keys;
    for (const Clip& clip : loops)
        keys += clip.keys;
    return keys;
}

ChannelKeying ClipsKeying(const wem::Document& document, u32 model, u32 channel) {
    ChannelKeying keying;
    for (u32 c = 0; c < document.clips.size(); ++c) {
        const wem::Clip& clip = document.clips[c];
        if (clip.model != model)
            continue;
        const bool loop = wem::IsGlobalLoop(clip);
        u32 keys = 0;
        for (const wem::SubTrackContainer& container : clip.containers)
            for (const wem::SubTrack& track : container.subTracks) {
                if (track.channel != channel)
                    continue;
                for (const f32 t : track.times)
                    keys += loop || (t >= -1e-4f && t <= clip.duration + 1e-4f) ? 1u : 0u;
            }
        if (keys != 0)
            (loop ? keying.loops : keying.animations).push_back({c, keys});
    }
    return keying;
}

} // namespace whiteout::flakes::edit

#include "edit/node_create.h"

#include "camera_project.h"
#include "edit/effect_gizmo_math.h"
#include "edit/node_edits.h"
#include "edit/portrait.h"
#include "edit/sc2_events.h"
#include "edit/sc2_units.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <limits>
#include <utility>

namespace whiteout::flakes::edit {

namespace {

constexpr f32 kPi = 3.14159265358979323846f;

struct ToolRow {
    CreateCategory category;
    wem::NodeKind kind;
    const char* stem; ///< The default name, before its number.
    /// What the button and the wheel's Create ring call it. A KEY, not a
    /// string: this layer does not translate, and one table is what keeps the
    /// panel and the wheel naming the same tool the same way.
    const char* nameKey;
};

constexpr std::array<ToolRow, static_cast<usize>(CreateTool::Count)> kTools = {{
    {CreateCategory::Skeleton, wem::NodeKind::Bone, "Bone", "edit.create.tool.bone"},
    {CreateCategory::Skeleton, wem::NodeKind::Helper, "Helper", "edit.create.tool.helper"},
    {CreateCategory::InGame, wem::NodeKind::Attachment, "Attachment",
     "edit.create.tool.attachment"},
    {CreateCategory::InGame, wem::NodeKind::Event, "Event", "edit.create.tool.event"},
    {CreateCategory::Scene, wem::NodeKind::Light, "Omni", "edit.create.tool.omni"},
    {CreateCategory::Scene, wem::NodeKind::Light, "Spot", "edit.create.tool.spot"},
    {CreateCategory::Scene, wem::NodeKind::Light, "Directional", "edit.create.tool.directional"},
    {CreateCategory::Scene, wem::NodeKind::Camera, "Camera", "edit.create.tool.camera"},
    {CreateCategory::Collision, wem::NodeKind::CollisionShape, "Collision Box",
     "edit.create.tool.box"},
    {CreateCategory::Collision, wem::NodeKind::CollisionShape, "Collision Sphere",
     "edit.create.tool.sphere"},
    {CreateCategory::Collision, wem::NodeKind::CollisionShape, "Collision Cylinder",
     "edit.create.tool.cylinder"},
    {CreateCategory::Effects, wem::NodeKind::Wc3ParticleEmitter1, "Emitter",
     "edit.create.tool.particle"},
    {CreateCategory::Effects, wem::NodeKind::Wc3ParticleEmitter2, "Particle",
     "edit.create.tool.particle2"},
    {CreateCategory::Effects, wem::NodeKind::Wc3RibbonEmitter, "Ribbon",
     "edit.create.tool.ribbon"},
    {CreateCategory::Effects, wem::NodeKind::Wc3CornEmitter, "PopcornFX",
     "edit.create.tool.corn"},
    {CreateCategory::InGame, wem::NodeKind::Wc3FaceFx, "Node", "edit.create.tool.facefx"},
    {CreateCategory::Effects, wem::NodeKind::Sc2ParticleEmitter, "Particle System",
     "edit.create.tool.sc2_particle"},
    {CreateCategory::Effects, wem::NodeKind::Sc2RibbonEmitter, "Ribbon", "edit.create.tool.sc2_ribbon"},
    {CreateCategory::Effects, wem::NodeKind::Sc2RibbonEmitter, "Spline Ribbon",
     "edit.create.tool.spline_ribbon"},
    {CreateCategory::Effects, wem::NodeKind::ForceField, "Force Field", "edit.create.tool.force_field"},
    {CreateCategory::Effects, wem::NodeKind::VertexWarp, "Vertex Warp", "edit.create.tool.vertex_warp"},
    {CreateCategory::Collision, wem::NodeKind::CollisionShape, "Hit Test", "edit.create.tool.hit_test"},
    {CreateCategory::Scene, wem::NodeKind::Projector, "Projector", "edit.create.tool.projector"},
}};

const ToolRow& Row(CreateTool tool) {
    return kTools[static_cast<usize>(tool)];
}

constexpr CreateStep kPlaceOnly[] = {CreateStep::Place};
constexpr CreateStep kBoxSteps[] = {CreateStep::Place, CreateStep::Base, CreateStep::Height};
constexpr CreateStep kSphereSteps[] = {CreateStep::Place, CreateStep::Radius};
constexpr CreateStep kCylinderSteps[] = {CreateStep::Place, CreateStep::Radius,
                                         CreateStep::Height};
constexpr CreateStep kPlaneSteps[] = {CreateStep::Place, CreateStep::Plane};
constexpr CreateStep kSpanSteps[] = {CreateStep::Place, CreateStep::Span};
constexpr CreateStep kEndSteps[] = {CreateStep::Place, CreateStep::End};

template <class T>
void Rest(wem::Sc2Property<T>& property, const T& value) {
    property.initValue = value;
}

/// What the Art Tools' particle system and ribbon share, as their ParamBlocks
/// start them (`Star2Exporter.dlt`): white, opaque, size 10, speed 100, mass
/// 1, in world space, each range off.
template <class P>
void SeedSc2Shared(P& p, f32 lifetime) {
    Rest(p.initialSpeed, 100.0f * kArtToolsUnit);
    Rest(p.initialSpeedRandom, 100.0f * kArtToolsUnit);
    Rest(p.lifetime, lifetime);
    Rest(p.lifetimeRandom, lifetime);
    const f32 size = 10.0f * kArtToolsUnit;
    Rest(p.sizeAnimation, Vector3f{size, size, size});
    const Vector4f white{1, 1, 1, 1};
    Rest(p.colorStart, white);
    Rest(p.colorMid, white);
    Rest(p.colorEnd, white);
    p.sizeMidTime = p.colorMidTime = p.alphaMidTime = p.rotationMidTime = 0.5f;
    p.mass = 1.0f;
    p.massRandom = 1.0f;
    p.noiseEdge = 0.1f;
    p.friction = 1.0f; // the exporter writes 1 - friction%, and it starts at 0
    p.lodReduce = 2;
    p.additionalFlags = 0x8; // world space
}

/// How far the view has to look down (the sine of its pitch) for the ground to
/// be the plane: a ray that grazes it lands six times as far off per pixel at
/// ten degrees, and three times at twenty.
constexpr f32 kGroundPitch = 0.34f;

/// How tall a cylinder is while only its radius has been measured: enough to
/// give it an axis, so its ring is drawn square to the one it will grow along.
constexpr f32 kDiscHeight = 1e-3f;

/// The axis a collision cylinder stands on, whatever the view it is drawn in:
/// a Warcraft III file holds its base, its height and its radius, and the game
/// builds the top straight above the base.
constexpr u32 kCylinderAxis = 2;

/// How nearly a height's line may run along the view before the height is read
/// up the screen instead: past it a pixel would be three units of height, and
/// at the end-on view itself, infinitely many. Mesh Create's number.
constexpr f32 kEndOn = 0.94f;

Vector3f Axis(u32 axis) {
    Vector3f v{0, 0, 0};
    v.data[axis] = 1.0f;
    return v;
}

f32 Snapped(f32 value, f32 step) {
    return step > 0.0f ? std::round(value / step) * step : value;
}

bool Hit(const CreateRay& ray, const Vector3f& point, const Vector3f& normal, Vector3f* hit) {
    return tools::RayPlane(ray.origin, ray.direction, point, normal, hit);
}

wem::Transform ParentBind(const wem::NodeTree& tree, u32 parent) {
    return parent < tree.size() ? tree.worldBind(parent) : wem::Transform::identity();
}

/// What each type starts as. An emitter that emits nothing, or a light whose
/// reach ends where it starts, is a node the user has to finish before the
/// preview shows it — the whole point of these numbers is that it does not.
void SeedPayload(CreateTool tool, wem::NodePayload& payload, wem::ProfileId profile) {
    switch (tool) {
    case CreateTool::Event: {
        auto& event = std::get<wem::EventPayload>(payload);
        // The id is the event track's global sequence, and zero is one.
        event.id = wem::kInvalidIndex;
        // The commonest of the seven; which sound is the Edit tab's to pick.
        // StarCraft II's is a sound too, by the game's event name.
        if (wem::IsStarCraft(profile))
            event.sc2Event = kSc2DefaultEvent;
        else
            event.category = wem::EventCategory::Sound;
        break;
    }
    case CreateTool::OmniLight:
    case CreateTool::SpotLight:
    case CreateTool::DirectionalLight: {
        // 3ds Max's new light: far attenuation 80 to 200, and a spot's hotspot
        // 43 degrees and falloff 45, whole cones as an `.m3` keeps them. A
        // StarCraft II one is the Art Tools' export of it, in the file's unit.
        auto& light = std::get<wem::LightPayload>(payload);
        light.kind = tool == CreateTool::SpotLight          ? wem::LightKind::Spot
                     : tool == CreateTool::DirectionalLight ? wem::LightKind::Directional
                                                            : wem::LightKind::Omni;
        const f32 unit = wem::IsStarCraft(profile) ? kArtToolsUnit : 1.0f;
        light.attenuationStart = 80.0f * unit;
        light.attenuationEnd = 200.0f * unit;
        if (tool == CreateTool::SpotLight) {
            light.hotSpot = 43.0f * kPi / 180.0f;
            light.falloff = 45.0f * kPi / 180.0f;
        }
        break;
    }
    case CreateTool::Camera: {
        auto& camera = std::get<wem::CameraPayload>(payload);
        camera.fov = kPi / 4.0f; // radians, as MDX stores it
        camera.nearClip = 8.0f;
        camera.farClip = 1000.0f;
        // In the file's unit, clipped as most of the game's own cameras are.
        if (wem::IsStarCraft(profile)) {
            camera.nearClip = 0.1f;
            camera.farClip = 20.0f;
            camera.sc2 = Sc2CameraRecord();
        }
        break;
    }
    case CreateTool::Box:
        std::get<wem::CollisionPayload>(payload).shape.kind = wem::CollisionShapeKind::Box;
        break;
    case CreateTool::HitTest: {
        // A fuzzy sphere a unit across, the shape most shipped hit tests are.
        // The record is what the export writes; the shape around it the view's.
        auto& shape = std::get<wem::CollisionPayload>(payload).shape;
        shape.kind = wem::CollisionShapeKind::Sphere;
        shape.hitTest = wem::Sc2HitTest::Fuzzy;
        shape.sphere.radius = 0.5f;
        wem::native::M3HitTest record;
        // `SSGS` v1, as every shipped one: the writer states the chunk's
        // version from its first record, and an unset one reads as v0.
        record.sourceVersion = 1;
        record.shapeType = wem::native::M3HitTestShapeType::Sphere;
        record.transform = Matrix44f::identity();
        record.sizeX = 0.5f;
        shape.sc2 = record;
        break;
    }
    case CreateTool::Projector: {
        // A box a unit across, cast a unit down and up, front below back as
        // on every shipped one. The rest is the shipped majority: on, fading
        // in over a second and out over one, laid where it lands (Static),
        // with 0x8, whose meaning is unknown.
        auto& record = std::get<wem::ProjectorPayload>(payload).record;
        // As shipped: `PROJ` v5, every AnimRef's last word -1.
        record.sourceVersion = 5;
        for (wem::native::M3AnimRef<f32>* ref :
             {&record.pitch, &record.yaw, &record.roll, &record.fieldOfView, &record.aspectRatio, &record.near,
              &record.far, &record.boxOffsetZBottom, &record.boxOffsetZTop, &record.boxOffsetXLeft,
              &record.boxOffsetXRight, &record.boxOffsetYFront, &record.boxOffsetYBack})
            ref->unused = -1;
        record.offset.unused = -1;
        record.active.unused = -1;
        record.projectionType = wem::native::M3ProjectionType::Orthographic;
        record.boxOffsetXLeft.initValue = -0.5f;
        record.boxOffsetXRight.initValue = 0.5f;
        record.boxOffsetYFront.initValue = -0.5f;
        record.boxOffsetYBack.initValue = 0.5f;
        record.boxOffsetZBottom.initValue = -1.0f;
        record.boxOffsetZTop.initValue = 1.0f;
        record.alphaInit = 0.0f;
        record.alphaMid = 1.0f;
        record.alphaEnd = 0.0f;
        record.active.initValue = 1;
        record.lifetimeAttack = 1.0f;
        record.lifetimeHold = std::numeric_limits<f32>::max();
        record.lifetimeDecay = 1.0f;
        record.attenuationDistance = 1.0f;
        record.flags = wem::native::M3ProjectorFlag::Static | wem::native::M3ProjectorFlag::UnknownFlag0x8;
        break;
    }
    case CreateTool::Sphere:
        std::get<wem::CollisionPayload>(payload).shape.kind = wem::CollisionShapeKind::Sphere;
        break;
    case CreateTool::Cylinder:
        std::get<wem::CollisionPayload>(payload).shape.kind = wem::CollisionShapeKind::Cylinder;
        break;
    case CreateTool::Particle: {
        auto& pe = std::get<wem::Wc3ParticleEmitter1Payload>(payload);
        pe.emissionRate = 10.0f;
        pe.speed = 50.0f;
        pe.latitude = 15.0f * kPi / 180.0f; // radians, unlike PRE2's
        pe.lifespan = 1.0f;
        pe.usesMdl = true; // a PREM's particles are models
        break;
    }
    case CreateTool::Particle2: {
        auto& pe = std::get<wem::Wc3ParticleEmitter2Payload>(payload);
        pe.speed = 50.0f;
        pe.variation = 0.1f;
        pe.latitude = 15.0f;
        pe.lifespan = 1.0f;
        pe.emissionRate = 20.0f;
        pe.filter = wem::Wc3ParticleFilter::Additive;
        pe.time = 0.5f;
        const Vector3f white{1, 1, 1};
        pe.start = {white, 255, 10.0f};
        pe.middle = {white, 255, 15.0f};
        pe.end = {white, 0, 20.0f};
        const wem::Wc3ParticleInterval firstCell{0, 0, 1};
        pe.headLife = firstCell;
        pe.headDecay = firstCell;
        pe.tailLife = firstCell;
        pe.tailDecay = firstCell;
        pe.unshaded = true;
        break;
    }
    case CreateTool::Ribbon: {
        auto& ribbon = std::get<wem::Wc3RibbonEmitterPayload>(payload);
        ribbon.lifespan = 0.5f;
        ribbon.emissionRate = 30;
        break;
    }
    case CreateTool::Sc2Particle: {
        auto& pe = std::get<wem::Sc2ParticleEmitterPayload>(payload);
        SeedSc2Shared(pe, 5.0f);
        Rest(pe.emissionRate, 25.0f);
        // Auto-calculated: an unkeyed emitter's peak is rate x lifetime.
        pe.maxParticles = 125;
        pe.rotationFlags = 0x2; // rotation relative
        Rest(pe.uvTiling, Vector2f{1, 1});
        break;
    }
    case CreateTool::Sc2Ribbon:
    case CreateTool::Sc2SplineRibbon: {
        auto& ribbon = std::get<wem::Sc2RibbonEmitterPayload>(payload);
        SeedSc2Shared(ribbon, 1.0f);
        // Elements a second, which over its one-second lifetime is the density.
        ribbon.divisions = tool == CreateTool::Sc2SplineRibbon ? 60.0f : 30.0f;
        ribbon.edges = 5;
        ribbon.innerRadius = 0.5f; // 50%
        Rest(ribbon.maxLength, 100.0f * kArtToolsUnit);
        Rest(ribbon.active, 1u);
        if (tool == CreateTool::Sc2SplineRibbon) {
            // The Art Tools' arch: both ends leave straight up at speed 100,
            // which they write as the two tangents, the factors at 1 (every
            // shipped SRIB). Its end point is named when committed.
            // Infinite, where the Art Tools start Time based: a timed spline
            // shows once for its lifetime and never again (RIBBON_RE R8), and
            // 99.5 % of shipped ones are Infinite. Active it never reads, and
            // every shipped one rests at 0.
            ribbon.cullMethod = wem::Sc2RibbonCull::Length;
            Rest(ribbon.active, 0u);
            wem::Sc2RibbonSplinePoint point;
            const f32 speed = 100.0f * kArtToolsUnit;
            point.emissionVector = {0.0f, 0.0f, speed};
            point.endTangent = {0.0f, 0.0f, speed};
            Rest(point.velocityBaseFactor, 1.0f);
            Rest(point.velocityEndFactor, 1.0f);
            const wem::Sc2SplineNorms norms = wem::Sc2SplineNormFactors(point);
            point.emissionVectorNormFactor = norms.emissionVector;
            point.velocityNormFactor = norms.velocity;
            ribbon.splinePoints.push_back(point);
        }
        break;
    }
    case CreateTool::ForceField: {
        // The exporter halves the height and length, and scales the strength.
        auto& field = std::get<wem::ForceFieldPayload>(payload);
        field.kind = wem::ForceKind::Radial;
        field.volume = wem::ForceVolume::Sphere;
        field.strength = 1000.0f * kArtToolsUnit;
        field.width = 10.0f * kArtToolsUnit;
        field.height = 0.5f * 10.0f * kArtToolsUnit;
        field.length = 0.5f * 10.0f * kArtToolsUnit;
        field.channels = 1;
        field.affectsParticles = true;
        field.affectsBodies = true;
        break;
    }
    case CreateTool::VertexWarp: {
        // Only the radius goes through the exporter's unit.
        auto& warp = std::get<wem::VertexWarpPayload>(payload);
        warp.radius = 1200.0f * kArtToolsUnit;
        warp.height = 10.0f;
        warp.strength = 1.0f;
        break;
    }
    // Every multiplier starts at 1, which is the effect as it was authored;
    // the effect itself is the Edit tab's to name.
    case CreateTool::Corn:
    case CreateTool::FaceFx:
    case CreateTool::Bone:
    case CreateTool::Helper:
    case CreateTool::Attachment:
    case CreateTool::Count:
        break;
    }
}

/// Stand @p draft's node at @p at, in model space.
void Stand(NodeDraft& draft, const wem::NodeTree& tree, const Vector3f& at) {
    draft.anchor = at;
    wem::Transform world;
    world.translation = at;
    draft.node.local = wem::FromMatrix(wem::ToMatrix(world) *
                                       Matrix44f::inverse(wem::ToMatrix(ParentBind(tree, draft.node.parent))));
}

/// The pointer's corner across from `draft.corner`, on the plane with normal
/// @p axis: the node moves to the middle between the two, and @p extent is the
/// snapped span along each axis in it.
bool SpanBase(NodeDraft& draft, const wem::NodeTree& tree, const CreateRay& ray, u32 axis, f32 snap,
              Vector3f* extent) {
    Vector3f hit;
    if (!Hit(ray, draft.corner, Axis(axis), &hit))
        return false;
    Vector3f d = hit - draft.corner;
    for (u32 a = 0; a < 3; ++a)
        d.data[a] = a == axis ? 0.0f : Snapped(d.data[a], snap);
    Stand(draft, tree, draft.corner + d * 0.5f);
    for (u32 a = 0; a < 3; ++a)
        extent->data[a] = std::abs(d.data[a]);
    return true;
}

wem::CollisionShapeDesc* ShapeOf(NodeDraft& draft) {
    auto* collision = std::get_if<wem::CollisionPayload>(&draft.node.payload);
    return collision ? &collision->shape : nullptr;
}

/// A hit test's record: what its steps size, and what the export writes.
const wem::native::M3HitTest* HitRecordOf(const NodeDraft& draft) {
    const auto* collision = std::get_if<wem::CollisionPayload>(&draft.node.payload);
    return draft.tool == CreateTool::HitTest && collision && collision->shape.sc2 ? &*collision->shape.sc2 : nullptr;
}
wem::native::M3HitTest* HitRecordOf(NodeDraft& draft) {
    return const_cast<wem::native::M3HitTest*>(HitRecordOf(std::as_const(draft)));
}

bool Tube(wem::native::M3HitTestShapeType type) {
    return type == wem::native::M3HitTestShapeType::Capsule || type == wem::native::M3HitTestShapeType::Cylinder;
}

/// The shape around a hit test's record, filled as the import fills it.
void MirrorHitTest(wem::CollisionShapeDesc& shape) {
    const wem::native::M3HitTest& r = *shape.sc2;
    switch (r.shapeType) {
    case wem::native::M3HitTestShapeType::Box:
        shape.kind = wem::CollisionShapeKind::Box;
        break;
    case wem::native::M3HitTestShapeType::Capsule:
        shape.kind = wem::CollisionShapeKind::Capsule;
        break;
    case wem::native::M3HitTestShapeType::Cylinder:
        shape.kind = wem::CollisionShapeKind::Cylinder;
        break;
    default:
        shape.kind = wem::CollisionShapeKind::Sphere;
        break;
    }
    shape.sphere.radius = r.sizeX;
    shape.height = r.sizeY;
    shape.box.minimum = Vector3f{-r.sizeY, -r.sizeX, -r.sizeZ};
    shape.box.maximum = Vector3f{r.sizeY, r.sizeX, r.sizeZ};
}

/// Write a centred shape's whole @p size along model axis @p axis where its
/// record keeps it: a system's outer size; a hit test box's half sizes, WEM's
/// ground axes the record's two swapped, and a tube's length up Z; a
/// projector's box edges, the record's X along WEM's Y and its Y along WEM's
/// X (`ProjectorSpace`).
void SizeCentred(NodeDraft& draft, u32 axis, f32 size) {
    const f32 half = 0.5f * size;
    if (auto* par = std::get_if<wem::Sc2ParticleEmitterPayload>(&draft.node.payload)) {
        par->shapeOuter.initValue.data[axis] = size;
    } else if (wem::native::M3HitTest* hit = HitRecordOf(draft)) {
        if (!Tube(hit->shapeType))
            (axis == 0 ? hit->sizeY : axis == 1 ? hit->sizeX : hit->sizeZ) = half;
        else if (axis == kCylinderAxis)
            hit->sizeY = size;
        MirrorHitTest(std::get<wem::CollisionPayload>(draft.node.payload).shape);
    } else if (auto* projector = std::get_if<wem::ProjectorPayload>(&draft.node.payload)) {
        wem::native::M3Projector& r = projector->record;
        (axis == 0 ? r.boxOffsetYFront : axis == 1 ? r.boxOffsetXLeft : r.boxOffsetZBottom).initValue = -half;
        (axis == 0 ? r.boxOffsetYBack : axis == 1 ? r.boxOffsetXRight : r.boxOffsetZTop).initValue = half;
    }
}

/// Whether a radius is measured where the shape is seen, as a sphere's is,
/// rather than in its base on Z, as a disc's, a cylinder's or a capsule's.
bool Round(const NodeDraft& draft) {
    if (const auto* par = std::get_if<wem::Sc2ParticleEmitterPayload>(&draft.node.payload))
        return par->emitterShape == wem::Sc2EmitterShape::Sphere;
    if (const wem::native::M3HitTest* hit = HitRecordOf(draft))
        return !Tube(hit->shapeType);
    if (std::holds_alternative<wem::ForceFieldPayload>(draft.node.payload))
        return true;
    const auto* collision = std::get_if<wem::CollisionPayload>(&draft.node.payload);
    return collision && collision->shape.kind == wem::CollisionShapeKind::Sphere;
}

/// Write the radius a step measured where @p draft's type keeps it.
bool SetRadius(NodeDraft& draft, f32 radius) {
    if (auto* par = std::get_if<wem::Sc2ParticleEmitterPayload>(&draft.node.payload)) {
        par->outerRadius.initValue = radius;
    } else if (wem::native::M3HitTest* hit = HitRecordOf(draft)) {
        hit->sizeX = radius;
        MirrorHitTest(std::get<wem::CollisionPayload>(draft.node.payload).shape);
    } else if (auto* field = std::get_if<wem::ForceFieldPayload>(&draft.node.payload)) {
        field->width = radius;
    } else if (wem::CollisionShapeDesc* shape = ShapeOf(draft)) {
        shape->sphere.radius = radius;
    } else {
        return false;
    }
    return true;
}

/// Whether @p draft is a box: a base, then a height.
bool BoxShaped(const NodeDraft& draft) {
    const std::span<const CreateStep> steps = StepsOf(draft);
    return steps.size() > 1 && steps[1] == CreateStep::Base;
}

/// The line a height grows along: a box's off its base, the way its plane
/// faces; a cylinder's or a capsule's up Z.
Vector3f RiseLine(const NodeDraft& draft) {
    return BoxShaped(draft) ? Axis(draft.plane.axis) * draft.plane.toward : Axis(kCylinderAxis);
}

/// Whether a height is read on the upright plane through its own line, which
/// keeps the corner under the pointer as it rises. A line seen end on has no
/// such plane, and is read up the screen instead, as 3ds Max reads one.
bool Upright(const Vector3f& line, const CreateRay& ray) {
    return std::abs(ray.forward.dot(line)) < kEndOn;
}

/// The plane a height is measured on: upright through its line and turned to
/// the camera, or the one facing the camera.
Vector3f RisePlane(const Vector3f& line, const CreateRay& ray, bool upright) {
    if (!upright)
        return ray.forward;
    const Vector3f across = ray.forward - line * ray.forward.dot(line);
    return across.length_squared() > 1e-12f ? across.normalized() : ray.forward;
}

} // namespace

CreateCategory CategoryOf(CreateTool tool) {
    return Row(tool).category;
}

wem::NodeKind KindOf(CreateTool tool) {
    return Row(tool).kind;
}

bool ToolOffered(wem::ProfileId profile, CreateTool tool) {
    if (tool == CreateTool::HitTest)
        return wem::IsStarCraft(profile);
    if (tool == CreateTool::SpotLight || tool == CreateTool::DirectionalLight)
        return wem::IsStarCraft(profile) && CreatableNodeKind(profile, KindOf(tool));
    return CreatableNodeKind(profile, KindOf(tool));
}

std::span<const CreateStep> StepsOf(CreateTool tool, wem::Sc2EmitterShape shape) {
    switch (tool) {
    case CreateTool::Box:
        return kBoxSteps;
    case CreateTool::Sphere:
        return kSphereSteps;
    case CreateTool::Cylinder:
        return kCylinderSteps;
    case CreateTool::Particle2:
        return kPlaneSteps;
    case CreateTool::Ribbon:
    case CreateTool::Sc2Ribbon:
        return kSpanSteps;
    case CreateTool::Sc2SplineRibbon:
        return kEndSteps;
    case CreateTool::Projector:
        return kBoxSteps;
    case CreateTool::HitTest: // a sphere until its shape is picked
    case CreateTool::ForceField:
        return kSphereSteps;
    case CreateTool::Sc2Particle:
        switch (shape) {
        case wem::Sc2EmitterShape::Sphere:
        case wem::Sc2EmitterShape::Disc:
            return kSphereSteps;
        case wem::Sc2EmitterShape::Cylinder:
            return kCylinderSteps;
        case wem::Sc2EmitterShape::Box:
            return kBoxSteps;
        case wem::Sc2EmitterShape::Plane:
            return kPlaneSteps;
        default:
            return kPlaceOnly;
        }
    default:
        return kPlaceOnly;
    }
}

std::span<const CreateStep> StepsOf(const NodeDraft& draft) {
    if (const wem::native::M3HitTest* hit = HitRecordOf(draft)) {
        if (hit->shapeType == wem::native::M3HitTestShapeType::Box)
            return kBoxSteps;
        return Tube(hit->shapeType) ? std::span<const CreateStep>(kCylinderSteps) : kSphereSteps;
    }
    const auto* par = std::get_if<wem::Sc2ParticleEmitterPayload>(&draft.node.payload);
    return StepsOf(draft.tool, par ? par->emitterShape : wem::Sc2EmitterShape::Point);
}

void SeedSc2Shape(NodeDraft& draft, wem::Sc2EmitterShape shape) {
    if (auto* par = std::get_if<wem::Sc2ParticleEmitterPayload>(&draft.node.payload))
        par->emitterShape = shape;
}

void SeedHitTestShape(NodeDraft& draft, wem::native::M3HitTestShapeType shape) {
    wem::native::M3HitTest* hit = HitRecordOf(draft);
    if (!hit)
        return;
    // A unit across, as the sphere starts, and a tube a unit long.
    hit->shapeType = shape;
    hit->sizeX = 0.5f;
    hit->sizeY = shape == wem::native::M3HitTestShapeType::Box ? 0.5f : Tube(shape) ? 1.0f : 0.0f;
    hit->sizeZ = shape == wem::native::M3HitTestShapeType::Box ? 0.5f : 0.0f;
    MirrorHitTest(std::get<wem::CollisionPayload>(draft.node.payload).shape);
}

bool CentredOnNode(const NodeDraft& draft) {
    return std::holds_alternative<wem::Sc2ParticleEmitterPayload>(draft.node.payload) || HitRecordOf(draft) ||
           std::holds_alternative<wem::ProjectorPayload>(draft.node.payload);
}

std::vector<std::vector<Vector3f>> SplineDraftLines(const NodeDraft& draft) {
    const auto* ribbon = std::get_if<wem::Sc2RibbonEmitterPayload>(&draft.node.payload);
    if (!ribbon || ribbon->splinePoints.empty())
        return {};
    // Both stand square to the model, the node where it was placed and its
    // end point where it will be made (`CommitCreated`).
    Basis start;
    start.origin = draft.anchor;
    Basis end;
    end.origin = draft.end;
    const f32 marker = std::max((draft.end - draft.anchor).length(), 1e-3f) * 0.08f;
    return Sc2SplineRibbonBody(*ribbon, start, &end, 1.0f, marker).lines;
}

std::string DefaultNodeName(CreateTool tool, const wem::NodeTree& tree, wem::ProfileId profile) {
    if (tool == CreateTool::Attachment)
        for (const char* point : AttachmentPointNames(profile))
            if (!NodeNameTaken(tree, point))
                return point;
    if (tool == CreateTool::FaceFx && !NodeNameTaken(tree, Row(tool).stem))
        return Row(tool).stem;
    if (tool == CreateTool::Event && wem::IsStarCraft(profile))
        return Sc2EventNodeName(tree, kSc2DefaultEvent);
    return UniqueNodeName(tree, Row(tool).stem);
}

const char* CreateToolNameKey(CreateTool tool) {
    return Row(tool).nameKey;
}

CreatePlane FacingPlane(const Vector3f& origin, const Vector3f& viewDirection) {
    const f32 x = std::abs(viewDirection.x);
    const f32 y = std::abs(viewDirection.y);
    const f32 z = std::abs(viewDirection.z);
    CreatePlane plane;
    plane.origin = origin;
    plane.axis = z >= kGroundPitch ? 2u : (x >= y ? 0u : 1u);
    // An upright plane faces the eye, so a box drawn on it grows toward the
    // viewer, as on 3ds Max's Front grid.
    plane.toward = plane.axis != 2 && viewDirection.data[plane.axis] > 0.0f ? -1.0f : 1.0f;
    return plane;
}

u32 CreateParent(CreateTool tool, const wem::NodeTree& tree, u32 wanted) {
    return (RootOnly(tool) || wanted >= tree.size()) ? wem::kInvalidNode : wanted;
}

NodeDraft BeginDraft(CreateTool tool, const wem::NodeTree& tree, u32 parent, std::string name,
                     wem::ProfileId profile) {
    NodeDraft draft;
    draft.tool = tool;
    wem::Node& node = draft.node;
    node.kind = KindOf(tool);
    node.parent = CreateParent(tool, tree, parent);
    node.name = name.empty() ? DefaultNodeName(tool, tree, profile) : std::move(name);
    node.resetPayloadForKind();
    SeedPayload(tool, node.payload, profile);
    draft.plane.origin = ParentBind(tree, node.parent).translation;
    return draft;
}

bool AimDraft(NodeDraft& draft, const wem::NodeTree& tree, const CreateRay& ray, f32 snap) {
    const std::span<const CreateStep> steps = StepsOf(draft);
    if (draft.step >= steps.size())
        return false;
    wem::CollisionShapeDesc* shape = ShapeOf(draft);
    // A StarCraft II shape is centred in its own frame, as Shape draws it.
    const bool centred = CentredOnNode(draft);
    auto* par = std::get_if<wem::Sc2ParticleEmitterPayload>(&draft.node.payload);
    const u32 n = draft.plane.axis;
    Vector3f hit;

    switch (steps[draft.step]) {
    case CreateStep::Place: {
        // Until the click, the plane follows the view — and the parent, which
        // is what puts a node made from the front at its parent's depth.
        const wem::Transform parent = ParentBind(tree, draft.node.parent);
        draft.plane = FacingPlane(parent.translation, ray.forward);
        if (!Hit(ray, draft.plane.origin, Axis(draft.plane.axis), &hit))
            return false;
        Vector3f offset = hit - draft.plane.origin;
        for (u32 a = 0; a < 3; ++a)
            offset.data[a] = a == draft.plane.axis ? 0.0f : Snapped(offset.data[a], snap);
        Stand(draft, tree, draft.plane.origin + offset);
        draft.corner = draft.anchor;
        // A sphere's centre is a model-space point, not an offset (§5.2); a
        // hit test's is its node.
        if (shape && !centred && shape->kind == wem::CollisionShapeKind::Sphere)
            shape->sphere.center = draft.anchor;
        return true;
    }
    case CreateStep::Base: {
        // From the corner that was placed to the one under the pointer, as a
        // rectangle is drawn on the plane facing the view: the node stands in
        // the middle of the two. A centred box is flat there until its height.
        Vector3f extent;
        if ((!shape && !centred) || !SpanBase(draft, tree, ray, n, snap, &extent))
            return false;
        if (centred) {
            for (u32 a = 0; a < 3; ++a)
                SizeCentred(draft, a, extent.data[a]);
            return true;
        }
        for (u32 a = 0; a < 3; ++a) {
            shape->box.minimum.data[a] = -0.5f * extent.data[a];
            shape->box.maximum.data[a] = 0.5f * extent.data[a];
        }
        return true;
    }
    case CreateStep::Plane: {
        // The emitter's own plane, whatever the view's: a Warcraft III node
        // has no rest rotation to turn it by (§9.3).
        auto* pe = std::get_if<wem::Wc3ParticleEmitter2Payload>(&draft.node.payload);
        Vector3f extent;
        if ((!pe && !par) || !SpanBase(draft, tree, ray, 2, snap, &extent))
            return false;
        if (par) {
            par->shapeOuter.initValue.x = extent.x;
            par->shapeOuter.initValue.y = extent.y;
            return true;
        }
        pe->length = extent.x;
        pe->width = extent.y;
        return true;
    }
    case CreateStep::Radius: {
        // A sphere is sized where it is seen; a disc, a cylinder or a capsule
        // in its own base -- which a view from the side sees edge on, so there
        // it is sized across the view, by how far the pointer is from its axis.
        const bool round = Round(draft);
        const bool inBase = !round && n == kCylinderAxis;
        if (!Hit(ray, draft.anchor, inBase ? Axis(kCylinderAxis) : ray.forward, &hit))
            return false;
        Vector3f reach = hit - draft.anchor;
        if (!round)
            reach.data[kCylinderAxis] = 0.0f;
        const f32 radius = Snapped(reach.length(), snap);
        if (!SetRadius(draft, radius))
            return false;
        draft.radius = radius;
        if (reach.length_squared() > 1e-12f)
            draft.reach = reach.normalized();
        return true;
    }
    case CreateStep::Height: {
        // Along the shape's line, on the upright plane through where the
        // pointer took hold: the corner under the pointer rises with it, at any
        // pitch, as Mesh Create's does. A camera turned past the end-on view
        // mid-step takes hold again on the other plane, keeping the height.
        if (!shape && !centred)
            return false;
        const Vector3f line = RiseLine(draft);
        const bool upright = Upright(line, ray);
        if (upright != draft.upright) {
            draft.upright = upright;
            if (Hit(ray, draft.grab, RisePlane(line, ray, upright), &hit))
                draft.grab = hit;
            draft.held = draft.rise;
        }
        if (!Hit(ray, draft.grab, RisePlane(line, ray, upright), &hit))
            return false;
        const f32 h = Snapped(draft.held + (hit - draft.grab).dot(upright ? line : ray.up), snap);
        draft.rise = h;
        // A centred shape stands h either side of its node, 2h tall: along
        // its base's normal for a box, up Z for a tube.
        if (centred) {
            SizeCentred(draft, BoxShaped(draft) ? n : kCylinderAxis, 2.0f * std::abs(h));
            return true;
        }
        if (shape->kind == wem::CollisionShapeKind::Cylinder) {
            shape->box.minimum = Vector3f{0, 0, 0};
            shape->box.maximum = Axis(kCylinderAxis) * h;
        } else {
            const f32 along = h * draft.plane.toward;
            shape->box.minimum.data[n] = std::min(along, 0.0f);
            shape->box.maximum.data[n] = std::max(along, 0.0f);
        }
        return true;
    }
    case CreateStep::End: {
        // On the plane the ribbon was placed on, as a second placement.
        if (!Hit(ray, draft.plane.origin, Axis(n), &hit))
            return false;
        Vector3f offset = hit - draft.plane.origin;
        for (u32 a = 0; a < 3; ++a)
            offset.data[a] = a == n ? 0.0f : Snapped(offset.data[a], snap);
        draft.end = draft.plane.origin + offset;
        return true;
    }
    case CreateStep::Span: {
        // Out from the node, on the plane facing the view, the same either side.
        if (!Hit(ray, draft.anchor, ray.forward, &hit))
            return false;
        const f32 reach = Snapped((hit - draft.anchor).length(), snap);
        if (auto* ribbon = std::get_if<wem::Wc3RibbonEmitterPayload>(&draft.node.payload)) {
            ribbon->heightAbove = reach;
            ribbon->heightBelow = reach;
            return true;
        }
        // A StarCraft II ribbon is drawn a quarter of its size either side, and
        // one made here keeps that width over its life, as the Art Tools' does.
        if (auto* ribbon = std::get_if<wem::Sc2RibbonEmitterPayload>(&draft.node.payload)) {
            const f32 size = Sc2RibbonSizeOf(reach);
            Rest(ribbon->sizeAnimation, Vector3f{size, size, size});
            return true;
        }
        return false;
    }
    }
    return false;
}

bool StepSized(const NodeDraft& draft) {
    const std::span<const CreateStep> steps = StepsOf(draft);
    if (draft.step >= steps.size())
        return false;
    switch (steps[draft.step]) {
    case CreateStep::Base:
    case CreateStep::Plane: {
        // Corner to corner in the plane it is drawn on, the node between them.
        const u32 n = steps[draft.step] == CreateStep::Plane ? 2u : draft.plane.axis;
        const Vector3f half = draft.anchor - draft.corner;
        for (u32 a = 0; a < 3; ++a)
            if (a != n && !(std::abs(half.data[a]) > 0.0f))
                return false;
        return true;
    }
    case CreateStep::Radius:
        return draft.radius > 0.0f;
    case CreateStep::Span: {
        if (const auto* ribbon = std::get_if<wem::Wc3RibbonEmitterPayload>(&draft.node.payload))
            return ribbon->heightAbove > 0.0f;
        const auto* ribbon = std::get_if<wem::Sc2RibbonEmitterPayload>(&draft.node.payload);
        return ribbon && ribbon->sizeAnimation.initValue.x > 0.0f;
    }
    case CreateStep::End:
        return (draft.end - draft.anchor).length_squared() > 0.0f;
    case CreateStep::Height:
        // The game builds no projector from an edge at zero (`sub_1025DDE60`),
        // and a flat hit test is nothing to hit.
        return draft.rise != 0.0f ||
               !(HitRecordOf(draft) || std::holds_alternative<wem::ProjectorPayload>(draft.node.payload));
    case CreateStep::Place:
        return true;
    }
    return false;
}

bool AdvanceDraft(NodeDraft& draft, const CreateRay& ray) {
    const std::span<const CreateStep> steps = StepsOf(draft);
    if (++draft.step >= steps.size())
        return true;
    wem::CollisionShapeDesc* shape = ShapeOf(draft);
    switch (steps[draft.step]) {
    case CreateStep::Height: {
        // Hold on where the pointer meets the base -- a box's far corner, a
        // cylinder's rim -- so that is the point that rises under it, and the
        // first pixel of movement is the first unit of height. A cylinder
        // sized across a level view had its base edge on: the node stands in.
        const Vector3f line = RiseLine(draft);
        Vector3f from = draft.anchor;
        Vector3f hit;
        const bool flat = steps[draft.step - 1] == CreateStep::Base || draft.plane.axis == kCylinderAxis;
        if (flat && Hit(ray, draft.anchor, line, &hit))
            from = hit;
        draft.upright = Upright(line, ray);
        if (!Hit(ray, from, RisePlane(line, ray, draft.upright), &draft.grab))
            draft.grab = from;
        draft.rise = 0.0f;
        draft.held = 0.0f;
        break;
    }
    case CreateStep::Radius:
        if (shape && !HitRecordOf(draft) && shape->kind == wem::CollisionShapeKind::Cylinder) {
            shape->box.minimum = Vector3f{0, 0, 0};
            shape->box.maximum = Axis(kCylinderAxis) * kDiscHeight;
        }
        break;
    default:
        break;
    }
    return false;
}

wem::Node CameraAt(const wem::NodeTree& tree, std::string name, const Vector3f& eye, const Vector3f& target,
                   f32 fov, f32 nearClip, f32 farClip, wem::ProfileId profile, f32 aspect) {
    const bool aims = profile == wem::ProfileId::Count || CameraConventionOf(profile).aimsAtTarget;
    wem::Node node = BeginDraft(CreateTool::Camera, tree, wem::kInvalidNode, std::move(name),
                                profile == wem::ProfileId::Count ? wem::ProfileId::Generic : profile)
                         .node;
    if (aims) {
        node.local.translation = eye; // a root, so its local is where it stands
        std::get<wem::CameraPayload>(node.payload).target = target;
    } else {
        node = Aimed(std::move(node), CameraAim{eye, target}, profile);
        // The view's diagonal angle, which it scales and not its tangent, as
        // the vertical one the record keeps.
        if (fov > 0.0f)
            fov /= std::sqrt(std::max(aspect, 0.01f) * std::max(aspect, 0.01f) + 1.0f);
    }
    auto& camera = std::get<wem::CameraPayload>(node.payload);
    if (fov > 0.0f)
        camera.fov = fov;
    if (nearClip > 0.0f)
        camera.nearClip = nearClip;
    if (farClip > 0.0f)
        camera.farClip = farClip;
    return node;
}

wem::Node NewPortraitCamera(const wem::Model& model, wem::CoordSpace space, wem::ProfileId profile) {
    const bool starcraft = wem::IsStarCraft(profile);
    std::string name;
    if (starcraft && !NodeNameTaken(model.nodes, PortraitCameraName(profile)))
        name = PortraitCameraName(profile);
    wem::Node node = BeginDraft(CreateTool::Camera, model.nodes, wem::kInvalidNode, std::move(name), profile).node;
    auto* payload = std::get_if<wem::CameraPayload>(&node.payload);
    if (!payload)
        return node;
    const PortraitShot shot =
        DefaultPortraitShot(model, space, payload->fov,
                            starcraft ? FrameVerticalFov(profile, *payload, payload->fov) : 0.0f,
                            starcraft ? kArtToolsUnit : 1.0f);
    node = Aimed(std::move(node), shot.aim, profile);
    payload = std::get_if<wem::CameraPayload>(&node.payload);
    payload->nearClip = shot.nearClip;
    payload->farClip = shot.farClip;
    return node;
}

wem::native::M3Camera Sc2CameraRecord() {
    wem::native::M3Camera record;
    record.sourceVersion = 5;
    record.useVerticalFOV = 1;
    for (wem::native::M3AnimRef<f32>* ref :
         {&record.fieldOfView, &record.farClip, &record.nearClip, &record.shadowClipDistance, &record.focusDistance,
          &record.farFocusRange, &record.nearFocusRange, &record.nearFalloffStart, &record.nearFalloffEnd,
          &record.dofAmount, &record.bokehFStop, &record.bokehMaxCoCDiameter})
        ref->unused = -1;
    record.shadowClipDistance.initValue = 20.0f;
    record.focusDistance.initValue = 0.05f;
    record.farFocusRange.initValue = 0.01f;
    record.nearFocusRange.initValue = 0.02f;
    record.bokehFStop.initValue = 1.0f;
    record.bokehMaxCoCDiameter.initValue = 27.0f;
    return record;
}

wem::Node CameraFromView(const wem::NodeTree& tree, const ViewCamera& view,
                         const Matrix44f& renderToDoc) {
    const Vector3f eye = whiteout::transform_point(view.eye, renderToDoc);
    const Vector3f target = whiteout::transform_point(view.target, renderToDoc);
    // A clip plane is a distance along the view, so it scales as the view does
    // between the two spaces.
    const f32 along = (view.target - view.eye).length();
    const f32 scale = along > 1e-6f ? (target - eye).length() / along : 1.0f;
    return CameraAt(tree, {}, eye, target, view.fov, view.nearClip * scale, view.farClip * scale);
}

} // namespace whiteout::flakes::edit

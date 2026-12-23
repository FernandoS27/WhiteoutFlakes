#include "edit/edit_defaults.h"

#include "edit/node_emphasis.h"
#include "ini_file.h"
#include "renderer/core/weight_slots.h"
#include "settings_ini.h"

#include <whiteout/models/wem/profile.h>

#include <algorithm>
#include <string>
#include <string_view>
#include <type_traits>

namespace whiteout::flakes::edit {

namespace {

/// The session's options by reference, in `EditDefaults`' shape, so one list
/// of fields walks both.
template <class Gizmo, class Nodes, class Timeline, class SkinView, class Brush, class Amounts, class Uv, class Normals,
          class KeyReduce, class CurveFit, class BoneReduce, class Physics, class Effects, class Soft, class Snap>
struct Refs {
    Gizmo& gizmo;
    Nodes& nodes;
    Timeline& timeline;
    SkinView& skinView;
    Brush& brush;
    Amounts& skinAmounts;
    Uv& uv;
    Normals& normals;
    KeyReduce& keyReduce;
    CurveFit& curveFit;
    BoneReduce& boneReduce;
    Physics& physics;
    Effects& effects;
    Soft& soft;
    Snap& snap;
};

/// The Normals workspace's options, which live in a session slot: made on
/// first use, which reading them for the defaults may be.
template <class S>
auto& NormalsOf(S& session) {
    NormalsViewOptions& held = const_cast<EditSession&>(session).template State<NormalsViewOptions>();
    return static_cast<std::conditional_t<std::is_const_v<S>, const NormalsViewOptions&, NormalsViewOptions&>>(held);
}

template <class S>
auto& CurveFitOf(S& session) {
    CurveFitSettings& held = const_cast<EditSession&>(session).template State<CurveFitSettings>();
    return static_cast<std::conditional_t<std::is_const_v<S>, const CurveFitSettings&, CurveFitSettings&>>(held);
}

template <class S>
auto& BoneReduceOf(S& session) {
    BoneReduceSettings& held = const_cast<EditSession&>(session).template State<BoneReduceSettings>();
    return static_cast<std::conditional_t<std::is_const_v<S>, const BoneReduceSettings&, BoneReduceSettings&>>(held);
}

template <class S>
auto& SoftOf(S& session) {
    SoftSelection& held = const_cast<EditSession&>(session).template State<SoftSelection>();
    return static_cast<std::conditional_t<std::is_const_v<S>, const SoftSelection&, SoftSelection&>>(held);
}

template <class S>
auto& SnapOf(S& session) {
    ElementSnap& held = const_cast<EditSession&>(session).template State<ElementSnap>();
    return static_cast<std::conditional_t<std::is_const_v<S>, const ElementSnap&, ElementSnap&>>(held);
}

template <class S>
auto RefsOf(S& session) {
    auto& brush = session.SkinTools().brush;
    auto& amounts = session.SkinTools().amounts;
    return Refs<std::remove_reference_t<decltype(session.Gizmo())>,
                std::remove_reference_t<decltype(session.View())>,
                std::remove_reference_t<decltype(session.Timeline())>,
                std::remove_reference_t<decltype(session.SkinView())>,
                std::remove_reference_t<decltype(brush)>,
                std::remove_reference_t<decltype(amounts)>,
                std::remove_reference_t<decltype(session.UvView())>,
                std::remove_reference_t<decltype(NormalsOf(session))>,
                std::remove_reference_t<decltype(session.KeyReduce())>,
                std::remove_reference_t<decltype(CurveFitOf(session))>,
                std::remove_reference_t<decltype(BoneReduceOf(session))>,
                std::remove_reference_t<decltype(session.PhysicsView())>,
                std::remove_reference_t<decltype(session.EffectView())>,
                std::remove_reference_t<decltype(SoftOf(session))>,
                std::remove_reference_t<decltype(SnapOf(session))>>{
        session.Gizmo(), session.View(),   session.Timeline(),  session.SkinView(),
        brush,           amounts,          session.UvView(),    NormalsOf(session), session.KeyReduce(),
        CurveFitOf(session), BoneReduceOf(session), session.PhysicsView(), session.EffectView(),
        SoftOf(session), SnapOf(session)};
}

/// Every saved field, once: its key, and the same field of @p a and @p b. An
/// enum's or a count's bound comes too, so a hand-edited ini cannot put a value
/// past the end of one; 0 is none.
template <class A, class B, class F>
void Visit(A& a, B& b, F&& f) {
    f("TransformSpace", a.gizmo.space, b.gizmo.space, 4u);
    f("SnapMove", a.gizmo.snapTranslate, b.gizmo.snapTranslate, 0u);
    f("MoveStep", a.gizmo.translateStep, b.gizmo.translateStep, 0u);
    f("SnapRotate", a.gizmo.snapRotate, b.gizmo.snapRotate, 0u);
    f("RotateStep", a.gizmo.rotateStepDeg, b.gizmo.rotateStepDeg, 0u);
    f("SnapScale", a.gizmo.snapScale, b.gizmo.snapScale, 0u);
    f("ScaleStep", a.gizmo.scaleStepPct, b.gizmo.scaleStepPct, 0u);
    f("ChainLength", a.gizmo.chainLength, b.gizmo.chainLength, 9u);

    f("ShowBones", a.nodes.showBones, b.nodes.showBones, 0u);
    f("ShowHelpers", a.nodes.showHelpers, b.nodes.showHelpers, 0u);
    f("ShowAttachments", a.nodes.showAttachments, b.nodes.showAttachments, 0u);
    f("ShowLights", a.nodes.showLights, b.nodes.showLights, 0u);
    f("ShowCameras", a.nodes.showCameras, b.nodes.showCameras, 0u);
    f("ShowEmitters", a.nodes.showEmitters, b.nodes.showEmitters, 0u);
    f("ShowEvents", a.nodes.showEvents, b.nodes.showEvents, 0u);
    f("ShowCollision", a.nodes.showCollision, b.nodes.showCollision, 0u);
    f("ShowLabels", a.nodes.showLabels, b.nodes.showLabels, 0u);
    f("ShowBindPose", a.nodes.showBind, b.nodes.showBind, 0u);
    // Renamed when the default turned on: every saved ini held the old "0".
    f("BonesAsSolids", a.nodes.solidBones, b.nodes.solidBones, 0u);
    f("WorkshopBones", a.nodes.workshopBones, b.nodes.workshopBones, 0u);
    f("SkeletonDepth", a.nodes.depth, b.nodes.depth, 3u);
    f("HierarchyRadius", a.nodes.hierarchyRadius, b.nodes.hierarchyRadius, kMaxHierarchyRadius + 1u);
    f("NodeDetail", a.nodes.detail, b.nodes.detail, 2u);
    f("DimUnrelated", a.nodes.dimUnrelated, b.nodes.dimUnrelated, 0u);
    f("MotionTrail", a.nodes.motionTrail, b.nodes.motionTrail, 0u);
    f("GhostPoses", a.nodes.ghostPoses, b.nodes.ghostPoses, kMaxGhostPoses + 1u);
    f("GhostEvery", a.nodes.ghostEvery, b.nodes.ghostEvery, kMaxGhostEvery + 1u);
    f("GhostStyle", a.nodes.ghostStyle, b.nodes.ghostStyle, 3u);
    f("ChannelPips", a.nodes.channelPips, b.nodes.channelPips, 0u);
    f("KeyedRing", a.nodes.keyedRing, b.nodes.keyedRing, 0u);

    f("TimeScale", a.timeline.scale, b.timeline.scale, 4u);
    f("TimelineSnap", a.timeline.snap, b.timeline.snap, 0u);
    f("TimelineSnapStep", a.timeline.snapStep, b.timeline.snapStep, 0u);
    f("TimelineRows", a.timeline.rows, b.timeline.rows, kMaxDopeRows + 1u);

    f("WeightView", a.skinView.view, b.skinView.view, static_cast<u32>(renderer::core::WeightViewMode::Count_));
    f("WeightContours", a.skinView.contours, b.skinView.contours, 0u);
    f("WeightOpacity", a.skinView.opacity, b.skinView.opacity, 0u);
    f("WeightPoints", a.skinView.points, b.skinView.points, 3u);
    // Renamed when the default turned off: every saved ini held the old "1".
    f("SkinSelectVisibleOnly", a.skinView.visibleOnly, b.skinView.visibleOnly, 0u);
    f("SkinBones", a.skinView.bones, b.skinView.bones, 0u);
    f("SkinDepth", a.skinView.depth, b.skinView.depth, 3u);
    f("BrushRadius", a.brush.radiusPixels, b.brush.radiusPixels, 0u);
    f("BrushStrength", a.brush.strength, b.brush.strength, 0u);
    f("BrushTarget", a.brush.target, b.brush.target, 0u);
    f("BrushFalloff", a.brush.falloff, b.brush.falloff, 3u);
    f("BrushFootprint", a.brush.footprint, b.brush.footprint, 2u);
    f("BrushFrontFaces", a.brush.frontFacesOnly, b.brush.frontFacesOnly, 0u);
    f("BrushSymmetry", a.brush.symmetry, b.brush.symmetry, 0u);
    f("BrushLimit", a.brush.limit, b.brush.limit, 0u);
    f("SkinSmooth", a.skinAmounts.smooth, b.skinAmounts.smooth, 0u);
    f("SkinSmoothPasses", a.skinAmounts.smoothPasses, b.skinAmounts.smoothPasses, kMaxSmoothPasses + 1u);
    f("SkinSoften", a.skinAmounts.soften, b.skinAmounts.soften, 0u);
    f("SkinPrune", a.skinAmounts.prune, b.skinAmounts.prune, 0u);
    f("SkinLimit", a.skinAmounts.limit, b.skinAmounts.limit, 5u);
    f("SkinScale", a.skinAmounts.scale, b.skinAmounts.scale, 0u);

    f("UvBackdrop", a.uv.backdrop, b.uv.backdrop, 3u);
    f("UvLive", a.uv.live, b.uv.live, 0u);
    f("UvMirror", a.uv.mirror, b.uv.mirror, 0u);
    f("UvSnap", a.uv.snap, b.uv.snap, 0u);
    f("UvStretch", a.uv.stretch, b.uv.stretch, 0u);
    f("UvStretchOver", a.uv.stretchThreshold, b.uv.stretchThreshold, 0u);
    f("UvOverlaps", a.uv.overlaps, b.uv.overlaps, 0u);
    f("UvRelaxPasses", a.uv.relaxPasses, b.uv.relaxPasses, 0u);
    f("UvPadding", a.uv.padding, b.uv.padding, 0u);
    f("UvRotate", a.uv.rotate, b.uv.rotate, 0u);
    f("UvPackResolution", a.uv.packResolution, b.uv.packResolution, 0u);
    f("UvPackScope", a.uv.packScope, b.uv.packScope, 3u);
    f("UvLeavePinned", a.uv.leavePinned, b.uv.leavePinned, 0u);
    f("UvSeamAngle", a.uv.seamAngle, b.uv.seamAngle, 0u);
    f("UvDetail", a.uv.detail, b.uv.detail, 0u);
    f("UvOcclusionPadding", a.uv.occlusionPadding, b.uv.occlusionPadding, 0u);

    f("NormalsAuto", a.normals.autoLevel, b.normals.autoLevel, 0u);
    f("NormalsAngle", a.normals.angle, b.normals.angle, 0u);
    f("NormalsKeepHard", a.normals.keepHard, b.normals.keepHard, 0u);
    f("NormalsUvSeams", a.normals.hardAtUvSeams, b.normals.hardAtUvSeams, 0u);
    f("NormalsClay", a.normals.clay, b.normals.clay, 0u);
    f("NormalsNormalMaps", a.normals.normalMaps, b.normals.normalMaps, 0u);
    f("NormalsHardEdges", a.normals.hardEdges, b.normals.hardEdges, 0u);
    f("NormalsGroups", a.normals.groups, b.normals.groups, 0u);
    f("NormalsLines", a.normals.lines, b.normals.lines, 0u);
    f("NormalsLineLength", a.normals.lineLength, b.normals.lineLength, 0u);
    f("NormalsFaintAngle", a.normals.faintAngle, b.normals.faintAngle, 0u);

    f("KeyReducePercent", a.keyReduce.percent, b.keyReduce.percent, 0u);
    f("KeyReduceSearch", a.keyReduce.search, b.keyReduce.search, 2u);
    f("KeyReduceMeasure", a.keyReduce.measure, b.keyReduce.measure, 2u);
    f("KeyReduceAlign", a.keyReduce.align, b.keyReduce.align, 0u);
    f("KeyReduceRefit", a.keyReduce.refit, b.keyReduce.refit, 0u);

    f("CurveFitPercent", a.curveFit.percent, b.curveFit.percent, 0u);
    f("CurveFitBezier", a.curveFit.bezier, b.curveFit.bezier, 0u);
    f("CurveFitOnlyWherePays", a.curveFit.onlyWherePays, b.curveFit.onlyWherePays, 0u);
    f("CurveFitWorthPercent", a.curveFit.worthPercent, b.curveFit.worthPercent, 0u);
    f("CurveFitRefine", a.curveFit.refine, b.curveFit.refine, 0u);

    f("BoneReduceQuality", a.boneReduce.quality, b.boneReduce.quality, 4u);
    f("BoneReduceCapped", a.boneReduce.capped, b.boneReduce.capped, 0u);
    f("BoneReduceKeep", a.boneReduce.keep, b.boneReduce.keep, 0u);

    f("PhysicsPickFilter", a.physics.filter, b.physics.filter, 8u);
    f("PhysicsListView", a.physics.listView, b.physics.listView, 3u);
    f("PhysicsListBodies", a.physics.listBodies, b.physics.listBodies, 0u);
    f("PhysicsListJoints", a.physics.listJoints, b.physics.listJoints, 0u);
    f("PhysicsListBones", a.physics.listBones, b.physics.listBones, 0u);
    f("PhysicsListLive", a.physics.listLive, b.physics.listLive, 0u);
    f("PhysicsBodyKind", a.physics.bodyKind, b.physics.bodyKind, 6u);
    f("PhysicsJointKind", a.physics.jointKind, b.physics.jointKind, 7u);
    f("PhysicsSymmetric", a.physics.symmetric, b.physics.symmetric, 0u);
    // The old PhysicsDrawByHand is not read: everyone starts on the bone's
    // vertices (EDIT_MODE_PHYSICS_MODES_PLAN.md P5).
    f("PhysicsPlacing", a.physics.placing, b.physics.placing, 3u);
    f("PhysicsInfluence", a.physics.influence, b.physics.influence, 0u);
    f("PhysicsTestStart", a.physics.test.start, b.physics.test.start, 2u);
    f("PhysicsTestDrop", a.physics.test.drop, b.physics.test.drop, 0u);
    f("PhysicsTestTiltX", a.physics.test.tiltX, b.physics.test.tiltX, 0u);
    f("PhysicsTestTiltY", a.physics.test.tiltY, b.physics.test.tiltY, 0u);
    f("PhysicsTestRandomTilt", a.physics.test.randomTilt, b.physics.test.randomTilt, 0u);
    f("PhysicsTestSpeed", a.physics.test.speed, b.physics.test.speed, 0u);
    f("PhysicsTestFloor", a.physics.test.floor, b.physics.test.floor, 0u);
    f("PhysicsTestKick", a.physics.test.kick, b.physics.test.kick, 0u);
    f("PhysicsTestLoop", a.physics.test.loop, b.physics.test.loop, 0u);
    f("PhysicsTestRagdolls", a.physics.test.ragdolls, b.physics.test.ragdolls,
      static_cast<u32>(PhysicsTestOptions::Ragdolls::Count));
    f("PhysicsForceKind", a.physics.forceKind, b.physics.forceKind, 4u);
    f("PhysicsForceVolume", a.physics.forceVolume, b.physics.forceVolume, 5u);
    f("PhysicsWind", a.physics.test.wind, b.physics.test.wind, 0u);
    f("PhysicsWindHeading", a.physics.test.windHeading, b.physics.test.windHeading, 0u);
    f("PhysicsWindRise", a.physics.test.windRise, b.physics.test.windRise, 0u);
    f("PhysicsWindStrength", a.physics.test.windStrength, b.physics.test.windStrength, 0u);
    f("PhysicsWindGusts", a.physics.test.gusts, b.physics.test.gusts, 0u);
    f("PhysicsWindGustSpeed", a.physics.test.gustSpeed, b.physics.test.gustSpeed, 0u);
    f("PhysicsSimulateSpeed", a.physics.sim.speed, b.physics.sim.speed, 0u);
    f("PhysicsSimulateRows", a.physics.sim.rows, b.physics.sim.rows, 0u);
    f("PhysicsWindChannel", a.physics.test.windChannel, b.physics.test.windChannel, 8u);
    f("PhysicsBlastAtStart", a.physics.test.blastAtStart, b.physics.test.blastAtStart, 0u);
    f("PhysicsBlastStrength", a.physics.test.blastStrength, b.physics.test.blastStrength, 0u);
    f("PhysicsBlastRadius", a.physics.test.blastRadius, b.physics.test.blastRadius, 0u);
    f("PhysicsBlastHeight", a.physics.test.blastHeight, b.physics.test.blastHeight, 0u);
    f("PhysicsBlastChannel", a.physics.test.blastChannel, b.physics.test.blastChannel, 8u);

    f("EffectsMotion", a.effects.motion, b.effects.motion, static_cast<u32>(EffectMotion::Count));
    f("EffectsMotionSet", a.effects.motionSet, b.effects.motionSet, 0u);
    f("EffectsShow", a.effects.show, b.effects.show, static_cast<u32>(EffectShow::Count));
    f("EffectsEmit", a.effects.emit, b.effects.emit, static_cast<u32>(EffectEmit::Count));
    f("EffectsSpeed", a.effects.speed, b.effects.speed, 4u);
    f("EffectsTick", a.effects.tick, b.effects.tick, 3u);
    f("EffectsWarm", a.effects.warm, b.effects.warm, 0u);
    f("EffectsBackdrop", a.effects.backdrop, b.effects.backdrop, static_cast<u32>(EffectBackdrop::Count));
    f("EffectsGrid", a.effects.grid, b.effects.grid, 0u);
    f("EffectsLenses", a.effects.lenses, b.effects.lenses, kLensAll + 1u);
    f("EffectsAllShapes", a.effects.allShapes, b.effects.allShapes, 0u);
    f("EffectsFlightLines", a.effects.flightLines, b.effects.flightLines, 0u);
    f("EffectsSweep", a.effects.sweep, b.effects.sweep, 0u);
    f("EffectsRadius", a.effects.radius, b.effects.radius, 0u);
    f("EffectsPeriod", a.effects.period, b.effects.period, 0u);
    f("EffectsFullTurn", a.effects.fullTurn, b.effects.fullTurn, 0u);
    f("EffectsTurn", a.effects.turn, b.effects.turn, 3u);
    f("EffectsWithForces", a.effects.withForces, b.effects.withForces, 0u);
    f("EffectsGravityScale", a.effects.gravityScale, b.effects.gravityScale, 0u);
    f("EffectsWind", a.effects.wind, b.effects.wind, 0u);
    f("EffectsWindHeading", a.effects.windHeading, b.effects.windHeading, 0u);
    f("EffectsWindStrength", a.effects.windStrength, b.effects.windStrength, 0u);
    f("EffectsBlast", a.effects.blast, b.effects.blast, 0u);
    f("EffectsBlastStrength", a.effects.blastStrength, b.effects.blastStrength, 0u);
    f("EffectsQuality", a.effects.quality, b.effects.quality, 5u);

    f("SoftFalloff", a.soft.falloff, b.soft.falloff, static_cast<u32>(SoftFalloff::Count));
    f("SoftPinch", a.soft.pinch, b.soft.pinch, 0u);
    f("SoftBubble", a.soft.bubble, b.soft.bubble, 0u);
    f("SoftDistance", a.soft.distance, b.soft.distance, static_cast<u32>(SoftDistance::Count));
    f("SoftConnected", a.soft.connected, b.soft.connected, 0u);
    f("SoftAcrossMeshes", a.soft.acrossMeshes, b.soft.acrossMeshes, 0u);
    f("SoftBackfacing", a.soft.backfacing, b.soft.backfacing, 0u);

    f("MeshSnapTo", a.snap.to, b.snap.to, kSnapFeatures);
    f("MeshWeldOnSnap", a.snap.weld, b.snap.weld, 0u);
}

template <class T>
void Read(const std::string& text, T& out, u32 bound) {
    if constexpr (std::is_same_v<T, bool>) {
        ini::ParseBool(text, out);
    } else if constexpr (std::is_floating_point_v<T>) {
        f32 v = 0.0f;
        if (ini::ParseFloat(text, v))
            out = v;
    } else {
        i32 v = 0;
        if (ini::ParseInt(text, v) && v >= 0 && (bound == 0 || static_cast<u32>(v) < bound))
            out = static_cast<T>(v);
    }
}

template <class T>
std::string Write(const T& value) {
    if constexpr (std::is_same_v<T, bool>)
        return value ? "1" : "0";
    else if constexpr (std::is_floating_point_v<T>)
        return ini::FloatToString(value, 6);
    else if constexpr (std::is_enum_v<T>)
        return ini::ToString(static_cast<i32>(value));
    else
        return ini::ToString(static_cast<i64>(value));
}

} // namespace

EditDefaults LoadEditDefaults() {
    EditDefaults defaults;
    ini::IniMap file;
    file.Load(SettingsIniPath());
    Visit(defaults, defaults, [&](const char* key, auto& field, auto&, u32 bound) {
        if (const std::string* text = file.Get(std::string("Edit.") + key))
            Read(*text, field, bound);
    });
    if (const std::string* text = file.Get("Edit.MoveStepStarCraft"))
        Read(*text, defaults.starCraftMoveStep, 0u);
    if (const std::string* text = file.Get("Edit.WorkshopTool"))
        Read(*text, defaults.workshopTool, 0u);
    // The fields whose zero means nothing rather than something.
    defaults.gizmo.chainLength = std::max<u32>(defaults.gizmo.chainLength, 1);
    defaults.skinView.opacity = std::clamp(defaults.skinView.opacity, 0.0f, 1.0f);
    defaults.brush.radiusPixels = std::max(defaults.brush.radiusPixels, 1.0f);
    defaults.brush.strength = std::clamp(defaults.brush.strength, 0.0f, 1.0f);
    defaults.brush.target = std::clamp(defaults.brush.target, 0.0f, 1.0f);
    defaults.skinAmounts.smooth = std::clamp(defaults.skinAmounts.smooth, 0.05f, 1.0f);
    defaults.skinAmounts.smoothPasses = std::max(defaults.skinAmounts.smoothPasses, 1u);
    defaults.skinAmounts.soften = std::clamp(defaults.skinAmounts.soften, 0.0f, 1.0f);
    defaults.skinAmounts.prune = std::clamp(defaults.skinAmounts.prune, 0.0f, 0.5f);
    defaults.skinAmounts.limit = std::max(defaults.skinAmounts.limit, 1u);
    defaults.skinAmounts.scale = std::clamp(defaults.skinAmounts.scale, 0.0f, 2.0f);
    defaults.timeline.snapStep = std::max(defaults.timeline.snapStep, 0.001f);
    defaults.keyReduce.percent = std::clamp(defaults.keyReduce.percent, 0.001f, 10.0f);
    defaults.curveFit.percent = std::clamp(defaults.curveFit.percent, 0.01f, 10.0f);
    defaults.curveFit.worthPercent = std::clamp(defaults.curveFit.worthPercent, 10.0f, 150.0f);
    defaults.boneReduce.keep = std::clamp(defaults.boneReduce.keep, 1, 4096);
    defaults.uv.stretchThreshold = std::clamp(defaults.uv.stretchThreshold, 1.05f, 4.0f);
    defaults.normals.angle = std::clamp(defaults.normals.angle, 0.0f, 180.0f);
    defaults.normals.lineLength = std::clamp(defaults.normals.lineLength, 0.002f, 0.5f);
    defaults.normals.faintAngle = std::clamp(defaults.normals.faintAngle, 0.0f, 90.0f);
    defaults.soft.pinch = std::clamp(defaults.soft.pinch, -kSoftShapeLimit, kSoftShapeLimit);
    defaults.soft.bubble = std::clamp(defaults.soft.bubble, -kSoftShapeLimit, kSoftShapeLimit);
    // A filter that picks nothing is no filter: everything.
    if (defaults.physics.filter == 0)
        defaults.physics.filter = kPickEverything;
    defaults.physics.sim.speed = std::clamp(defaults.physics.sim.speed, 0.25f, 1.0f);
    defaults.physics.sim.rows = std::min<u32>(defaults.physics.sim.rows, 256);
    return defaults;
}

void SaveEditDefaults(const EditDefaults& defaults) {
    const std::filesystem::path path = SettingsIniPath();
    ini::IniMap file;
    file.Load(path);
    Visit(defaults, defaults, [&](const char* key, const auto& field, const auto&, u32) {
        file.Set(std::string("Edit.") + key, Write(field));
    });
    file.Set("Edit.MoveStepStarCraft", Write(defaults.starCraftMoveStep));
    file.Set("Edit.WorkshopTool", Write(defaults.workshopTool));
    file.Save(path);
}

void SeedSession(EditSession& session, const EditDefaults& defaults) {
    auto into = RefsOf(session);
    Visit(into, defaults, [](const char*, auto& field, const auto& value, u32) { field = value; });
    if (::whiteout::models::wem::IsStarCraft(session.Profile()))
        session.Gizmo().translateStep = defaults.starCraftMoveStep;
}

bool TakeFromSession(EditDefaults& defaults, const EditSession& session) {
    const bool starCraft = ::whiteout::models::wem::IsStarCraft(session.Profile());
    const auto from = RefsOf(session);
    bool changed = false;
    Visit(defaults, from, [&](const char* key, auto& field, const auto& value, u32) {
        // A StarCraft document's step is its own game's.
        if (starCraft && std::string_view(key) == "MoveStep")
            return;
        if (field != value) {
            field = value;
            changed = true;
        }
    });
    if (starCraft && defaults.starCraftMoveStep != session.Gizmo().translateStep) {
        defaults.starCraftMoveStep = session.Gizmo().translateStep;
        changed = true;
    }
    return changed;
}

} // namespace whiteout::flakes::edit

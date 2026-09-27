#include "edit/edit_defaults.h"

#include "edit/node_emphasis.h"
#include "ini_file.h"
#include "renderer/core/weight_slots.h"
#include "settings_ini.h"

#include <algorithm>
#include <string>
#include <type_traits>

namespace whiteout::flakes::edit {

namespace {

/// The session's options by reference, in `EditDefaults`' shape, so one list
/// of fields walks both.
template <class Gizmo, class Nodes, class Timeline, class SkinView, class Brush, class Uv, class KeyReduce>
struct Refs {
    Gizmo& gizmo;
    Nodes& nodes;
    Timeline& timeline;
    SkinView& skinView;
    Brush& brush;
    Uv& uv;
    KeyReduce& keyReduce;
};

template <class S>
auto RefsOf(S& session) {
    auto& brush = session.SkinTools().brush;
    return Refs<std::remove_reference_t<decltype(session.Gizmo())>,
                std::remove_reference_t<decltype(session.View())>,
                std::remove_reference_t<decltype(session.Timeline())>,
                std::remove_reference_t<decltype(session.SkinView())>,
                std::remove_reference_t<decltype(brush)>,
                std::remove_reference_t<decltype(session.UvView())>,
                std::remove_reference_t<decltype(session.KeyReduce())>>{
        session.Gizmo(), session.View(),     session.Timeline(), session.SkinView(),
        brush,           session.UvView(),   session.KeyReduce()};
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
    f("SkeletonDepth", a.nodes.depth, b.nodes.depth, 3u);
    f("HierarchyRadius", a.nodes.hierarchyRadius, b.nodes.hierarchyRadius, kMaxHierarchyRadius + 1u);
    f("NodeDetail", a.nodes.detail, b.nodes.detail, 2u);
    f("DimUnrelated", a.nodes.dimUnrelated, b.nodes.dimUnrelated, 0u);
    f("MotionTrail", a.nodes.motionTrail, b.nodes.motionTrail, 0u);
    f("GhostPoses", a.nodes.ghostPoses, b.nodes.ghostPoses, 3u);
    f("ChannelPips", a.nodes.channelPips, b.nodes.channelPips, 0u);
    f("KeyedRing", a.nodes.keyedRing, b.nodes.keyedRing, 0u);

    f("TimeScale", a.timeline.scale, b.timeline.scale, 4u);
    f("TimelineSnap", a.timeline.snap, b.timeline.snap, 0u);
    f("TimelineSnapStep", a.timeline.snapStep, b.timeline.snapStep, 0u);

    f("WeightView", a.skinView.view, b.skinView.view, static_cast<u32>(renderer::core::WeightViewMode::Count_));
    f("WeightContours", a.skinView.contours, b.skinView.contours, 0u);
    f("WeightOpacity", a.skinView.opacity, b.skinView.opacity, 0u);
    f("WeightPoints", a.skinView.points, b.skinView.points, 3u);
    f("SkinVisibleOnly", a.skinView.visibleOnly, b.skinView.visibleOnly, 0u);
    f("BrushRadius", a.brush.radiusPixels, b.brush.radiusPixels, 0u);
    f("BrushStrength", a.brush.strength, b.brush.strength, 0u);
    f("BrushTarget", a.brush.target, b.brush.target, 0u);
    f("BrushFalloff", a.brush.falloff, b.brush.falloff, 3u);
    f("BrushFootprint", a.brush.footprint, b.brush.footprint, 2u);
    f("BrushFrontFaces", a.brush.frontFacesOnly, b.brush.frontFacesOnly, 0u);
    f("BrushSymmetry", a.brush.symmetry, b.brush.symmetry, 0u);
    f("BrushLimit", a.brush.limit, b.brush.limit, 0u);

    f("UvBackdrop", a.uv.backdrop, b.uv.backdrop, 3u);
    f("UvLive", a.uv.live, b.uv.live, 0u);
    f("UvMirror", a.uv.mirror, b.uv.mirror, 0u);
    f("UvSnap", a.uv.snap, b.uv.snap, 0u);
    f("UvStretch", a.uv.stretch, b.uv.stretch, 0u);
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

    f("KeyReducePercent", a.keyReduce.percent, b.keyReduce.percent, 0u);
    f("KeyReduceSearch", a.keyReduce.search, b.keyReduce.search, 2u);
    f("KeyReduceMeasure", a.keyReduce.measure, b.keyReduce.measure, 2u);
    f("KeyReduceAlign", a.keyReduce.align, b.keyReduce.align, 0u);
    f("KeyReduceRefit", a.keyReduce.refit, b.keyReduce.refit, 0u);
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
    // The fields whose zero means nothing rather than something.
    defaults.gizmo.chainLength = std::max<u32>(defaults.gizmo.chainLength, 1);
    defaults.skinView.opacity = std::clamp(defaults.skinView.opacity, 0.0f, 1.0f);
    defaults.brush.radiusPixels = std::max(defaults.brush.radiusPixels, 1.0f);
    defaults.brush.strength = std::clamp(defaults.brush.strength, 0.0f, 1.0f);
    defaults.brush.target = std::clamp(defaults.brush.target, 0.0f, 1.0f);
    defaults.timeline.snapStep = std::max(defaults.timeline.snapStep, 0.001f);
    defaults.keyReduce.percent = std::clamp(defaults.keyReduce.percent, 0.001f, 10.0f);
    return defaults;
}

void SaveEditDefaults(const EditDefaults& defaults) {
    const std::filesystem::path path = SettingsIniPath();
    ini::IniMap file;
    file.Load(path);
    Visit(defaults, defaults, [&](const char* key, const auto& field, const auto&, u32) {
        file.Set(std::string("Edit.") + key, Write(field));
    });
    file.Save(path);
}

void SeedSession(EditSession& session, const EditDefaults& defaults) {
    auto into = RefsOf(session);
    Visit(into, defaults, [](const char*, auto& field, const auto& value, u32) { field = value; });
}

bool TakeFromSession(EditDefaults& defaults, const EditSession& session) {
    const auto from = RefsOf(session);
    bool changed = false;
    Visit(defaults, from, [&](const char*, auto& field, const auto& value, u32) {
        if (field != value) {
            field = value;
            changed = true;
        }
    });
    return changed;
}

} // namespace whiteout::flakes::edit

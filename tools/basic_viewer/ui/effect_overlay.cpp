#include "ui/effect_overlay.h"

#include "app/viewer_app.h"
#include "camera_project.h"
#include "documents/document_manager.h"
#include "edit/anim_channels.h"
#include "edit/anim_sample.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/edit_space.h"
#include "edit/effect_stage_doc.h"
#include "edit/effect_view.h"
#include "edit/transform_options.h"
#include "imgui_gizmo.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "renderer/scene_overlay.h"
#include "ui/effect_stage.h"
#include "ui/ui_context.h"
#include "ui/theme_ink.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

constexpr f32 kPi = 3.14159265358979323846f;
constexpr f32 kDegrees = 180.0f / kPi;
constexpr f32 kPickPixels = 9.0f;
constexpr f32 kDotPixels = 5.0f;
const Vector4f kShape{240.0f / 255.0f, 150.0f / 255.0f, 70.0f / 255.0f, 1.0f};
const Vector4f kFaint{240.0f / 255.0f, 150.0f / 255.0f, 70.0f / 255.0f, 0.45f};
/// The sphere a spread is read against: dim, since the overlay draws opaque.
const Vector4f kGuide{0.34f, 0.36f, 0.42f, 1.0f};
constexpr ImU32 kIdle = IM_COL32(226, 232, 244, 255);
/// A handle in hand, as the gizmo draws one.
ImU32 Hot() {
    return ui::Ink(ui::Colors().active);
}
constexpr ImU32 kOutline = IM_COL32(20, 22, 28, 255);

const char* T(const char* key) {
    return i18n::tr(key);
}

} // namespace

EffectOverlay::EffectOverlay(UiContext& ctx, EffectStage& stage) : ctx_(ctx), stage_(stage) {}

namespace {

f32* FieldOf(wem::Wc3ParticleEmitter2Payload& p, u8 field) {
    switch (field) {
    case 0: return &p.width;
    case 1: return &p.length;
    case 2: return &p.latitude;
    case 3: return &p.speed;
    case 4: return &p.variation;
    case 5: return &p.gravity;
    case 6: return &p.start.scaling;
    case 7: return &p.middle.scaling;
    case 8: return &p.end.scaling;
    case 9: return &p.time;
    case 10: return &p.width;
    default: return nullptr;
    }
}

/// The track a field is keyed on, when the format animates it.
std::optional<u32> PropertyOf(u8 field) {
    switch (field) {
    case 0: return static_cast<u32>(wem::Wc3Particle2Property::Width);
    case 1: return static_cast<u32>(wem::Wc3Particle2Property::Length);
    case 2: return static_cast<u32>(wem::Wc3Particle2Property::Latitude);
    case 3: return static_cast<u32>(wem::Wc3Particle2Property::Speed);
    case 4: return static_cast<u32>(wem::Wc3Particle2Property::Variation);
    case 5: return static_cast<u32>(wem::Wc3Particle2Property::Gravity);
    default: return std::nullopt;
    }
}

/// The `EffectField` a handle's field is.
const char* FieldName(u8 field) {
    static constexpr const char* kNames[] = {"width",       "length",       "latitude",     "speed",
                                             "variation",   "gravity",      "start_size",   "middle_size",
                                             "end_size",    "middle_time",  "width",        "height_above",
                                             "height_below", "lifespan",    "gravity",      "longitude",
                                             "tail_length"};
    return field < std::size(kNames) ? kNames[field] : "";
}

const char* ReadoutKey(u8 field) {
    static constexpr const char* kKeys[] = {"effects.readout.width",    "effects.readout.length",
                                            "effects.readout.latitude", "effects.readout.speed",
                                            "effects.readout.variation", "effects.readout.gravity",
                                            "effects.readout.size",     "effects.readout.size",
                                            "effects.readout.size",     "effects.readout.time",
                                            "effects.readout.width",    "effects.readout.above",
                                            "effects.readout.below",    "effects.readout.lifespan",
                                            "effects.readout.fall",     "effects.readout.longitude",
                                            "edit.field.tail_length"};
    return field < std::size(kKeys) ? kKeys[field] : "";
}

void Polyline(renderer::SceneOverlay& overlay, const std::vector<Vector3f>& points, const Vector4f& colour) {
    for (usize i = 1; i < points.size(); ++i)
        overlay.AddLine(points[i - 1], points[i], colour);
}

/// The spread's guide sphere where the spread does not cover it: more than
/// @p latitudeDeg off S's Z, so the two never draw over each other.
void GuideBeyond(renderer::SceneOverlay& overlay, const std::vector<Vector3f>& points, const edit::Basis& s,
                 f32 latitudeDeg) {
    const f32 rim = std::cos(edit::EffectiveLatitude(latitudeDeg) / kDegrees);
    for (usize i = 1; i < points.size(); ++i) {
        const Vector3f out = (points[i - 1] + points[i]) * 0.5f - s.origin;
        if (out.dot(s.z) < (rim - 1e-3f) * out.length())
            overlay.AddLine(points[i - 1], points[i], kGuide);
    }
}

void Dashed(renderer::SceneOverlay& overlay, const Vector3f& a, const Vector3f& b, const Vector4f& colour) {
    constexpr int kDashes = 12;
    for (int i = 0; i < kDashes; i += 2)
        overlay.AddLine(a + (b - a) * (static_cast<f32>(i) / kDashes), a + (b - a) * (static_cast<f32>(i + 1) / kDashes),
                        colour);
}

/// The screen direction of @p dir at @p at, unit length; right when it has none.
ImVec2 ScreenDir(const tools::CameraProjection& projection, const Vector3f& at, const Vector3f& dir) {
    ImVec2 a, b;
    if (!tools::WorldToScreen(projection, at, &a) ||
        !tools::WorldToScreen(projection, at + dir * tools::WorldSizeForPixels(projection, at, 20.0f), &b))
        return ImVec2(1.0f, 0.0f);
    const f32 dx = b.x - a.x, dy = b.y - a.y;
    const f32 length = std::sqrt(dx * dx + dy * dy);
    return length > 1e-3f ? ImVec2(dx / length, dy / length) : ImVec2(1.0f, 0.0f);
}

} // namespace

void EffectOverlay::Build() {
    wantsMouse_ = false;
    ViewerApp& app = ctx_.app;
    const DocumentState& state = app.Documents().ActiveState();
    edit::EditSession* session = app.Edit().Session();
    const renderer::SceneId scene = stage_.ViewScene();
    if (state.mode != ViewerMode::Edit || state.workspace != Workspace::Effects || !session || !scene) {
        Drop(session);
        return;
    }
    renderer::RenderService& service = app.Service();
    renderer::SceneOverlay& overlay = service.SceneAt(scene).Overlay();
    overlay.Clear();
    const edit::StageDocument* stage = stage_.Stage();
    const u32 effect = stage_.Effect();
    wem::NodeTree* tree = session->Nodes();
    renderer::model::Actor* actor = service.SceneAt(scene).Actors().Find(stage_.Actor());
    if (!stage || !tree || !actor || effect >= tree->size()) {
        Drop(session);
        return;
    }
    u32 stageNode = wem::kInvalidNode;
    for (const edit::StageDocument::Emitter& e : stage->emitters)
        if (e.source == effect)
            stageNode = e.stage;
    if (stageNode == wem::kInvalidNode)
        return;

    // The node's frame at the stage's playhead, by the host sampler, as the
    // runtime places it: in render space through the stage actor.
    const f32 duration = stage_.DurationSeconds();
    const f32 time = stage_.TimeSeconds();
    edit::PoseTime when;
    when.clip = edit::ClipOfSequence(stage->document, 0, stage_.Sequence());
    when.ms = static_cast<u32>((duration > 0.0f ? std::fmod(time, duration) : 0.0f) * 1000.0f);
    when.globalMs = static_cast<i32>(time * 1000.0f);
    const edit::NodePose pose = edit::PoseNodes(stage->document, 0, when, {}, /*constrain=*/false);
    if (stageNode >= pose.frame.size())
        return;
    const Matrix44f toRender =
        edit::DocumentToRender(actor->worldTransform, actor->worldScale, stage->document.space);
    const Matrix44f nodeFrame =
        edit::RuntimeFrame(stage->document.models[0].nodes, stageNode, pose.frame[stageNode]) * toRender;

    const bool offered = !stage_.Travelling() || !stage_.Playing();
    const ImVec2 pointer = ImGui::GetIO().MousePos;

    const wem::NodeKind kind = tree->nodes[effect].kind;
    const edit::Basis frame = edit::BasisOf(kind == wem::NodeKind::Wc3ParticleEmitter2 ? edit::Pre2Frame(nodeFrame)
                                                                                      : nodeFrame);
    BuildLenses(*session, effect, stageNode, frame, overlay, *actor);
    // Each kind's shapes, and its handles while one of its tools is up; Aim,
    // tool 4, is every kind's.
    if (kind == wem::NodeKind::Wc3ParticleEmitter2)
        BuildPre2(*session, effect, frame, pointer, offered);
    else if (kind == wem::NodeKind::Wc3ParticleEmitter1)
        BuildPrem(*session, effect, frame, pointer, offered);
    else if (kind == wem::NodeKind::Wc3RibbonEmitter)
        BuildRibbon(*session, effect, stageNode, frame, *actor, pointer, offered);
    else if (kind == wem::NodeKind::Wc3CornEmitter && (session->EffectView().tool == 0 || cornCapture_))
        BuildCorn(*session, effect, frame, *actor, offered);
    if (session->EffectView().tool == 3 || aimCapture_)
        BuildAim(*session, effect, stageNode, nodeFrame, toRender, when, offered);
    const bool beacon = BuildBeacons(*session, effect, *stage, pose, toRender, pointer);

    // A travelling effect is held by a click on it (§5.1): on a ribbon's
    // strip, between the edges the runtime holds, else inside the bounds it
    // reports.
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const tools::CameraProjection projection =
        tools::MakeCameraProjection(service.SceneAt(scene).Camera(), vp->Pos, vp->Size);
    bool held = false;
    if (!offered && !dragging_ && !beacon && !stage_.Handling() && !ImGui::GetIO().WantCaptureMouse) {
        renderer::EffectInspect inspect;
        const i32 id = stage_.RuntimeId(effect);
        const renderer::EffectKind kind = EffectStage::InspectKind(tree->nodes[effect].kind);
        const bool ribbon = kind == renderer::EffectKind::Ribbon;
        bool onEffect = false;
        if (id >= 0 && service.InspectEmitter(scene, actor->handle, kind, id, Matrix44f::identity(),
                                              ribbon ? renderer::kInspectEdges : renderer::kInspectBounds, inspect)) {
            if (ribbon) {
                const auto inside = [&](ImVec2 a, ImVec2 b, ImVec2 c) {
                    const auto side = [&](ImVec2 p, ImVec2 q) {
                        return (q.x - p.x) * (pointer.y - p.y) - (q.y - p.y) * (pointer.x - p.x);
                    };
                    const f32 d0 = side(a, b), d1 = side(b, c), d2 = side(c, a);
                    return (d0 >= 0 && d1 >= 0 && d2 >= 0) || (d0 <= 0 && d1 <= 0 && d2 <= 0);
                };
                for (usize e = 1; e < inspect.edges.size() && !onEffect; ++e) {
                    ImVec2 q[4];
                    if (tools::WorldToScreen(projection, inspect.edges[e - 1].top, &q[0]) &&
                        tools::WorldToScreen(projection, inspect.edges[e - 1].bottom, &q[1]) &&
                        tools::WorldToScreen(projection, inspect.edges[e].top, &q[2]) &&
                        tools::WorldToScreen(projection, inspect.edges[e].bottom, &q[3]))
                        onEffect = inside(q[0], q[1], q[2]) || inside(q[2], q[1], q[3]);
                }
            } else if (inspect.hasBounds) {
                ImVec2 lo{1e9f, 1e9f}, hi{-1e9f, -1e9f};
                for (int corner = 0; corner < 8; ++corner) {
                    const Vector3f p{corner & 1 ? inspect.boundsMax.x : inspect.boundsMin.x,
                                     corner & 2 ? inspect.boundsMax.y : inspect.boundsMin.y,
                                     corner & 4 ? inspect.boundsMax.z : inspect.boundsMin.z};
                    ImVec2 at;
                    if (tools::WorldToScreen(projection, p, &at)) {
                        lo = {std::min(lo.x, at.x), std::min(lo.y, at.y)};
                        hi = {std::max(hi.x, at.x), std::max(hi.y, at.y)};
                    }
                }
                onEffect = pointer.x >= lo.x && pointer.x <= hi.x && pointer.y >= lo.y && pointer.y <= hi.y;
            }
        }
        if (onEffect) {
            wantsMouse_ = true;
            ImGui::SetTooltip("%s", T("effects.hold.click"));
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                stage_.PlayPause();
                held = true;
            }
        }
    }

    // Hand (§3.4): a press away from a handle and from the effect draws a
    // stroke in the plane through the emitter's rest that faces the camera;
    // while it is held the emitter follows the pointer.
    if (stage_.Motion() == edit::EffectMotion::Hand && !dragging_ && stage->carrier != wem::kInvalidNode) {
        const Matrix44f restToRender =
            edit::DocumentToRender(Matrix44f::identity(), actor->worldScale, stage->document.space);
        const Vector3f pivot = stage->document.models[0].nodes.nodes[stage->carrier].pivot;
        const Vector3f rest = transform_point(pivot, restToRender);
        const auto pointed = [&]() -> std::optional<Vector3f> {
            Vector3f origin, direction;
            tools::ScreenToRay(projection, pointer, &origin, &direction);
            const f32 facing = direction.dot(projection.forward);
            if (std::abs(facing) < 1e-6f)
                return std::nullopt;
            const Vector3f hit = origin + direction * ((rest - origin).dot(projection.forward) / facing);
            return hit - rest;
        };
        const ImGuiIO& io = ImGui::GetIO();
        if (stage_.Handling()) {
            wantsMouse_ = true;
            if (!io.MouseDown[ImGuiMouseButton_Left])
                stage_.HandEnd();
            else if (const std::optional<Vector3f> at = pointed())
                stage_.HandMove(*at);
        } else if (!held && !beacon && !aimCapture_ && !io.WantCaptureMouse) {
            wantsMouse_ = true;
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
                if (const std::optional<Vector3f> at = pointed())
                    stage_.HandBegin(*at);
        }
    }
}

void EffectOverlay::BuildPre2(edit::EditSession& session, u32 node, const edit::Basis& s, const ImVec2& pointer,
                              bool offered) {
    ViewerApp& app = ctx_.app;
    renderer::RenderService& service = app.Service();
    const renderer::SceneId scene = stage_.ViewScene();
    renderer::SceneOverlay& overlay = service.SceneAt(scene).Overlay();
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const tools::CameraProjection projection =
        tools::MakeCameraProjection(service.SceneAt(scene).Camera(), vp->Pos, vp->Size);
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::Node& source = session.Nodes()->nodes[node];
    auto& payload = std::get<wem::Wc3ParticleEmitter2Payload>(session.Nodes()->nodes[node].payload);

    // The values playing: a keyed field's at the playhead (§5.1), else the payload.
    const auto channelOf = [&](u8 field) {
        const std::optional<u32> property = PropertyOf(field);
        return property ? edit::PropertyChannel(document.models[model], node, *property) : edit::kNoChannel;
    };
    const auto playing = [&](u8 field) {
        const std::optional<u32> property = PropertyOf(field);
        return property ? PlayingValue(session, node, *property, *FieldOf(payload, field)) : *FieldOf(payload, field);
    };
    const auto keyed = [&](u8 field) {
        const u32 channel = channelOf(field);
        return channel != edit::kNoChannel && edit::ClipsKeying(document, model, channel).Keyed();
    };
    f32 values[11];
    for (u8 f = 0; f < 10; ++f)
        values[f] = playing(f);
    values[10] = values[0];
    const f32 width = values[0], length = values[1], latitude = values[2];
    Flight flight;
    flight.speed = values[3];
    flight.gravity = values[5];
    flight.lifespan = std::max(payload.lifespan, 0.0f);
    flight.time = payload.time;
    flight.zG = edit::GravityAxis(s, wem::hasFlag(source.flags, wem::NodeFlags::ModelSpace));
    flight.forward = projection.forward;
    const f32 speed = flight.speed, gravity = flight.gravity, lifespan = flight.lifespan;
    const Vector3f zG = flight.zG;
    const f32 variation = values[4];
    const u32 tool = session.EffectView().tool;
    const bool all = session.EffectView().allShapes && ctx_.app.OverlaysShown();
    const bool axisEndOn = edit::AxisEndOn(s.z, projection.forward);

    std::vector<Handle> handles;
    const auto shapeColour = [&](u32 of) { return of == tool ? kShape : kFaint; };

    // ① The area.
    if (tool == 0 || all) {
        const std::array<Vector3f, 4> corners = edit::AreaCorners(s, width, length);
        for (int i = 0; i < 4; ++i)
            overlay.AddLine(corners[i], corners[(i + 1) % 4], shapeColour(0));
        if (tool == 0 && !edit::PlaneEdgeOn(s.z, projection.forward)) {
            handles.push_back({Field::Width, s.origin + s.x * (width * 0.5f)});
            handles.push_back({Field::Width, s.origin - s.x * (width * 0.5f), {}, true});
            handles.push_back({Field::Length, s.origin + s.y * (length * 0.5f)});
            handles.push_back({Field::Length, s.origin - s.y * (length * 0.5f), {}, true});
            // A corner drags both sides as one edit, so one track at most:
            // a keyed area takes its edges.
            if (!keyed(0) && !keyed(1))
                for (const Vector3f& corner : corners)
                    handles.push_back({Field::Area, corner});
        }
    }
    // ③'s reach is ②'s slant; 80 px at the emitter when it is shorter.
    const f32 reach = std::abs(speed) * lifespan;
    const f32 slant = std::max(reach, tools::WorldSizeForPixels(projection, s.origin, 80.0f));
    // ② The spread, on the sphere the reach draws while the tool is up.
    if (tool == 1 || all) {
        if (payload.lineEmitter) {
            // A line emitter has no turn: its directions fan in S's X–Z plane,
            // on that plane's circle.
            const Vector3f a = edit::ConeRimPoint(s, latitude, slant, s.x);
            const Vector3f b = edit::ConeRimPoint(s, latitude, slant, s.x * -1.0f);
            overlay.AddLine(s.origin, a, shapeColour(1));
            overlay.AddLine(s.origin, b, shapeColour(1));
            Polyline(overlay, edit::FanArc(s, latitude, slant, 32), shapeColour(1));
            if (tool == 1)
                GuideBeyond(overlay, edit::Circle(s.origin, s.x, s.z, slant, 64), s, latitude);
            if (tool == 1 && !axisEndOn) {
                handles.push_back({Field::Latitude, a, {}, false, Mark::Dot, {}, s.x});
                handles.push_back({Field::Latitude, b, {}, true, Mark::Dot, {}, s.x * -1.0f});
            }
        } else {
            const std::vector<Vector3f> rim = edit::ConeRim(s, latitude, slant, 32);
            Polyline(overlay, rim, shapeColour(1));
            for (int r = 0; r < 4; ++r)
                overlay.AddLine(s.origin, rim[static_cast<usize>(r * 8)], shapeColour(1));
            for (const std::vector<Vector3f>& meridian : edit::ConeCap(s, latitude, slant, 8, 16))
                Polyline(overlay, meridian, shapeColour(1));
            if (tool == 1) {
                GuideBeyond(overlay, edit::Circle(s.origin, s.x, s.y, slant, 64), s, latitude);
                GuideBeyond(overlay, edit::Circle(s.origin, s.x, s.z, slant, 64), s, latitude);
                GuideBeyond(overlay, edit::Circle(s.origin, s.y, s.z, slant, 64), s, latitude);
                GuideBeyond(overlay, edit::SphereOutline(s.origin, slant, projection.eye, 64), s, latitude);
            }
            if (tool == 1 && !axisEndOn)
                handles.push_back({Field::Latitude, edit::ConeRimPoint(s, latitude, slant, projection.right), {},
                                   false, Mark::Dot, {}, projection.right});
        }
    }
    // ③ The flight, and the particle at its three keys.
    struct Square {
        Vector3f centre, right, up;
        u8 alpha;
        Vector3f colour;
    };
    std::vector<Square> squares;
    if (tool == 2 || all) {
        Polyline(overlay, edit::FlightPath(s, zG, speed, gravity, lifespan, 32), shapeColour(2));
        for (int q = 1; q <= 4; ++q) {
            const Vector3f at = edit::FlightAt(s, zG, speed, gravity, lifespan * static_cast<f32>(q) * 0.25f);
            const Vector3f tick = projection.right * tools::WorldSizeForPixels(projection, at, 5.0f);
            overlay.AddLine(at - tick, at + tick, shapeColour(2));
        }
        const Vector3f tip = s.origin + s.z * (speed * lifespan);
        Dashed(overlay, s.origin, tip, shapeColour(2));
        if (tool == 2) {
            // In precedence order (§5.3): the first of coinciding handles wins.
            if (lifespan > 0.0f && !axisEndOn) {
                handles.push_back({Field::Speed, tip, {}, false, Mark::Diamond});
                Vector3f end = edit::FlightAt(s, zG, speed, gravity, lifespan);
                // Gravity 0 puts the arrow on the tip: 12 px below, so it can still be reached.
                if ((end - tip).length() < 1e-3f)
                    end = end - zG * tools::WorldSizeForPixels(projection, end, 12.0f);
                handles.push_back({Field::Gravity, end, {}, false, Mark::Arrow, {}, zG * -1.0f});
            }
            handles.push_back({Field::Time, edit::FlightAt(s, zG, speed, gravity, payload.time * lifespan)});
            const f32 times[3] = {0.0f, payload.time, 1.0f};
            const wem::Wc3ParticleSegment* segments[3] = {&payload.start, &payload.middle, &payload.end};
            for (int k = 0; k < 3; ++k) {
                const f32 t = times[k] * lifespan;
                Square square{edit::FlightAt(s, zG, speed, gravity, t), projection.right, projection.up,
                              segments[k]->alpha, segments[k]->color};
                // An XYQuad faces along its velocity's XY, when it has one.
                if (payload.xyQuad && !wem::hasFlag(source.flags, wem::NodeFlags::ModelSpace)) {
                    const Vector3f v = s.z * speed - zG * (gravity * t);
                    const Vector3f along{v.x, v.y, 0.0f};
                    if (along.length() > 1e-4f) {
                        square.up = along * (1.0f / along.length());
                        square.right = Vector3f{v.y, -v.x, 0.0f} * (1.0f / along.length());
                    }
                }
                const f32 size = segments[k]->scaling;
                handles.push_back({static_cast<Field>(static_cast<u8>(Field::StartSize) + k),
                                   square.centre + square.right * size + square.up * size, {}, false, Mark::Dot,
                                   square.right, square.up});
                squares.push_back(square);
            }
            // The tail the middle particle trails, for Tail or Both: back along
            // its velocity, v·tail length, its end the tail length's handle.
            if (payload.headOrTail != wem::Wc3ParticleHeadOrTail::Head) {
                const f32 t = payload.time * lifespan;
                const Vector3f v = s.z * speed - zG * (gravity * t);
                const Vector3f end = squares[1].centre - v * payload.tailLength;
                overlay.AddLine(squares[1].centre, end, shapeColour(2));
                const f32 pace = v.length();
                if (pace > 1e-4f && !edit::AxisEndOn(v, projection.forward)) {
                    const Vector3f back = v * (-1.0f / pace);
                    // A short tail's handle stands 12 px out, clear of the middle time's.
                    const f32 reachable = tools::WorldSizeForPixels(projection, end, 12.0f);
                    const f32 out = std::max(payload.tailLength * pace, reachable);
                    handles.push_back({Field::TailLength, squares[1].centre + back * out, {}, false, Mark::Bar, {}, back});
                }
            }
            if (lifespan > 0.0f && !axisEndOn) {
                handles.push_back({Field::Variation, s.origin + s.z * (speed * (1.0f + variation) * lifespan), {},
                                   false, Mark::Bar, {}, s.z});
                handles.push_back({Field::Variation, s.origin + s.z * (speed * (1.0f - variation) * lifespan), {},
                                   true, Mark::Bar, {}, s.z});
            }
        }
    }

    // The handles: marks at the value, the nearest within reach taking the drag.
    const i32 hot = PickHandle(handles, pointer, offered, projection);
    const auto lit = [&](usize i) {
        return static_cast<i32>(i) == hot ||
               (dragging_ && held_.field == handles[i].field && held_.mirrored == handles[i].mirrored);
    };
    // The segment squares carry their segment's colour, and the outline the
    // state of their size handle (§5.7).
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    for (usize k = 0; k < squares.size(); ++k) {
        const Square& q = squares[k];
        const f32 size = std::max(*FieldOf(payload, static_cast<u8>(static_cast<u8>(Field::StartSize) + k)), 0.0f);
        ImVec2 c[4];
        bool visible = true;
        const std::array<Vector3f, 4> corners = edit::SquareCorners(q.centre, q.right, q.up, size);
        for (int i = 0; i < 4; ++i)
            visible &= tools::WorldToScreen(projection, corners[static_cast<usize>(i)], &c[i]);
        if (!visible)
            continue;
        const auto channel = [](f32 v) { return static_cast<int>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
        // Faintly, so the particles it describes stay in sight.
        dl->AddQuadFilled(c[0], c[1], c[2], c[3],
                          IM_COL32(channel(q.colour.x), channel(q.colour.y), channel(q.colour.z), q.alpha / 3));
        bool handleLit = false;
        for (usize i = 0; i < handles.size(); ++i)
            if (handles[i].field == static_cast<Field>(static_cast<u8>(Field::StartSize) + k))
                handleLit = lit(i);
        dl->AddQuad(c[0], c[1], c[2], c[3], handleLit ? Hot() : kIdle, 1.5f);
    }
    f32 played[static_cast<usize>(Field::Count)] = {};
    for (usize f = 0; f <= static_cast<usize>(Field::Area); ++f)
        played[f] = values[f];
    played[static_cast<u8>(Field::TailLength)] = payload.tailLength;
    // What a grab this frame would solve in: held through the drag after it.
    if (!dragging_) {
        grabFrame_ = s;
        grabFlight_ = flight;
        grabSecond_ = length;
    }
    RunHandles(session, node, handles, hot, pointer, offered, projection, played);
}

void EffectOverlay::BuildPrem(edit::EditSession& session, u32 node, const edit::Basis& s, const ImVec2& pointer,
                              bool offered) {
    renderer::RenderService& service = ctx_.app.Service();
    const renderer::SceneId scene = stage_.ViewScene();
    renderer::SceneOverlay& overlay = service.SceneAt(scene).Overlay();
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const tools::CameraProjection projection =
        tools::MakeCameraProjection(service.SceneAt(scene).Camera(), vp->Pos, vp->Size);
    const wem::Node& source = session.Nodes()->nodes[node];
    const auto& payload = std::get<wem::Wc3ParticleEmitter1Payload>(source.payload);
    using P1 = wem::Wc3Particle1Property;
    const auto playing = [&](P1 property, f32 rest) {
        return PlayingValue(session, node, static_cast<u32>(property), rest);
    };
    const f32 latitude = playing(P1::Latitude, payload.latitude);
    const f32 longitude = playing(P1::Longitude, payload.longitude);
    Flight flight;
    flight.speed = playing(P1::Speed, payload.speed);
    flight.gravity = playing(P1::Gravity, payload.gravity);
    flight.lifespan = std::max(playing(P1::Lifespan, payload.lifespan), 0.0f);
    flight.zG = edit::GravityAxis(s, wem::hasFlag(source.flags, wem::NodeFlags::ModelSpace));
    flight.forward = projection.forward;
    const u32 tool = session.EffectView().tool;
    const bool all = session.EffectView().allShapes && ctx_.app.OverlaysShown();
    const bool axisEndOn = edit::AxisEndOn(s.z, projection.forward);
    const auto shapeColour = [&](u32 of) { return of == tool ? kShape : kFaint; };
    std::vector<Handle> handles;

    const f32 slant =
        std::max(std::abs(flight.speed) * flight.lifespan, tools::WorldSizeForPixels(projection, s.origin, 80.0f));
    // The longitude rides a ring at least 20° out, so a narrow cone keeps it in reach.
    const f32 ringPolar = std::max(std::min(std::abs(latitude), kPi), 20.0f / kDegrees);
    // ② Spread: the rim a signed tilt reaches, over the longitude's arcs (§5.6).
    if (tool == 1 || all) {
        for (const std::vector<Vector3f>& arc : edit::PremRim(s, latitude, longitude, slant, 32)) {
            Polyline(overlay, arc, shapeColour(1));
            overlay.AddLine(s.origin, arc.front(), shapeColour(1));
            overlay.AddLine(s.origin, arc.back(), shapeColour(1));
        }
        if (tool == 1) {
            if (!axisEndOn)
                handles.push_back({Field::Latitude, s.origin + edit::PremDirection(s, std::abs(latitude), 0.0f) * slant,
                                   {}, false, Mark::Dot, {}, s.x});
            if (!edit::PlaneEdgeOn(s.z, projection.forward)) {
                const f32 turn = std::min(std::abs(longitude), kPi);
                if (std::abs(latitude) < ringPolar)
                    Polyline(overlay, edit::PremRim(s, ringPolar, turn, slant, 16).front(), kFaint);
                handles.push_back(
                    {Field::Longitude, s.origin + edit::PremDirection(s, ringPolar, turn) * slant, {}, false, Mark::Diamond});
            }
        }
    }
    // ③ Flight: no sizes, the particles are models the stage draws.
    if (tool == 2 || all) {
        Polyline(overlay, edit::FlightPath(s, flight.zG, flight.speed, flight.gravity, flight.lifespan, 32),
                 shapeColour(2));
        const Vector3f tip = s.origin + s.z * (flight.speed * flight.lifespan);
        Dashed(overlay, s.origin, tip, shapeColour(2));
        if (tool == 2 && flight.lifespan > 0.0f && !axisEndOn) {
            handles.push_back({Field::Speed, tip, {}, false, Mark::Diamond});
            Vector3f end = edit::FlightAt(s, flight.zG, flight.speed, flight.gravity, flight.lifespan);
            if ((end - tip).length() < 1e-3f)
                end = end - flight.zG * tools::WorldSizeForPixels(projection, end, 12.0f);
            handles.push_back({Field::Gravity, end, {}, false, Mark::Arrow, {}, flight.zG * -1.0f});
        }
    }

    const i32 hot = PickHandle(handles, pointer, offered, projection);
    f32 values[static_cast<usize>(Field::Count)] = {};
    values[static_cast<u8>(Field::Latitude)] = std::abs(latitude) * kDegrees;
    values[static_cast<u8>(Field::Longitude)] = std::abs(longitude) * kDegrees;
    values[static_cast<u8>(Field::Speed)] = flight.speed;
    values[static_cast<u8>(Field::Gravity)] = flight.gravity;
    if (!dragging_) {
        grabFrame_ = s;
        grabFlight_ = flight;
        grabRing_ = slant * std::cos(ringPolar);
    }
    RunHandles(session, node, handles, hot, pointer, offered, projection, values);
}

void EffectOverlay::BuildAim(edit::EditSession& session, u32 node, u32 stageNode, const Matrix44f& nodeFrame,
                             const Matrix44f& toRender, const edit::PoseTime& when, bool offered) {
    renderer::RenderService& service = ctx_.app.Service();
    const renderer::SceneId scene = stage_.ViewScene();
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const tools::CameraProjection projection =
        tools::MakeCameraProjection(service.SceneAt(scene).Camera(), vp->Pos, vp->Size);
    const edit::StageDocument* stage = stage_.Stage();
    if (!stage)
        return;
    // About the emitter's own axes, made square: the gizmo wants them so.
    const edit::Basis b = edit::BasisOf(nodeFrame);
    tools::GizmoFrame frame;
    frame.origin = b.origin;
    frame.axis[2] = b.z;
    const Vector3f x = b.x - b.z * b.x.dot(b.z);
    frame.axis[0] = x.length() > 1e-6f ? x * (1.0f / x.length()) : Vector3f{1, 0, 0};
    const Vector3f y = b.y - frame.axis[2] * b.y.dot(frame.axis[2]) - frame.axis[0] * b.y.dot(frame.axis[0]);
    frame.axis[1] = y.length() > 1e-6f ? y * (1.0f / y.length()) : cross(frame.axis[2], frame.axis[0]);

    const ImGuiIO& io = ImGui::GetIO();
    const edit::TransformOptions& steps = session.Gizmo();
    tools::GizmoOptions options;
    options.mode = tools::GizmoMode::Rotate;
    options.owner = tools::GizmoOwner::Effects;
    options.dpiScale = io.FontGlobalScale > 0.0f ? io.FontGlobalScale : 1.0f;
    options.rotateSnapRad = steps.snapRotate != io.KeyCtrl ? steps.rotateStepDeg / kDegrees : 0.0f;
    options.inputEnabled = (offered && !dragging_ && !io.WantCaptureMouse) || aimCapture_.has_value();
    options.dimmed = !offered && !aimCapture_;
    const tools::GizmoResult r = tools::DrawGizmo(ImGui::GetBackgroundDrawList(), projection, frame, options);
    wem::Document& document = session.Document();
    if (r.began && !aimCapture_) {
        aimCapture_ = edit::BeginPlacementCapture(document, session.ModelIndex(), {node});
        captureSession_ = &session;
        // The basis the stage hangs the emitter in, held for the drag: the
        // turn is the one the user sees.
        const edit::NodePose pose = edit::PoseNodes(stage->document, 0, when, {}, /*constrain=*/false);
        aimFrame_ = edit::SolveFrameOf(stage->document.models[0].nodes, pose, stageNode);
        aimToRender_ = toRender;
    }
    if (r.changed && aimCapture_) {
        // Render space's turn as the stage document's: M·T·D = (M·T·D·T⁻¹)·T.
        const Matrix44f delta = aimToRender_ * r.delta * Matrix44f::inverse(aimToRender_);
        edit::PlaceEffectFrom(document, *aimCapture_, node, edit::AimTurn(aimFrame_, delta), 1.0f);
        session.MarkWritten();
    }
    if (r.ended && aimCapture_) {
        edit::EndPlacementCapture(*aimCapture_, document);
        session.Commit(std::move(*aimCapture_));
        aimCapture_.reset();
        captureSession_ = nullptr;
    }
    if (r.hovered || r.dragging) {
        wantsMouse_ = true;
        // A Warcraft III node has no rest rotation: the aim is a key.
        if (!r.dragging)
            ImGui::SetTooltip("%s", T("effects.aim.tip"));
    }
}

bool EffectOverlay::BuildBeacons(edit::EditSession& session, u32 effect, const edit::StageDocument& stage,
                                 const edit::NodePose& pose, const Matrix44f& toRender, const ImVec2& pointer) {
    if (stage.emitters.size() < 2)
        return false;
    renderer::RenderService& service = ctx_.app.Service();
    const renderer::SceneId scene = stage_.ViewScene();
    renderer::SceneOverlay& overlay = service.SceneAt(scene).Overlay();
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const tools::CameraProjection projection =
        tools::MakeCameraProjection(service.SceneAt(scene).Camera(), vp->Pos, vp->Size);
    const wem::NodeTree& tree = stage.document.models[0].nodes;
    const f32 scale = ImGui::GetIO().FontGlobalScale > 0.0f ? ImGui::GetIO().FontGlobalScale : 1.0f;
    u32 hot = wem::kInvalidNode;
    f32 nearest = kPickPixels * scale;
    for (const edit::StageDocument::Emitter& e : stage.emitters) {
        if (e.source == effect || e.stage >= pose.frame.size())
            continue;
        const Matrix44f frame = edit::RuntimeFrame(tree, e.stage, pose.frame[e.stage]) * toRender;
        const Vector3f at{frame.data[3][0], frame.data[3][1], frame.data[3][2]};
        // An octahedron, in the scene's overlay so what stands in front hides it.
        const f32 r = tools::WorldSizeForPixels(projection, at, 7.0f * scale);
        const Vector3f axes[3] = {{r, 0, 0}, {0, r, 0}, {0, 0, r}};
        for (int i = 0; i < 3; ++i)
            for (int j = i + 1; j < 3; ++j)
                for (const f32 si : {-1.0f, 1.0f})
                    for (const f32 sj : {-1.0f, 1.0f})
                        overlay.AddLine(at + axes[i] * si, at + axes[j] * sj, kShape);
        ImVec2 screen;
        if (!tools::WorldToScreen(projection, at, &screen))
            continue;
        const f32 dx = screen.x - pointer.x, dy = screen.y - pointer.y;
        const f32 distance = std::sqrt(dx * dx + dy * dy);
        if (distance < nearest) {
            nearest = distance;
            hot = e.source;
        }
    }
    if (hot == wem::kInvalidNode || dragging_ || aimCapture_ || stage_.Handling() || ImGui::GetIO().WantCaptureMouse)
        return false;
    wantsMouse_ = true;
    ImGui::SetTooltip("%s", session.Nodes()->nodes[hot].name.c_str());
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        session.Selection().Set(hot);
    return true;
}

i32 EffectOverlay::PickHandle(std::vector<Handle>& handles, const ImVec2& pointer, bool offered,
                              const tools::CameraProjection& projection) const {
    const f32 scale = ImGui::GetIO().FontGlobalScale > 0.0f ? ImGui::GetIO().FontGlobalScale : 1.0f;
    i32 hot = -1;
    f32 nearest = kPickPixels * scale;
    for (usize i = 0; i < handles.size(); ++i) {
        if (!tools::WorldToScreen(projection, handles[i].at, &handles[i].screen))
            continue;
        const f32 dx = handles[i].screen.x - pointer.x, dy = handles[i].screen.y - pointer.y;
        const f32 distance = std::sqrt(dx * dx + dy * dy);
        if (offered && !dragging_ && !ImGui::GetIO().WantCaptureMouse && distance < nearest) {
            nearest = distance;
            hot = static_cast<i32>(i);
        }
    }
    return hot;
}

void EffectOverlay::RunHandles(edit::EditSession& session, u32 node, const std::vector<Handle>& handles, i32 hot,
                               const ImVec2& pointer, bool offered, const tools::CameraProjection& projection,
                               const f32 (&values)[static_cast<usize>(Field::Count)]) {
    if (!offered && !dragging_) {
        // Guides only: a travelling effect's handles would move too fast to catch.
        return;
    }
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const f32 scale = ImGui::GetIO().FontGlobalScale > 0.0f ? ImGui::GetIO().FontGlobalScale : 1.0f;
    const auto lit = [&](usize i) {
        return static_cast<i32>(i) == hot ||
               (dragging_ && held_.field == handles[i].field && held_.mirrored == handles[i].mirrored);
    };
    for (usize i = 0; i < handles.size(); ++i) {
        const Handle& h = handles[i];
        const ImU32 fill = lit(i) ? Hot() : kIdle;
        const f32 r = kDotPixels * scale;
        const ImVec2 p = h.screen;
        switch (h.mark) {
        case Mark::Dot:
            dl->AddCircleFilled(p, r + 1.0f, kOutline);
            dl->AddCircleFilled(p, r, fill);
            break;
        case Mark::Diamond: {
            const f32 d = r * 1.4f;
            dl->AddQuadFilled(ImVec2(p.x, p.y - d - 1), ImVec2(p.x + d + 1, p.y), ImVec2(p.x, p.y + d + 1),
                              ImVec2(p.x - d - 1, p.y), kOutline);
            dl->AddQuadFilled(ImVec2(p.x, p.y - d), ImVec2(p.x + d, p.y), ImVec2(p.x, p.y + d), ImVec2(p.x - d, p.y),
                              fill);
            break;
        }
        case Mark::Arrow: {
            const ImVec2 dir = ScreenDir(projection, h.at, h.up);
            const ImVec2 side(-dir.y, dir.x);
            const f32 a = r * 1.6f;
            const ImVec2 tipPt(p.x + dir.x * a, p.y + dir.y * a);
            const ImVec2 l(p.x - dir.x * a * 0.6f + side.x * a, p.y - dir.y * a * 0.6f + side.y * a);
            const ImVec2 rr(p.x - dir.x * a * 0.6f - side.x * a, p.y - dir.y * a * 0.6f - side.y * a);
            dl->AddTriangleFilled(tipPt, l, rr, fill);
            dl->AddTriangle(tipPt, l, rr, kOutline, 1.0f);
            break;
        }
        case Mark::Bar: {
            const ImVec2 dir = ScreenDir(projection, h.at, h.up);
            const ImVec2 side(-dir.y * r * 1.6f, dir.x * r * 1.6f);
            dl->AddLine(ImVec2(p.x - side.x, p.y - side.y), ImVec2(p.x + side.x, p.y + side.y), kOutline, 6.0f);
            dl->AddLine(ImVec2(p.x - side.x, p.y - side.y), ImVec2(p.x + side.x, p.y + side.y), fill, 4.0f);
            break;
        }
        }
    }

    const ImGuiIO& io = ImGui::GetIO();
    Vector3f rayOrigin, rayDir;
    tools::ScreenToRay(projection, pointer, &rayOrigin, &rayDir);
    if (dragging_) {
        wantsMouse_ = true;
        if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            edit_->Cancel();
            edit_.reset();
            dragging_ = false;
            readout_.clear();
            return;
        }
        if (!io.MouseDown[ImGuiMouseButton_Left]) {
            edit_->Commit();
            edit_.reset();
            dragging_ = false;
            readout_.clear();
            return;
        }
        f32 second = 0.0f;
        if (const std::optional<f32> solved = Solve(held_, rayOrigin, rayDir, &second)) {
            // Ctrl inverts the session's snap (§5.1).
            const edit::TransformOptions& steps = session.Gizmo();
            const bool snapLength = steps.snapTranslate != io.KeyCtrl;
            const bool snapAngle = steps.snapRotate != io.KeyCtrl;
            f32 value = grabValue_ + (*solved - grabSolve_);
            f32 other = grabSecond_ + (second - grabSolveSecond_);
            switch (held_.field) {
            case Field::Area:
                value = std::max(edit::Snapped(value, steps.translateStep, snapLength), 0.0f);
                other = std::max(edit::Snapped(other, steps.translateStep, snapLength), 0.0f);
                // Shift keeps the ratio.
                if (io.KeyShift && grabValue_ + grabSecond_ > 1e-6f) {
                    const f32 k = (value + other) / (grabValue_ + grabSecond_);
                    value = grabValue_ * k;
                    other = grabSecond_ * k;
                }
                break;
            case Field::Width:
            case Field::Length:
            case Field::StartSize:
            case Field::MiddleSize:
            case Field::EndSize:
            case Field::Above:
            case Field::Below:
                value = std::max(edit::Snapped(value, steps.translateStep, snapLength), 0.0f);
                // Shift scales the other height with it, keeping the ratio.
                other = grabSecond_ > 0.0f && grabValue_ > 1e-6f ? grabSecond_ * value / grabValue_ : grabSecond_;
                break;
            case Field::Latitude:
            case Field::Longitude:
                value = std::clamp(edit::Snapped(value, steps.rotateStepDeg, snapAngle), 0.0f, 180.0f);
                break;
            case Field::Speed:
            case Field::Gravity:
            case Field::Drop:
                value = edit::Snapped(value, steps.translateStep, snapLength);
                break;
            case Field::Variation:
                value = std::max(value, 0.0f);
                break;
            case Field::Time:
                // 0.05 s of the life, as a fraction of it.
                value = std::clamp(edit::Snapped(value, grabFlight_.lifespan > 0.0f ? 0.05f / grabFlight_.lifespan : 0.05f,
                                                 snapLength),
                                   0.0f, 1.0f);
                break;
            case Field::TrailLife:
                value = std::clamp(edit::Snapped(value, 0.05f, snapLength), 0.0f, 2.0f);
                break;
            case Field::TailLength:
                value = std::max(edit::Snapped(value, 0.05f, snapLength), 0.0f);
                break;
            case Field::Count:
                break;
            }
            Drag(value, other);
        }
    } else if (hot >= 0) {
        wantsMouse_ = true;
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            const Handle& h = handles[static_cast<usize>(hot)];
            grabValue_ = values[static_cast<u8>(h.field)];
            // A corner's other side, or the other height Shift scales with it.
            grabSecond_ = h.field == Field::Area   ? grabSecond_
                          : h.field == Field::Above ? values[static_cast<u8>(Field::Below)]
                          : h.field == Field::Below ? values[static_cast<u8>(Field::Above)]
                                                    : 0.0f;
            BeginDrag(session, node, h, rayOrigin, rayDir);
        }
    }

    // The readout plate: what the held or hot handle is, in numbers.
    if (dragging_ || hot >= 0) {
        const Field field = dragging_ ? held_.field : handles[static_cast<usize>(hot)].field;
        f32 value = values[static_cast<u8>(field)];
        if (dragging_ && edit_)
            if (const edit::EffectField* f = edit::FindEffectField(session.Nodes()->nodes[node].kind,
                                                                   FieldName(static_cast<u8>(field))))
                value = *f->ref(session.Nodes()->nodes[node]) * (radians_ ? kDegrees : 1.0f);
        char text[192];
        if (dragging_ && !readout_.empty())
            std::snprintf(text, sizeof(text), "%s", readout_.c_str());
        else if (field == Field::Latitude || field == Field::Longitude)
            std::snprintf(text, sizeof(text), "%s %.0f\xC2\xB0", T(ReadoutKey(static_cast<u8>(field))),
                          static_cast<double>(value));
        else if (field == Field::Speed)
            std::snprintf(text, sizeof(text), "%s %.1f \xC2\xB7 %s %.1f", T(ReadoutKey(3)), static_cast<double>(value),
                          T("effects.readout.reach"), static_cast<double>(std::abs(value) * grabFlight_.lifespan));
        else if (field == Field::TrailLife && value < 0.25f)
            std::snprintf(text, sizeof(text), T("effects.readout.floor"), static_cast<double>(value));
        else
            std::snprintf(text, sizeof(text), "%s %.2f", T(ReadoutKey(static_cast<u8>(field))),
                          static_cast<double>(value));
        const ImVec2 at(pointer.x + 16.0f, pointer.y + 12.0f);
        const ImVec2 size = ImGui::CalcTextSize(text);
        ImDrawList* plate = ImGui::GetForegroundDrawList();
        plate->AddRectFilled(ImVec2(at.x - 4.0f, at.y - 2.0f), ImVec2(at.x + size.x + 4.0f, at.y + size.y + 2.0f),
                             IM_COL32(20, 22, 28, 220), 3.0f);
        plate->AddText(at, IM_COL32(236, 238, 244, 255), text);
    }
}

std::optional<f32> EffectOverlay::Solve(const Handle& handle, const Vector3f& rayOrigin, const Vector3f& rayDir,
                                        f32* second) const {
    const edit::Basis& g = grabFrame_;
    const Flight& f = grabFlight_;
    switch (handle.field) {
    case Field::Width:
    case Field::Length:
        return edit::SolveAreaSpan(g, rayOrigin, rayDir, handle.field == Field::Width);
    case Field::Area: {
        const std::optional<f32> w = edit::SolveAreaSpan(g, rayOrigin, rayDir, true);
        const std::optional<f32> l = edit::SolveAreaSpan(g, rayOrigin, rayDir, false);
        if (!w || !l)
            return std::nullopt;
        *second = *l;
        return w;
    }
    case Field::Latitude:
        return edit::SolveLatitude(g, handle.up, f.forward, rayOrigin, rayDir);
    case Field::Longitude: {
        const std::optional<f32> turn = edit::SolveLongitude(g, grabRing_, rayOrigin, rayDir);
        return turn ? std::optional<f32>(*turn * kDegrees) : std::nullopt;
    }
    case Field::Speed: {
        const std::optional<f32> t = edit::AlongAxis(g.origin, g.z, rayOrigin, rayDir);
        if (!t || f.lifespan <= 0.0f)
            return std::nullopt;
        return *t / f.lifespan;
    }
    case Field::Variation: {
        const std::optional<f32> t = edit::AlongAxis(g.origin, g.z, rayOrigin, rayDir);
        const f32 aim = f.speed * f.lifespan;
        if (!t || std::abs(aim) < 1e-6f)
            return std::nullopt;
        return std::abs(*t - aim) / std::abs(aim);
    }
    case Field::Gravity: {
        // The drop below the aim tip is ½·g·L².
        const Vector3f tip = g.origin + g.z * (f.speed * f.lifespan);
        const std::optional<f32> drop = edit::AlongAxis(tip, f.zG * -1.0f, rayOrigin, rayDir);
        if (!drop || f.lifespan <= 0.0f)
            return std::nullopt;
        return 2.0f * *drop / (f.lifespan * f.lifespan);
    }
    case Field::TailLength: {
        // Along the tail from the middle particle, in seconds of its velocity.
        const f32 t = f.time * f.lifespan;
        const f32 pace = (g.z * f.speed - f.zG * (f.gravity * t)).length();
        const std::optional<f32> along =
            edit::AlongAxis(edit::FlightAt(g, f.zG, f.speed, f.gravity, t), handle.up, rayOrigin, rayDir);
        if (!along || pace <= 1e-4f)
            return std::nullopt;
        return *along / pace;
    }
    case Field::Time:
        if (f.lifespan <= 0.0f)
            return std::nullopt;
        return edit::NearestFlightTime(g, f.zG, f.speed, f.gravity, f.lifespan, rayOrigin, rayDir) / f.lifespan;
    case Field::StartSize:
    case Field::MiddleSize:
    case Field::EndSize: {
        const f32 at = handle.field == Field::StartSize ? 0.0f : handle.field == Field::MiddleSize ? f.time : 1.0f;
        const Vector3f centre = edit::FlightAt(g, f.zG, f.speed, f.gravity, at * f.lifespan);
        return edit::SolveSquare(centre, handle.right, handle.up, cross(handle.right, handle.up), rayOrigin, rayDir);
    }
    case Field::Above:
    case Field::Below: {
        // Along the span, from the origin: +Y up, −Y down (§5.4 ①).
        const std::optional<f32> t =
            edit::AlongAxis(g.origin, handle.field == Field::Above ? g.y : g.y * -1.0f, rayOrigin, rayDir);
        return t ? std::optional<f32>(std::max(*t, 0.0f)) : std::nullopt;
    }
    case Field::TrailLife: {
        const Vector3f down{0, 0, -1};
        if (grabRoute_.empty())
            return std::nullopt;
        // Still with gravity: the curtain's bottom, life = √(drop ÷ g).
        f32 spread = 0.0f;
        for (const Vector3f& p : grabRoute_)
            spread = std::max(spread, (p - grabRoute_.front()).length());
        if (spread < 1e-3f) {
            const std::optional<f32> drop = edit::AlongAxis(grabRoute_.front(), down, rayOrigin, rayDir);
            if (!drop || grabGravity_ <= 0.0f)
                return std::nullopt;
            return std::sqrt(std::max(*drop, 0.0f) / grabGravity_);
        }
        // The route's sample nearest the pointer's ray: its age.
        const Vector3f dir = rayDir * (1.0f / std::max(rayDir.length(), 1e-6f));
        usize best = 0;
        f32 bestDistance = 1e30f;
        for (usize i = 0; i < grabRoute_.size(); ++i) {
            const Vector3f to = grabRoute_[i] - rayOrigin;
            const f32 distance = (to - dir * to.dot(dir)).length();
            if (distance < bestDistance) {
                bestDistance = distance;
                best = i;
            }
        }
        return static_cast<f32>(best) / 60.0f;
    }
    case Field::Drop: {
        // The fall is g·t², along world −Z for every ribbon (§5.4 ③).
        const usize tail = std::min(static_cast<usize>(grabLife_ * 60.0f), grabRoute_.empty() ? 0 : grabRoute_.size() - 1);
        const Vector3f laid = grabRoute_.empty() ? g.origin : grabRoute_[tail];
        const std::optional<f32> drop = edit::AlongAxis(laid, Vector3f{0, 0, -1}, rayOrigin, rayDir);
        if (!drop || grabLife_ <= 0.0f)
            return std::nullopt;
        return *drop / (grabLife_ * grabLife_);
    }
    case Field::Count:
        break;
    }
    return std::nullopt;
}

void EffectOverlay::BeginDrag(edit::EditSession& session, u32 node, const Handle& handle, const Vector3f& rayOrigin,
                              const Vector3f& rayDir) {
    held_ = handle;
    readout_.clear();
    f32 second = 0.0f;
    const std::optional<f32> solved = Solve(handle, rayOrigin, rayDir, &second);
    const edit::EffectField* field =
        edit::FindEffectField(session.Nodes()->nodes[node].kind, FieldName(static_cast<u8>(handle.field)));
    if (!solved || !field)
        return;
    grabSolve_ = *solved;
    grabSolveSecond_ = second;
    radians_ = session.Nodes()->nodes[node].kind == wem::NodeKind::Wc3ParticleEmitter1 &&
               (handle.field == Field::Latitude || handle.field == Field::Longitude);
    // A keyed field is dragged as its whole track (§5.2), from the grab.
    edit_.emplace(session, node, *field, radians_ ? grabValue_ / kDegrees : grabValue_);
    dragging_ = true;
}

void EffectOverlay::BuildCorn(edit::EditSession& session, u32 node, const edit::Basis& b, renderer::model::Actor& actor,
                              bool offered) {
    renderer::RenderService& service = ctx_.app.Service();
    const renderer::SceneId scene = stage_.ViewScene();
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const tools::CameraProjection projection =
        tools::MakeCameraProjection(service.SceneAt(scene).Camera(), vp->Pos, vp->Size);
    // The effect's measured radius, smoothed over the last second.
    if (cornEffect_ != node) {
        cornRadii_.clear();
        cornEffect_ = node;
    }
    const f64 now = ImGui::GetTime();
    renderer::EffectInspect inspect;
    const i32 id = stage_.RuntimeId(node);
    if (id >= 0 && service.InspectEmitter(scene, actor.handle, renderer::EffectKind::Corn, id, Matrix44f::identity(),
                                          renderer::kInspectBounds, inspect) &&
        inspect.hasBounds)
        cornRadii_.emplace_back(now, 0.5f * (inspect.boundsMax - inspect.boundsMin).length());
    while (!cornRadii_.empty() && cornRadii_.front().first < now - 1.0)
        cornRadii_.pop_front();
    f32 radius = 0.0f;
    for (const auto& [at, r] : cornRadii_)
        radius += r;
    radius = cornRadii_.empty() ? 0.0f : radius / static_cast<f32>(cornRadii_.size());
    if (radius <= 1e-3f && !cornCapture_)
        return;

    tools::HandleOptions h;
    h.owner = tools::GizmoOwner::Effects;
    h.shape = tools::HandleShape::Ring;
    h.origin = b.origin;
    // Facing the eye, as Weld's threshold: a size has no plane of its own.
    h.direction = projection.forward;
    h.radius = 0.0f;
    h.value = cornCapture_ ? cornValue_ : radius;
    h.low = 1e-3f;
    h.high = std::max(radius, cornGrab_) * 20.0f;
    h.dpiScale = ImGui::GetIO().FontGlobalScale > 0.0f ? ImGui::GetIO().FontGlobalScale : 1.0f;
    h.inputEnabled = offered && !dragging_ && !ImGui::GetIO().WantCaptureMouse;
    char readout[64];
    std::snprintf(readout, sizeof(readout), T("effects.corn.scale"),
                  static_cast<double>(cornCapture_ && cornGrab_ > 0.0f ? cornValue_ / cornGrab_ : 1.0f));
    h.readout = readout;
    const tools::HandleResult r = tools::DrawHandle(ImGui::GetBackgroundDrawList(), projection, h);
    wem::Document& document = session.Document();
    if (r.began) {
        cornCapture_ = edit::BeginPlacementCapture(document, session.ModelIndex(), {node});
        captureSession_ = &session;
        cornGrab_ = radius;
        cornValue_ = radius;
    }
    if (r.changed && cornCapture_ && cornGrab_ > 0.0f) {
        // A factor on the node's scale, from the capture: the ring's radius
        // over the radius measured at the grab.
        cornValue_ = r.value;
        edit::PlaceEffectFrom(document, *cornCapture_, node, Quaternion{0, 0, 0, 1}, r.value / cornGrab_);
        session.MarkWritten();
    }
    if (r.ended && cornCapture_) {
        edit::EndPlacementCapture(*cornCapture_, document);
        session.Commit(std::move(*cornCapture_));
        cornCapture_.reset();
    }
    if (r.hovered || r.dragging)
        wantsMouse_ = true;
}

void EffectOverlay::Drop(edit::EditSession* session) {
    if (edit_ && session == &edit_->Session())
        edit_->Commit();
    edit_.reset();
    // A placement in flight is committed to the session it began on, else dropped.
    for (std::optional<edit::ScenePlaceEdit>* capture : {&aimCapture_, &cornCapture_}) {
        if (*capture && session && session == captureSession_) {
            edit::EndPlacementCapture(**capture, session->Document());
            session->Commit(std::move(**capture));
        }
        capture->reset();
    }
    captureSession_ = nullptr;
    dragging_ = false;
    readout_.clear();
}

void EffectOverlay::Drag(f32 value, f32 second) {
    edit_->Set(radians_ ? value / kDegrees : value);
    if (held_.field == Field::Area)
        edit_->SetAlso(*edit::FindEffectField(wem::NodeKind::Wc3ParticleEmitter2, "length"), second);
    // Shift keeps a span's ratio: the other height scales with it, when plain.
    if ((held_.field == Field::Above || held_.field == Field::Below) && ImGui::GetIO().KeyShift && !edit_->Keyed())
        edit_->SetAlso(*edit::FindEffectField(wem::NodeKind::Wc3RibbonEmitter,
                                              held_.field == Field::Above ? "height_below" : "height_above"),
                       second);
    if (!edit_->Keyed())
        return;
    const edit::ChannelKeying& keying = edit_->Keying();
    char text[192];
    if (edit_->Offsetting())
        std::snprintf(text, sizeof(text), T("effects.readout.offset"), static_cast<double>(edit_->Delta()),
                      keying.Keys(), static_cast<u32>(keying.animations.size()));
    else
        std::snprintf(text, sizeof(text), T("effects.readout.scaled"), static_cast<double>(edit_->Factor()),
                      keying.Keys(), static_cast<u32>(keying.animations.size()));
    readout_ = text;
}

} // namespace whiteout::flakes

// The Effects workspace's lenses (EDIT_MODE_EFFECTS_DESIGN.md §6): what the
// runtime holds for the effect, drawn over the stage. EffectOverlay's, in a
// file of their own: world shapes into the stage scene's overlay, dots and
// numbers into the view's draw list. Asked of E3 only as far as the lenses on
// need it.

#include "ui/effect_overlay.h"

#include "app/viewer_app.h"
#include "camera_project.h"
#include "edit/anim_sample.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/edit_space.h"
#include "edit/effect_inspect.h"
#include "edit/effect_stage_doc.h"
#include "edit/effect_view.h"
#include "localization.h"
#include "renderer/camera.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "renderer/scene_overlay.h"
#include "ui/effect_stage.h"
#include "ui/ui_context.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

const Vector4f kRoute{0.55f, 0.8f, 1.0f, 1.0f};
const Vector4f kPath{0.75f, 0.75f, 1.0f, 1.0f};
const Vector4f kQuad{1.0f, 0.9f, 0.45f, 1.0f};
const Vector4f kBounds{1.0f, 1.0f, 1.0f, 1.0f};
/// Paths drawn at most: a lens is for reading, and a thousand parabolas are not.
constexpr usize kMaxPaths = 256;
constexpr int kPathSegments = 8;
constexpr f32 kPi = 3.14159265358979323846f;

const char* T(const char* key) {
    return i18n::tr(key);
}

ImU32 ToU32(const Vector4f& c) {
    return ImGui::ColorConvertFloat4ToU32(ImVec4(c.x, c.y, c.z, c.w));
}

void Box(renderer::SceneOverlay& overlay, const Vector3f& lo, const Vector3f& hi, const Vector4f& colour) {
    const auto at = [&](int i) {
        return Vector3f{i & 1 ? hi.x : lo.x, i & 2 ? hi.y : lo.y, i & 4 ? hi.z : lo.z};
    };
    for (int i = 0; i < 8; ++i)
        for (const int bit : {1, 2, 4})
            if (!(i & bit))
                overlay.AddLine(at(i), at(i | bit), colour);
}

} // namespace

std::vector<Vector3f> EffectOverlay::RouteBack(u32 stageNode, const renderer::model::Actor& actor, f32 seconds) const {
    std::vector<Vector3f> route;
    const edit::StageDocument* staged = stage_.Stage();
    if (!staged)
        return route;
    const Matrix44f toRender = edit::DocumentToRender(actor.worldTransform, actor.worldScale, staged->document.space);
    const f32 now = stage_.TimeSeconds();
    const f32 duration = stage_.DurationSeconds();
    const u32 clip = edit::ClipOfSequence(staged->document, 0, stage_.Sequence());
    const usize steps = static_cast<usize>(seconds * 60.0f);
    route.reserve(steps + 1);
    for (usize i = 0; i <= steps; ++i) {
        // Before the stage began it stood where it began.
        const f32 t = std::max(now - static_cast<f32>(i) / 60.0f, 0.0f);
        edit::PoseTime when;
        when.clip = clip;
        when.ms = static_cast<u32>((duration > 0.0f ? std::fmod(t, duration) : 0.0f) * 1000.0f);
        when.globalMs = static_cast<i32>(t * 1000.0f);
        const edit::NodePose pose = edit::PoseNodes(staged->document, 0, when, {}, /*constrain=*/false);
        if (stageNode >= pose.frame.size())
            break;
        const Matrix44f frame = pose.frame[stageNode] * toRender;
        route.push_back({frame.data[3][0], frame.data[3][1], frame.data[3][2]});
    }
    return route;
}

void EffectOverlay::BuildRibbon(edit::EditSession& session, u32 node, u32 stageNode, const edit::Basis& b,
                                renderer::model::Actor& actor, const ImVec2& pointer, bool offered) {
    renderer::RenderService& service = ctx_.app.Service();
    const renderer::SceneId scene = stage_.ViewScene();
    renderer::SceneOverlay& overlay = service.SceneAt(scene).Overlay();
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const tools::CameraProjection projection =
        tools::MakeCameraProjection(service.SceneAt(scene).Camera(), vp->Pos, vp->Size);
    const auto& payload = std::get<wem::Wc3RibbonEmitterPayload>(session.Nodes()->nodes[node].payload);
    const f32 above = PlayingValue(session, node, static_cast<u32>(wem::Wc3RibbonProperty::HeightAbove), payload.heightAbove);
    const f32 below = PlayingValue(session, node, static_cast<u32>(wem::Wc3RibbonProperty::HeightBelow), payload.heightBelow);
    // The trail life, with the dialect's floor; the gravity, which no track keys.
    const f32 life = std::max(payload.lifespan, 0.25f);
    const f32 gravity = payload.gravity;
    const u32 tool = session.EffectView().tool;
    const bool all = session.EffectView().allShapes && ctx_.app.OverlaysShown();
    const Vector4f ink{0.72f, 0.52f, 1.0f, 1.0f};
    const Vector4f faint{0.72f, 0.52f, 1.0f, 0.45f};
    const auto shapeColour = [&](u32 of) { return of == tool ? ink : faint; };
    const Vector3f down{0, 0, -1};
    const std::vector<Vector3f> route = RouteBack(stageNode, actor, 2.0f);
    f32 spread = 0.0f;
    for (const Vector3f& p : route)
        spread = std::max(spread, (p - route.front()).length());
    const bool still = spread < 1e-3f;
    const usize tailIndex = route.empty() ? 0 : std::min(static_cast<usize>(life * 60.0f), route.size() - 1);
    const Vector3f laidTail = route.empty() ? b.origin : route[tailIndex];

    std::vector<Handle> handles;
    // ① Span: the head edge, along the node's +Y.
    if (tool == 0 || all) {
        const Vector3f top = b.origin + b.y * above;
        const Vector3f bottom = b.origin - b.y * below;
        overlay.AddLine(bottom, top, shapeColour(0));
        if (tool == 0 && !edit::AxisEndOn(b.y, projection.forward)) {
            handles.push_back({Field::Above, top, {}, false, Mark::Arrow, {}, b.y});
            handles.push_back({Field::Below, bottom, {}, true, Mark::Arrow, {}, b.y * -1.0f});
        }
    }
    // ② Length: the route over the trail life solid, back to 2 s dashed.
    if (tool == 1 || all) {
        for (usize i = 1; i < route.size(); ++i)
            if (i <= tailIndex || i % 2 == 0)
                overlay.AddLine(route[i - 1], route[i], i <= tailIndex ? shapeColour(1) : faint);
        if (tool == 1) {
            if (still && gravity == 0.0f) {
                // Nothing to grab: a still ribbon without gravity lays no trail.
                ImVec2 at;
                if (tools::WorldToScreen(projection, b.origin, &at))
                    ImGui::GetBackgroundDrawList()->AddText(ImVec2(at.x + 12.0f, at.y + 8.0f), IM_COL32(240, 200, 120, 255),
                                                          T("effects.refuse.still_ribbon"));
            } else {
                const Vector3f tail = still ? b.origin + down * (gravity * life * life) : laidTail;
                handles.push_back({Field::TrailLife, tail});
            }
        }
    }
    // ③ Fall: the trail as laid (dashed) and as it hangs, joined at the tail.
    if (tool == 2 || all) {
        for (usize i = 1; i <= tailIndex && i < route.size(); ++i) {
            const f32 a0 = static_cast<f32>(i - 1) / 60.0f, a1 = static_cast<f32>(i) / 60.0f;
            if (i % 2 == 0)
                overlay.AddLine(route[i - 1], route[i], faint);
            overlay.AddLine(route[i - 1] + down * (gravity * a0 * a0), route[i] + down * (gravity * a1 * a1),
                            shapeColour(2));
        }
        Vector3f fallen = laidTail + down * (gravity * life * life);
        overlay.AddLine(laidTail, fallen, shapeColour(2));
        if (tool == 2) {
            // No fall puts the handle on the tail: 12 px below, so it can be reached.
            if ((fallen - laidTail).length() < 1e-3f)
                fallen = fallen + down * tools::WorldSizeForPixels(projection, fallen, 12.0f);
            handles.push_back({Field::Drop, fallen, {}, false, Mark::Arrow, {}, down});
        }
    }

    const i32 hot = PickHandle(handles, pointer, offered, projection);
    f32 values[static_cast<usize>(Field::Count)] = {};
    values[static_cast<u8>(Field::Above)] = above;
    values[static_cast<u8>(Field::Below)] = below;
    values[static_cast<u8>(Field::TrailLife)] = payload.lifespan;
    values[static_cast<u8>(Field::Drop)] = gravity;
    if (!dragging_) {
        grabFrame_ = b;
        grabRoute_ = still ? std::vector<Vector3f>{b.origin} : route;
        grabLife_ = life;
        grabGravity_ = gravity;
    }
    RunHandles(session, node, handles, hot, pointer, offered, projection, values);
}

f32 EffectOverlay::PlayingValue(const edit::EditSession& session, u32 node, u32 property, f32 rest) const {
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 channel = edit::PropertyChannel(document.models[model], node, property);
    if (channel == edit::kNoChannel)
        return rest;
    const wem::AnimChannel* found = document.models[model].animChannels.find(channel);
    if (!found)
        return rest;
    edit::PoseTime when;
    when.clip = edit::ClipOfSequence(document, model, stage_.Sequence());
    const f32 duration = stage_.DurationSeconds();
    when.ms = static_cast<u32>((duration > 0.0f ? std::fmod(stage_.TimeSeconds(), duration) : 0.0f) * 1000.0f);
    when.globalMs = static_cast<i32>(stage_.TimeSeconds() * 1000.0f);
    const std::vector<u8> bytes = edit::SampleChannel(document, model, *found, when);
    f32 value = rest;
    if (bytes.size() >= sizeof(f32))
        std::memcpy(&value, bytes.data(), sizeof(f32));
    return value;
}

void EffectOverlay::BuildLenses(edit::EditSession& session, u32 effect, u32 stageNode, const edit::Basis& s,
                                renderer::SceneOverlay& overlay, renderer::model::Actor& actor) {
    const u32 lenses = ctx_.app.OverlaysShown() ? session.EffectView().lenses : 0u;
    if (lenses == 0 || effect != boundsEffect_) {
        bounds_.Clear();
        boundsEffect_ = effect;
    }
    if (lenses == 0)
        return;
    ViewerApp& app = ctx_.app;
    renderer::RenderService& service = app.Service();
    const renderer::SceneId scene = stage_.ViewScene();
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const renderer::Camera& camera = service.SceneAt(scene).Camera();
    const tools::CameraProjection projection = tools::MakeCameraProjection(camera, vp->Pos, vp->Size);
    const wem::Node& node = session.Nodes()->nodes[effect];
    const auto* pre2 = std::get_if<wem::Wc3ParticleEmitter2Payload>(&node.payload);
    // A PREM's particles are models: their flights and ages, no quads or cells.
    const auto* prem = std::get_if<wem::Wc3ParticleEmitter1Payload>(&node.payload);
    const bool particles = pre2 || prem;
    const f32 lifespan = pre2 ? std::max(pre2->lifespan, 0.0f) : prem ? std::max(prem->lifespan, 0.0f) : 0.0f;
    ImDrawList* dl = ImGui::GetBackgroundDrawList();

    // Route: where the emitter went over the last lifespan (§5.4's route);
    // a ribbon's over its trail life, and 2 s back dashed.
    const f32 routeLife = particles ? lifespan : edit::EffectLifespan(node, 1.0f);
    if ((lenses & edit::kLensRoute) && routeLife > 0.0f) {
        const std::vector<Vector3f> route = RouteBack(stageNode, actor, std::max(routeLife, 2.0f));
        const usize solid = std::min(static_cast<usize>(routeLife * 60.0f), route.size());
        for (usize i = 1; i < route.size(); ++i)
            if (i <= solid || i % 2 == 0)
                overlay.AddLine(route[i - 1], route[i], i <= solid ? kRoute : Vector4f{kRoute.x, kRoute.y, kRoute.z, 0.5f});
    }

    // What the runtime holds, as far as the lenses on need it.
    const renderer::EffectKind kind = EffectStage::InspectKind(node.kind);
    const auto* ribbon = std::get_if<wem::Wc3RibbonEmitterPayload>(&node.payload);
    u32 what = 0;
    if (particles && (lenses & (edit::kLensPaths | edit::kLensAge | edit::kLensCells)))
        what |= renderer::kInspectParticles;
    if (pre2 && (lenses & edit::kLensQuads))
        what |= renderer::kInspectQuads;
    if (ribbon && (lenses & (edit::kLensEdges | edit::kLensAge | edit::kLensQuads | edit::kLensCells)))
        what |= renderer::kInspectEdges;
    const bool corn = node.kind == wem::NodeKind::Wc3CornEmitter;
    if (corn && (lenses & edit::kLensPoints))
        what |= renderer::kInspectParticles;
    if (lenses & edit::kLensBounds)
        what |= renderer::kInspectBounds;
    const i32 id = stage_.RuntimeId(effect);
    renderer::EffectInspect inspect;
    if (what == 0 || id < 0 ||
        !service.InspectEmitter(scene, actor.handle, kind, id, camera.GetViewMatrix(), what, inspect))
        return;

    // Paths: each particle's flight, birth to now solid, now to death dashed (§6.1).
    if (particles && (lenses & edit::kLensPaths)) {
        const f32 gravity =
            pre2 ? PlayingValue(session, effect, static_cast<u32>(wem::Wc3Particle2Property::Gravity), pre2->gravity)
                 : PlayingValue(session, effect, static_cast<u32>(wem::Wc3Particle1Property::Gravity), prem->gravity);
        const Vector3f zG = edit::GravityAxis(s, wem::hasFlag(node.flags, wem::NodeFlags::ModelSpace));
        const usize count = std::min(inspect.particles.size(), kMaxPaths);
        for (usize i = 0; i < count; ++i) {
            const renderer::EffectInspect::Particle& p = inspect.particles[i];
            const edit::Flightline line = edit::BackProject(p.position, p.velocity, p.age, gravity, zG);
            Vector3f prev = line.birth;
            for (int k = 1; k <= kPathSegments; ++k) {
                const Vector3f next = edit::FlightlineAt(line, gravity, zG, p.age * k / kPathSegments);
                overlay.AddLine(prev, next, kPath);
                prev = next;
            }
            const f32 left = std::max(lifespan - p.age, 0.0f);
            for (int k = 0; k < kPathSegments; k += 2) {
                const Vector3f a = edit::FlightlineAt(line, gravity, zG, p.age + left * k / kPathSegments);
                const Vector3f b = edit::FlightlineAt(line, gravity, zG, p.age + left * (k + 1) / kPathSegments);
                overlay.AddLine(a, b, Vector4f{kPath.x, kPath.y, kPath.z, 0.5f});
            }
        }
    }

    // Quads: every quad as the runtime built it, its outline c0 c1 c3 c2.
    if (lenses & edit::kLensQuads)
        for (usize q = 0; q + 5 < inspect.quads.size(); q += 6) {
            const Vector3f c[4] = {inspect.quads[q].position, inspect.quads[q + 1].position,
                                   inspect.quads[q + 3].position, inspect.quads[q + 2].position};
            for (int e = 0; e < 4; ++e)
                overlay.AddLine(c[e], c[(e + 1) % 4], kQuad);
        }

    // A ribbon's strip as the runtime holds it (§6.1): the triangles between
    // its edges, each edge thin where the tick laid it and thick where the rate
    // did, the strip coloured by age, and the one cell it shows.
    if (ribbon && !inspect.edges.empty()) {
        const f32 life = inspect.trailLife > 0.0f ? inspect.trailLife : edit::EffectLifespan(node, 0.25f);
        const usize count = inspect.edges.size();
        std::vector<ImVec2> top(count), bottom(count);
        std::vector<u8> seen(count, 0);
        for (usize e = 0; e < count; ++e)
            seen[e] = tools::WorldToScreen(projection, inspect.edges[e].top, &top[e]) &&
                      tools::WorldToScreen(projection, inspect.edges[e].bottom, &bottom[e]);
        for (usize e = 1; e < count; ++e) {
            if (lenses & edit::kLensQuads) {
                overlay.AddLine(inspect.edges[e - 1].top, inspect.edges[e].top, kQuad);
                overlay.AddLine(inspect.edges[e - 1].bottom, inspect.edges[e].bottom, kQuad);
                overlay.AddLine(inspect.edges[e - 1].top, inspect.edges[e].bottom, kQuad);
            }
            if ((lenses & edit::kLensAge) && seen[e - 1] && seen[e]) {
                const f32 age = 0.5f * (inspect.edges[e - 1].age + inspect.edges[e].age);
                Vector4f c = edit::AgeColour(age, life, 0.5f);
                c.w = 0.45f;
                dl->AddQuadFilled(top[e - 1], bottom[e - 1], bottom[e], top[e], ToU32(c));
            }
        }
        if (lenses & edit::kLensEdges)
            for (usize e = 0; e < count; ++e)
                if (seen[e])
                    dl->AddLine(top[e], bottom[e], IM_COL32(255, 255, 255, 220), inspect.edges[e].byTick ? 1.0f : 3.0f);
        if ((lenses & edit::kLensCells) && seen[0]) {
            u32 cell = ribbon->textureSlot;
            for (const wem::AnimChannel& channel : session.Document().models[session.ModelIndex()].animChannels.channels)
                if (channel.target.kind == wem::TrackTarget::Kind::Node && channel.target.node == effect &&
                    channel.target.channel == wem::Channel::TextureIndex) {
                    edit::PoseTime when;
                    when.clip = edit::ClipOfSequence(session.Document(), session.ModelIndex(), stage_.Sequence());
                    const f32 duration = stage_.DurationSeconds();
                    when.ms = static_cast<u32>((duration > 0.0f ? std::fmod(stage_.TimeSeconds(), duration) : 0.0f) *
                                               1000.0f);
                    when.globalMs = static_cast<i32>(stage_.TimeSeconds() * 1000.0f);
                    const std::vector<u8> bytes = edit::SampleChannel(session.Document(), session.ModelIndex(), channel, when);
                    if (bytes.size() >= sizeof(u32))
                        std::memcpy(&cell, bytes.data(), sizeof(u32));
                }
            char text[16];
            std::snprintf(text, sizeof(text), "%u", cell);
            dl->AddText(ImVec2(top[0].x + 6.0f, top[0].y - 14.0f), IM_COL32(255, 255, 255, 230), text);
        }
    }

    // Points: a PopcornFX effect's particles where they were last drawn,
    // coloured by layer (the panel's list is the legend).
    if (corn && (lenses & edit::kLensPoints)) {
        constexpr usize kMaxPoints = 4096;
        usize drawn = 0;
        for (usize l = 0; l < inspect.layers.size(); ++l) {
            const ImU32 colour = ToU32(edit::LayerColour(static_cast<u32>(l)));
            for (const Vector3f& p : inspect.layers[l].points) {
                if (drawn++ >= kMaxPoints)
                    break;
                ImVec2 at;
                if (tools::WorldToScreen(projection, p, &at))
                    dl->AddCircleFilled(at, 2.0f, colour);
            }
        }
    }

    // Bounds: the box every particle touched over the last cycle.
    if ((lenses & edit::kLensBounds) && inspect.hasBounds) {
        const f64 now = ImGui::GetTime();
        const f32 duration = stage_.DurationSeconds();
        bounds_.Add(now, inspect.boundsMin, inspect.boundsMax);
        bounds_.Trim(now, static_cast<f64>(duration > 0.0f ? duration : std::max(lifespan, 1.0f)));
        Vector3f lo, hi;
        if (bounds_.Union(lo, hi))
            Box(overlay, lo, hi, kBounds);
    }

    // Age and Cells: a dot per particle by its life phase, with an arc for
    // its age; the cell its head shows beside it.
    if (particles && (lenses & (edit::kLensAge | edit::kLensCells)))
        for (const renderer::EffectInspect::Particle& p : inspect.particles) {
            ImVec2 at;
            if (!tools::WorldToScreen(projection, p.position, &at))
                continue;
            if (lenses & edit::kLensAge) {
                const ImU32 colour = ToU32(edit::AgeColour(p.age, lifespan, pre2 ? pre2->time : 0.5f));
                dl->AddCircleFilled(at, 3.0f, colour);
                const f32 u = lifespan > 0.0f ? std::clamp(p.age / lifespan, 0.0f, 1.0f) : 0.0f;
                dl->PathArcTo(at, 6.0f, -kPi * 0.5f, -kPi * 0.5f + u * 2.0f * kPi, 16);
                dl->PathStroke(colour, 0, 1.5f);
            }
            if (pre2 && (lenses & edit::kLensCells)) {
                char text[12];
                std::snprintf(text, sizeof(text), "%d", p.headCell);
                dl->AddText(ImVec2(at.x + 6.0f, at.y - 14.0f), IM_COL32(255, 255, 255, 220), text);
            }
        }
}

} // namespace whiteout::flakes

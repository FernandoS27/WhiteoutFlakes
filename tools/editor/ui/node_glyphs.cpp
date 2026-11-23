#include "ui/node_glyphs.h"

#include <cmath>
#include <variant>

namespace whiteout::flakes::ui {

namespace {

namespace wem = ::whiteout::models::wem;

constexpr f32 kPi = 3.14159265358979323846f;

/// A bone as the viewport draws one, seen flat: a fin from the joint out to its
/// widest a fifth of the way along, and in to the tip.
void DrawBoneIcon(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const ImVec2 joint(c.x - s * 0.36f, c.y + s * 0.36f);
    const ImVec2 tip(c.x + s * 0.36f, c.y - s * 0.36f);
    const ImVec2 along((tip.x - joint.x) * 0.2f, (tip.y - joint.y) * 0.2f);
    const f32 w = s * 0.13f;
    const ImVec2 ring(joint.x + along.x, joint.y + along.y);
    const ImVec2 fin[4] = {joint, ImVec2(ring.x - w, ring.y - w), tip, ImVec2(ring.x + w, ring.y + w)};
    dl->AddPolyline(fin, 4, col, ImDrawFlags_Closed, 1.4f);
    dl->AddCircleFilled(joint, s * 0.09f, col, 0);
}

/// A camera as the viewport draws one, from the side and facing right: the lens
/// flaring out to the eye, the body, and the two reels on top. The proportions
/// are node_shapes' `CameraBody`, in units of @p k.
void DrawCameraIcon(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 k = s * 0.36f;
    const f32 eye = c.x + k;
    const f32 mid = c.y + k * 0.33f; // the reels stand above, so the body sits low
    const ImVec2 lens[4] = {ImVec2(eye, mid - k * 0.42f), ImVec2(eye, mid + k * 0.42f),
                            ImVec2(eye - k * 0.6f, mid + k * 0.24f),
                            ImVec2(eye - k * 0.6f, mid - k * 0.24f)};
    dl->AddPolyline(lens, 4, col, ImDrawFlags_Closed, 1.4f);
    dl->AddRect(ImVec2(eye - k * 2.0f, mid - k * 0.5f), ImVec2(eye - k * 0.6f, mid + k * 0.5f), col,
                0.0f, 0, 1.4f);
    for (const f32 along : {0.95f, 1.65f})
        dl->AddCircle(ImVec2(eye - k * along, mid - k * 0.83f), k * 0.33f, col, 0, 1.4f);
}

/// A PopcornFX emitter as the viewport's burst, flat: a jagged star round a
/// core, the shock ring the body draws in the node's plane.
void DrawBlastIcon(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    constexpr i32 kPoints = 8;
    ImVec2 star[kPoints * 2];
    for (i32 i = 0; i < kPoints * 2; ++i) {
        const f32 a = -kPi * 0.5f + static_cast<f32>(i) * kPi / static_cast<f32>(kPoints);
        const f32 r = s * ((i % 2 == 0) ? 0.44f : 0.22f);
        star[i] = ImVec2(c.x + std::cos(a) * r, c.y + std::sin(a) * r);
    }
    dl->AddPolyline(star, kPoints * 2, col, ImDrawFlags_Closed, 1.3f);
    dl->AddCircleFilled(c, s * 0.1f, col, 0);
}

/// A particle emitter 1 as the viewport's spray, from the side: the nozzle at
/// the bottom, the cone opening up from it and droplets in it.
void DrawSprayIcon(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const ImVec2 mouth(c.x, c.y + s * 0.18f);
    dl->AddRect(ImVec2(c.x - s * 0.08f, mouth.y), ImVec2(c.x + s * 0.08f, c.y + s * 0.42f), col, 0.0f, 0,
                1.3f);
    dl->AddLine(mouth, ImVec2(c.x - s * 0.38f, c.y - s * 0.38f), col, 1.3f);
    dl->AddLine(mouth, ImVec2(c.x + s * 0.38f, c.y - s * 0.38f), col, 1.3f);
    const ImVec2 drops[4] = {ImVec2(c.x, c.y - s * 0.3f), ImVec2(c.x - s * 0.15f, c.y - s * 0.1f),
                             ImVec2(c.x + s * 0.16f, c.y - s * 0.2f), ImVec2(c.x + s * 0.04f, c.y + s * 0.02f)};
    for (const ImVec2& drop : drops)
        dl->AddCircleFilled(drop, s * 0.055f, col, 0);
}

/// A projector casting its image: the lens above, two parallel rays down (a
/// box casts straight, unlike a spot light's cone), and the ground they land
/// on, seen at a slant, with the image filled in it.
void DrawProjectorIcon(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    dl->AddRect(ImVec2(c.x - s * 0.24f, c.y - s * 0.42f), ImVec2(c.x + s * 0.24f, c.y - s * 0.3f), col, 0.0f, 0,
                1.4f);
    for (const f32 x : {-0.16f, 0.16f})
        dl->AddLine(ImVec2(c.x + s * x, c.y - s * 0.3f), ImVec2(c.x + s * x, c.y + s * 0.2f), col, 1.3f);
    const f32 ground = c.y + s * 0.26f;
    dl->AddQuad(ImVec2(c.x - s * 0.44f, ground), ImVec2(c.x, ground - s * 0.16f), ImVec2(c.x + s * 0.44f, ground),
                ImVec2(c.x, ground + s * 0.16f), col, 1.3f);
    dl->AddQuadFilled(ImVec2(c.x - s * 0.22f, ground), ImVec2(c.x, ground - s * 0.08f),
                      ImVec2(c.x + s * 0.22f, ground), ImVec2(c.x, ground + s * 0.08f), col);
}

/// A FaceFX actor as the viewport draws one, from the front: the head's
/// outline, two eyes and an open mouth.
void DrawFaceIcon(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    dl->AddEllipse(c, ImVec2(s * 0.3f, s * 0.38f), col, 0.0f, 0, 1.4f);
    dl->AddEllipse(ImVec2(c.x, c.y + s * 0.17f), ImVec2(s * 0.11f, s * 0.07f), col, 0.0f, 0, 1.2f);
    for (const f32 eye : {-0.12f, 0.12f})
        dl->AddCircleFilled(ImVec2(c.x + s * eye, c.y - s * 0.1f), s * 0.045f, col, 0);
}

/// A light of @p kind: the bulb, and how it throws. Rays all round for an omni
/// light, falling side by side for a directional one, a cone for a spot, and
/// none for an ambient light, which has a glow and no source to point from.
void DrawLightSymbol(ImDrawList* dl, wem::LightKind kind, ImVec2 c, f32 size, ImU32 col) {
    dl->AddCircleFilled(c, size * 0.55f, col, 0);
    switch (kind) {
    case wem::LightKind::Directional:
        for (const f32 across : {-0.9f, 0.0f, 0.9f}) {
            const ImVec2 from(c.x + across * size, c.y + size * (across == 0.0f ? 0.85f : 0.55f));
            const ImVec2 to(from.x, c.y + size * 1.9f);
            dl->AddLine(from, to, col, 1.3f);
            dl->AddLine(to, ImVec2(to.x - size * 0.22f, to.y - size * 0.3f), col, 1.3f);
            dl->AddLine(to, ImVec2(to.x + size * 0.22f, to.y - size * 0.3f), col, 1.3f);
        }
        return;
    case wem::LightKind::Spot:
        dl->AddLine(c, ImVec2(c.x - size * 1.1f, c.y + size * 1.8f), col, 1.3f);
        dl->AddLine(c, ImVec2(c.x + size * 1.1f, c.y + size * 1.8f), col, 1.3f);
        dl->AddEllipse(ImVec2(c.x, c.y + size * 1.8f), ImVec2(size * 1.1f, size * 0.3f), col, 0.0f, 0, 1.3f);
        return;
    case wem::LightKind::Ambient:
        dl->AddCircle(c, size * 1.15f, col, 0, 1.3f);
        return;
    case wem::LightKind::Omni:
        break;
    }
    for (i32 i = 0; i < 8; ++i) {
        const f32 a = static_cast<f32>(i) * (kPi / 4.0f);
        const f32 dx = std::cos(a);
        const f32 dy = std::sin(a);
        dl->AddLine(ImVec2(c.x + dx * size * 0.8f, c.y + dy * size * 0.8f),
                    ImVec2(c.x + dx * size * 1.5f, c.y + dy * size * 1.5f), col, 1.3f);
    }
}

/// What an event plays, in the event's diamond: a speaker for a sound, a blot
/// for a splat, a sole and its toes for a footprint, a spark for a spawn.
void DrawEventSymbol(ImDrawList* dl, EventCue cue, ImVec2 c, f32 size, ImU32 col) {
    const f32 s = size;
    switch (cue) {
    case EventCue::Sound: {
        const ImVec2 horn[6] = {ImVec2(c.x - s * 0.95f, c.y - s * 0.3f), ImVec2(c.x - s * 0.5f, c.y - s * 0.3f),
                                ImVec2(c.x, c.y - s * 0.75f),            ImVec2(c.x, c.y + s * 0.75f),
                                ImVec2(c.x - s * 0.5f, c.y + s * 0.3f),  ImVec2(c.x - s * 0.95f, c.y + s * 0.3f)};
        dl->AddPolyline(horn, 6, col, ImDrawFlags_Closed, 1.4f);
        for (const f32 r : {0.55f, 1.0f}) {
            dl->PathArcTo(ImVec2(c.x + s * 0.15f, c.y), s * r, -0.75f, 0.75f, 8);
            dl->PathStroke(col, 0, 1.4f);
        }
        return;
    }
    case EventCue::Splat: {
        // A blot: a lobed outline, and the drops thrown clear of it.
        constexpr i32 kLobes = 14;
        ImVec2 blot[kLobes];
        for (i32 i = 0; i < kLobes; ++i) {
            const f32 a = static_cast<f32>(i) * 2.0f * kPi / kLobes;
            const f32 r = s * ((i % 2 == 0) ? 0.85f : 0.5f);
            blot[i] = ImVec2(c.x + std::cos(a) * r, c.y + std::sin(a) * r * 0.8f);
        }
        dl->AddPolyline(blot, kLobes, col, ImDrawFlags_Closed, 1.4f);
        dl->AddCircleFilled(ImVec2(c.x + s * 1.15f, c.y - s * 0.6f), s * 0.16f, col, 0);
        dl->AddCircleFilled(ImVec2(c.x - s * 1.1f, c.y + s * 0.65f), s * 0.13f, col, 0);
        return;
    }
    case EventCue::Footprint:
        dl->AddEllipse(ImVec2(c.x, c.y + s * 0.3f), ImVec2(s * 0.5f, s * 0.75f), col, 0.0f, 0, 1.4f);
        for (const f32 toe : {-0.55f, 0.0f, 0.55f})
            dl->AddCircleFilled(ImVec2(c.x + s * toe, c.y - s * (toe == 0.0f ? 0.95f : 0.8f)), s * 0.17f, col,
                                0);
        return;
    case EventCue::Spawn: {
        // A four-pointed spark: something appearing.
        const ImVec2 spark[8] = {ImVec2(c.x, c.y - s * 1.1f),         ImVec2(c.x + s * 0.25f, c.y - s * 0.25f),
                                 ImVec2(c.x + s * 1.1f, c.y),         ImVec2(c.x + s * 0.25f, c.y + s * 0.25f),
                                 ImVec2(c.x, c.y + s * 1.1f),         ImVec2(c.x - s * 0.25f, c.y + s * 0.25f),
                                 ImVec2(c.x - s * 1.1f, c.y),         ImVec2(c.x - s * 0.25f, c.y - s * 0.25f)};
        dl->AddPolyline(spark, 8, col, ImDrawFlags_Closed, 1.4f);
        return;
    }
    case EventCue::Other:
        break;
    }
    const ImVec2 diamond[4] = {ImVec2(c.x, c.y - s), ImVec2(c.x + s, c.y), ImVec2(c.x, c.y + s),
                               ImVec2(c.x - s, c.y)};
    dl->AddPolyline(diamond, 4, col, ImDrawFlags_Closed, 1.6f);
}

} // namespace

EventCue EventCueOf(const wem::Node& node) {
    const auto* event = std::get_if<wem::EventPayload>(&node.payload);
    // One that says no category is read as its file spells it.
    wem::EventCategory category = event ? event->category : wem::EventCategory::None;
    if (category == wem::EventCategory::None)
        category = wem::ParseEventObjectName(node.name).category;
    switch (category) {
    case wem::EventCategory::Sound:
        return EventCue::Sound;
    case wem::EventCategory::Splat:
    case wem::EventCategory::UberSplat:
        return EventCue::Splat;
    case wem::EventCategory::Footprint:
        return EventCue::Footprint;
    case wem::EventCategory::SpawnModel:
        return EventCue::Spawn;
    default:
        break;
    }
    return EventCue::Other;
}

void DrawNodeSymbol(ImDrawList* dl, const wem::Node& node, ImVec2 at, f32 size, ImU32 col) {
    if (const auto* light = std::get_if<wem::LightPayload>(&node.payload); light && node.kind == wem::NodeKind::Light)
        DrawLightSymbol(dl, light->kind, at, size, col);
    else if (node.kind == wem::NodeKind::Event)
        DrawEventSymbol(dl, EventCueOf(node), at, size, col);
    else
        DrawNodeSymbol(dl, node.kind, at, size, col);
}

void DrawNodeSymbol(ImDrawList* dl, wem::NodeKind kind, ImVec2 at, f32 size, ImU32 col) {
    const ImVec2 c = at;
    if (kind == wem::NodeKind::Light) {
        DrawLightSymbol(dl, wem::LightKind::Omni, c, size, col);
        return;
    }
    if (kind == wem::NodeKind::ForceField) {
        // What it does to a particle: a ring, and the push out of it.
        dl->AddCircle(c, size * 0.7f, col, 0, 1.4f);
        for (i32 i = 0; i < 4; ++i) {
            const f32 a = kPi * 0.25f + static_cast<f32>(i) * kPi * 0.5f;
            const ImVec2 d(std::cos(a), std::sin(a));
            const ImVec2 tip(c.x + d.x * size * 1.55f, c.y + d.y * size * 1.55f);
            dl->AddLine(ImVec2(c.x + d.x * size * 0.95f, c.y + d.y * size * 0.95f), tip, col, 1.4f);
            dl->AddLine(tip, ImVec2(tip.x - (d.x + d.y) * size * 0.3f, tip.y - (d.y - d.x) * size * 0.3f), col, 1.4f);
            dl->AddLine(tip, ImVec2(tip.x - (d.x - d.y) * size * 0.3f, tip.y - (d.y + d.x) * size * 0.3f), col, 1.4f);
        }
        return;
    }
    if (kind == wem::NodeKind::VertexWarp) {
        // A ring bent out of round, which is what it does to what passes.
        constexpr i32 kSteps = 24;
        ImVec2 ring[kSteps];
        for (i32 i = 0; i < kSteps; ++i) {
            const f32 a = static_cast<f32>(i) * 2.0f * kPi / kSteps;
            const f32 r = size * (1.1f + 0.22f * std::sin(a * 4.0f));
            ring[i] = ImVec2(c.x + std::cos(a) * r, c.y + std::sin(a) * r);
        }
        dl->AddPolyline(ring, kSteps, col, ImDrawFlags_Closed, 1.4f);
        dl->AddCircle(c, size * 0.4f, col, 0, 1.2f);
        return;
    }
    if (wem::IsParticleEmitterKind(kind)) {
        for (i32 i = 0; i < 4; ++i) {
            const f32 a = -kPi * 0.5f + (static_cast<f32>(i) - 1.5f) * 0.35f;
            const f32 dx = std::cos(a);
            const f32 dy = std::sin(a);
            dl->AddLine(c, ImVec2(c.x + dx * size * 1.6f, c.y + dy * size * 1.6f), col, 1.6f);
        }
        return;
    }
    if (wem::IsRibbonEmitterKind(kind)) {
        for (i32 i = 0; i < 8; ++i) {
            const f32 t0 = static_cast<f32>(i) / 8.0f;
            const f32 t1 = static_cast<f32>(i + 1) / 8.0f;
            const auto curve = [&](f32 t) {
                return ImVec2(c.x + (t - 0.5f) * size * 3.0f, c.y + std::sin(t * kPi * 2.0f) * size * 0.7f);
            };
            dl->AddLine(curve(t0), curve(t1), col, 1.6f);
        }
        return;
    }
    if (kind == wem::NodeKind::Event) {
        DrawEventSymbol(dl, EventCue::Other, c, size, col);
        return;
    }
}

void DrawNodeIcon(ImDrawList* dl, wem::NodeKind kind, ImVec2 centre, f32 side, ImU32 col) {
    const ImVec2 c = centre;
    const f32 s = side;
    switch (kind) {
    case wem::NodeKind::Bone:
        DrawBoneIcon(dl, c, s, col);
        return;
    case wem::NodeKind::Helper:
        // The dummy's box.
        dl->AddRect(ImVec2(c.x - s * 0.3f, c.y - s * 0.3f), ImVec2(c.x + s * 0.3f, c.y + s * 0.3f), col,
                    0.0f, 0, 1.4f);
        return;
    case wem::NodeKind::Attachment: {
        // The cone from the side: square end at the node, point down +X.
        const ImVec2 cone[3] = {ImVec2(c.x - s * 0.3f, c.y - s * 0.28f), ImVec2(c.x + s * 0.34f, c.y),
                                ImVec2(c.x - s * 0.3f, c.y + s * 0.28f)};
        dl->AddPolyline(cone, 3, col, ImDrawFlags_Closed, 1.4f);
        return;
    }
    case wem::NodeKind::Camera:
        DrawCameraIcon(dl, c, s, col);
        return;
    case wem::NodeKind::Wc3CornEmitter:
        DrawBlastIcon(dl, c, s, col);
        return;
    case wem::NodeKind::Wc3ParticleEmitter1:
        DrawSprayIcon(dl, c, s, col);
        return;
    case wem::NodeKind::Wc3FaceFx:
        DrawFaceIcon(dl, c, s, col);
        return;
    case wem::NodeKind::Projector:
        DrawProjectorIcon(dl, c, s, col);
        return;
    case wem::NodeKind::CollisionShape:
        // A wire sphere: its outline and its equator.
        dl->AddCircle(c, s * 0.32f, col, 0, 1.4f);
        dl->AddEllipse(c, ImVec2(s * 0.32f, s * 0.11f), col, 0.0f, 0, 1.1f);
        return;
    default:
        break;
    }
    // Every other kind is its viewport symbol, recentred: the fan hangs above
    // the point it springs from.
    const f32 size = s * 0.32f;
    ImVec2 at = c;
    if (wem::IsParticleEmitterKind(kind))
        at.y += size * 0.8f;
    DrawNodeSymbol(dl, kind, at, size, col);
}

} // namespace whiteout::flakes::ui

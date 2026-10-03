#include "ui/node_glyphs.h"

#include <cmath>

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

} // namespace

void DrawNodeSymbol(ImDrawList* dl, wem::NodeKind kind, ImVec2 at, f32 size, ImU32 col) {
    const ImVec2 c = at;
    if (kind == wem::NodeKind::Light) {
        dl->AddCircleFilled(c, size * 0.55f, col, 0);
        for (i32 i = 0; i < 8; ++i) {
            const f32 a = static_cast<f32>(i) * (kPi / 4.0f);
            const f32 dx = std::cos(a);
            const f32 dy = std::sin(a);
            dl->AddLine(ImVec2(c.x + dx * size * 0.8f, c.y + dy * size * 0.8f),
                        ImVec2(c.x + dx * size * 1.5f, c.y + dy * size * 1.5f), col, 1.3f);
        }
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
        const ImVec2 diamond[4] = {ImVec2(c.x, c.y - size), ImVec2(c.x + size, c.y), ImVec2(c.x, c.y + size),
                                   ImVec2(c.x - size, c.y)};
        dl->AddPolyline(diamond, 4, col, ImDrawFlags_Closed, 1.6f);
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

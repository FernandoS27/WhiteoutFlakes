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
    if (kind == wem::NodeKind::Camera) {
        const ImVec2 wedge[3] = {ImVec2(c.x - size, c.y - size * 0.8f), ImVec2(c.x + size * 1.3f, c.y),
                                 ImVec2(c.x - size, c.y + size * 0.8f)};
        dl->AddPolyline(wedge, 3, col, ImDrawFlags_Closed, 1.6f);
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
    case wem::NodeKind::CollisionShape:
        // A wire sphere: its outline and its equator.
        dl->AddCircle(c, s * 0.32f, col, 0, 1.4f);
        dl->AddEllipse(c, ImVec2(s * 0.32f, s * 0.11f), col, 0.0f, 0, 1.1f);
        return;
    default:
        break;
    }
    // Every other kind is its viewport symbol, recentred: the fan hangs above
    // the point it springs from and the camera's wedge runs long to the right.
    const f32 size = s * 0.32f;
    ImVec2 at = c;
    if (wem::IsParticleEmitterKind(kind))
        at.y += size * 0.8f;
    else if (kind == wem::NodeKind::Camera)
        at.x -= size * 0.15f;
    DrawNodeSymbol(dl, kind, at, size, col);
}

} // namespace whiteout::flakes::ui

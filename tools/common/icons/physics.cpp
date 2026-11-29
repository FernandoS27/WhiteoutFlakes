// The Physics workspace's glyphs. Drawn for DrawIcon (draw_icon.cpp) on the grid
// in glyphs.h.

#include "glyphs.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>

namespace whiteout::flakes::ui::glyphs {

// ---- The Physics workspace's shapes, joints and tools (EDIT_MODE_PHYSICS_REDESIGN.md §10) ----

void DrawPhysicsGlyph(ImDrawList* dl, Icon icon, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    const f32 dot = th * 1.5f;
    const auto at = [&](f32 x, f32 y) { return ImVec2(c.x + r * x, c.y + r * y); };
    const auto capsule = [&](ImVec2 a, ImVec2 b, f32 w, ImU32 ink) {
        dl->AddLine(a, b, ink, w * 2.0f);
        dl->AddCircleFilled(a, w, ink);
        dl->AddCircleFilled(b, w, ink);
    };
    switch (icon) {
    case Icon::Physics: {
        // Newton's cradle, the end ball swung out: physics' own picture, and
        // like nothing else on the rail. A ball on its arc read as a hook.
        // Big touching balls on short faint strings: small ones ran together
        // into a comb, and heavy strings made the row read as beamed notes.
        constexpr f32 kBall = 0.28f;
        constexpr f32 kFirst = 0.0f;
        constexpr f32 kBar = -0.75f;
        constexpr f32 kRest = 0.6f;
        const ImU32 string = Fade(col, 0.6f);
        dl->AddLine(at(kFirst - 2.0f * kBall - 0.12f, kBar), at(kFirst + 4.0f * kBall + 0.12f, kBar), col, th * 1.1f);
        for (i32 k = 0; k < 3; ++k) {
            const f32 x = kFirst + 2.0f * kBall * static_cast<f32>(k);
            dl->AddLine(at(x, kBar), at(x, kRest), string, th * 0.5f);
            dl->AddCircleFilled(at(x, kRest), r * kBall, col);
        }
        // Swung 25 degrees on a string as long as the others.
        const f32 pivot = kFirst - 2.0f * kBall;
        const f32 len = kRest - kBar;
        const ImVec2 swung = at(pivot - len * 0.4226f, kBar + len * 0.9063f);
        dl->AddLine(at(pivot, kBar), swung, string, th * 0.5f);
        dl->AddCircleFilled(swung, r * kBall, col);
        break;
    }
    case Icon::BodyChain:
        // Apart, so the joint shows: overlapped, the three ran into one stroke.
        capsule(at(-0.56f, -0.81f), at(-0.27f, -0.53f), r * 0.19f, col);
        dl->AddCircleFilled(at(0.14f, -0.12f), r * 0.14f, col);
        capsule(at(0.38f, 0.41f), at(0.55f, 0.77f), r * 0.19f, Fade(col, 0.75f));
        break;
    case Icon::Fracture: {
        // PhysBox's box, cracked: each half its own outline, so the gap reads.
        const auto p = [&](f32 x, f32 y, f32 dx) { return at((x + dx) * 0.86f - 0.06f, y * 0.86f + 0.04f); };
        constexpr f32 kApart = 0.16f;
        const ImVec2 left[] = {p(-0.85f, -0.4f, 0), p(-0.4f, -0.85f, 0), p(0.2f, -0.85f, 0), p(0.02f, -0.62f, 0),
                               p(-0.2f, -0.4f, 0), p(-0.34f, 0.05f, 0), p(-0.06f, 0.35f, 0), p(-0.22f, 0.85f, 0),
                               p(-0.85f, 0.85f, 0)};
        const ImVec2 right[] = {p(0.2f, -0.85f, kApart),  p(0.85f, -0.85f, kApart), p(0.85f, 0.4f, kApart),
                                p(0.4f, 0.85f, kApart),   p(-0.22f, 0.85f, kApart), p(-0.06f, 0.35f, kApart),
                                p(-0.34f, 0.05f, kApart), p(-0.2f, -0.4f, kApart),  p(0.02f, -0.62f, kApart)};
        dl->AddConcavePolyFilled(left, IM_ARRAYSIZE(left), Fade(col, 0.25f));
        dl->AddConcavePolyFilled(right, IM_ARRAYSIZE(right), Fade(col, 0.25f));
        dl->AddPolyline(left, IM_ARRAYSIZE(left), col, ImDrawFlags_Closed, th);
        dl->AddPolyline(right, IM_ARRAYSIZE(right), col, ImDrawFlags_Closed, th);
        // The box's front edges, where the halves' outlines leave them out.
        dl->AddLine(p(-0.85f, -0.4f, 0), p(-0.2f, -0.4f, 0), col, th);
        dl->AddLine(p(-0.2f, -0.4f, kApart), p(0.4f, -0.4f, kApart), col, th);
        dl->AddLine(p(0.4f, -0.4f, kApart), p(0.85f, -0.85f, kApart), col, th);
        dl->AddLine(p(0.4f, -0.4f, kApart), p(0.4f, 0.85f, kApart), col, th);
        break;
    }
    case Icon::SoftBody: {
        // A blob sagging on the floor: flat under, bulged to one side.
        ImVec2 blob[28];
        for (int i = 0; i < 28; ++i) {
            const f32 a = 6.2831853f * static_cast<f32>(i) / 28.0f;
            const f32 x = std::cos(a), y = std::sin(a);
            const f32 swell = 0.80f + 0.10f * std::cos(3.0f * a + 0.6f) + 0.07f * x;
            // Squashed where it rests.
            blob[i] = at(x * swell, std::min(y * swell * 0.92f + 0.06f, 0.74f));
        }
        dl->AddConcavePolyFilled(blob, IM_ARRAYSIZE(blob), Fade(col, 0.25f));
        dl->AddPolyline(blob, IM_ARRAYSIZE(blob), col, ImDrawFlags_Closed, th);
        // The highlight, up and to the left.
        dl->PathArcTo(at(-0.12f, -0.08f), r * 0.46f, 3.45f, 4.45f, 8);
        dl->PathStroke(Fade(col, 0.8f), 0, th);
        break;
    }
    case Icon::Sphere:
        dl->AddCircle(c, r * 0.9f, col, 24, th);
        dl->AddEllipse(c, ImVec2(r * 0.9f, r * 0.32f), Fade(col, 0.55f), 0.0f, 24, th * 0.8f);
        break;
    case Icon::PhysBox: {
        const ImVec2 f[4] = {at(-0.85f, -0.4f), at(0.4f, -0.4f), at(0.4f, 0.85f), at(-0.85f, 0.85f)};
        const ImVec2 b[4] = {at(-0.4f, -0.85f), at(0.85f, -0.85f), at(0.85f, 0.4f), at(-0.4f, 0.4f)};
        dl->AddQuadFilled(f[0], f[1], f[2], f[3], Fade(col, 0.25f));
        dl->AddQuad(f[0], f[1], f[2], f[3], col, th);
        dl->AddLine(f[0], b[0], col, th);
        dl->AddLine(f[1], b[1], col, th);
        dl->AddLine(f[2], b[2], col, th);
        dl->AddLine(b[0], b[1], col, th);
        dl->AddLine(b[1], b[2], col, th);
        dl->AddLine(f[3], b[3], Fade(col, 0.45f), th * 0.8f);
        break;
    }
    case Icon::Cylinder:
        dl->AddEllipse(at(0.0f, -0.65f), ImVec2(r * 0.7f, r * 0.25f), col, 0.0f, 20, th);
        dl->PathArcTo(at(0.0f, 0.65f), r * 0.7f, 0.0f, 3.14159265f, 12);
        dl->PathStroke(col, 0, th);
        dl->AddLine(at(-0.7f, -0.65f), at(-0.7f, 0.65f), col, th);
        dl->AddLine(at(0.7f, -0.65f), at(0.7f, 0.65f), col, th);
        break;
    case Icon::Hull: {
        const ImVec2 p[6] = {at(-0.3f, -0.9f), at(0.6f, -0.6f), at(0.9f, 0.2f), at(0.3f, 0.85f), at(-0.7f, 0.6f),
                             at(-0.9f, -0.2f)};
        dl->AddConvexPolyFilled(p, 6, Fade(col, 0.25f));
        dl->AddPolyline(p, 6, col, ImDrawFlags_Closed, th);
        dl->AddLine(p[0], at(0.05f, 0.05f), Fade(col, 0.55f), th * 0.8f);
        dl->AddLine(p[2], at(0.05f, 0.05f), Fade(col, 0.55f), th * 0.8f);
        dl->AddLine(p[4], at(0.05f, 0.05f), Fade(col, 0.55f), th * 0.8f);
        break;
    }
    case Icon::TriMesh: {
        const ImVec2 a = at(0.0f, -0.85f), b = at(0.9f, 0.7f), d = at(-0.9f, 0.7f);
        dl->AddTriangle(a, b, d, col, th);
        const ImVec2 m = at(0.0f, 0.2f);
        for (const ImVec2 corner : {a, b, d})
            dl->AddLine(corner, m, Fade(col, 0.6f), th * 0.8f);
        dl->AddCircleFilled(m, dot, col);
        break;
    }
    case Icon::ConeTwist: {
        const ImVec2 apex = at(-0.85f, 0.0f);
        dl->AddLine(apex, at(0.6f, -0.75f), col, th);
        dl->AddLine(apex, at(0.6f, 0.75f), col, th);
        dl->AddEllipse(at(0.6f, 0.0f), ImVec2(r * 0.25f, r * 0.75f), col, 0.0f, 20, th);
        dl->AddLine(apex, at(1.0f, 0.0f), Fade(col, 0.5f), th * 0.8f);
        dl->AddCircleFilled(apex, dot, col);
        break;
    }
    case Icon::JointHinge: {
        const ImVec2 pin = at(-0.2f, 0.4f);
        dl->AddLine(pin, at(0.9f, 0.4f), col, th * 1.8f);
        dl->AddLine(pin, at(0.45f, -0.75f), col, th * 1.8f);
        dl->PathArcTo(pin, r * 0.65f, -1.05f, 0.0f, 10);
        dl->PathStroke(Fade(col, 0.6f), 0, th);
        dl->AddCircleFilled(pin, r * 0.28f, col);
        break;
    }
    case Icon::JointBall:
        dl->AddCircleFilled(at(0.0f, -0.2f), r * 0.5f, col);
        dl->PathArcTo(at(0.0f, -0.2f), r * 0.8f, 0.35f, 2.79f, 14);
        dl->PathStroke(col, 0, th * 1.4f);
        dl->AddLine(at(0.0f, 0.6f), at(0.0f, 0.95f), col, th * 1.6f);
        break;
    case Icon::JointWeld:
        dl->AddLine(at(-0.95f, 0.35f), at(0.35f, 0.35f), col, th * 2.0f);
        dl->AddLine(at(-0.35f, -0.35f), at(0.95f, -0.35f), col, th * 2.0f);
        dl->AddLine(at(-0.25f, -0.7f), at(0.25f, 0.7f), Fade(col, 0.7f), th);
        dl->AddLine(at(0.25f, -0.7f), at(-0.25f, 0.7f), Fade(col, 0.7f), th);
        break;
    case Icon::JointSlider:
        dl->AddLine(at(-1.0f, 0.55f), at(1.0f, 0.55f), col, th);
        dl->AddRectFilled(at(-0.35f, -0.1f), at(0.35f, 0.45f), col);
        Arrow(dl, at(-0.45f, -0.55f), at(-0.95f, -0.55f), th, th * 3.0f, col);
        Arrow(dl, at(0.45f, -0.55f), at(0.95f, -0.55f), th, th * 3.0f, col);
        break;
    case Icon::JointDistance: {
        dl->AddCircleFilled(at(-0.85f, 0.0f), dot * 1.6f, col);
        dl->AddCircleFilled(at(0.85f, 0.0f), dot * 1.6f, col);
        ImVec2 points[8];
        for (int k = 0; k < 8; ++k)
            points[k] = at(-0.6f + 1.2f * static_cast<f32>(k) / 7.0f, (k == 0 || k == 7) ? 0.0f : (k % 2 ? -0.35f : 0.35f));
        dl->AddPolyline(points, 8, col, 0, th);
        break;
    }
    case Icon::Padlock:
        dl->AddRectFilled(at(-0.7f, -0.05f), at(0.7f, 0.9f), col, r * 0.12f);
        dl->PathArcTo(at(0.0f, -0.1f), r * 0.45f, 3.14159265f, 6.2831853f, 12);
        dl->PathStroke(col, 0, th * 1.4f);
        dl->AddLine(at(-0.45f, -0.1f), at(-0.45f, 0.0f), col, th * 1.4f);
        dl->AddLine(at(0.45f, -0.1f), at(0.45f, 0.0f), col, th * 1.4f);
        break;
    case Icon::Ragdoll: {
        const f32 w = r * 0.15f;
        dl->AddCircleFilled(at(0.0f, -0.75f), r * 0.24f, col);
        capsule(at(0.0f, -0.4f), at(0.0f, 0.2f), w, col);
        capsule(at(-0.2f, -0.3f), at(-0.8f, 0.05f), w, Fade(col, 0.8f));
        capsule(at(0.2f, -0.3f), at(0.8f, -0.55f), w, Fade(col, 0.8f));
        capsule(at(-0.12f, 0.45f), at(-0.45f, 0.95f), w, Fade(col, 0.8f));
        capsule(at(0.12f, 0.45f), at(0.55f, 0.85f), w, Fade(col, 0.8f));
        break;
    }
    case Icon::PickBones: {
        const ImVec2 a = at(-0.8f, 0.6f), b = at(-0.1f, -0.1f), d = at(0.8f, -0.6f);
        dl->AddLine(a, b, Fade(col, 0.6f), th);
        dl->AddLine(b, d, Fade(col, 0.6f), th);
        for (const ImVec2 p : {a, b, d})
            dl->AddCircleFilled(p, dot * 1.7f, col);
        break;
    }
    case Icon::PickBodies:
        capsule(at(-0.55f, 0.55f), at(0.55f, -0.55f), r * 0.38f, col);
        break;
    case Icon::PickJoints: {
        const ImVec2 d[4] = {at(0.0f, -0.8f), at(0.8f, 0.0f), at(0.0f, 0.8f), at(-0.8f, 0.0f)};
        dl->AddConvexPolyFilled(d, 4, col);
        break;
    }
    case Icon::Drop:
        Arrow(dl, at(0.0f, -0.95f), at(0.0f, 0.45f), th * 1.2f, th * 3.4f, col);
        dl->AddLine(at(-0.9f, 0.85f), at(0.9f, 0.85f), col, th * 1.4f);
        break;
    case Icon::Tilt: {
        const f32 a = 0.5f, ca = std::cos(a), sa = std::sin(a);
        const auto turn = [&](f32 x, f32 y) { return at(x * ca - y * sa, x * sa + y * ca - 0.15f); };
        const ImVec2 box[4] = {turn(-0.45f, -0.45f), turn(0.45f, -0.45f), turn(0.45f, 0.45f), turn(-0.45f, 0.45f)};
        dl->AddQuad(box[0], box[1], box[2], box[3], col, th);
        dl->AddLine(at(-0.95f, 0.85f), at(0.95f, 0.85f), col, th * 1.4f);
        dl->PathArcTo(c, r * 0.95f, -2.4f, -1.4f, 8);
        dl->PathStroke(Fade(col, 0.7f), 0, th);
        break;
    }
    case Icon::Kick:
        dl->AddCircle(at(0.45f, 0.0f), r * 0.45f, col, 16, th);
        Arrow(dl, at(-1.0f, 0.55f), at(-0.1f, 0.12f), th * 1.2f, th * 3.2f, col);
        for (const f32 y : {-0.75f, 0.75f})
            dl->AddLine(at(0.45f, y * 0.8f), at(0.45f, y * 1.2f), Fade(col, 0.6f), th);
        dl->AddLine(at(1.05f, 0.0f), at(1.25f, 0.0f), Fade(col, 0.6f), th);
        break;
    case Icon::ForceField:
        dl->AddCircle(c, r * 0.85f, Fade(col, 0.6f), 24, th);
        dl->AddCircleFilled(c, dot * 1.6f, col);
        Arrow(dl, at(0.15f, -0.15f), at(0.95f, -0.95f), th * 1.2f, th * 3.2f, col);
        break;
    case Icon::ForceDirectional:
        for (const f32 x : {-0.55f, 0.0f, 0.55f})
            Arrow(dl, at(x, 0.85f), at(x, -0.85f), th * 1.1f, th * 3.0f, col);
        break;
    case Icon::ForceRadial:
        dl->AddCircleFilled(c, dot * 1.6f, col);
        for (u32 k = 0; k < 6; ++k) {
            const f32 a = 6.2831853f * static_cast<f32>(k) / 6.0f;
            Arrow(dl, at(0.3f * std::cos(a), 0.3f * std::sin(a)), at(0.95f * std::cos(a), 0.95f * std::sin(a)),
                  th, th * 2.6f, col);
        }
        break;
    case Icon::ForceDrag:
        Arrow(dl, at(-0.95f, 0.0f), at(0.2f, 0.0f), th * 1.2f, th * 3.2f, col);
        dl->AddLine(at(0.55f, -0.8f), at(0.55f, 0.8f), col, th * 1.6f);
        dl->AddLine(at(0.9f, -0.6f), at(0.9f, 0.6f), Fade(col, 0.55f), th);
        break;
    case Icon::ForceVortex:
        dl->PathArcTo(c, r * 0.8f, 0.3f, 5.2f, 20);
        dl->PathStroke(col, 0, th * 1.2f);
        dl->PathArcTo(c, r * 0.4f, 2.0f, 6.0f, 12);
        dl->PathStroke(Fade(col, 0.6f), 0, th);
        Arrow(dl, at(0.8f * std::cos(4.9f), 0.8f * std::sin(4.9f)), at(0.8f * std::cos(5.4f), 0.8f * std::sin(5.4f)),
              th, th * 3.0f, col);
        break;
    case Icon::Hemisphere:
        dl->PathArcTo(at(0.0f, 0.45f), r * 0.9f, 3.14159265f, 6.2831853f, 20);
        dl->PathStroke(col, 0, th);
        dl->AddEllipse(at(0.0f, 0.45f), ImVec2(r * 0.9f, r * 0.28f), col, 0.0f, 24, th);
        break;
    case Icon::Cone:
        dl->AddLine(at(0.0f, -0.9f), at(-0.8f, 0.6f), col, th);
        dl->AddLine(at(0.0f, -0.9f), at(0.8f, 0.6f), col, th);
        dl->AddEllipse(at(0.0f, 0.6f), ImVec2(r * 0.8f, r * 0.28f), col, 0.0f, 24, th);
        break;
    case Icon::Wind:
        for (const f32 y : {-0.55f, 0.0f, 0.55f}) {
            const f32 x = y == 0.0f ? 0.25f : -0.05f;
            dl->AddLine(at(-0.95f, y), at(x, y), col, th * 1.2f);
            dl->PathArcTo(at(x, y - 0.22f), r * 0.22f, 1.5708f, -1.5708f, 10);
            dl->PathStroke(col, 0, th * 1.2f);
        }
        break;
    case Icon::Blast:
        for (u32 k = 0; k < 8; ++k) {
            const f32 a = 6.2831853f * static_cast<f32>(k) / 8.0f + 0.2f;
            const f32 inner = k % 2 == 0 ? 0.25f : 0.4f, outer = k % 2 == 0 ? 0.98f : 0.7f;
            dl->AddLine(at(inner * std::cos(a), inner * std::sin(a)), at(outer * std::cos(a), outer * std::sin(a)),
                        col, th * 1.2f);
        }
        dl->AddCircleFilled(c, dot * 1.8f, col);
        break;
    case Icon::Effects: {
        // Not Blast, Create's PopcornFX glyph: the tab is all four systems.
        const auto spark = [&](f32 x, f32 y, f32 s) {
            const f32 w = 0.28f * s;
            dl->PathLineTo(at(x, y - s));
            dl->PathLineTo(at(x + w, y - w));
            dl->PathLineTo(at(x + s, y));
            dl->PathLineTo(at(x + w, y + w));
            dl->PathLineTo(at(x, y + s));
            dl->PathLineTo(at(x - w, y + w));
            dl->PathLineTo(at(x - s, y));
            dl->PathLineTo(at(x - w, y - w));
            dl->PathStroke(col, ImDrawFlags_Closed, th);
        };
        spark(-0.18f, 0.18f, 0.78f);
        spark(0.62f, -0.58f, 0.3f);
        spark(0.8f, 0.36f, 0.18f);
        break;
    }
    default:
        break;
    }
}

} // namespace whiteout::flakes::ui::glyphs

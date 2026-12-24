#pragma once

// ============================================================================
// ImGui view-cube widget — an orientation gizmo drawn entirely with ImDrawList.
//
// Host code (editor, max_plugin) calls DrawViewCube() once per frame
// between ImGui::NewFrame() and ImGui::Render(). It reflects the camera's
// yaw/pitch and snaps the camera to an axis view when a face is clicked. Its
// Home button is the host's, which knows what the view should go back to. The
// renderer knows nothing about it.
// ============================================================================

#include "imgui_dp.h"
#include "renderer/camera.h"
#include "whiteout/flakes/util/coordinate_system.h"

#include <imgui.h>
#include <imgui_internal.h> // ImTextCharFromUtf8

#include <algorithm>
#include <array>
#include <cmath>

namespace whiteout::flakes::tools {

using whiteout::Vector3f;

namespace detail {

inline f32 Dot(const Vector3f& a, const Vector3f& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

// Lerp a packed colour towards white by `t` (alpha kept). Channel-order
// agnostic — uses ImGui's IM_COL32 shift constants.
inline ImU32 Brighten(ImU32 c, f32 t) {
    auto ch = [&](i32 shift) -> ImU32 {
        const i32 v = static_cast<i32>((c >> shift) & 0xFF);
        return static_cast<ImU32>(v + static_cast<i32>((255 - v) * t));
    };
    return (ch(IM_COL32_R_SHIFT) << IM_COL32_R_SHIFT) | (ch(IM_COL32_G_SHIFT) << IM_COL32_G_SHIFT) |
           (ch(IM_COL32_B_SHIFT) << IM_COL32_B_SHIFT) |
           (((c >> IM_COL32_A_SHIFT) & 0xFF) << IM_COL32_A_SHIFT);
}

// True if `p` lies inside the convex quad `q[0..3]` (consistent edge winding).
inline bool PointInQuad(const ImVec2& p, const ImVec2 q[4]) {
    bool pos = false, neg = false;
    for (i32 i = 0; i < 4; ++i) {
        const ImVec2& a = q[i];
        const ImVec2& b = q[(i + 1) & 3];
        const f32 s = (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x);
        pos |= (s > 0.0f);
        neg |= (s < 0.0f);
    }
    return !(pos && neg);
}

} // namespace detail

/// What a click on the cube did: snapped the camera to a face, or asked the
/// host to put the view back.
enum class ViewCubeClick { None, Face, Home };

/// The words on the cube, for a host that translates its own.
struct ViewCubeWords {
    /// Front, Back, Left, Right, Top, Bottom.
    std::array<const char*, 6> faces{"Front", "Back", "Left", "Right", "Top", "Bottom"};
    const char* home = "Home";
};

// Draws the view-cube as a small borderless overlay in the top-right corner of
// `areaMin..areaMax` — the 3D view's screen rectangle, which is the host's to
// know: it is the window less whatever chrome overlays it, and a cube that
// anchored to the window instead would sit on top of a right-edge panel.
//
// `faceColors`, when given, is six colours for Front, Back, Left, Right, Top
// and Bottom in place of the cube's own: a host that colours its axes can put
// the same three on the faces that look along them.
inline ViewCubeClick DrawViewCube(renderer::Camera& camera, const ImVec2& areaMin, const ImVec2& areaMax,
                                  const ImU32* faceColors = nullptr, const ViewCubeWords& words = {}) {
    using renderer::CoordinateSystem;
    using renderer::CoordSpace;

    // The six faces, in the historical view-cube order (Front, Back, Left,
    // Right, Top, Bottom): Max-space normals converted once to the renderer's
    // native space, plus a distinct per-face colour so orientation reads at a
    // glance without text labels.
    static constexpr Vector3f kNormalsMax[6] = {
        {0, 1, 0}, {0, -1, 0}, {-1, 0, 0}, {1, 0, 0}, {0, 0, 1}, {0, 0, -1},
    };
    static constexpr ImU32 kFaceColor[6] = {
        IM_COL32(94, 138, 196, 240),  // Front  — blue
        IM_COL32(196, 110, 92, 240),  // Back   — red
        IM_COL32(104, 178, 116, 240), // Left   — green
        IM_COL32(204, 176, 96, 240),  // Right  — amber
        IM_COL32(150, 156, 174, 240), // Top    — light grey
        IM_COL32(120, 112, 104, 240), // Bottom — dark taupe
    };
    static const std::array<Vector3f, 6> kFaceN = [] {
        std::array<Vector3f, 6> a{};
        for (i32 i = 0; i < 6; ++i)
            a[i] = CoordinateSystem::ConvertDirection(CoordSpace::Max, CoordinateSystem::Default(),
                                                      kNormalsMax[i]);
        return a;
    }();

    // The in-plane "up" each face's word reads against
    // (Max space): the four side faces use world up; Top / Bottom pick a
    // horizontal axis so the word isn't upside-down when that face is viewed.
    static constexpr Vector3f kLabelUpMax[6] = {
        {0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, -1, 0}, {0, 1, 0},
    };
    static const std::array<Vector3f, 6> kLabelUp = [] {
        std::array<Vector3f, 6> a{};
        for (i32 i = 0; i < 6; ++i)
            a[i] = CoordinateSystem::ConvertDirection(CoordSpace::Max, CoordinateSystem::Default(),
                                                      kLabelUpMax[i]);
        return a;
    }();

    // ---- Layout ----
    constexpr ui::Dp kCube{86.0f}; // cube draw area (square)
    constexpr ui::Dp kHome{22.0f}; // home-button strip height
    constexpr ui::Dp kPad{10.0f};
    const f32 boxW = kCube + 2.0f * kPad;
    const f32 boxH = kCube + kHome + 2.0f * kPad;

    const ImVec2 boxPos(areaMax.x - boxW - ui::Dp(8.0f), areaMin.y + ui::Dp(8.0f));

    ImGui::SetNextWindowPos(boxPos);
    ImGui::SetNextWindowSize(ImVec2(boxW, boxH));
    constexpr ImGuiWindowFlags kFlags =
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus |
        ImGuiWindowFlags_NoNavInputs;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    if (!ImGui::Begin("##viewcube", nullptr, kFlags)) {
        ImGui::End();
        ImGui::PopStyleVar(2);
        return ViewCubeClick::None;
    }
    ViewCubeClick result = ViewCubeClick::None;

    // One invisible button makes the whole box an interactive item — that
    // gates camera input (WantCaptureMouse) and gives a clean click signal.
    ImGui::InvisibleButton("##viewcube_hit", ImVec2(boxW, boxH));
    const bool active = ImGui::IsItemHovered();
    const bool clicked = ImGui::IsItemClicked(ImGuiMouseButton_Left);
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    ImDrawList* dl = ImGui::GetWindowDrawList();

    // ---- Home button ----
    const ImVec2 homeMin(boxPos.x + kPad, boxPos.y + kPad);
    const ImVec2 homeMax(homeMin.x + kCube, homeMin.y + kHome);
    const bool homeHover = active && mouse.x >= homeMin.x && mouse.x <= homeMax.x &&
                           mouse.y >= homeMin.y && mouse.y <= homeMax.y;
    dl->AddRectFilled(homeMin, homeMax,
                      homeHover ? IM_COL32(96, 132, 188, 235) : IM_COL32(48, 56, 68, 190), 4.0f);
    {
        const char* txt = words.home;
        const ImVec2 ts = ImGui::CalcTextSize(txt);
        dl->AddText(
            ImVec2((homeMin.x + homeMax.x - ts.x) * 0.5f, (homeMin.y + homeMax.y - ts.y) * 0.5f),
            IM_COL32(235, 235, 235, 255), txt);
    }
    if (homeHover && clicked)
        result = ViewCubeClick::Home;

    // ---- Cube ----
    const ImVec2 center(boxPos.x + kPad + kCube * 0.5f, boxPos.y + kPad + kHome + kCube * 0.5f);
    const f32 scale = kCube * 0.5f / 0.92f; // fit the projected unit cube

    // Eye direction in renderer-native space. The scene camera's yaw is both
    // mirrored and 180°-offset from this cube's axis convention, so the cube's
    // effective yaw is (π − cameraYaw): cos negated, sin kept. Without it the
    // cube spins the wrong way and the Front/Back + Left/Right faces swap.
    const f32 cp = std::cos(camera.GetPitch()), sp = std::sin(camera.GetPitch());
    const f32 cy = -std::cos(camera.GetYaw()), sy = std::sin(camera.GetYaw());
    const Vector3f eye{cp * cy, cp * sy, sp};
    const Vector3f fwd{-eye.x, -eye.y, -eye.z}; // into the screen

    Vector3f right = cross(Vector3f{0, 0, 1}, fwd);
    if (right.length_squared() < 1e-5f)
        right = Vector3f{1, 0, 0};
    right = right.normalized();
    const Vector3f vUp = cross(fwd, right).normalized();

    auto project = [&](const Vector3f& p) -> ImVec2 {
        return ImVec2(center.x + detail::Dot(p, right) * scale,
                      center.y - detail::Dot(p, vUp) * scale);
    };

    // Front-facing faces only, painter-sorted (nearest the eye drawn last).
    struct Vis {
        i32 face;
        f32 depth;
    };
    std::array<Vis, 6> vis{};
    i32 nVis = 0;
    for (i32 i = 0; i < 6; ++i) {
        const f32 d = detail::Dot(kFaceN[i], eye);
        if (d > 0.0f)
            vis[nVis++] = {i, d};
    }
    std::sort(vis.begin(), vis.begin() + nVis,
              [](const Vis& a, const Vis& b) { return a.depth < b.depth; });

    // Draws a face's label baked onto its plane: every glyph quad is taken
    // from the font atlas and mapped through `project`, so the text skews and
    // rotates with the cube instead of floating flat on top of it.
    auto drawFaceLabel = [&](i32 face) {
        const char* text = words.faces[static_cast<usize>(face)];
        ImFontBaked* baked = ImGui::GetFontBaked();
        if (!baked || !text)
            return;
        const Vector3f n = kFaceN[face];
        const Vector3f up = kLabelUp[face];
        const Vector3f rt = cross(n, up).normalized(); // in-plane, non-mirrored
        const ImTextureRef tex = ImGui::GetIO().Fonts->TexRef;

        const auto nextGlyph = [baked](const char*& s) {
            unsigned int c = 0;
            s += ImTextCharFromUtf8(&c, s, nullptr);
            return baked->FindGlyph(static_cast<ImWchar>(c));
        };

        // Measure the run: total advance + vertical glyph extent.
        f32 w = 0.0f, minY = 1e9f, maxY = -1e9f;
        for (const char* s = text; *s;) {
            const ImFontGlyph* g = nextGlyph(s);
            if (!g)
                continue;
            w += g->AdvanceX;
            minY = std::min(minY, g->Y0);
            maxY = std::max(maxY, g->Y1);
        }
        if (w <= 0.0f)
            return;
        // Fit the word inside the face: cap width at 74% and height at 42% of
        // the unit face, whichever bites first — long words shrink to fit.
        const f32 pxToUnit = std::min(0.74f / w, 0.42f / (maxY - minY));
        const f32 midY = (minY + maxY) * 0.5f;
        const Vector3f faceC = n * 0.5f;

        // Emit the glyph run once; called twice for a drop shadow + the label.
        auto emit = [&](f32 du, f32 dv, ImU32 col) {
            f32 penX = -w * 0.5f;
            for (const char* s = text; *s;) {
                const ImFontGlyph* g = nextGlyph(s);
                if (!g)
                    continue;
                auto corner = [&](f32 px, f32 py) -> ImVec2 {
                    const f32 u = (penX + px) * pxToUnit + du;
                    const f32 vv = (midY - py) * pxToUnit + dv; // pen Y is down
                    return project(faceC + rt * u + up * vv);
                };
                dl->AddImageQuad(tex, corner(g->X0, g->Y0), corner(g->X1, g->Y0),
                                 corner(g->X1, g->Y1), corner(g->X0, g->Y1),
                                 ImVec2(g->U0, g->V0), ImVec2(g->U1, g->V0),
                                 ImVec2(g->U1, g->V1), ImVec2(g->U0, g->V1), col);
                penX += g->AdvanceX;
            }
        };
        const f32 sh = pxToUnit * 1.4f; // ~1.4 px drop-shadow offset
        emit(sh, -sh, IM_COL32(18, 22, 28, 170));
        emit(0.0f, 0.0f, IM_COL32(250, 250, 252, 250));
    };

    i32 hoverFace = -1;
    for (i32 v = 0; v < nVis; ++v) {
        const i32 i = vis[v].face;
        const Vector3f n = kFaceN[i];
        // Two in-plane axes for an axis-aligned normal.
        Vector3f a{n.y, n.z, n.x};
        a = (a - n * detail::Dot(a, n)).normalized();
        const Vector3f b = cross(n, a);
        const Vector3f c = n * 0.5f;
        const ImVec2 quad[4] = {
            project(c + a * 0.5f + b * 0.5f),
            project(c - a * 0.5f + b * 0.5f),
            project(c - a * 0.5f - b * 0.5f),
            project(c + a * 0.5f - b * 0.5f),
        };

        const bool hover = active && detail::PointInQuad(mouse, quad);
        if (hover)
            hoverFace = i;

        const ImU32 face = faceColors ? faceColors[i] : kFaceColor[i];
        const ImU32 fill = hover ? detail::Brighten(face, 0.38f) : face;
        dl->AddConvexPolyFilled(quad, 4, fill);
        dl->AddPolyline(quad, 4, IM_COL32(28, 32, 40, 255), ImDrawFlags_Closed, 1.5f);
        drawFaceLabel(i);
    }

    // Through the same mirror the cube is drawn with (`cy` above): the camera
    // yaw that shows a face is its normal's with x negated. Passing the normal
    // itself showed Back for a click on Front.
    if (hoverFace >= 0 && clicked) {
        const Vector3f& n = kFaceN[hoverFace];
        camera.SnapToAxisView(Vector3f{-n.x, n.y, n.z});
        result = ViewCubeClick::Face;
    }

    ImGui::End();
    ImGui::PopStyleVar(2);
    return result;
}

/// For a host whose 3D view IS the window: the main viewport's work rect.
inline ViewCubeClick DrawViewCube(renderer::Camera& camera) {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    return DrawViewCube(camera, vp->WorkPos,
                        ImVec2(vp->WorkPos.x + vp->WorkSize.x, vp->WorkPos.y + vp->WorkSize.y));
}

} // namespace whiteout::flakes::tools

// The draw list fills in one flat colour and has no blur, so a shaded face and
// a glow are both triangles with a colour per corner, written by hand. Their
// edges are not anti-aliased: each is used under something that is.

#include "ribbon_tile_art.h"

#include <imgui_internal.h>

#include <cmath>
#include <initializer_list>

namespace whiteout::flakes::ui {

namespace {

constexpr f32 kPi = 3.14159265358979323846f;

} // namespace

void GradientFan(ImDrawList* dl, ImVec2 centre, ImU32 centreCol, const ImVec2* rim, const ImU32* rimCol,
                 i32 count) {
    const ImVec2 uv = dl->_Data->TexUvWhitePixel;
    dl->PrimReserve(count * 3, count + 1);
    const u32 base = dl->_VtxCurrentIdx;
    dl->PrimWriteVtx(centre, uv, centreCol);
    for (i32 i = 0; i < count; ++i)
        dl->PrimWriteVtx(rim[i], uv, rimCol[i]);
    for (i32 i = 0; i < count; ++i) {
        dl->PrimWriteIdx(static_cast<ImDrawIdx>(base));
        dl->PrimWriteIdx(static_cast<ImDrawIdx>(base + 1u + static_cast<u32>(i)));
        dl->PrimWriteIdx(static_cast<ImDrawIdx>(base + 1u + static_cast<u32>((i + 1) % count)));
    }
}

void GradientBand(ImDrawList* dl, const ImVec2* inner, ImU32 innerCol, const ImVec2* outer, ImU32 outerCol,
                  i32 count) {
    const ImVec2 uv = dl->_Data->TexUvWhitePixel;
    dl->PrimReserve(count * 6, count * 2);
    const u32 base = dl->_VtxCurrentIdx;
    for (i32 i = 0; i < count; ++i) {
        dl->PrimWriteVtx(inner[i], uv, innerCol);
        dl->PrimWriteVtx(outer[i], uv, outerCol);
    }
    for (i32 i = 0; i < count; ++i) {
        const u32 a = base + static_cast<u32>(i) * 2u;
        const u32 b = base + static_cast<u32>((i + 1) % count) * 2u;
        for (const u32 index : {a, a + 1u, b + 1u, a, b + 1u, b})
            dl->PrimWriteIdx(static_cast<ImDrawIdx>(index));
    }
}

void DrawGlow(ImDrawList* dl, ImVec2 centre, f32 radius, ImU32 col) {
    constexpr i32 kSides = 24;
    ImVec2 mid[kSides];
    ImVec2 rim[kSides];
    ImU32 midCol[kSides];
    for (i32 i = 0; i < kSides; ++i) {
        const f32 a = static_cast<f32>(i) * (2.0f * kPi / static_cast<f32>(kSides));
        const ImVec2 d(std::cos(a), std::sin(a));
        mid[i] = ImVec2(centre.x + d.x * radius * 0.45f, centre.y + d.y * radius * 0.45f);
        rim[i] = ImVec2(centre.x + d.x * radius, centre.y + d.y * radius);
        midCol[i] = Fade(col, 0.38f);
    }
    GradientFan(dl, centre, col, mid, midCol, kSides);
    GradientBand(dl, mid, midCol[0], rim, Fade(col, 0.0f), kSides);
}

i32 ClipConvex(const ImVec2* in, i32 count, ImVec2 n, f32 limit, ImVec2* out) {
    i32 written = 0;
    for (i32 i = 0; i < count; ++i) {
        const ImVec2 a = in[i];
        const ImVec2 b = in[(i + 1) % count];
        const f32 da = a.x * n.x + a.y * n.y - limit;
        const f32 db = b.x * n.x + b.y * n.y - limit;
        if (da <= 0.0f)
            out[written++] = a;
        if ((da < 0.0f) != (db < 0.0f) && da != db) {
            const f32 t = da / (da - db);
            out[written++] = ImVec2(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t);
        }
    }
    return written;
}

void DrawCrystalFlake(ImDrawList* dl, ImVec2 c, f32 r, f32 turn, ImU32 lit, ImU32 shade) {
    constexpr f32 kAt[2] = {0.40f, 0.68f};   // where a pair of blades leaves the arm
    constexpr f32 kLen[2] = {0.35f, 0.23f};  // and how far each reaches
    constexpr f32 kHalf[2] = {0.070f, 0.058f};
    constexpr f32 kCos60 = 0.5f;
    constexpr f32 kSin60 = 0.8660254f;
    for (i32 pass = 0; pass < 2; ++pass) {
        for (i32 i = 0; i < 6; ++i) {
            const f32 a = turn + static_cast<f32>(i) * (kPi / 3.0f) - kPi * 0.5f;
            const ImVec2 d(std::cos(a), std::sin(a));
            const ImVec2 n(-d.y, d.x);
            if (pass == 0) {
                // The blades first, so the arm closes over their roots.
                for (i32 j = 0; j < 2; ++j) {
                    for (const f32 side : {-1.0f, 1.0f}) {
                        const ImVec2 root(c.x + d.x * r * kAt[j], c.y + d.y * r * kAt[j]);
                        const ImVec2 b(d.x * kCos60 + n.x * kSin60 * side, d.y * kCos60 + n.y * kSin60 * side);
                        const ImVec2 m(-b.y, b.x);
                        const f32 len = r * kLen[j];
                        const f32 half = r * kHalf[j];
                        const auto at = [&](f32 along, f32 across) {
                            return ImVec2(root.x + b.x * len * along + m.x * half * across,
                                          root.y + b.y * len * along + m.y * half * across);
                        };
                        const ImVec2 kite[4] = {at(0.0f, 0.0f), at(0.55f, -1.0f), at(1.0f, 0.0f), at(0.55f, 1.0f)};
                        dl->AddConvexPolyFilled(kite, 4, shade);
                        // The face turned to the arm's tip takes the light.
                        if (side > 0.0f)
                            dl->AddTriangleFilled(kite[0], kite[1], kite[2], lit);
                        else
                            dl->AddTriangleFilled(kite[0], kite[2], kite[3], lit);
                    }
                }
                continue;
            }
            const auto at = [&](f32 along, f32 across) {
                return ImVec2(c.x + (d.x * along + n.x * across) * r, c.y + (d.y * along + n.y * across) * r);
            };
            // A bar that swells into a spear point.
            const ImVec2 arm[5] = {at(0.0f, -0.050f), at(0.80f, -0.092f), at(1.0f, 0.0f), at(0.80f, 0.092f),
                                   at(0.0f, 0.050f)};
            dl->AddConvexPolyFilled(arm, 5, shade);
            const ImVec2 face[4] = {arm[0], arm[1], arm[2], c};
            dl->AddConvexPolyFilled(face, 4, lit);
        }
    }
    // The core, its corners on the arms.
    ImVec2 core[6];
    for (i32 i = 0; i < 6; ++i) {
        const f32 a = turn + static_cast<f32>(i) * (kPi / 3.0f) - kPi * 0.5f;
        core[i] = ImVec2(c.x + std::cos(a) * r * 0.15f, c.y + std::sin(a) * r * 0.15f);
    }
    dl->AddConvexPolyFilled(core, 6, lit);
}

} // namespace whiteout::flakes::ui

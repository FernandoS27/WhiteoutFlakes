#include "imgui_ribbon.h"
#include "imgui_palette.h"

#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <string>

namespace whiteout::flakes::ui {

namespace {

constexpr f32 kPi = 3.14159265358979323846f;

// One ribbon per frame, so the geometry the groups share lives here rather than
// being threaded through every call. BeginRibbon resets it.
struct RibbonState {
    RibbonLayout layout{};
    /// Screen position of the ribbon body's content area: where a group starts.
    ImVec2 bodyOrigin{};
    /// Screen y the group captions are drawn at, under the controls.
    f32 captionY = 0.0f;
    /// Half the gap a group's trailing rule sits in.
    f32 groupGap = 0.0f;
    /// Where RibbonRow puts the control after its caption.
    f32 rowLabelW = 0.0f;
    /// The x a group must end before, or it collapses to a drop-down.
    f32 bodyRight = 0.0f;
    /// Set by the first group that did not fit: everything after it collapses
    /// too, so the row cannot re-flow into a different order.
    bool collapsing = false;
    /// The ribbon window's padding: what a group's card may grow into.
    f32 pad = 0.0f;
    /// Inside a group drawn on its card, where a button at rest is the card
    /// itself. Anywhere else a button keeps a ground of its own.
    bool onCard = false;
};
RibbonState s_ribbon;
/// The card goes under a group whose width is only known once it has drawn.
ImDrawListSplitter s_cardLayers;
/// A collapsed group held open for a `--ui-shot` (`HoldGroupOpen`), by
/// caption. Not part of `RibbonState`, which is reset every frame.
const char* s_heldGroup = nullptr;

/// What each group measured last frame, by id. A group is only as wide as what
/// it draws, and immediate mode cannot know that before drawing it — so the
/// decision to collapse is made on the previous frame's width, which is wrong
/// for one frame after the group's contents change and right after that.
struct GroupWidth {
    ImGuiID id;
    f32 width;
};
ImVector<GroupWidth> s_groupWidths;

f32 MeasuredWidth(ImGuiID id) {
    for (const GroupWidth& g : s_groupWidths)
        if (g.id == id)
            return g.width;
    return 0.0f;
}

void RecordWidth(ImGuiID id, f32 width) {
    for (GroupWidth& g : s_groupWidths) {
        if (g.id == id) {
            g.width = width;
            return;
        }
    }
    s_groupWidths.push_back(GroupWidth{id, width});
}

/// The row as the last frame drew it: each group in order, with the room it
/// takes collapsed — its drop-down and the gap before it. A group that fits by
/// itself can still leave no room for the collapsed groups after it, which then
/// run off the window's edge; reserving their room is what stops that.
struct GroupSlot {
    ImGuiID id;
    f32 collapsed;
};
ImVector<GroupSlot> s_lastRow;
ImVector<GroupSlot> s_thisRow;
/// The first collapsed group's caption: the last frame's answer, and this
/// frame's while it is being drawn.
std::string s_collapsedFrom;
std::string s_collapsingFrom;

/// The room every group after @p id took collapsed, by the last frame's row.
f32 CollapsedAfter(ImGuiID id) {
    f32 after = 0.0f;
    bool past = false;
    for (const GroupSlot& slot : s_lastRow) {
        if (past)
            after += slot.collapsed;
        else if (slot.id == id)
            past = true;
    }
    return after;
}

/// Where the next rail cell goes. The cells stack flush, which zero item
/// spacing would also give — but the host's popups are built inside the rail's
/// window, and a pushed spacing (or padding) would land in those too.
struct RailState {
    f32 x = 0.0f;
    f32 y = 0.0f;
    /// The selected tab's cell this frame, and where the accent bar is on its
    /// way there: one bar for the rail, so a change of tab slides it.
    f32 barTarget = 0.0f;
    f32 barH = 0.0f;
    f32 barY = 0.0f;
    bool barSeen = false;
    bool barPlaced = false;
};
RailState s_rail;

/// The application tile's mark: how far it is lit, turned and pressed, where
/// the glint that crosses it on the way in has got to, and the turn a busy host
/// keeps adding.
struct TileState {
    f32 lit = 0.0f;
    f32 turn = 0.0f;
    f32 press = 0.0f;
    f32 glint = 1.0f;
    f32 spin = 0.0f;
    bool wasLit = false;
};
TileState s_tile;

// ---- The glyphs ----
// Each draws inside a box of side `s` centred on `c`, in the caller's colour, so
// one shape serves the small rail tab and the larger application tile alike.
//
// They share one design grid, which is what makes a row of them read as a set
// rather than as a pile of separate drawings: the ink runs to kUnit of the
// centre along the glyph's long axis and no further than kWide across it, it is
// centred on `c` — the INK, not the construction that produced it — and every
// outline carries the same weight, so none of them looks bolder than the ones
// beside it.
constexpr f32 kUnit = 0.30f;   ///< Half the ink's extent along the long axis.
constexpr f32 kWide = 0.32f;   ///< Half the widest a glyph may run.
constexpr f32 kStroke = 0.07f; ///< Outline weight, as a fraction of the box.

f32 Stroke(f32 s) {
    return std::max(1.2f, s * kStroke);
}

/// @p col at @p alpha of its own: what a glyph's secondary ink is drawn in, so
/// a shade reads as part of the same mark rather than as a second colour.
ImU32 Fade(ImU32 col, f32 alpha) {
    const u32 a = static_cast<u32>(static_cast<f32>((col >> IM_COL32_A_SHIFT) & 0xFFu) *
                                   std::clamp(alpha, 0.0f, 1.0f));
    return (col & ~(0xFFu << IM_COL32_A_SHIFT)) | (a << IM_COL32_A_SHIFT);
}

ImU32 Mix(ImU32 a, ImU32 b, f32 t) {
    return ImGui::ColorConvertFloat4ToU32(
        ImLerp(ImGui::ColorConvertU32ToFloat4(a), ImGui::ColorConvertU32ToFloat4(b), std::clamp(t, 0.0f, 1.0f)));
}

// ---- Motion ----
// A hover fades in rather than switching on, and the application tile's mark
// turns. All of it runs off ImGui's frame time, and all of it can be turned
// off: a capture is a still, so `--ui-shot` draws every ease already settled.
bool s_motion = true;
constexpr f32 kEase = 0.12f; ///< A hover's fade, in seconds.

/// @p v one frame nearer @p target, at the rate that crosses 0-1 in @p seconds.
f32 Approach(f32 v, f32 target, f32 seconds) {
    if (!s_motion)
        return target;
    const f32 step = ImGui::GetIO().DeltaTime / seconds;
    return target > v ? std::min(target, v + step) : std::max(target, v - step);
}

f32 Smooth(f32 t) {
    return t * t * (3.0f - 2.0f * t);
}

/// How far item @p id is lit, 0-1, eased. Kept in its window's storage under a
/// key of its own, so it cannot meet the state ImGui keeps there by item id.
f32 Ease(ImGuiID id, bool on, f32 seconds = kEase) {
    f32* v = ImGui::GetStateStorage()->GetFloatRef(ImHashStr("##ease", 0, id), 0.0f);
    *v = Approach(*v, on ? 1.0f : 0.0f, seconds);
    return Smooth(*v);
}

void DrawPage(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 w = s * 0.23f;
    const f32 h = s * kUnit;
    const f32 fold = s * 0.12f;
    const f32 th = Stroke(s);
    const ImVec2 p0(c.x - w, c.y - h);
    const ImVec2 p1(c.x + w, c.y + h);
    dl->PathLineTo(p0);
    dl->PathLineTo(ImVec2(p1.x - fold, p0.y));
    dl->PathLineTo(ImVec2(p1.x, p0.y + fold));
    dl->PathLineTo(p1);
    dl->PathLineTo(ImVec2(p0.x, p1.y));
    dl->PathStroke(col, ImDrawFlags_Closed, th);
    // The fold itself, and two rules standing in for the page's text.
    dl->AddLine(ImVec2(p1.x - fold, p0.y), ImVec2(p1.x, p0.y + fold), col, th);
    for (i32 i = 0; i < 2; ++i) {
        const f32 y = c.y + s * (0.02f + 0.11f * static_cast<f32>(i));
        dl->AddLine(ImVec2(p0.x + s * 0.07f, y), ImVec2(p1.x - s * 0.07f, y), col, th * 0.8f);
    }
}

/// The application's own mark: the snowflake off the window icon. Drawn rather
/// than sampled from resources/WhiteoutFlakes.png so it takes the theme's
/// colour, stays crisp at every DPI, and costs a host no texture.
void DrawSnowflake(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 r = s * kUnit;
    const f32 th = Stroke(s) * 0.7f;
    // Where the branches fork along an arm, and how long they are: six bare
    // spokes read as an asterisk, and it is the forks that make it ice.
    constexpr f32 kAt[2] = {0.46f, 0.78f};
    constexpr f32 kLen[2] = {0.36f, 0.22f};
    constexpr f32 kDiag = 0.70710678f; // 45 degrees off the arm, the way a dendrite grows
    for (i32 i = 0; i < 6; ++i) {
        const f32 a = static_cast<f32>(i) * (kPi / 3.0f) + kPi * 0.5f;
        const ImVec2 d(std::cos(a), std::sin(a));
        const ImVec2 n(-d.y, d.x);
        dl->AddLine(c, ImVec2(c.x + d.x * r, c.y + d.y * r), col, th);
        for (i32 j = 0; j < 2; ++j) {
            const ImVec2 root(c.x + d.x * r * kAt[j], c.y + d.y * r * kAt[j]);
            const f32 len = r * kLen[j];
            const ImVec2 out(d.x * kDiag * len, d.y * kDiag * len);
            const ImVec2 side(n.x * kDiag * len, n.y * kDiag * len);
            dl->AddLine(root, ImVec2(root.x + out.x + side.x, root.y + out.y + side.y), col, th);
            dl->AddLine(root, ImVec2(root.x + out.x - side.x, root.y + out.y - side.y), col, th);
        }
    }
}

// ---- The application tile's own drawing ----
// The draw list fills in one flat colour and has no blur, so a shaded face and
// a glow are both triangles with a colour per corner, written by hand. Their
// edges are not anti-aliased: each is used under something that is.

/// A fan from @p centre round the closed outline @p rim, a colour per corner.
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

/// The band between two closed outlines of @p count corners each, one colour
/// along the inner and one along the outer.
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

/// @p col at @p centre falling away to nothing at @p radius, faster near the
/// middle than a straight ramp: what stands in for a blur.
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

/// What is left of the convex outline @p in on the side of a line where
/// dot(p, @p n) <= @p limit. Returns the corners written to @p out, which
/// needs room for one more than @p count.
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

/// The mark as cut ice, for the application tile: every arm and blade split
/// down its length into a lit face and a shaded one, which is what tells ice
/// from an asterisk at this size. The inner blades stop just short of their
/// neighbours', so they close a ring round the core. Six-fold in shape and in
/// shading, so a sixth of a turn brings it back to itself. @p r is the reach
/// of an arm and @p turn is in radians.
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

void DrawFolder(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    // Outlined rather than filled: solid, at this size, it carried half again
    // the weight of the strokes either side of it, which is most of what made
    // the row look uneven.
    const f32 w = s * kWide;
    const f32 th = Stroke(s);
    const f32 top = c.y - s * 0.25f; // the raised tab
    const f32 lip = c.y - s * 0.12f; // where the body's top edge runs
    const f32 bot = c.y + s * 0.25f;
    dl->PathLineTo(ImVec2(c.x - w, bot));
    dl->PathLineTo(ImVec2(c.x - w, top));
    dl->PathLineTo(ImVec2(c.x - w * 0.34f, top));
    dl->PathLineTo(ImVec2(c.x - w * 0.08f, lip));
    dl->PathLineTo(ImVec2(c.x + w, lip));
    dl->PathLineTo(ImVec2(c.x + w, bot));
    dl->PathStroke(col, ImDrawFlags_Closed, th);
}

void DrawFloppy(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 r = s * 0.27f;
    const f32 th = Stroke(s);
    dl->AddRect(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), col, s * 0.05f, 0, th);
    // The shutter above, the label below: filled, so the disk reads on any
    // background without needing to know it.
    dl->AddRectFilled(ImVec2(c.x - r * 0.42f, c.y - r * 0.74f), ImVec2(c.x + r * 0.42f, c.y - r * 0.16f), col);
    dl->AddRectFilled(ImVec2(c.x - r * 0.58f, c.y + r * 0.12f), ImVec2(c.x + r * 0.58f, c.y + r * 0.72f), col);
}

/// An arrow leaving an open tray.
void DrawTray(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 w = s * 0.28f;
    const f32 th = Stroke(s);
    const f32 lip = c.y + s * 0.04f;
    const f32 base = c.y + s * 0.28f;
    dl->PathLineTo(ImVec2(c.x - w, lip));
    dl->PathLineTo(ImVec2(c.x - w, base));
    dl->PathLineTo(ImVec2(c.x + w, base));
    dl->PathLineTo(ImVec2(c.x + w, lip));
    dl->PathStroke(col, ImDrawFlags_None, th);

    const f32 tip = c.y - s * 0.28f;
    dl->AddLine(ImVec2(c.x, lip), ImVec2(c.x, tip), col, th);
    const f32 head = s * 0.11f;
    dl->AddTriangleFilled(ImVec2(c.x, tip), ImVec2(c.x - head, tip + head), ImVec2(c.x + head, tip + head), col);
}

void DrawFrames(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    // Two offset cards: a sequence of images, which is what an animation export
    // writes. It was a sprocketed film strip, and at a ribbon button's size the
    // sprockets closed up into a solid band — a glyph has to hold at the size it
    // is actually drawn, not at the size it is designed at.
    const f32 w = s * 0.23f;
    const f32 h = s * 0.20f;
    const f32 off = s * 0.09f;
    const f32 th = Stroke(s);
    // The card behind, as the two edges of it the front card leaves showing:
    // stroked shapes cannot occlude one another without knowing the background.
    dl->PathLineTo(ImVec2(c.x - w + off * 0.6f, c.y - h - off));
    dl->PathLineTo(ImVec2(c.x + w + off, c.y - h - off));
    dl->PathLineTo(ImVec2(c.x + w + off, c.y + h - off * 0.6f));
    dl->PathStroke(col, ImDrawFlags_None, th);
    dl->AddRect(ImVec2(c.x - w - off, c.y - h + off), ImVec2(c.x + w - off, c.y + h + off), col, s * 0.04f, 0, th);
}

void DrawGear(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 r = s * 0.20f;
    const f32 tooth = s * 0.10f;
    const f32 th = Stroke(s) * 1.15f;
    dl->AddCircle(c, r, col, 0, th);
    for (i32 i = 0; i < 8; ++i) {
        const f32 a = static_cast<f32>(i) * (kPi * 0.25f);
        const ImVec2 d(std::cos(a), std::sin(a));
        dl->AddLine(ImVec2(c.x + d.x * r, c.y + d.y * r), ImVec2(c.x + d.x * (r + tooth), c.y + d.y * (r + tooth)),
                    col, th);
    }
}

void DrawStack(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    // The cylinder every archive is drawn as. It was three platters seen
    // edge-on, which struck the same problem the film strip did: an outline a
    // third as thick as the platter it outlines fills the platter in.
    const f32 w = s * 0.24f;
    const f32 h = s * kUnit;
    const f32 lid = s * 0.09f; // half the height the end caps are seen at
    const f32 th = Stroke(s);
    const ImVec2 cap(w, lid);
    dl->AddEllipse(ImVec2(c.x, c.y - h + lid), cap, col, 0.0f, 0, th);
    dl->AddLine(ImVec2(c.x - w, c.y - h + lid), ImVec2(c.x - w, c.y + h - lid), col, th);
    dl->AddLine(ImVec2(c.x + w, c.y - h + lid), ImVec2(c.x + w, c.y + h - lid), col, th);
    // Only the near half of the lower cap is on a solid, and one band across the
    // middle is what makes it a stack of volumes rather than a tin.
    dl->PathEllipticalArcTo(ImVec2(c.x, c.y + h - lid), cap, 0.0f, 0.0f, kPi);
    dl->PathStroke(col, ImDrawFlags_None, th);
    dl->PathEllipticalArcTo(ImVec2(c.x, c.y), cap, 0.0f, 0.0f, kPi);
    dl->PathStroke(col, ImDrawFlags_None, th * 0.85f);
}

void DrawPerson(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    // Head and shoulders: the wardrobe controls act on who is wearing it, not
    // on a garment, and a bust is the one silhouette that reads at this size.
    dl->AddCircleFilled(ImVec2(c.x, c.y - s * 0.17f), s * 0.12f, col, 0);
    dl->PathArcTo(ImVec2(c.x, c.y + s * 0.29f), s * 0.28f, kPi, kPi * 2.0f);
    dl->PathFillConvex(col);
}

void DrawCube(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    // An isometric box: the hexagon silhouette plus the three edges meeting at
    // the near corner, which is what makes it read as a solid rather than a tile.
    const f32 r = s * kUnit;
    const f32 th = Stroke(s);
    ImVec2 p[6];
    for (i32 i = 0; i < 6; ++i) {
        const f32 a = static_cast<f32>(i) * (kPi / 3.0f) - kPi / 6.0f;
        p[i] = ImVec2(c.x + r * std::cos(a), c.y + r * std::sin(a));
    }
    for (i32 i = 0; i < 6; ++i)
        dl->PathLineTo(p[i]);
    dl->PathStroke(col, ImDrawFlags_Closed, th);
    for (i32 i = 0; i < 3; ++i)
        dl->AddLine(c, p[i * 2 + 1], col, th);
}

// The editor's. Same grid as the rest: ink inside kUnit along the long axis,
// kWide across it, one stroke weight.

/// A hierarchy: a parent over two children, joined by the org chart's bracket.
/// It was three joints on a diagonal, which read as a graph rather than a tree.
void DrawNodes(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * 0.10f;             // half a box's side
    const f32 kid = s * (kWide - 0.10f); // the children's centres, either side
    const f32 top = c.y - s * kUnit + r;
    const f32 bot = c.y + s * kUnit - r;
    const f32 corner = s * 0.03f;
    dl->AddRectFilled(ImVec2(c.x - r, top - r), ImVec2(c.x + r, top + r), col, corner);
    for (const f32 side : {-1.0f, 1.0f}) {
        const f32 x = c.x + side * kid;
        dl->AddRectFilled(ImVec2(x - r, bot - r), ImVec2(x + r, bot + r), col, corner);
    }
    dl->AddLine(ImVec2(c.x, top + r), ImVec2(c.x, c.y), col, th);
    dl->PathLineTo(ImVec2(c.x - kid, bot - r));
    dl->PathLineTo(ImVec2(c.x - kid, c.y));
    dl->PathLineTo(ImVec2(c.x + kid, c.y));
    dl->PathLineTo(ImVec2(c.x + kid, bot - r));
    dl->PathStroke(col, ImDrawFlags_None, th);
}

/// A hammer raised over an anvil: Edit Model, the forge the model goes into,
/// so the button that enters the editor stops wearing one workspace's glyph.
void DrawAnvil(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    // The anvil in silhouette across the lower half: the horn tapering left off
    // the face, the waist, and the foot it stands on.
    const auto at = [&](f32 x, f32 y) { return ImVec2(c.x + s * x, c.y + s * y); };
    const ImVec2 anvil[] = {
        at(-kWide, 0.03f), at(0.30f, 0.03f), at(0.30f, 0.12f), at(0.17f, 0.12f), at(0.12f, 0.20f),
        at(0.24f, 0.30f),  at(-0.08f, 0.30f), at(0.03f, 0.20f), at(-0.02f, 0.12f), at(-0.12f, 0.12f),
        at(-0.22f, 0.09f),
    };
    dl->AddConcavePolyFilled(anvil, IM_ARRAYSIZE(anvil), col);

    // The hammer above it, mid-swing: the handle rising to the upper right, the
    // head square across it with its face turned down towards the anvil's.
    const f32 th = Stroke(s);
    const ImVec2 head = at(-0.08f, -0.15f);
    const ImVec2 grip = at(0.29f, -0.29f);
    ImVec2 d(grip.x - head.x, grip.y - head.y);
    const f32 len = std::sqrt(d.x * d.x + d.y * d.y);
    d = ImVec2(d.x / len, d.y / len);
    const ImVec2 n(-d.y, d.x);
    dl->AddLine(head, grip, col, th * 1.1f);
    const f32 hl = s * 0.13f; // along the head
    const f32 hw = s * 0.06f; // across it
    const ImVec2 quad[] = {
        ImVec2(head.x + n.x * hl + d.x * hw, head.y + n.y * hl + d.y * hw),
        ImVec2(head.x + n.x * hl - d.x * hw, head.y + n.y * hl - d.y * hw),
        ImVec2(head.x - n.x * hl - d.x * hw, head.y - n.y * hl - d.y * hw),
        ImVec2(head.x - n.x * hl + d.x * hw, head.y - n.y * hl + d.y * hw),
    };
    dl->AddQuadFilled(quad[0], quad[1], quad[2], quad[3], col);
}

void DrawMove(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    // Two axes in the plane and a third running down-left, which is how an
    // isometric third axis reads at this size.
    const f32 th = Stroke(s);
    const f32 len = s * kUnit;
    const ImVec2 dirs[3] = {ImVec2(1.0f, 0.0f), ImVec2(0.0f, -1.0f), ImVec2(-0.72f, 0.69f)};
    for (const ImVec2& d : dirs) {
        const ImVec2 tip(c.x + d.x * len, c.y + d.y * len);
        dl->AddLine(c, tip, col, th);
        const ImVec2 n(-d.y, d.x);
        const f32 hl = s * 0.11f;
        const f32 hw = s * 0.055f;
        dl->AddTriangleFilled(ImVec2(tip.x + d.x * hl, tip.y + d.y * hl),
                              ImVec2(tip.x + n.x * hw, tip.y + n.y * hw),
                              ImVec2(tip.x - n.x * hw, tip.y - n.y * hw), col);
    }
}

void DrawRotate(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    // A ring seen at an angle with the axis through it: the rotate gizmo's own
    // silhouette, which is what the button turns on.
    const f32 th = Stroke(s);
    const f32 rx = s * kWide;
    const f32 ry = s * 0.15f;
    constexpr i32 kSteps = 28;
    for (i32 i = 0; i < kSteps; ++i) {
        const f32 a = static_cast<f32>(i) * (2.0f * kPi / kSteps);
        dl->PathLineTo(ImVec2(c.x + rx * std::cos(a), c.y + s * 0.11f + ry * std::sin(a)));
    }
    dl->PathStroke(col, ImDrawFlags_Closed, th * 0.9f);
    dl->AddLine(ImVec2(c.x, c.y + s * 0.17f), ImVec2(c.x, c.y - s * kUnit), col, th);
    const f32 hl = s * 0.10f;
    const f32 hw = s * 0.055f;
    const ImVec2 tip(c.x, c.y - s * kUnit);
    dl->AddTriangleFilled(ImVec2(tip.x, tip.y - hl), ImVec2(tip.x + hw, tip.y),
                          ImVec2(tip.x - hw, tip.y), col);
}

/// An arrow that turns back the way it came. @p mirrored is redo, which is the
/// same glyph about the vertical: the pair only reads as a pair if it is.
void DrawUndoArrow(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col, bool mirrored) {
    const f32 th = Stroke(s);
    const f32 dir = mirrored ? -1.0f : 1.0f;
    const f32 r = s * kWide * 0.78f;
    const ImVec2 pivot(c.x, c.y + s * 0.10f);
    // The upper half of a circle, walked from the far side back to the tip, so
    // the head lands on the end the arrow is travelling to.
    constexpr i32 kSteps = 16;
    for (i32 i = 0; i <= kSteps; ++i) {
        const f32 a = kPi * (static_cast<f32>(i) / kSteps);
        dl->PathLineTo(ImVec2(pivot.x - dir * r * std::cos(a), pivot.y - r * std::sin(a)));
    }
    dl->PathStroke(col, ImDrawFlags_None, th);
    // Down the near side and into the head: an arrow with no tail is a crescent.
    const ImVec2 tip(pivot.x - dir * r, pivot.y);
    dl->AddLine(tip, ImVec2(tip.x, tip.y + s * 0.13f), col, th);
    const ImVec2 head(tip.x, tip.y + s * 0.13f);
    const f32 hw = s * 0.10f;
    dl->AddTriangleFilled(ImVec2(head.x, head.y + s * 0.10f), ImVec2(head.x - hw, head.y),
                          ImVec2(head.x + hw, head.y), col);
}

/// A bin: a lid and its handle over an open body that narrows to the floor,
/// with two ribs so it reads as a bin and not a cup.
void DrawBin(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 lid = c.y - s * 0.19f;
    const f32 top = c.y - s * 0.11f;
    const f32 bot = c.y + s * kUnit;
    const f32 grip = s * 0.08f;
    dl->AddLine(ImVec2(c.x - s * 0.27f, lid), ImVec2(c.x + s * 0.27f, lid), col, th);
    dl->PathLineTo(ImVec2(c.x - grip, lid));
    dl->PathLineTo(ImVec2(c.x - grip, c.y - s * kUnit));
    dl->PathLineTo(ImVec2(c.x + grip, c.y - s * kUnit));
    dl->PathLineTo(ImVec2(c.x + grip, lid));
    dl->PathStroke(col, ImDrawFlags_None, th);
    dl->PathLineTo(ImVec2(c.x - s * 0.21f, top));
    dl->PathLineTo(ImVec2(c.x - s * 0.16f, bot));
    dl->PathLineTo(ImVec2(c.x + s * 0.16f, bot));
    dl->PathLineTo(ImVec2(c.x + s * 0.21f, top));
    dl->PathStroke(col, ImDrawFlags_None, th);
    for (const f32 side : {-1.0f, 1.0f}) {
        const f32 x = c.x + side * s * 0.065f;
        dl->AddLine(ImVec2(x, top + s * 0.08f), ImVec2(x, bot - s * 0.07f), col, th * 0.8f);
    }
}

/// One link of a chain: a stadium along @p dir (unit), @p half from its centre
/// to either end's centre, @p r round.
void StrokeLink(ImDrawList* dl, ImVec2 at, ImVec2 dir, f32 half, f32 r, ImU32 col, f32 th) {
    const f32 a = std::atan2(dir.y, dir.x);
    dl->PathArcTo(ImVec2(at.x + dir.x * half, at.y + dir.y * half), r, a - kPi * 0.5f, a + kPi * 0.5f);
    dl->PathArcTo(ImVec2(at.x - dir.x * half, at.y - dir.y * half), r, a + kPi * 0.5f, a + kPi * 1.5f);
    dl->PathStroke(col, ImDrawFlags_Closed, th);
}

/// Two links along the rising diagonal. Closed, they overlap and read as a
/// chain; @p broken pulls them apart over two sparks, which is what unlinking
/// looks like in every editor that has a chain for linking.
void DrawChain(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col, bool broken) {
    const f32 th = Stroke(s);
    const ImVec2 dir(0.70710678f, -0.70710678f);
    const f32 apart = broken ? s * 0.20f : s * 0.12f;
    const f32 half = broken ? s * 0.06f : s * 0.09f;
    const f32 r = s * 0.085f;
    StrokeLink(dl, ImVec2(c.x - dir.x * apart, c.y - dir.y * apart), dir, half, r, col, th);
    StrokeLink(dl, ImVec2(c.x + dir.x * apart, c.y + dir.y * apart), dir, half, r, col, th);
    if (!broken)
        return;
    const ImVec2 n(-dir.y, dir.x);
    for (const f32 side : {-1.0f, 1.0f})
        dl->AddLine(ImVec2(c.x + n.x * side * s * 0.09f, c.y + n.y * side * s * 0.09f),
                    ImVec2(c.x + n.x * side * s * 0.20f, c.y + n.y * side * s * 0.20f), col, th * 0.8f);
}

/// A root row and two rows indented under it, joined by the tree's own elbow:
/// the node list, which is a tree drawn as rows.
void DrawTreeList(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 dot = s * 0.05f;
    const f32 rootX = c.x - s * 0.24f;
    const f32 childX = c.x - s * 0.06f;
    const f32 right = c.x + s * kWide;
    const f32 rows[3] = {c.y - s * 0.22f, c.y, c.y + s * 0.22f};
    dl->AddRectFilled(ImVec2(rootX - dot, rows[0] - dot), ImVec2(rootX + dot, rows[0] + dot), col);
    dl->AddLine(ImVec2(rootX + dot * 2.5f, rows[0]), ImVec2(right, rows[0]), col, th);
    dl->AddLine(ImVec2(rootX, rows[0] + dot), ImVec2(rootX, rows[2]), col, th * 0.8f);
    for (i32 i = 1; i < 3; ++i) {
        dl->AddLine(ImVec2(rootX, rows[i]), ImVec2(childX - dot * 1.5f, rows[i]), col, th * 0.8f);
        dl->AddRectFilled(ImVec2(childX - dot, rows[i] - dot), ImVec2(childX + dot, rows[i] + dot), col);
        dl->AddLine(ImVec2(childX + dot * 2.5f, rows[i]), ImVec2(right, rows[i]), col, th);
    }
}

// The Materials workspace's four.

/// A sample sphere: the outline and the highlight a light puts on its upper
/// left, which is what makes a disc read as a ball rather than a ring.
void DrawSampleSphere(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    dl->AddCircle(c, r, col, 0, th);
    dl->PathArcTo(c, r * 0.62f, kPi * 1.08f, kPi * 1.42f);
    dl->PathStroke(col, ImDrawFlags_None, th * 1.4f);
}

/// A two-by-two checker: the frame and two of its four cells filled.
void DrawChecker(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 h = s * kUnit * 0.92f;
    dl->AddRect(ImVec2(c.x - h, c.y - h), ImVec2(c.x + h, c.y + h), col, 0.0f, 0, th);
    dl->AddRectFilled(ImVec2(c.x - h, c.y - h), c, col);
    dl->AddRectFilled(c, ImVec2(c.x + h, c.y + h), col);
}

/// Two pages, the second offset down and right: upright where Frames' cards
/// are landscape, so the two do not read as one glyph.
void DrawCopy(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 w = s * 0.15f;
    const f32 h = s * 0.21f;
    const f32 off = s * 0.085f;
    // The page behind, as the two edges the front one leaves showing.
    dl->PathLineTo(ImVec2(c.x - w - off, c.y + h - off));
    dl->PathLineTo(ImVec2(c.x - w - off, c.y - h - off));
    dl->PathLineTo(ImVec2(c.x + w - off, c.y - h - off));
    dl->PathStroke(col, ImDrawFlags_None, th);
    dl->AddRect(ImVec2(c.x - w + off, c.y - h + off), ImVec2(c.x + w + off, c.y + h + off), col,
                s * 0.03f, 0, th);
}

/// Delete's bin, smaller and to the left, with the sweep that empties
/// everything at once beside it.
void DrawPurge(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    DrawBin(dl, ImVec2(c.x - s * 0.07f, c.y + s * 0.02f), s * 0.86f, col);
    for (i32 i = 0; i < 3; ++i) {
        const f32 y = c.y - s * 0.06f + s * 0.11f * static_cast<f32>(i);
        const f32 x = c.x + s * (0.18f + 0.03f * static_cast<f32>(i));
        dl->AddLine(ImVec2(x, y), ImVec2(c.x + s * kWide, y), col, th * 0.85f);
    }
}

// The Animations workspace's.

/// A key: a filled diamond, half as wide as it is tall.
void FillKey(ImDrawList* dl, ImVec2 c, f32 halfW, f32 halfH, ImU32 col) {
    dl->AddQuadFilled(ImVec2(c.x, c.y - halfH), ImVec2(c.x + halfW, c.y), ImVec2(c.x, c.y + halfH),
                      ImVec2(c.x - halfW, c.y), col);
}

/// A figure in mid-stride: a model in motion, which is what the workspace makes.
/// It was a key on a timeline, which said how an animation is stored rather
/// than what one is.
void DrawRunner(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const auto at = [&](f32 x, f32 y) { return ImVec2(c.x + s * x, c.y + s * y); };
    // Limbs a little heavier than an outline, or the figure thins to wire; the
    // dots round its joints and ends, which a thick PathStroke leaves square.
    const f32 th = Stroke(s) * 1.25f;
    const auto limb = [&](std::initializer_list<ImVec2> joints) {
        for (const ImVec2& p : joints)
            dl->PathLineTo(p);
        dl->PathStroke(col, ImDrawFlags_None, th);
        for (const ImVec2& p : joints)
            dl->AddCircleFilled(p, th * 0.5f, col);
    };
    dl->AddCircleFilled(at(0.10f, -0.225f), s * 0.075f, col);
    const ImVec2 shoulder = at(0.035f, -0.09f);
    const ImVec2 hip = at(-0.035f, 0.05f);
    limb({at(0.045f, -0.11f), hip});
    limb({shoulder, at(0.13f, -0.03f), at(0.21f, -0.10f)});  // the arm swinging forward
    limb({shoulder, at(-0.07f, -0.06f), at(-0.15f, 0.01f)}); // and the one swinging back
    limb({hip, at(0.11f, 0.10f), at(0.09f, 0.26f)});         // the leg reaching forward
    limb({hip, at(-0.08f, 0.17f), at(-0.23f, 0.21f)});       // and the one pushing off
}

/// A small box in the corner of a larger one and the arrow that grows it: what
/// every editor's scale tool looks like.
void DrawScaleBoxes(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    const ImVec2 lo(c.x - r, c.y - r);
    const ImVec2 hi(c.x + r, c.y + r);
    dl->AddRect(lo, hi, col, 0.0f, 0, th);
    const f32 small = s * 0.20f;
    dl->AddRectFilled(ImVec2(lo.x, hi.y - small), ImVec2(lo.x + small, hi.y), col);
    const ImVec2 from(lo.x + small + s * 0.05f, hi.y - small - s * 0.05f);
    const ImVec2 tip(hi.x - s * 0.07f, lo.y + s * 0.07f);
    dl->AddLine(from, tip, col, th);
    const f32 head = s * 0.11f;
    dl->AddTriangleFilled(tip, ImVec2(tip.x - head, tip.y), ImVec2(tip.x, tip.y + head), col);
}

/// A slow rise, a steep middle and a slow top, with a key and its handles on it.
void DrawCurve(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    // A slow rise, a steep middle and a slow top: what a curve editor draws.
    const ImVec2 from(c.x - r, c.y + r * 0.8f);
    const ImVec2 to(c.x + r, c.y - r * 0.8f);
    dl->PathLineTo(from);
    dl->PathBezierCubicCurveTo(ImVec2(c.x - r * 0.1f, from.y), ImVec2(c.x + r * 0.1f, to.y), to);
    dl->PathStroke(col, ImDrawFlags_None, th);
    // The key in the middle and its handles: a line through it, a dot at each end.
    const ImVec2 left(c.x - r * 0.55f, c.y + r * 0.55f);
    const ImVec2 right(c.x + r * 0.55f, c.y - r * 0.55f);
    dl->AddLine(left, right, col, th * 0.6f);
    dl->AddCircleFilled(left, th * 1.1f, col);
    dl->AddCircleFilled(right, th * 1.1f, col);
    dl->AddRectFilled(ImVec2(c.x - th * 1.4f, c.y - th * 1.4f), ImVec2(c.x + th * 1.4f, c.y + th * 1.4f), col);
}

/// Three clips one after another, each a row lower: the model's sequences,
/// which Warcraft III lays end to end on one timeline. Stepped, so it does not
/// read as Tracks' flush-left list.
void DrawSequences(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 w = s * kWide;
    const f32 half = s * 0.075f;
    // Where each clip ends, as a fraction of the width: unequal, as clips are,
    // or three equal blocks read as a staircase.
    constexpr f32 kEnds[4] = {0.0f, 0.42f, 0.74f, 1.0f};
    for (i32 i = 0; i < 3; ++i) {
        const f32 y = c.y + (static_cast<f32>(i) - 1.0f) * s * 0.215f;
        dl->AddRectFilled(ImVec2(c.x - w + 2.0f * w * kEnds[i], y - half),
                          ImVec2(c.x - w + 2.0f * w * kEnds[i + 1], y + half), col, half * 0.4f);
    }
}

/// Corner brackets round a solid box: a model and the bounds it is measured to,
/// framed the way a viewfinder frames what it measures.
void DrawMeshQuad(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    const ImVec2 p[4] = {ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y - r),
                         ImVec2(c.x + r, c.y + r), ImVec2(c.x - r, c.y + r)};
    dl->AddQuad(p[0], p[1], p[2], p[3], col, th);
    dl->AddLine(p[0], p[2], col, th);
    dl->AddLine(p[1], p[3], col, th);
    for (const ImVec2& corner : p)
        dl->AddCircleFilled(corner, th * 1.7f, col);
}

// ---- The Skin workspace's (EDIT_MODE_SKIN_DESIGN.md §2.3) ----

/// A bone: two knuckles and the shaft between them, along `dir`.
void DrawBoneShape(ImDrawList* dl, ImVec2 a, ImVec2 b, f32 knuckle, f32 th, ImU32 col) {
    dl->AddLine(a, b, col, th * 1.6f);
    dl->AddCircle(a, knuckle, col, 0, th);
    dl->AddCircle(b, knuckle, col, 0, th);
}

/// A bone inside the envelope of what it moves: the flesh round it, which is
/// what the workspace weights. Solid, as a cartoon bone is: the outlined
/// knuckles and the rungs it had ran together at rail size.
void DrawSkin(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 r = s * kUnit;
    const ImVec2 dir(0.70710678f, -0.70710678f);
    const ImVec2 n(-dir.y, dir.x);
    // One convex path: a line and two discs would darken where they overlap.
    const f32 a = std::atan2(dir.y, dir.x);
    const f32 half = r * 0.52f;
    dl->PathArcTo(ImVec2(c.x + dir.x * half, c.y + dir.y * half), r * 0.7f, a - kPi * 0.5f, a + kPi * 0.5f);
    dl->PathArcTo(ImVec2(c.x - dir.x * half, c.y - dir.y * half), r * 0.7f, a + kPi * 0.5f, a + kPi * 1.5f);
    dl->PathFillConvex(Fade(col, 0.2f));
    const f32 len = r * 0.66f;
    const f32 knob = r * 0.23f;
    dl->AddLine(ImVec2(c.x - dir.x * len, c.y - dir.y * len), ImVec2(c.x + dir.x * len, c.y + dir.y * len), col,
                r * 0.28f);
    for (const f32 end : {-1.0f, 1.0f})
        for (const f32 side : {-1.0f, 1.0f}) {
            const f32 out = len + knob * 0.15f;
            dl->AddCircleFilled(ImVec2(c.x + dir.x * end * out + n.x * side * knob * 0.95f,
                                       c.y + dir.y * end * out + n.y * side * knob * 0.95f),
                                knob, col);
        }
}

void DrawPaint(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    // The brush: a handle and a flared head.
    dl->AddLine(ImVec2(c.x + r * 0.62f, c.y - r * 0.78f), ImVec2(c.x - r * 0.1f, c.y - r * 0.02f),
                col, th * 1.4f);
    const ImVec2 head[3] = {ImVec2(c.x - r * 0.12f, c.y - r * 0.18f),
                            ImVec2(c.x - r * 0.52f, c.y + r * 0.26f),
                            ImVec2(c.x + r * 0.06f, c.y + r * 0.14f)};
    dl->AddTriangle(head[0], head[1], head[2], col, th);
    // The gradient it lays down.
    for (i32 k = 0; k < 3; ++k) {
        const f32 t = static_cast<f32>(k) / 2.0f;
        dl->AddLine(ImVec2(c.x - r * 0.9f, c.y + r * (0.48f + 0.2f * t)),
                    ImVec2(c.x + r * 0.9f, c.y + r * (0.48f + 0.2f * t)), Fade(col, 1.0f - 0.3f * t),
                    th);
    }
}

void DrawEnvelope(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    const auto capsule = [&](f32 half, f32 radius, ImU32 colour, bool dashed) {
        const ImVec2 a(c.x - half, c.y);
        const ImVec2 b(c.x + half, c.y);
        if (!dashed) {
            dl->AddLine(ImVec2(a.x, a.y - radius), ImVec2(b.x, b.y - radius), colour, th);
            dl->AddLine(ImVec2(a.x, a.y + radius), ImVec2(b.x, b.y + radius), colour, th);
        } else {
            for (i32 k = 0; k < 3; ++k) {
                const f32 t0 = static_cast<f32>(k) / 3.0f + 0.04f;
                const f32 t1 = static_cast<f32>(k + 1) / 3.0f - 0.04f;
                for (const f32 sy : {-1.0f, 1.0f}) {
                    dl->AddLine(ImVec2(a.x + (b.x - a.x) * t0, c.y + sy * radius),
                                ImVec2(a.x + (b.x - a.x) * t1, c.y + sy * radius), colour, th);
                }
            }
        }
        dl->PathArcTo(a, radius, 1.5708f, 4.7124f, 12);
        dl->PathStroke(colour, ImDrawFlags_None, th);
        dl->PathArcTo(b, radius, -1.5708f, 1.5708f, 12);
        dl->PathStroke(colour, ImDrawFlags_None, th);
    };
    capsule(r * 0.42f, r * 0.72f, col, false);
    capsule(r * 0.42f, r * 0.34f, Fade(col, 0.7f), true);
}

void DrawPose(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    // A bent joint: two bones meeting at a knuckle, and the arc of the bend.
    const ImVec2 elbow(c.x + r * 0.2f, c.y + r * 0.28f);
    DrawBoneShape(dl, ImVec2(c.x - r * 0.8f, c.y + r * 0.62f), elbow, r * 0.18f, th, col);
    DrawBoneShape(dl, elbow, ImVec2(c.x + r * 0.62f, c.y - r * 0.68f), r * 0.18f, th, col);
    dl->PathArcTo(elbow, r * 0.52f, -1.9f, -0.35f, 12);
    dl->PathStroke(Fade(col, 0.75f), ImDrawFlags_None, th);
}

/// A figure standing in the pose the tool recovers: head, spine, arms level to
/// the sides, legs straight down. It is the shape of the word.
void DrawTPose(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    dl->AddCircle(ImVec2(c.x, c.y - r * 0.66f), r * 0.24f, col, 0, th);
    dl->AddLine(ImVec2(c.x, c.y - r * 0.42f), ImVec2(c.x, c.y + r * 0.18f), col, th);
    // The arms: level, which is the whole point of a T.
    dl->AddLine(ImVec2(c.x - r * 0.84f, c.y - r * 0.18f), ImVec2(c.x + r * 0.84f, c.y - r * 0.18f),
                col, th);
    dl->AddLine(ImVec2(c.x, c.y + r * 0.18f), ImVec2(c.x - r * 0.42f, c.y + r * 0.88f), col, th);
    dl->AddLine(ImVec2(c.x, c.y + r * 0.18f), ImVec2(c.x + r * 0.42f, c.y + r * 0.88f), col, th);
}

/// Rigging: a joint lifted off its place, the bone above following it, the
/// bone below left where it was, faint, and an arrow from the old place.
void DrawRigging(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    const ImVec2 parent(c.x - r * 0.82f, c.y + r * 0.62f);
    const ImVec2 was(c.x - r * 0.02f, c.y + r * 0.2f);
    const ImVec2 now(c.x + r * 0.04f, c.y - r * 0.62f);
    const ImVec2 child(c.x + r * 0.82f, c.y + r * 0.56f);
    DrawBoneShape(dl, was, child, r * 0.16f, th, Fade(col, 0.5f));
    DrawBoneShape(dl, parent, now, r * 0.18f, th, col);
    // The step the joint took, its head at the new place.
    const ImVec2 tip(now.x, now.y + r * 0.3f);
    dl->AddLine(ImVec2(was.x, was.y - r * 0.2f), tip, col, th);
    dl->AddTriangleFilled(ImVec2(tip.x - r * 0.14f, tip.y + r * 0.04f), ImVec2(tip.x + r * 0.14f, tip.y + r * 0.04f),
                          ImVec2(tip.x, tip.y - r * 0.12f), col);
}

void DrawRigid(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    DrawBoneShape(dl, ImVec2(c.x - r * 0.78f, c.y + r * 0.5f), ImVec2(c.x + r * 0.78f, c.y + r * 0.5f),
                  r * 0.18f, th, col);
    // The block the bone carries whole.
    dl->AddRectFilled(ImVec2(c.x - r * 0.5f, c.y - r * 0.72f), ImVec2(c.x + r * 0.5f, c.y - r * 0.02f),
                      col, r * 0.12f);
}

/// An eye: two arcs meeting at the corners, with a pupil — and, when @p shut,
/// the slash that every viewer draws over one it has turned off.
void DrawEye(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col, bool shut) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    const f32 w = r * 0.78f;
    const f32 h = r * 0.46f;
    // Each lid is a quadratic arc from corner to corner; two of them make the
    // almond an eye reads as at any size.
    for (const f32 sign : {-1.0f, 1.0f}) {
        dl->PathLineTo(ImVec2(c.x - w, c.y));
        dl->PathBezierQuadraticCurveTo(ImVec2(c.x, c.y + sign * h * 2.0f), ImVec2(c.x + w, c.y),
                                       12);
        dl->PathStroke(col, ImDrawFlags_None, th);
    }
    dl->AddCircle(c, h * 0.62f, col, 12, th);
    if (shut)
        dl->AddLine(ImVec2(c.x - w * 0.9f, c.y + h * 1.1f), ImVec2(c.x + w * 0.9f, c.y - h * 1.1f),
                    col, th * 1.1f);
}

/// A padlock: a body and a closed shackle.
void DrawPadlock(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    const f32 w = r * 0.52f;
    const ImVec2 lo(c.x - w, c.y - r * 0.02f);
    const ImVec2 hi(c.x + w, c.y + r * 0.62f);
    dl->AddRect(lo, hi, col, r * 0.12f, ImDrawFlags_None, th);
    dl->AddCircleFilled(ImVec2(c.x, (lo.y + hi.y) * 0.5f), th * 1.1f, col, 8);
    dl->PathArcTo(ImVec2(c.x, lo.y), w * 0.62f, 3.1416f, 6.2832f, 14);
    dl->PathStroke(col, ImDrawFlags_None, th);
}

// ---- The Profiles workspace's ----

/// The layers glyph: a solid sheet over the edges of two more, which is one
/// geometry carrying several material sets and drawing one of them.
void DrawProfiles(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    const f32 hw = r;
    const f32 hh = r * 0.5f;
    for (i32 k = 2; k >= 1; --k) {
        const f32 y = c.y - r * 0.4f + r * 0.4f * static_cast<f32>(k);
        const ImVec2 edge[3] = {ImVec2(c.x - hw, y), ImVec2(c.x, y + hh), ImVec2(c.x + hw, y)};
        dl->AddPolyline(edge, 3, Fade(col, k == 2 ? 0.6f : 1.0f), ImDrawFlags_None, th);
    }
    const f32 y = c.y - r * 0.4f;
    dl->AddQuadFilled(ImVec2(c.x - hw, y), ImVec2(c.x, y - hh), ImVec2(c.x + hw, y), ImVec2(c.x, y + hh),
                      col);
}

void DrawAuto(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    const ImVec2 a(c.x - r * 0.35f, c.y + r * 0.16f);
    const ImVec2 b(c.x + r * 0.25f, c.y + r * 0.16f);
    const f32 radius = r * 0.5f;
    dl->AddLine(ImVec2(a.x, a.y - radius), ImVec2(b.x, b.y - radius), col, th);
    dl->AddLine(ImVec2(a.x, a.y + radius), ImVec2(b.x, b.y + radius), col, th);
    dl->PathArcTo(a, radius, 1.5708f, 4.7124f, 12);
    dl->PathStroke(col, ImDrawFlags_None, th);
    dl->PathArcTo(b, radius, -1.5708f, 1.5708f, 12);
    dl->PathStroke(col, ImDrawFlags_None, th);
    // The spark: generated rather than painted.
    const ImVec2 spark(c.x + r * 0.62f, c.y - r * 0.6f);
    for (i32 k = 0; k < 4; ++k) {
        const f32 angle = 0.7854f * static_cast<f32>(k);
        const ImVec2 d(std::cos(angle) * r * 0.3f, std::sin(angle) * r * 0.3f);
        dl->AddLine(ImVec2(spark.x - d.x, spark.y - d.y), ImVec2(spark.x + d.x, spark.y + d.y), col,
                    th);
    }
}

void DrawMerge(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    const f32 small = r * 0.36f;
    const f32 big = r * 0.55f;
    const ImVec2 into(c.x + r - 2.0f * big, c.y);
    for (const f32 sy : {-1.0f, 1.0f}) {
        const ImVec2 mid(c.x - r + small, c.y + sy * (r - small));
        dl->AddRect(ImVec2(mid.x - small, mid.y - small), ImVec2(mid.x + small, mid.y + small), col,
                    0.0f, ImDrawFlags_None, th);
        dl->AddLine(ImVec2(mid.x + small, mid.y), into, col, th);
    }
    dl->AddRect(ImVec2(c.x + r - 2.0f * big, c.y - big), ImVec2(c.x + r, c.y + big), col, 0.0f,
                ImDrawFlags_None, th);
}

void DrawExtents(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    const f32 arm = s * 0.12f;
    for (const f32 sx : {-1.0f, 1.0f}) {
        for (const f32 sy : {-1.0f, 1.0f}) {
            dl->PathLineTo(ImVec2(c.x + sx * r, c.y + sy * (r - arm)));
            dl->PathLineTo(ImVec2(c.x + sx * r, c.y + sy * r));
            dl->PathLineTo(ImVec2(c.x + sx * (r - arm), c.y + sy * r));
            dl->PathStroke(col, ImDrawFlags_None, th);
        }
    }
    // The box's three faces, each pulled in toward its own middle: in one colour
    // the gaps between them are the only way to draw its edges.
    const f32 b = s * 0.21f;
    const f32 w = b * 0.866f;
    const ImVec2 top(c.x, c.y - b);
    const ImVec2 bottom(c.x, c.y + b);
    const ImVec2 upperLeft(c.x - w, c.y - b * 0.5f);
    const ImVec2 upperRight(c.x + w, c.y - b * 0.5f);
    const ImVec2 lowerLeft(c.x - w, c.y + b * 0.5f);
    const ImVec2 lowerRight(c.x + w, c.y + b * 0.5f);
    const auto face = [&](ImVec2 p0, ImVec2 p1, ImVec2 p2, ImVec2 p3) {
        const ImVec2 mid((p0.x + p1.x + p2.x + p3.x) * 0.25f, (p0.y + p1.y + p2.y + p3.y) * 0.25f);
        const auto in = [&](ImVec2 p) { return ImVec2(p.x + (mid.x - p.x) * 0.26f, p.y + (mid.y - p.y) * 0.26f); };
        dl->AddQuadFilled(in(p0), in(p1), in(p2), in(p3), col);
    };
    face(top, upperRight, c, upperLeft);
    face(c, upperRight, lowerRight, bottom);
    face(c, bottom, lowerLeft, upperLeft);
}

/// A frame with a handle on each corner and a knob on a stem over it: the box
/// a selection is moved, scaled and turned by.
void DrawTransformBox(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    // Low in its square, so the knob has its room over the frame.
    const ImVec2 lo(c.x - r * 0.85f, c.y - r * 0.3f);
    const ImVec2 hi(c.x + r * 0.85f, c.y + r * 0.85f);
    dl->AddRect(lo, hi, col, 0.0f, ImDrawFlags_None, th);
    const f32 half = std::max(1.5f, s * 0.07f);
    for (const ImVec2 at : {lo, ImVec2(hi.x, lo.y), hi, ImVec2(lo.x, hi.y)})
        dl->AddRectFilled(ImVec2(at.x - half, at.y - half), ImVec2(at.x + half, at.y + half), col);
    const ImVec2 knob(c.x, c.y - r * 0.85f);
    dl->AddLine(ImVec2(c.x, lo.y), knob, col, th);
    dl->AddCircleFilled(knob, half * 1.25f, col, 12);
}

// The Curve Editor's. A key is the graph's dot rather than the timeline's
// diamond, so the toolbar reads as being about what is under it.

f32 KeyDot(f32 s) {
    return std::max(1.6f, s * 0.07f);
}

/// A filled head at @p tip pointing along the unit @p d.
void FillHead(ImDrawList* dl, ImVec2 tip, ImVec2 d, f32 s, ImU32 col) {
    const ImVec2 n(-d.y, d.x);
    const f32 hl = s * 0.13f;
    const f32 hw = s * 0.09f;
    dl->AddTriangleFilled(tip, ImVec2(tip.x - d.x * hl + n.x * hw, tip.y - d.y * hl + n.y * hw),
                          ImVec2(tip.x - d.x * hl - n.x * hw, tip.y - d.y * hl - n.y * hw), col);
}

/// A key and an arrow pointing away from it along each of @p dirs.
void DrawMoveKeys(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col, std::initializer_list<ImVec2> dirs) {
    const f32 th = Stroke(s);
    dl->AddCircleFilled(c, s * 0.08f, col);
    for (const ImVec2& d : dirs) {
        const ImVec2 tip(c.x + d.x * s * kUnit, c.y + d.y * s * kUnit);
        dl->AddLine(ImVec2(c.x + d.x * s * 0.08f, c.y + d.y * s * 0.08f),
                    ImVec2(tip.x - d.x * s * 0.1f, tip.y - d.y * s * 0.1f), col, th);
        FillHead(dl, tip, d, s, col);
    }
}

/// A double arrow between two bars across @p d: a span stretched along it.
void DrawScaleSpan(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col, ImVec2 d) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    const f32 bar = s * 0.20f;
    const ImVec2 n(-d.y, d.x);
    for (const f32 side : {-1.0f, 1.0f}) {
        const ImVec2 at(c.x + d.x * r * side, c.y + d.y * r * side);
        dl->AddLine(ImVec2(at.x - n.x * bar, at.y - n.y * bar), ImVec2(at.x + n.x * bar, at.y + n.y * bar), col, th);
        const ImVec2 tip(c.x + d.x * (r - th * 1.6f) * side, c.y + d.y * (r - th * 1.6f) * side);
        FillHead(dl, tip, ImVec2(d.x * side, d.y * side), s, col);
    }
    const f32 shaft = r - th * 1.6f - s * 0.1f;
    dl->AddLine(ImVec2(c.x - d.x * shaft, c.y - d.y * shaft), ImVec2(c.x + d.x * shaft, c.y + d.y * shaft), col, th);
}

/// A handle through @p key along the unit @p d: a thin line, a square at each end.
void DrawHandle(ImDrawList* dl, ImVec2 key, ImVec2 d, f32 arm, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const ImVec2 lo(key.x - d.x * arm, key.y - d.y * arm);
    const ImVec2 hi(key.x + d.x * arm, key.y + d.y * arm);
    dl->AddLine(lo, hi, col, th * 0.75f);
    const f32 h = std::max(1.2f, s * 0.045f);
    dl->AddRectFilled(ImVec2(lo.x - h, lo.y - h), ImVec2(lo.x + h, lo.y + h), col);
    dl->AddRectFilled(ImVec2(hi.x - h, hi.y - h), ImVec2(hi.x + h, hi.y + h), col);
}

/// A key and the curve through it as @p icon's tangents leave it: a corner
/// (linear); a bend along a slanted handle (smooth); or a rounded top along a
/// level one (flat), a peak so that the level handle is what the eye finds.
void DrawTangents(ImDrawList* dl, Icon icon, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    if (icon == Icon::TangentFlat) {
        const ImVec2 key(c.x, c.y - r * 0.35f);
        for (const f32 side : {-1.0f, 1.0f}) {
            const ImVec2 foot(c.x + side * r, c.y + r * 0.8f);
            dl->PathLineTo(foot);
            dl->PathBezierCubicCurveTo(ImVec2(foot.x - side * r * 0.25f, key.y), ImVec2(key.x + side * r * 0.35f, key.y),
                                       key);
            dl->PathStroke(col, ImDrawFlags_None, th);
        }
        DrawHandle(dl, key, ImVec2(1.0f, 0.0f), r * 0.75f, s, col);
        dl->AddCircleFilled(key, s * 0.08f, col);
        return;
    }
    const ImVec2 k[3] = {ImVec2(c.x - r, c.y + r * 0.8f), ImVec2(c.x - r * 0.2f, c.y - r * 0.2f),
                         ImVec2(c.x + r, c.y - r * 0.55f)};
    if (icon == Icon::TangentLinear) {
        dl->PathLineTo(k[0]);
        dl->PathLineTo(k[1]);
        dl->PathLineTo(k[2]);
        dl->PathStroke(col, ImDrawFlags_None, th);
    } else {
        // Catmull-Rom through the three, as Smooth sets them: one-sided at the ends.
        const ImVec2 m[3] = {ImVec2(k[1].x - k[0].x, k[1].y - k[0].y),
                             ImVec2((k[2].x - k[0].x) * 0.5f, (k[2].y - k[0].y) * 0.5f),
                             ImVec2(k[2].x - k[1].x, k[2].y - k[1].y)};
        dl->PathLineTo(k[0]);
        for (i32 i = 0; i < 2; ++i)
            dl->PathBezierCubicCurveTo(ImVec2(k[i].x + m[i].x / 3.0f, k[i].y + m[i].y / 3.0f),
                                       ImVec2(k[i + 1].x - m[i + 1].x / 3.0f, k[i + 1].y - m[i + 1].y / 3.0f), k[i + 1]);
        dl->PathStroke(col, ImDrawFlags_None, th);
        const f32 len = std::sqrt(m[1].x * m[1].x + m[1].y * m[1].y);
        DrawHandle(dl, k[1], ImVec2(m[1].x / len, m[1].y / len), r * 0.75f, s, col);
    }
    dl->AddCircleFilled(k[1], s * 0.08f, col);
}

void DrawCurveTool(ImDrawList* dl, Icon icon, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    switch (icon) {
    case Icon::MoveKeys:
        DrawMoveKeys(dl, c, s, col, {ImVec2(1, 0), ImVec2(-1, 0), ImVec2(0, 1), ImVec2(0, -1)});
        break;
    case Icon::MoveKeysTime:
        DrawMoveKeys(dl, c, s, col, {ImVec2(1, 0), ImVec2(-1, 0)});
        break;
    case Icon::MoveKeysValue:
        DrawMoveKeys(dl, c, s, col, {ImVec2(0, 1), ImVec2(0, -1)});
        break;
    case Icon::AddKey: {
        // A key, as the timeline and the tree draw one, and a plus at its
        // shoulder: two solid marks, where a key on a curve under a plus was
        // three thin ones that ran together at a button's size.
        FillKey(dl, ImVec2(c.x - r * 0.32f, c.y + r * 0.24f), r * 0.56f, r * 0.74f, col);
        const ImVec2 plus(std::floor(c.x + r * 0.56f) + 0.5f, std::floor(c.y - r * 0.52f) + 0.5f);
        const f32 arm = r * 0.44f;
        dl->AddLine(ImVec2(plus.x - arm, plus.y), ImVec2(plus.x + arm, plus.y), col, th * 1.2f);
        dl->AddLine(ImVec2(plus.x, plus.y - arm), ImVec2(plus.x, plus.y + arm), col, th * 1.2f);
        break;
    }
    case Icon::ScaleTime:
        DrawScaleSpan(dl, c, s, col, ImVec2(1, 0));
        break;
    case Icon::ScaleValues:
        DrawScaleSpan(dl, c, s, col, ImVec2(0, 1));
        break;
    case Icon::TangentSmooth:
    case Icon::TangentFlat:
    case Icon::TangentLinear:
        DrawTangents(dl, icon, c, s, col);
        break;
    case Icon::Normalize: {
        // The band a normalised curve fills, and one wave touching both edges.
        const f32 w = s * kWide;
        dl->AddLine(ImVec2(c.x - w, c.y - r), ImVec2(c.x + w, c.y - r), col, th * 0.7f);
        dl->AddLine(ImVec2(c.x - w, c.y + r), ImVec2(c.x + w, c.y + r), col, th * 0.7f);
        const f32 amp = r - th * 1.1f;
        constexpr i32 kSteps = 20;
        for (i32 i = 0; i <= kSteps; ++i) {
            const f32 u = static_cast<f32>(i) / kSteps;
            dl->PathLineTo(ImVec2(c.x - w * 0.85f + u * w * 1.7f, c.y - amp * std::sin(u * 2.0f * kPi)));
        }
        dl->PathStroke(col, ImDrawFlags_None, th);
        break;
    }
    case Icon::FrameKeys: {
        const f32 arm = s * 0.12f;
        for (const f32 sx : {-1.0f, 1.0f}) {
            for (const f32 sy : {-1.0f, 1.0f}) {
                dl->PathLineTo(ImVec2(c.x + sx * r, c.y + sy * (r - arm)));
                dl->PathLineTo(ImVec2(c.x + sx * r, c.y + sy * r));
                dl->PathLineTo(ImVec2(c.x + sx * (r - arm), c.y + sy * r));
                dl->PathStroke(col, ImDrawFlags_None, th);
            }
        }
        const ImVec2 from(c.x - s * 0.15f, c.y + s * 0.11f);
        const ImVec2 to(c.x + s * 0.15f, c.y - s * 0.11f);
        dl->PathLineTo(from);
        dl->PathBezierCubicCurveTo(ImVec2(c.x, from.y), ImVec2(c.x, to.y), to);
        dl->PathStroke(col, ImDrawFlags_None, th);
        dl->AddCircleFilled(from, KeyDot(s), col);
        dl->AddCircleFilled(to, KeyDot(s), col);
        break;
    }
    case Icon::KeyedOnly:
        FillKey(dl, c, s * 0.21f, s * 0.28f, col);
        break;
    case Icon::CopyKey: {
        // The key it is taken from, an outline up and to the left, and the
        // copy solid in front of it: a copy glyph's two sheets, as keys.
        const ImVec2 from(c.x - s * 0.13f, c.y - s * 0.07f);
        const f32 w = s * 0.15f;
        const f32 h = s * 0.21f;
        dl->PathLineTo(ImVec2(from.x, from.y - h));
        dl->PathLineTo(ImVec2(from.x + w, from.y));
        dl->PathLineTo(ImVec2(from.x, from.y + h));
        dl->PathLineTo(ImVec2(from.x - w, from.y));
        dl->PathStroke(col, ImDrawFlags_Closed, th);
        FillKey(dl, ImVec2(c.x + s * 0.12f, c.y + s * 0.07f), s * 0.16f, s * 0.22f, col);
        break;
    }
    case Icon::MulticopyKeys: {
        // Copy Key's outline, and two copies of it side by side: one key to
        // several places.
        const ImVec2 from(c.x - s * 0.22f, c.y - s * 0.07f);
        const f32 w = s * 0.11f;
        const f32 h = s * 0.19f;
        dl->PathLineTo(ImVec2(from.x, from.y - h));
        dl->PathLineTo(ImVec2(from.x + w, from.y));
        dl->PathLineTo(ImVec2(from.x, from.y + h));
        dl->PathLineTo(ImVec2(from.x - w, from.y));
        dl->PathStroke(col, ImDrawFlags_Closed, th);
        for (const f32 x : {0.02f, 0.25f})
            FillKey(dl, ImVec2(c.x + s * x, c.y + s * 0.07f), s * 0.10f, s * 0.19f, col);
        break;
    }
    case Icon::Pointer: {
        // The arrow every desktop draws, on its own grid 11 wide and 19 tall: a
        // head and a tail apart, since at this size a filled outline closes the
        // notch between them.
        const f32 k = 2.0f * s * 0.33f / 19.0f;
        const auto at = [&](f32 x, f32 y) { return ImVec2(c.x + (x - 5.5f) * k, c.y + (y - 9.5f) * k); };
        dl->AddTriangleFilled(at(0, 0), at(0, 15), at(11, 11), col);
        dl->AddLine(at(5.0f, 12.0f), at(8.2f, 19.0f), col, 2.6f * k);
        break;
    }
    case Icon::KeyProperties: {
        FillKey(dl, ImVec2(c.x - s * 0.18f, c.y), s * 0.11f, s * 0.17f, col);
        for (const f32 y : {-0.17f, 0.0f, 0.17f})
            dl->AddLine(ImVec2(c.x + s * 0.0f, c.y + s * y), ImVec2(c.x + r, c.y + s * y), col, th);
        break;
    }
    default:
        break;
    }
}

/// One transport triangle, pointing along @p dir (+1 right, -1 left), its point
/// at @p tipX.
void FillArrow(ImDrawList* dl, f32 tipX, f32 cy, f32 len, f32 half, f32 dir, ImU32 col) {
    const f32 back = tipX - dir * len;
    dl->AddTriangleFilled(ImVec2(back, cy - half), ImVec2(tipX, cy), ImVec2(back, cy + half), col);
}

void DrawTimelineTransport(ImDrawList* dl, Icon icon, ImVec2 c, f32 s, ImU32 col) {
    const f32 half = s * 0.22f;
    const f32 len = s * 0.24f;
    const f32 bar = std::max(1.5f, s * 0.08f);
    switch (icon) {
    case Icon::Stop: {
        const f32 r = s * 0.22f;
        dl->AddRectFilled(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), col, r * 0.15f);
        break;
    }
    case Icon::GoStart:
    case Icon::GoEnd: {
        // |<<  and  >>|: the pair of triangles is centred with the bar outside it.
        const f32 dir = icon == Icon::GoEnd ? 1.0f : -1.0f;
        const f32 edge = c.x + dir * s * kUnit;
        dl->AddRectFilled(ImVec2(std::min(edge, edge - dir * bar), c.y - half),
                          ImVec2(std::max(edge, edge - dir * bar), c.y + half), col);
        const f32 tip = edge - dir * bar;
        FillArrow(dl, tip, c.y, len * 0.85f, half, dir, col);
        FillArrow(dl, tip - dir * len * 0.85f, c.y, len * 0.85f, half, dir, col);
        break;
    }
    case Icon::StepBack:
    case Icon::StepForward: {
        // <|  and  |>: one triangle and the bar it steps from.
        const f32 dir = icon == Icon::StepForward ? 1.0f : -1.0f;
        const f32 barX = c.x - dir * len * 0.5f;
        dl->AddRectFilled(ImVec2(std::min(barX, barX - dir * bar), c.y - half),
                          ImVec2(std::max(barX, barX - dir * bar), c.y + half), col);
        FillArrow(dl, c.x + dir * len * 0.75f, c.y, len, half, dir, col);
        break;
    }
    case Icon::PrevKey:
    case Icon::NextKey: {
        // <<>  and  <>>: which way the next key is, and the key.
        const f32 dir = icon == Icon::NextKey ? 1.0f : -1.0f;
        FillKey(dl, ImVec2(c.x - dir * s * 0.12f, c.y), s * 0.12f, s * 0.20f, col);
        FillArrow(dl, c.x + dir * s * kUnit, c.y, len * 0.8f, half * 0.8f, dir, col);
        break;
    }
    case Icon::Loop: {
        // A track in two halves, each bending round one end and running to a
        // head: the top one going on, the bottom one coming back.
        const f32 w = s * kUnit;
        const f32 h = s * 0.19f;
        const f32 th = Stroke(s);
        for (const f32 dir : {1.0f, -1.0f}) {
            dl->PathArcTo(ImVec2(c.x - dir * (w - h), c.y), h, dir > 0.0f ? kPi : 0.0f,
                          dir > 0.0f ? kPi * 1.5f : kPi * 0.5f);
            const ImVec2 end(c.x + dir * w * 0.36f, c.y - dir * h);
            dl->PathLineTo(end);
            dl->PathStroke(col, ImDrawFlags_None, th);
            dl->AddTriangleFilled(ImVec2(end.x + dir * th * 2.2f, end.y), ImVec2(end.x, end.y + dir * th * 1.6f),
                                  ImVec2(end.x, end.y - dir * th * 1.6f), col);
        }
        break;
    }
    case Icon::Magnet: {
        // A horseshoe, bow down. The poles are cut off from it by a gap: they
        // are what make a U a magnet.
        const f32 arm = s * 0.17f;
        const f32 th = s * 0.13f;
        const f32 top = c.y - s * kUnit;
        const f32 pole = s * 0.13f;
        const f32 gap = std::max(1.0f, s * 0.05f);
        const f32 bow = c.y + s * kUnit - arm - th * 0.5f;
        dl->PathLineTo(ImVec2(c.x - arm, top + pole + gap));
        dl->PathArcTo(ImVec2(c.x, bow), arm, kPi, 0.0f);
        dl->PathLineTo(ImVec2(c.x + arm, top + pole + gap));
        dl->PathStroke(col, ImDrawFlags_None, th);
        for (const f32 x : {c.x - arm, c.x + arm})
            dl->AddRectFilled(ImVec2(x - th * 0.5f, top), ImVec2(x + th * 0.5f, top + pole), col);
        break;
    }
    case Icon::Gamepad: {
        // The pad seen from above, its two grips hanging off the ends: it is
        // the grips that keep the outline from reading as a cassette. Wider
        // than the grid allows the rest, for the room the cross and the two
        // buttons need inside it.
        const f32 w = s * 0.37f;
        const f32 top = c.y - s * 0.20f;
        const f32 waist = c.y + s * 0.07f;
        const f32 foot = c.y + s * 0.24f;
        const f32 grip = s * 0.15f;
        const f32 th = Stroke(s);
        dl->PathLineTo(ImVec2(c.x - w + grip, foot));
        dl->PathLineTo(ImVec2(c.x - w, waist));
        dl->PathLineTo(ImVec2(c.x - w + grip * 0.45f, top));
        dl->PathLineTo(ImVec2(c.x + w - grip * 0.45f, top));
        dl->PathLineTo(ImVec2(c.x + w, waist));
        dl->PathLineTo(ImVec2(c.x + w - grip, foot));
        dl->PathLineTo(ImVec2(c.x + w - grip * 1.9f, waist));
        dl->PathLineTo(ImVec2(c.x - w + grip * 1.9f, waist));
        dl->PathStroke(col, ImDrawFlags_Closed, th);
        const f32 reach = s * 0.07f;
        const ImVec2 cross(c.x - w * 0.47f, c.y - s * 0.065f);
        dl->AddLine(ImVec2(cross.x - reach, cross.y), ImVec2(cross.x + reach, cross.y), col, th);
        dl->AddLine(ImVec2(cross.x, cross.y - reach), ImVec2(cross.x, cross.y + reach), col, th);
        dl->AddCircleFilled(ImVec2(c.x + w * 0.47f, c.y - s * 0.065f), std::max(1.2f, s * 0.06f), col, 8);
        break;
    }
    case Icon::More: {
        const f32 dot = std::max(1.2f, s * 0.06f);
        for (const f32 x : {-0.2f, 0.0f, 0.2f})
            dl->AddCircleFilled(ImVec2(c.x + s * x, c.y), dot, col, 10);
        break;
    }
    default:
        break;
    }
}

void DrawTransport(ImDrawList* dl, Icon icon, ImVec2 c, f32 s, ImU32 col) {
    switch (icon) {
    case Icon::Play: {
        // The box sits a shade right of centre: a triangle centred on its
        // bounding box reads as leaning left, because its mass is in the flat
        // edge rather than at the point.
        const f32 h = s * 0.28f;
        const f32 back = c.x - s * 0.20f;
        const f32 tip = c.x + s * 0.24f;
        dl->AddTriangleFilled(ImVec2(back, c.y - h), ImVec2(tip, c.y), ImVec2(back, c.y + h), col);
        break;
    }
    case Icon::Pause: {
        const f32 bar = s * 0.12f;
        const f32 gap = s * 0.08f; // half the space between the two bars
        const f32 h = s * 0.28f;
        dl->AddRectFilled(ImVec2(c.x - gap - bar, c.y - h), ImVec2(c.x - gap, c.y + h), col, bar * 0.3f);
        dl->AddRectFilled(ImVec2(c.x + gap, c.y - h), ImVec2(c.x + gap + bar, c.y + h), col, bar * 0.3f);
        break;
    }
    case Icon::Restart: {
        // The circle-arrow everything else uses for "play it again": most of a
        // circle with the gap across the top, and the head at the END of travel,
        // so the arrow points the way the stroke was going.
        const f32 r = s * 0.26f;
        const f32 th = Stroke(s) * 1.2f;
        constexpr f32 kFrom = -0.28f * kPi;
        constexpr f32 kTo = 1.28f * kPi;
        dl->PathArcTo(c, r, kFrom, kTo);
        dl->PathStroke(col, ImDrawFlags_None, th);

        // Tangent at kTo, in the direction the arc was drawn, and its normal.
        // The head's base sits ON the arc's last point so the two read as one
        // stroke; longer than it is wide, or it looks like a blob.
        const ImVec2 end(c.x + r * std::cos(kTo), c.y + r * std::sin(kTo));
        const ImVec2 dir(-std::sin(kTo), std::cos(kTo));
        const ImVec2 nrm(-dir.y, dir.x);
        const f32 len = th * 2.3f;
        const f32 wide = th * 1.15f;
        dl->AddTriangleFilled(ImVec2(end.x + dir.x * len, end.y + dir.y * len),
                              ImVec2(end.x + nrm.x * wide, end.y + nrm.y * wide),
                              ImVec2(end.x - nrm.x * wide, end.y - nrm.y * wide), col);
        break;
    }
    case Icon::Tracks: {
        // Three stacked bars of unequal length — the track list a timeline puts
        // beside its transport, which is what these open.
        const f32 th = Stroke(s) * 1.35f;
        const f32 x0 = c.x - s * kWide;
        const f32 w[3] = {s * kWide * 2.0f, s * kWide * 1.15f, s * kWide * 1.6f};
        for (i32 i = 0; i < 3; ++i) {
            const f32 y = c.y + (static_cast<f32>(i) - 1.0f) * s * 0.21f;
            dl->AddRectFilled(ImVec2(x0, y - th * 0.5f), ImVec2(x0 + w[i], y + th * 0.5f), col, th * 0.5f);
        }
        break;
    }
    default:
        break;
    }
}

// ---- The Skin workspace's ribbon, panel and wheel (EDIT_MODE_SKIN_UX_DESIGN.md §3.6) ----
//
// Most of these sit on a frame-height square with no word beside them, so each
// is one idea drawn on the grid above: what a click picks, what a drag draws,
// what a command does to the weights. Dashed lines are "a selection", a bone is
// a bone, and a filled shape is the thing the command acts on.

ImVec2 Lerp2(ImVec2 a, ImVec2 b, f32 t) {
    return ImVec2(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t);
}

/// @p n dashes from @p a to @p b: how a selection's edge is drawn.
void DashLine(ImDrawList* dl, ImVec2 a, ImVec2 b, i32 n, ImU32 col, f32 th) {
    for (i32 k = 0; k < n; ++k) {
        const f32 t0 = (static_cast<f32>(k) + 0.18f) / static_cast<f32>(n);
        const f32 t1 = (static_cast<f32>(k) + 0.82f) / static_cast<f32>(n);
        dl->AddLine(Lerp2(a, b, t0), Lerp2(a, b, t1), col, th);
    }
}

void DashRect(ImDrawList* dl, ImVec2 lo, ImVec2 hi, ImU32 col, f32 th) {
    DashLine(dl, lo, ImVec2(hi.x, lo.y), 3, col, th);
    DashLine(dl, ImVec2(hi.x, lo.y), hi, 3, col, th);
    DashLine(dl, hi, ImVec2(lo.x, hi.y), 3, col, th);
    DashLine(dl, ImVec2(lo.x, hi.y), lo, 3, col, th);
}

/// A filled arrowhead with its tip at @p tip, pointing along the unit @p d.
void Head(ImDrawList* dl, ImVec2 tip, ImVec2 d, f32 len, f32 half, ImU32 col) {
    const ImVec2 n(-d.y, d.x);
    const ImVec2 back(tip.x - d.x * len, tip.y - d.y * len);
    dl->AddTriangleFilled(tip, ImVec2(back.x + n.x * half, back.y + n.y * half),
                          ImVec2(back.x - n.x * half, back.y - n.y * half), col);
}

/// A padlock whose shackle has swung open: the body, and the arc lifted clear
/// of it on one leg.
void DrawOpenPadlock(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    const f32 w = r * 0.52f;
    const ImVec2 lo(c.x - w, c.y - r * 0.02f);
    const ImVec2 hi(c.x + w, c.y + r * 0.62f);
    dl->AddRect(lo, hi, col, r * 0.12f, ImDrawFlags_None, th);
    dl->AddCircleFilled(ImVec2(c.x, (lo.y + hi.y) * 0.5f), th * 1.1f, col, 8);
    const ImVec2 hinge(c.x - w * 0.62f, lo.y);
    const ImVec2 centre(hinge.x + w * 0.62f, lo.y - r * 0.32f);
    dl->AddLine(hinge, ImVec2(hinge.x, centre.y), col, th);
    dl->PathArcTo(centre, w * 0.62f, 3.1416f, 6.2832f, 14);
    dl->PathStroke(col, ImDrawFlags_None, th);
}

/// A clipboard: the board, its clip, and two lines of what is on it.
void DrawClipboard(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    dl->AddRect(ImVec2(c.x - r * 0.75f, c.y - r * 0.8f), ImVec2(c.x + r * 0.75f, c.y + r), col,
                r * 0.1f, ImDrawFlags_None, th);
    dl->AddRectFilled(ImVec2(c.x - r * 0.38f, c.y - r * 1.02f), ImVec2(c.x + r * 0.38f, c.y - r * 0.58f),
                      col, r * 0.08f);
    for (const f32 y : {-0.05f, 0.42f})
        dl->AddLine(ImVec2(c.x - r * 0.4f, c.y + r * y), ImVec2(c.x + r * 0.4f, c.y + r * y), col, th * 0.9f);
}

/// A bone lying across the glyph's lower left, leaving the upper right for the
/// sign that says what happens to it.
void DrawSignedBone(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col, bool plus) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    DrawBoneShape(dl, ImVec2(c.x - r * 0.85f, c.y + r * 0.7f), ImVec2(c.x + r * 0.15f, c.y - r * 0.2f),
                  r * 0.2f, th, col);
    const ImVec2 sign(c.x + r * 0.62f, c.y - r * 0.62f);
    const f32 arm = r * 0.4f;
    dl->AddLine(ImVec2(sign.x - arm, sign.y), ImVec2(sign.x + arm, sign.y), col, th * 1.3f);
    if (plus)
        dl->AddLine(ImVec2(sign.x, sign.y - arm), ImVec2(sign.x, sign.y + arm), col, th * 1.3f);
}

/// The brush ring every brush mode wears, and what goes inside it.
void DrawBrushMode(ImDrawList* dl, Icon icon, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    dl->AddCircle(c, r, col, 20, th);
    const f32 k = r * 0.5f;
    switch (icon) {
    case Icon::BrushAdd:
        dl->AddLine(ImVec2(c.x - k, c.y), ImVec2(c.x + k, c.y), col, th * 1.2f);
        dl->AddLine(ImVec2(c.x, c.y - k), ImVec2(c.x, c.y + k), col, th * 1.2f);
        break;
    case Icon::BrushSubtract:
        dl->AddLine(ImVec2(c.x - k, c.y), ImVec2(c.x + k, c.y), col, th * 1.2f);
        break;
    case Icon::BrushSet:
        for (const f32 y : {-0.36f, 0.36f})
            dl->AddLine(ImVec2(c.x - k, c.y + k * y), ImVec2(c.x + k, c.y + k * y), col, th * 1.1f);
        break;
    case Icon::BrushSmooth: {
        constexpr i32 kSteps = 12;
        for (i32 i = 0; i <= kSteps; ++i) {
            const f32 u = static_cast<f32>(i) / kSteps;
            dl->PathLineTo(ImVec2(c.x - k + u * 2.0f * k, c.y - k * 0.45f * std::sin(u * 2.0f * kPi)));
        }
        dl->PathStroke(col, ImDrawFlags_None, th * 1.1f);
        break;
    }
    case Icon::BrushSharpen: {
        const ImVec2 peak[3] = {ImVec2(c.x - k, c.y + k * 0.45f), ImVec2(c.x, c.y - k * 0.55f),
                                ImVec2(c.x + k, c.y + k * 0.45f)};
        dl->AddPolyline(peak, 3, col, ImDrawFlags_None, th * 1.1f);
        break;
    }
    default:
        break;
    }
}

/// A falloff's profile from the brush's centre (left, full strength) to its
/// edge (right, none), over the axis it falls to. Half a profile rather than
/// the whole bell: at button size a whole smooth bell and a whole tent are the
/// same triangle, while the half is an S, a slope and a step.
void DrawFalloff(ImDrawList* dl, Icon icon, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    const f32 base = c.y + r * 0.78f;
    const f32 top = c.y - r * 0.78f;
    dl->AddLine(ImVec2(c.x - r, base), ImVec2(c.x + r, base), Fade(col, 0.5f), th * 0.8f);
    dl->AddLine(ImVec2(c.x - r, top), ImVec2(c.x - r, base), Fade(col, 0.5f), th * 0.8f);
    if (icon == Icon::FalloffSmooth) {
        dl->PathLineTo(ImVec2(c.x - r, top));
        dl->PathBezierCubicCurveTo(ImVec2(c.x + r * 0.1f, top), ImVec2(c.x - r * 0.1f, base), ImVec2(c.x + r, base),
                                   16);
        dl->PathStroke(col, ImDrawFlags_None, th * 1.2f);
    } else if (icon == Icon::FalloffLinear) {
        dl->AddLine(ImVec2(c.x - r, top), ImVec2(c.x + r, base), col, th * 1.2f);
    } else {
        const ImVec2 step[3] = {ImVec2(c.x - r, top), ImVec2(c.x + r * 0.55f, top), ImVec2(c.x + r * 0.55f, base)};
        dl->AddPolyline(step, 3, col, ImDrawFlags_None, th * 1.2f);
    }
}

void DrawSkinGlyph(ImDrawList* dl, Icon icon, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    const f32 dot = th * 1.15f;
    switch (icon) {
    // ---- What a click picks ----
    case Icon::PickPoint: {
        const ImVec2 a(c.x - r, c.y + r * 0.72f), b(c.x + r, c.y + r * 0.72f), t(c.x, c.y - r * 0.55f);
        dl->AddTriangle(a, b, t, Fade(col, 0.7f), th);
        dl->AddCircleFilled(a, dot, col);
        dl->AddCircleFilled(b, dot, col);
        dl->AddCircleFilled(t, th * 2.3f, col);
        break;
    }
    case Icon::PickFace: {
        const f32 y0 = c.y + r * 0.62f;
        const f32 y1 = c.y - r * 0.62f;
        dl->AddTriangle(ImVec2(c.x - r * 1.05f, y0), ImVec2(c.x - r * 0.05f, y0), ImVec2(c.x - r * 0.55f, y1),
                        Fade(col, 0.7f), th);
        dl->AddTriangle(ImVec2(c.x + r * 0.05f, y0), ImVec2(c.x + r * 1.05f, y0), ImVec2(c.x + r * 0.55f, y1),
                        Fade(col, 0.7f), th);
        dl->AddTriangleFilled(ImVec2(c.x - r * 0.5f, y1), ImVec2(c.x + r * 0.5f, y1), ImVec2(c.x, y0), col);
        break;
    }
    case Icon::PickIsland: {
        const ImVec2 solid[4] = {ImVec2(c.x - r, c.y - r * 0.45f), ImVec2(c.x - r * 0.2f, c.y - r * 0.8f),
                                 ImVec2(c.x - r * 0.1f, c.y + r * 0.35f), ImVec2(c.x - r * 0.85f, c.y + r * 0.72f)};
        dl->AddConvexPolyFilled(solid, 4, col);
        const ImVec2 other[4] = {ImVec2(c.x + r * 0.28f, c.y - r * 0.3f), ImVec2(c.x + r, c.y - r * 0.58f),
                                 ImVec2(c.x + r * 0.9f, c.y + r * 0.66f), ImVec2(c.x + r * 0.32f, c.y + r * 0.5f)};
        dl->AddPolyline(other, 4, Fade(col, 0.7f), ImDrawFlags_Closed, th);
        break;
    }
    case Icon::PickMesh:
        dl->AddRectFilled(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), Fade(col, 0.45f));
        DrawMeshQuad(dl, c, s, col);
        break;
    // ---- What a drag draws ----
    case Icon::RegionBox:
        DashRect(dl, ImVec2(c.x - r, c.y - r * 0.78f), ImVec2(c.x + r, c.y + r * 0.78f), col, th);
        break;
    case Icon::RegionLasso: {
        const ImVec2 o(c.x + r * 0.08f, c.y - r * 0.18f);
        constexpr i32 kSegments = 14;
        for (i32 k = 0; k < kSegments; k += 2) {
            const f32 a0 = 2.0f * kPi * static_cast<f32>(k) / kSegments;
            const f32 a1 = 2.0f * kPi * static_cast<f32>(k + 1) / kSegments;
            dl->AddLine(ImVec2(o.x + r * 0.95f * std::cos(a0), o.y + r * 0.6f * std::sin(a0)),
                        ImVec2(o.x + r * 0.95f * std::cos(a1), o.y + r * 0.6f * std::sin(a1)), col, th);
        }
        // The tail, where the drag began and ended.
        const ImVec2 from(o.x - r * 0.55f, o.y + r * 0.5f);
        dl->PathLineTo(from);
        dl->PathBezierQuadraticCurveTo(ImVec2(from.x - r * 0.1f, c.y + r * 0.95f),
                                       ImVec2(c.x - r * 0.95f, c.y + r * 0.9f), 8);
        dl->PathStroke(col, ImDrawFlags_None, th);
        break;
    }
    case Icon::RegionBrush:
        dl->AddCircle(c, r * 0.95f, col, 20, th);
        dl->AddCircleFilled(ImVec2(c.x - r * 0.35f, c.y + r * 0.25f), dot, col);
        dl->AddCircleFilled(ImVec2(c.x + r * 0.35f, c.y + r * 0.25f), dot, col);
        dl->AddCircleFilled(ImVec2(c.x, c.y - r * 0.35f), dot, col);
        break;
    case Icon::Visible:
        DrawEye(dl, c, s, col, /*shut=*/false);
        break;
    // ---- The selection's commands ----
    case Icon::SelectAll:
    case Icon::SelectNone:
    case Icon::SelectInvert: {
        const ImVec2 lo(c.x - r, c.y - r);
        const ImVec2 hi(c.x + r, c.y + r);
        DashRect(dl, lo, hi, col, th);
        if (icon == Icon::SelectAll) {
            for (const f32 x : {-0.45f, 0.0f, 0.45f})
                for (const f32 y : {-0.45f, 0.0f, 0.45f})
                    dl->AddCircleFilled(ImVec2(c.x + r * x, c.y + r * y), dot, col);
        } else if (icon == Icon::SelectInvert) {
            const f32 in = th * 1.8f;
            dl->AddTriangleFilled(ImVec2(hi.x - in, lo.y + in), ImVec2(hi.x - in, hi.y - in),
                                  ImVec2(lo.x + in, hi.y - in), col);
        }
        break;
    }
    case Icon::Grow:
    case Icon::Shrink: {
        dl->AddCircleFilled(c, r * 0.22f, col);
        const ImVec2 dirs[4] = {ImVec2(0, -1), ImVec2(1, 0), ImVec2(0, 1), ImVec2(-1, 0)};
        for (const ImVec2& d : dirs) {
            if (icon == Icon::Grow)
                Head(dl, ImVec2(c.x + d.x * r * 1.02f, c.y + d.y * r * 1.02f), d, r * 0.42f, r * 0.34f, col);
            else
                Head(dl, ImVec2(c.x + d.x * r * 0.5f, c.y + d.y * r * 0.5f), ImVec2(-d.x, -d.y), r * 0.42f,
                     r * 0.34f, col);
        }
        break;
    }
    case Icon::Islands:
        dl->AddRectFilled(ImVec2(c.x - r, c.y - r * 0.75f), ImVec2(c.x - r * 0.12f, c.y + r * 0.2f), col,
                          r * 0.3f);
        dl->AddRectFilled(ImVec2(c.x + r * 0.08f, c.y - r * 0.12f), ImVec2(c.x + r, c.y + r * 0.82f), col,
                          r * 0.3f);
        break;
    case Icon::ByBone: {
        DrawBoneShape(dl, ImVec2(c.x - r * 0.8f, c.y + r * 0.42f), ImVec2(c.x + r * 0.8f, c.y - r * 0.42f),
                      r * 0.2f, th, col);
        const ImVec2 dots[4] = {ImVec2(c.x - r * 0.62f, c.y - r * 0.55f), ImVec2(c.x - r * 0.05f, c.y - r * 0.85f),
                                ImVec2(c.x + r * 0.05f, c.y + r * 0.85f), ImVec2(c.x + r * 0.62f, c.y + r * 0.55f)};
        for (const ImVec2& p : dots)
            dl->AddCircleFilled(p, dot, col);
        break;
    }
    case Icon::MirrorSelect: {
        DashLine(dl, ImVec2(c.x, c.y - r * 1.05f), ImVec2(c.x, c.y + r * 1.05f), 3, Fade(col, 0.7f), th * 0.9f);
        const ImVec2 dots[3] = {ImVec2(r * 0.55f, -r * 0.6f), ImVec2(r * 0.95f, r * 0.05f), ImVec2(r * 0.5f, r * 0.68f)};
        for (const ImVec2& d : dots) {
            dl->AddCircleFilled(ImVec2(c.x - d.x, c.y + d.y), dot, col);
            dl->AddCircle(ImVec2(c.x + d.x, c.y + d.y), dot, col, 10, th * 0.7f);
        }
        break;
    }
    case Icon::Sets: {
        dl->AddRect(ImVec2(c.x - r * 0.8f, c.y - r), ImVec2(c.x + r * 0.8f, c.y + r), col, r * 0.1f,
                    ImDrawFlags_None, th);
        // The bookmark hangs from the top edge, notched at its foot.
        const f32 x0 = c.x + r * 0.05f;
        const f32 x1 = c.x + r * 0.55f;
        const f32 mid = (x0 + x1) * 0.5f;
        const f32 top = c.y - r;
        dl->AddQuadFilled(ImVec2(x0, top), ImVec2(mid, top), ImVec2(mid, c.y - r * 0.05f),
                          ImVec2(x0, c.y + r * 0.22f), col);
        dl->AddQuadFilled(ImVec2(mid, top), ImVec2(x1, top), ImVec2(x1, c.y + r * 0.22f),
                          ImVec2(mid, c.y - r * 0.05f), col);
        for (const f32 y : {0.45f, 0.72f})
            dl->AddLine(ImVec2(c.x - r * 0.5f, c.y + r * y), ImVec2(c.x + r * 0.5f, c.y + r * y), col, th * 0.8f);
        break;
    }
    // ---- The weight commands ----
    case Icon::Smooth: {
        const f32 lo = c.y + r * 0.62f;
        const f32 hi = c.y - r * 0.62f;
        const ImVec2 step[4] = {ImVec2(c.x - r, lo), ImVec2(c.x, lo), ImVec2(c.x, hi), ImVec2(c.x + r, hi)};
        dl->AddPolyline(step, 4, Fade(col, 0.35f), ImDrawFlags_None, th);
        dl->PathLineTo(ImVec2(c.x - r, lo));
        dl->PathBezierCubicCurveTo(ImVec2(c.x - r * 0.05f, lo), ImVec2(c.x + r * 0.05f, hi), ImVec2(c.x + r, hi), 16);
        dl->PathStroke(col, ImDrawFlags_None, th * 1.2f);
        break;
    }
    case Icon::RemoveBone:
        DrawSignedBone(dl, c, s, col, /*plus=*/false);
        break;
    case Icon::NewPart:
        DrawSignedBone(dl, c, s, col, /*plus=*/true);
        break;
    case Icon::ReplaceBone: {
        // The bone that gives its weight up, faint, over the one that takes
        // it, and the arrow round the right-hand side from one to the other.
        DrawBoneShape(dl, ImVec2(c.x - r, c.y - r * 0.62f), ImVec2(c.x + r * 0.2f, c.y - r * 0.62f), r * 0.17f, th,
                      Fade(col, 0.55f));
        DrawBoneShape(dl, ImVec2(c.x - r, c.y + r * 0.62f), ImVec2(c.x + r * 0.2f, c.y + r * 0.62f), r * 0.17f, th,
                      col);
        dl->PathArcTo(ImVec2(c.x + r * 0.55f, c.y), r * 0.5f, -0.5f * kPi, 0.35f * kPi, 10);
        dl->PathStroke(col, ImDrawFlags_None, th);
        const ImVec2 end(c.x + r * 0.55f + r * 0.5f * std::cos(0.35f * kPi),
                         c.y + r * 0.5f * std::sin(0.35f * kPi));
        Head(dl, ImVec2(end.x - r * 0.2f, end.y + r * 0.18f), ImVec2(-0.75f, 0.66f), r * 0.4f, r * 0.28f, col);
        break;
    }
    case Icon::MirrorWeights:
    case Icon::Symmetry: {
        DashLine(dl, ImVec2(c.x, c.y - r * 1.05f), ImVec2(c.x, c.y + r * 1.05f), 3, Fade(col, 0.7f), th * 0.9f);
        const f32 in = r * 0.22f;
        if (icon == Icon::MirrorWeights) {
            dl->AddTriangleFilled(ImVec2(c.x - in, c.y - r), ImVec2(c.x - in, c.y + r), ImVec2(c.x - r, c.y + r), col);
            const ImVec2 copy[3] = {ImVec2(c.x + in, c.y - r), ImVec2(c.x + in, c.y + r), ImVec2(c.x + r, c.y + r)};
            dl->AddPolyline(copy, 3, col, ImDrawFlags_Closed, th);
        } else {
            for (const f32 side : {-1.0f, 1.0f}) {
                const ImVec2 leaf[3] = {ImVec2(c.x + side * in, c.y), ImVec2(c.x + side * r, c.y - r * 0.75f),
                                        ImVec2(c.x + side * r, c.y + r * 0.75f)};
                dl->AddPolyline(leaf, 3, col, ImDrawFlags_Closed, th);
            }
        }
        break;
    }
    case Icon::Soften: {
        dl->AddRectFilled(ImVec2(c.x - r, c.y - r * 0.6f), ImVec2(c.x - r * 0.58f, c.y + r * 0.6f), col, r * 0.08f);
        dl->AddRectFilled(ImVec2(c.x + r * 0.58f, c.y - r * 0.6f), ImVec2(c.x + r, c.y + r * 0.6f),
                          Fade(col, 0.45f), r * 0.08f);
        for (i32 k = 0; k < 3; ++k) {
            const f32 x = c.x + r * (-0.3f + 0.3f * static_cast<f32>(k));
            dl->AddLine(ImVec2(x, c.y - r * 0.42f), ImVec2(x, c.y + r * 0.42f),
                        Fade(col, 0.9f - 0.22f * static_cast<f32>(k)), th);
        }
        break;
    }
    case Icon::Prune: {
        const f32 base = c.y + r;
        const f32 half = r * 0.19f;
        const f32 xs[3] = {-0.62f, 0.0f, 0.62f};
        const f32 hs[3] = {1.85f, 1.15f, 0.45f};
        for (i32 k = 0; k < 3; ++k)
            dl->AddRectFilled(ImVec2(c.x + r * xs[k] - half, base - r * hs[k]), ImVec2(c.x + r * xs[k] + half, base),
                              k == 2 ? Fade(col, 0.5f) : col);
        dl->AddLine(ImVec2(c.x + r * 0.2f, c.y + r * 1.02f), ImVec2(c.x + r * 1.02f, c.y + r * 0.15f), col, th);
        break;
    }
    case Icon::Limit: {
        const f32 base = c.y + r;
        const f32 half = r * 0.13f;
        const f32 hs[5] = {1.85f, 1.5f, 1.15f, 0.85f, 0.55f};
        for (i32 k = 0; k < 5; ++k) {
            const f32 x = c.x - r * 0.9f + r * 0.45f * static_cast<f32>(k);
            dl->AddRectFilled(ImVec2(x - half, base - r * hs[k]), ImVec2(x + half, base),
                              k == 4 ? Fade(col, 0.28f) : col);
        }
        break;
    }
    case Icon::Unify: {
        const ImVec2 into(c.x + r * 0.5f, c.y);
        for (const f32 sy : {-1.0f, 1.0f}) {
            const ImVec2 from(c.x - r * 0.78f, c.y + sy * r * 0.62f);
            dl->AddLine(from, into, Fade(col, 0.8f), th);
            dl->AddCircleFilled(from, dot * 1.3f, col);
        }
        dl->AddCircleFilled(into, r * 0.36f, col);
        break;
    }
    case Icon::LockPoints:
    case Icon::UnlockPoints: {
        const ImVec2 at(c.x + r * 0.32f, c.y - r * 0.28f);
        if (icon == Icon::LockPoints)
            DrawPadlock(dl, at, s * 0.72f, col);
        else
            DrawOpenPadlock(dl, at, s * 0.72f, col);
        for (const f32 x : {-0.85f, -0.35f, 0.15f})
            dl->AddCircleFilled(ImVec2(c.x + r * x, c.y + r * 0.82f), dot, col);
        break;
    }
    case Icon::Unlocked:
        DrawOpenPadlock(dl, c, s, col);
        break;
    // ---- Generate's ----
    case Icon::Paste:
        DrawClipboard(dl, c, s, col);
        break;
    case Icon::PasteNearest: {
        DrawClipboard(dl, ImVec2(c.x - r * 0.3f, c.y - r * 0.15f), s * 0.8f, col);
        const ImVec2 target(c.x + r * 0.6f, c.y + r * 0.58f);
        dl->AddCircle(target, r * 0.4f, col, 14, th);
        dl->AddCircleFilled(target, dot, col);
        break;
    }
    case Icon::Transfer: {
        dl->AddRect(ImVec2(c.x - r, c.y - r * 0.35f), ImVec2(c.x - r * 0.42f, c.y + r * 0.35f), col, r * 0.1f,
                    ImDrawFlags_None, th);
        dl->AddRect(ImVec2(c.x + r * 0.2f, c.y - r * 0.7f), ImVec2(c.x + r, c.y + r * 0.7f), col, r * 0.12f,
                    ImDrawFlags_None, th);
        dl->AddLine(ImVec2(c.x - r * 0.36f, c.y), ImVec2(c.x - r * 0.05f, c.y), col, th);
        Head(dl, ImVec2(c.x + r * 0.14f, c.y), ImVec2(1, 0), r * 0.3f, r * 0.26f, col);
        break;
    }
    case Icon::Lods: {
        const f32 base = c.y + r * 0.72f;
        const f32 xs[3] = {-0.6f, 0.22f, 0.82f};
        const f32 half[3] = {0.42f, 0.29f, 0.17f};
        for (i32 k = 0; k < 3; ++k) {
            const f32 x = c.x + r * xs[k];
            const f32 h = r * half[k] * 3.4f;
            dl->AddTriangle(ImVec2(x - r * half[k], base), ImVec2(x + r * half[k], base), ImVec2(x, base - h), col, th);
        }
        break;
    }
    case Icon::Heat: {
        const ImVec2 foot(c.x, c.y + r);
        const ImVec2 tip(c.x + r * 0.08f, c.y - r * 1.02f);
        dl->PathLineTo(foot);
        dl->PathBezierCubicCurveTo(ImVec2(c.x - r * 1.0f, c.y + r * 0.95f), ImVec2(c.x - r * 0.25f, c.y - r * 0.25f),
                                   tip, 12);
        dl->PathBezierCubicCurveTo(ImVec2(c.x + r * 0.3f, c.y - r * 0.3f), ImVec2(c.x + r * 1.0f, c.y + r * 0.9f),
                                   foot, 12);
        dl->PathStroke(col, ImDrawFlags_Closed, th);
        dl->PathLineTo(ImVec2(c.x, c.y + r * 0.82f));
        dl->PathBezierCubicCurveTo(ImVec2(c.x - r * 0.45f, c.y + r * 0.78f), ImVec2(c.x - r * 0.1f, c.y + r * 0.1f),
                                   ImVec2(c.x + r * 0.05f, c.y - r * 0.15f), 8);
        dl->PathBezierCubicCurveTo(ImVec2(c.x + r * 0.15f, c.y + r * 0.2f), ImVec2(c.x + r * 0.45f, c.y + r * 0.78f),
                                   ImVec2(c.x, c.y + r * 0.82f), 8);
        dl->PathFillConvex(col);
        break;
    }
    case Icon::Geodesic: {
        const f32 cell = r * 0.6f;
        const f32 gap = std::max(1.0f, th * 0.55f);
        for (i32 i = 0; i < 3; ++i) {
            for (i32 j = 0; j < 3; ++j) {
                const ImVec2 lo(c.x - r + static_cast<f32>(i) * (cell + gap),
                                c.y - r + static_cast<f32>(j) * (cell + gap));
                const ImVec2 hi(lo.x + cell, lo.y + cell);
                if (i + j == 2)
                    dl->AddRectFilled(lo, hi, col);
                else
                    dl->AddRect(lo, hi, Fade(col, 0.6f), 0.0f, ImDrawFlags_None, th * 0.7f);
            }
        }
        break;
    }
    // ---- The brush ----
    case Icon::BrushAdd:
    case Icon::BrushSubtract:
    case Icon::BrushSet:
    case Icon::BrushSmooth:
    case Icon::BrushSharpen:
        DrawBrushMode(dl, icon, c, s, col);
        break;
    case Icon::FrontFaces: {
        const ImVec2 face[4] = {ImVec2(c.x - r, c.y + r * 0.78f), ImVec2(c.x + r * 0.45f, c.y + r * 0.78f),
                                ImVec2(c.x + r, c.y + r * 0.28f), ImVec2(c.x - r * 0.45f, c.y + r * 0.28f)};
        dl->AddPolyline(face, 4, col, ImDrawFlags_Closed, th);
        dl->AddLine(ImVec2(c.x, c.y + r * 0.53f), ImVec2(c.x, c.y - r * 0.6f), col, th);
        Head(dl, ImVec2(c.x, c.y - r * 1.02f), ImVec2(0, -1), r * 0.45f, r * 0.3f, col);
        break;
    }
    case Icon::Through:
        for (const f32 y : {-0.38f, 0.38f})
            dl->AddLine(ImVec2(c.x - r * 1.05f, c.y + r * y), ImVec2(c.x + r * 1.05f, c.y + r * y), Fade(col, 0.6f),
                        th);
        dl->AddCircle(c, r * 0.72f, col, 18, th);
        break;
    case Icon::FalloffSmooth:
    case Icon::FalloffLinear:
    case Icon::FalloffConstant:
        DrawFalloff(dl, icon, c, s, col);
        break;
    // ---- The weight views ----
    case Icon::ViewBone: {
        const ImVec2 lo(c.x - r, c.y - r * 0.5f);
        const ImVec2 hi(c.x + r, c.y + r * 0.5f);
        const f32 step = (hi.x - lo.x) / 5.0f;
        for (i32 k = 0; k < 5; ++k)
            dl->AddRectFilled(ImVec2(lo.x + step * static_cast<f32>(k), lo.y),
                              ImVec2(lo.x + step * static_cast<f32>(k + 1), hi.y),
                              Fade(col, 0.15f + 0.21f * static_cast<f32>(k)));
        dl->AddRect(lo, hi, col, 0.0f, ImDrawFlags_None, th * 0.8f);
        break;
    }
    case Icon::ViewInfluences: {
        const ImVec2 at[3] = {ImVec2(c.x - r * 0.4f, c.y - r * 0.28f), ImVec2(c.x + r * 0.4f, c.y - r * 0.28f),
                              ImVec2(c.x, c.y + r * 0.42f)};
        const f32 alpha[3] = {0.9f, 0.55f, 0.3f};
        for (i32 k = 0; k < 3; ++k) {
            dl->AddCircleFilled(at[k], r * 0.55f, Fade(col, alpha[k]), 16);
            dl->AddCircle(at[k], r * 0.55f, col, 16, th * 0.7f);
        }
        break;
    }
    case Icon::ViewCount:
        for (i32 column = 0; column < 4; ++column)
            for (i32 k = 0; k <= column; ++k)
                dl->AddCircleFilled(ImVec2(c.x + r * (-0.78f + 0.52f * static_cast<f32>(column)),
                                           c.y + r * (0.82f - 0.52f * static_cast<f32>(k))),
                                    r * 0.18f, col);
        break;
    case Icon::ViewProblems:
        dl->AddTriangle(ImVec2(c.x, c.y - r * 1.02f), ImVec2(c.x + r * 1.05f, c.y + r * 0.82f),
                        ImVec2(c.x - r * 1.05f, c.y + r * 0.82f), col, th);
        dl->AddLine(ImVec2(c.x, c.y - r * 0.38f), ImVec2(c.x, c.y + r * 0.18f), col, th * 1.2f);
        dl->AddCircleFilled(ImVec2(c.x, c.y + r * 0.5f), th * 0.9f, col);
        break;
    case Icon::ViewStretch:
        for (const f32 side : {-1.0f, 1.0f}) {
            dl->AddLine(ImVec2(c.x + side * r, c.y - r * 0.65f), ImVec2(c.x + side * r, c.y + r * 0.65f), col, th);
            Head(dl, ImVec2(c.x + side * r * 0.78f, c.y), ImVec2(side, 0), r * 0.4f, r * 0.34f, col);
        }
        dl->AddLine(ImVec2(c.x - r * 0.45f, c.y), ImVec2(c.x + r * 0.45f, c.y), col, th);
        break;
    // ---- The strip's and the wheel's ----
    case Icon::Stress:
        dl->AddTriangleFilled(ImVec2(c.x + r * 0.28f, c.y - r * 1.02f), ImVec2(c.x - r * 0.55f, c.y + r * 0.12f),
                              ImVec2(c.x + r * 0.12f, c.y + r * 0.12f), col);
        dl->AddTriangleFilled(ImVec2(c.x - r * 0.12f, c.y - r * 0.15f), ImVec2(c.x + r * 0.55f, c.y - r * 0.15f),
                              ImVec2(c.x - r * 0.3f, c.y + r * 1.02f), col);
        break;
    case Icon::BonesHere: {
        DrawBoneShape(dl, ImVec2(c.x - r * 0.9f, c.y - r * 0.5f), ImVec2(c.x + r * 0.55f, c.y - r * 0.5f), r * 0.2f,
                      th, col);
        const ImVec2 tip(c.x - r * 0.05f, c.y - r * 0.02f);
        dl->AddTriangleFilled(tip, ImVec2(tip.x, tip.y + r * 1.02f), ImVec2(tip.x + r * 0.72f, tip.y + r * 0.72f),
                              col);
        break;
    }
    case Icon::SetWeight: {
        const ImVec2 lo(c.x - r, c.y - r * 0.05f);
        const ImVec2 hi(c.x + r, c.y + r * 0.6f);
        dl->AddRectFilled(lo, ImVec2(lo.x + (hi.x - lo.x) * 0.6f, hi.y), col);
        dl->AddRect(lo, hi, col, 0.0f, ImDrawFlags_None, th);
        const f32 x = lo.x + (hi.x - lo.x) * 0.6f;
        dl->AddTriangleFilled(ImVec2(x - r * 0.28f, c.y - r * 0.85f), ImVec2(x + r * 0.28f, c.y - r * 0.85f),
                              ImVec2(x, c.y - r * 0.3f), col);
        break;
    }
    case Icon::Cross:
        dl->AddLine(ImVec2(c.x - r * 0.7f, c.y - r * 0.7f), ImVec2(c.x + r * 0.7f, c.y + r * 0.7f), col, th * 1.2f);
        dl->AddLine(ImVec2(c.x + r * 0.7f, c.y - r * 0.7f), ImVec2(c.x - r * 0.7f, c.y + r * 0.7f), col, th * 1.2f);
        break;
    default:
        break;
    }
}

/// One mode tab: an invisible button at the caller's size, painted by hand,
/// with the icon over the label.
bool RailCell(const char* id, Icon icon, const char* label, ImVec2 size, bool selected) {
    const ImVec2 p(s_rail.x, s_rail.y);
    s_rail.y += size.y;
    ImGui::SetCursorScreenPos(p);
    const bool clicked = ImGui::InvisibleButton(id, size);
    const bool held = ImGui::IsItemActive();
    const ImGuiID cell = ImGui::GetItemID();
    const f32 lit = Ease(cell, ImGui::IsItemHovered() || held);
    const f32 on = Ease(cell + 1u, selected);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 hi(p.x + size.x, p.y + size.y);
    const f32 inset = std::floor(size.x * 0.08f);
    // Flush to the content area rather than inset: a mode tab is the mouth of
    // the panel it opens, not a button that happens to be lit.
    if (on > 0.0f)
        dl->AddRectFilled(p, hi, Fade(ImGui::GetColorU32(ImGuiCol_WindowBg), on));
    // Its accent bar is the rail's to draw (EndRibbonRail).
    if (selected) {
        s_rail.barTarget = p.y;
        s_rail.barH = size.y;
        s_rail.barSeen = true;
    }
    if (lit > 0.0f && on < 1.0f) {
        // What a ribbon button takes under the pointer (ButtonGround), on the
        // rail's ground, and gone by the time the tab is the selected one.
        const ImU32 ground = ImGui::GetColorU32(ImGuiCol_MenuBarBg);
        const ImU32 wash = ImGui::GetColorU32(ImGuiCol_ButtonHovered);
        const f32 show = lit * (1.0f - on);
        const ImVec2 pillLo(p.x + inset, p.y + inset);
        const ImVec2 pillHi(hi.x - inset, hi.y - inset);
        const f32 round = std::floor(size.x * 0.10f);
        dl->AddRectFilled(pillLo, pillHi, Fade(Mix(ground, wash, held ? 0.36f : 0.22f), show), round);
        dl->AddRect(pillLo, pillHi, Fade(Mix(ground, wash, 0.58f), show), round);
    }
    const ImU32 fg =
        Mix(ImGui::GetColorU32(ImGuiCol_TextDisabled), ImGui::GetColorU32(ImGuiCol_Text), std::max(lit, on));
    // Selected, the icon is in the accent and the label in plain text: two
    // levels, so the tab still says which mode it is with the rail glanced at
    // rather than read.
    const ImU32 iconCol = Mix(fg, ImGui::GetColorU32(ImGuiCol_ButtonActive), on);

    // Icon and label are one block, centred in the cell. Hung off the bottom edge
    // instead, the glyph drifts with whatever height the cell happens to have.
    const f32 textH = ImGui::GetTextLineHeight();
    const f32 iconS = std::floor(std::min(size.x, size.y - textH) * 0.60f);
    const f32 gap = std::floor(textH * 0.35f);
    const f32 top = p.y + std::floor((size.y - iconS - gap - textH) * 0.5f);
    const f32 cx = std::floor((p.x + hi.x - iconS) * 0.5f);
    DrawIcon(dl, icon, ImVec2(cx + iconS * 0.5f, top + iconS * 0.5f), iconS, iconCol);
    const f32 textW = ImGui::CalcTextSize(label).x;
    dl->AddText(ImVec2(std::floor((p.x + hi.x - textW) * 0.5f), top + iconS + gap), fg, label);
    return clicked;
}

// ---- The Mesh workspace's levels and tools (EDIT_MODE_MODELLING_DESIGN.md §5.1) ----

/// A faint unit quad, its corners at @p p: the surface the level's glyph
/// picks out a part of.
void FaintQuad(ImDrawList* dl, const ImVec2 (&p)[4], ImU32 col, f32 th) {
    dl->AddQuad(p[0], p[1], p[2], p[3], Fade(col, 0.45f), th * 0.8f);
}

/// An arrowhead at @p tip, pointing along @p dir (not normalised).
void Head(ImDrawList* dl, ImVec2 tip, ImVec2 dir, f32 size, ImU32 col) {
    const f32 len = std::sqrt(dir.x * dir.x + dir.y * dir.y);
    if (len <= 0.0f)
        return;
    const ImVec2 d(dir.x / len, dir.y / len);
    const ImVec2 n(-d.y, d.x);
    dl->AddTriangleFilled(tip, ImVec2(tip.x - d.x * size + n.x * size * 0.6f, tip.y - d.y * size + n.y * size * 0.6f),
                          ImVec2(tip.x - d.x * size - n.x * size * 0.6f, tip.y - d.y * size - n.y * size * 0.6f), col);
}

/// A line from @p a to @p b with a head at @p b.
void Arrow(ImDrawList* dl, ImVec2 a, ImVec2 b, f32 th, f32 head, ImU32 col) {
    dl->AddLine(a, b, col, th);
    Head(dl, b, ImVec2(b.x - a.x, b.y - a.y), head, col);
}

void DrawModellingGlyph(ImDrawList* dl, Icon icon, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    const f32 dot = th * 1.5f;
    const f32 head = th * 3.0f;
    const ImVec2 q[4] = {ImVec2(c.x - r * 0.8f, c.y - r * 0.8f), ImVec2(c.x + r * 0.8f, c.y - r * 0.8f),
                         ImVec2(c.x + r * 0.8f, c.y + r * 0.8f), ImVec2(c.x - r * 0.8f, c.y + r * 0.8f)};
    switch (icon) {
    // ---- The levels: the same quad, the part a level picks drawn solid ----
    case Icon::MeshLevel:
        dl->AddQuadFilled(q[0], q[1], q[2], q[3], Fade(col, 0.35f));
        dl->AddQuad(q[0], q[1], q[2], q[3], col, th);
        dl->AddLine(q[0], q[2], Fade(col, 0.6f), th * 0.8f);
        break;
    case Icon::Vertex:
        FaintQuad(dl, q, col, th);
        for (i32 k = 1; k < 4; ++k)
            dl->AddCircleFilled(q[k], dot * 0.8f, Fade(col, 0.6f));
        dl->AddCircleFilled(q[0], dot * 1.9f, col);
        break;
    case Icon::Edge:
        FaintQuad(dl, q, col, th);
        dl->AddLine(q[0], q[1], col, th * 2.2f);
        dl->AddCircleFilled(q[0], dot, col);
        dl->AddCircleFilled(q[1], dot, col);
        break;
    case Icon::Border: {
        // An open surface: its outer loop solid, an inner edge faint.
        dl->AddLine(ImVec2(c.x, q[0].y), ImVec2(c.x, q[3].y), Fade(col, 0.45f), th * 0.8f);
        dl->AddLine(q[0], q[1], col, th * 1.8f);
        dl->AddLine(q[1], q[2], col, th * 1.8f);
        dl->AddLine(q[3], q[0], col, th * 1.8f);
        // The open side, dashed.
        for (i32 k = 0; k < 4; ++k) {
            const f32 x0 = q[3].x + (q[2].x - q[3].x) * (k / 4.0f);
            dl->AddLine(ImVec2(x0, q[3].y), ImVec2(x0 + (q[2].x - q[3].x) * 0.14f, q[3].y), col, th * 1.8f);
        }
        break;
    }
    case Icon::Polygon: {
        const ImVec2 mid0(c.x, q[0].y), mid3(c.x, q[3].y);
        dl->AddQuadFilled(q[0], mid0, mid3, q[3], col);
        dl->AddQuad(mid0, q[1], q[2], mid3, Fade(col, 0.45f), th * 0.8f);
        break;
    }
    // ---- The polygon tools ----
    case Icon::Extrude: {
        // A face lifted off its footprint, walls between, an arrow up.
        const f32 lift = r * 0.7f;
        const ImVec2 f[4] = {ImVec2(c.x - r * 0.85f, c.y + r * 0.35f), ImVec2(c.x + r * 0.25f, c.y + r * 0.35f),
                             ImVec2(c.x + r * 0.85f, c.y + r * 0.85f), ImVec2(c.x - r * 0.25f, c.y + r * 0.85f)};
        const ImVec2 t[4] = {ImVec2(f[0].x, f[0].y - lift), ImVec2(f[1].x, f[1].y - lift),
                             ImVec2(f[2].x, f[2].y - lift), ImVec2(f[3].x, f[3].y - lift)};
        dl->AddQuad(f[0], f[1], f[2], f[3], Fade(col, 0.45f), th * 0.8f);
        for (i32 k = 0; k < 4; ++k)
            dl->AddLine(f[k], t[k], Fade(col, 0.7f), th * 0.8f);
        dl->AddQuadFilled(t[0], t[1], t[2], t[3], col);
        Arrow(dl, ImVec2(c.x + r * 0.9f, c.y - r * 0.1f), ImVec2(c.x + r * 0.9f, c.y - r * 1.0f), th, head, col);
        break;
    }
    case Icon::Inset: {
        const ImVec2 in[4] = {ImVec2(c.x - r * 0.38f, c.y - r * 0.38f), ImVec2(c.x + r * 0.38f, c.y - r * 0.38f),
                              ImVec2(c.x + r * 0.38f, c.y + r * 0.38f), ImVec2(c.x - r * 0.38f, c.y + r * 0.38f)};
        dl->AddQuad(q[0], q[1], q[2], q[3], col, th);
        dl->AddQuadFilled(in[0], in[1], in[2], in[3], col);
        for (i32 k = 0; k < 4; ++k)
            dl->AddLine(q[k], in[k], Fade(col, 0.6f), th * 0.8f);
        break;
    }
    case Icon::Hinge: {
        // A flap swung up from its hinge: the footprint faint, the hinge edge
        // solid, the flap standing off it.
        const ImVec2 hA(c.x - r * 0.85f, c.y + r * 0.55f), hB(c.x + r * 0.3f, c.y + r * 0.55f);
        const ImVec2 fB(c.x + r * 0.9f, c.y + r * 0.95f), fA(c.x - r * 0.25f, c.y + r * 0.95f);
        dl->AddQuad(hA, hB, fB, fA, Fade(col, 0.4f), th * 0.8f);
        const f32 lift = r * 1.15f;
        const ImVec2 tB(fB.x - r * 0.3f, fB.y - lift), tA(fA.x - r * 0.3f, fA.y - lift);
        dl->AddQuadFilled(hA, hB, tB, tA, Fade(col, 0.85f));
        dl->AddLine(hA, hB, col, th * 2.0f);
        break;
    }
    case Icon::Chamfer: {
        // A corner cut away, the cut solid.
        const ImVec2 cutA(c.x + r * 0.15f, q[0].y), cutB(q[1].x, c.y - r * 0.15f);
        const ImVec2 shape[5] = {q[0], cutA, cutB, q[2], q[3]};
        dl->AddPolyline(shape, 5, Fade(col, 0.6f), ImDrawFlags_Closed, th);
        dl->AddLine(cutA, cutB, col, th * 2.2f);
        break;
    }
    case Icon::Collapse: {
        const ImVec2 from[3] = {ImVec2(c.x - r, c.y - r * 0.6f), ImVec2(c.x + r, c.y - r * 0.6f),
                                ImVec2(c.x, c.y + r)};
        for (const ImVec2& p : from) {
            dl->AddCircleFilled(p, dot, Fade(col, 0.7f));
            const ImVec2 to(c.x + (p.x - c.x) * 0.35f, c.y + (p.y - c.y) * 0.35f);
            Arrow(dl, ImVec2(c.x + (p.x - c.x) * 0.8f, c.y + (p.y - c.y) * 0.8f), to, th * 0.9f, head * 0.8f, col);
        }
        dl->AddCircleFilled(c, dot * 1.6f, col);
        break;
    }
    case Icon::TargetWeld: {
        const ImVec2 from(c.x - r * 0.85f, c.y + r * 0.55f), to(c.x + r * 0.55f, c.y - r * 0.45f);
        dl->AddCircleFilled(from, dot * 1.3f, col);
        dl->AddCircle(to, r * 0.42f, col, 0, th);
        dl->AddCircleFilled(to, dot, col);
        Arrow(dl, ImVec2(from.x + r * 0.2f, from.y - r * 0.15f), ImVec2(to.x - r * 0.45f, to.y + r * 0.3f), th,
              head, col);
        break;
    }
    case Icon::Weld: {
        // Two points drawn into one, a threshold ring round them.
        dl->AddCircle(c, r * 0.9f, Fade(col, 0.5f), 0, th * 0.8f);
        dl->AddCircleFilled(ImVec2(c.x - r * 0.45f, c.y), dot, Fade(col, 0.7f));
        dl->AddCircleFilled(ImVec2(c.x + r * 0.45f, c.y), dot, Fade(col, 0.7f));
        Head(dl, ImVec2(c.x - r * 0.12f, c.y), ImVec2(1.0f, 0.0f), head * 0.8f, col);
        Head(dl, ImVec2(c.x + r * 0.12f, c.y), ImVec2(-1.0f, 0.0f), head * 0.8f, col);
        dl->AddCircleFilled(ImVec2(c.x, c.y - r * 0.5f), dot * 1.3f, col);
        break;
    }
    case Icon::Remove: {
        // An edge dissolved: the quad's diagonal dashed away, and a minus.
        FaintQuad(dl, q, col, th);
        for (i32 k = 0; k < 4; ++k) {
            const f32 a = k / 4.0f, b = a + 0.14f;
            dl->AddLine(ImVec2(q[0].x + (q[2].x - q[0].x) * a, q[0].y + (q[2].y - q[0].y) * a),
                        ImVec2(q[0].x + (q[2].x - q[0].x) * b, q[0].y + (q[2].y - q[0].y) * b), col, th * 1.4f);
        }
        dl->AddLine(ImVec2(c.x + r * 0.25f, c.y - r * 0.45f), ImVec2(c.x + r * 0.85f, c.y - r * 0.45f), col,
                    th * 1.6f);
        break;
    }
    case Icon::Cap: {
        // A rim, and the lid across it.
        dl->AddEllipse(ImVec2(c.x, c.y + r * 0.35f), ImVec2(r * 0.9f, r * 0.4f), Fade(col, 0.6f), 0.0f, 0, th);
        dl->AddEllipseFilled(ImVec2(c.x, c.y - r * 0.35f), ImVec2(r * 0.9f, r * 0.4f), col);
        Arrow(dl, ImVec2(c.x, c.y - r * 0.05f), ImVec2(c.x, c.y + r * 0.35f), th, head * 0.8f, Fade(col, 0.8f));
        break;
    }
    case Icon::Flip: {
        // A face and its normal, turned round.
        dl->AddLine(ImVec2(c.x - r, c.y + r * 0.2f), ImVec2(c.x + r, c.y + r * 0.2f), col, th * 1.6f);
        Arrow(dl, ImVec2(c.x - r * 0.35f, c.y + r * 0.2f), ImVec2(c.x - r * 0.35f, c.y - r * 0.8f), th, head,
              Fade(col, 0.5f));
        Arrow(dl, ImVec2(c.x + r * 0.35f, c.y + r * 0.2f), ImVec2(c.x + r * 0.35f, c.y + r * 0.95f), th, head, col);
        break;
    }
    case Icon::Turn: {
        // A quad whose diagonal swings to the other one.
        FaintQuad(dl, q, col, th);
        dl->AddLine(q[1], q[3], Fade(col, 0.5f), th);
        dl->AddLine(q[0], q[2], col, th * 1.8f);
        dl->PathArcTo(c, r * 0.5f, -2.4f, -0.9f, 10);
        dl->PathStroke(col, ImDrawFlags_None, th);
        Head(dl, ImVec2(c.x + std::cos(-0.9f) * r * 0.5f, c.y + std::sin(-0.9f) * r * 0.5f), ImVec2(0.8f, 0.6f),
             head * 0.8f, col);
        break;
    }
    case Icon::ToQuads: {
        // Two triangles on the left, a quad on the right, an arrow between.
        const f32 y0 = c.y - r * 0.55f, y1 = c.y + r * 0.55f;
        dl->AddTriangle(ImVec2(c.x - r, y1), ImVec2(c.x - r * 0.3f, y1), ImVec2(c.x - r * 0.3f, y0), Fade(col, 0.7f), th);
        dl->AddTriangle(ImVec2(c.x - r, y1), ImVec2(c.x - r * 0.3f, y0), ImVec2(c.x - r, y0), Fade(col, 0.7f), th);
        Arrow(dl, ImVec2(c.x - r * 0.15f, c.y), ImVec2(c.x + r * 0.2f, c.y), th, head * 0.7f, col);
        dl->AddRect(ImVec2(c.x + r * 0.35f, y0), ImVec2(c.x + r, y1), col, 0.0f, 0, th * 1.4f);
        break;
    }
    case Icon::ToPolygons: {
        // A fan of triangles on the left, one polygon on the right.
        const f32 y0 = c.y - r * 0.6f, y1 = c.y + r * 0.6f;
        const ImVec2 hub(c.x - r * 0.65f, y1);
        dl->AddLine(hub, ImVec2(c.x - r, y0), Fade(col, 0.7f), th);
        dl->AddLine(hub, ImVec2(c.x - r * 0.5f, y0), Fade(col, 0.7f), th);
        dl->AddLine(hub, ImVec2(c.x - r * 0.3f, y1 - r * 0.4f), Fade(col, 0.7f), th);
        dl->AddLine(ImVec2(c.x - r, y0), ImVec2(c.x - r * 0.5f, y0), Fade(col, 0.7f), th);
        Arrow(dl, ImVec2(c.x - r * 0.2f, c.y), ImVec2(c.x + r * 0.15f, c.y), th, head * 0.7f, col);
        const ImVec2 poly[5] = {ImVec2(c.x + r * 0.62f, y0), ImVec2(c.x + r, c.y - r * 0.15f),
                                ImVec2(c.x + r * 0.85f, y1), ImVec2(c.x + r * 0.4f, y1),
                                ImVec2(c.x + r * 0.28f, c.y - r * 0.15f)};
        dl->AddPolyline(poly, 5, col, ImDrawFlags_Closed, th * 1.4f);
        break;
    }
    case Icon::Triangulate: {
        // A polygon cut into the triangles it is drawn as.
        const ImVec2 poly[5] = {ImVec2(c.x, c.y - r), ImVec2(c.x + r, c.y - r * 0.25f), ImVec2(c.x + r * 0.62f, c.y + r),
                                ImVec2(c.x - r * 0.62f, c.y + r), ImVec2(c.x - r, c.y - r * 0.25f)};
        dl->AddPolyline(poly, 5, col, ImDrawFlags_Closed, th * 1.3f);
        dl->AddLine(poly[0], poly[2], Fade(col, 0.7f), th);
        dl->AddLine(poly[0], poly[3], Fade(col, 0.7f), th);
        break;
    }
    case Icon::Retopology: {
        // A round outline, and a grid of quads inside it bowed to its curve.
        dl->AddCircle(c, r, col, 24, th * 1.3f);
        for (const f32 side : {-1.0f, 1.0f}) {
            dl->PathArcTo(ImVec2(c.x - side * r * 1.6f, c.y), r * 1.25f, side > 0 ? -0.66f : 2.48f,
                          side > 0 ? 0.66f : 3.80f, 10);
            dl->PathStroke(Fade(col, 0.75f), ImDrawFlags_None, th);
            dl->PathArcTo(ImVec2(c.x, c.y - side * r * 1.6f), r * 1.25f, side > 0 ? 0.91f : 4.05f,
                          side > 0 ? 2.23f : 5.37f, 10);
            dl->PathStroke(Fade(col, 0.75f), ImDrawFlags_None, th);
        }
        break;
    }
    // ---- The edge tools ----
    case Icon::Hard: {
        // Two planes meeting at a crease, the crease solid and sharp.
        const ImVec2 ridge[3] = {ImVec2(c.x - r, c.y + r * 0.55f), ImVec2(c.x, c.y - r * 0.6f),
                                 ImVec2(c.x + r, c.y + r * 0.55f)};
        dl->AddPolyline(ridge, 3, col, ImDrawFlags_None, th * 1.4f);
        dl->AddCircleFilled(ridge[1], dot * 1.2f, col);
        dl->AddLine(ImVec2(c.x - r, c.y + r * 0.85f), ImVec2(c.x + r, c.y + r * 0.85f), Fade(col, 0.4f), th * 0.8f);
        break;
    }
    case Icon::Soft: {
        dl->PathLineTo(ImVec2(c.x - r, c.y + r * 0.55f));
        dl->PathBezierCubicCurveTo(ImVec2(c.x - r * 0.35f, c.y - r * 0.9f), ImVec2(c.x + r * 0.35f, c.y - r * 0.9f),
                                   ImVec2(c.x + r, c.y + r * 0.55f), 16);
        dl->PathStroke(col, ImDrawFlags_None, th * 1.4f);
        dl->AddLine(ImVec2(c.x - r, c.y + r * 0.85f), ImVec2(c.x + r, c.y + r * 0.85f), Fade(col, 0.4f), th * 0.8f);
        break;
    }
    case Icon::Connect: {
        // Two edges, and the new one joining them.
        dl->AddLine(ImVec2(c.x - r * 0.75f, c.y - r), ImVec2(c.x - r * 0.75f, c.y + r), Fade(col, 0.7f), th * 1.3f);
        dl->AddLine(ImVec2(c.x + r * 0.75f, c.y - r), ImVec2(c.x + r * 0.75f, c.y + r), Fade(col, 0.7f), th * 1.3f);
        dl->AddLine(ImVec2(c.x - r * 0.75f, c.y), ImVec2(c.x + r * 0.75f, c.y), col, th * 1.8f);
        dl->AddCircleFilled(ImVec2(c.x - r * 0.75f, c.y), dot, col);
        dl->AddCircleFilled(ImVec2(c.x + r * 0.75f, c.y), dot, col);
        break;
    }
    case Icon::LoopCut: {
        // A strip of quads, a dashed loop across all of them.
        dl->AddRect(ImVec2(c.x - r, c.y - r * 0.55f), ImVec2(c.x + r, c.y + r * 0.55f), Fade(col, 0.6f), 0.0f, 0, th);
        dl->AddLine(ImVec2(c.x - r * 0.33f, c.y - r * 0.55f), ImVec2(c.x - r * 0.33f, c.y + r * 0.55f), Fade(col, 0.6f), th * 0.8f);
        dl->AddLine(ImVec2(c.x + r * 0.33f, c.y - r * 0.55f), ImVec2(c.x + r * 0.33f, c.y + r * 0.55f), Fade(col, 0.6f), th * 0.8f);
        for (i32 k = 0; k < 5; ++k) {
            const f32 x0 = c.x - r + (2.0f * r) * (k / 5.0f);
            dl->AddLine(ImVec2(x0, c.y), ImVec2(x0 + r * 0.24f, c.y), col, th * 1.6f);
        }
        break;
    }
    case Icon::InsertVertex: {
        dl->AddLine(ImVec2(c.x - r, c.y + r * 0.35f), ImVec2(c.x + r, c.y + r * 0.35f), Fade(col, 0.7f), th * 1.3f);
        dl->AddCircleFilled(ImVec2(c.x, c.y + r * 0.35f), dot * 1.7f, col);
        dl->AddLine(ImVec2(c.x, c.y - r), ImVec2(c.x, c.y - r * 0.3f), col, th * 1.3f);
        dl->AddLine(ImVec2(c.x - r * 0.35f, c.y - r * 0.65f), ImVec2(c.x + r * 0.35f, c.y - r * 0.65f), col, th * 1.3f);
        break;
    }
    case Icon::Cut: {
        // A zigzag stroke across a quad.
        FaintQuad(dl, q, col, th);
        const ImVec2 zig[4] = {ImVec2(q[0].x, c.y - r * 0.2f), ImVec2(c.x - r * 0.25f, c.y + r * 0.35f),
                               ImVec2(c.x + r * 0.25f, c.y - r * 0.35f), ImVec2(q[1].x, c.y + r * 0.2f)};
        dl->AddPolyline(zig, 4, col, ImDrawFlags_None, th * 1.6f);
        for (const ImVec2& p : zig)
            dl->AddCircleFilled(p, dot, col);
        break;
    }
    case Icon::Slice: {
        // A dashed plane across a box.
        dl->AddRect(ImVec2(c.x - r * 0.75f, c.y - r * 0.75f), ImVec2(c.x + r * 0.75f, c.y + r * 0.75f), Fade(col, 0.6f),
                    0.0f, 0, th);
        for (i32 k = 0; k < 5; ++k) {
            const f32 a = k / 5.0f;
            const ImVec2 p0(c.x - r + 2.0f * r * a, c.y + r * 0.6f - 1.2f * r * a);
            const ImVec2 p1(p0.x + r * 0.25f, p0.y - r * 0.15f);
            dl->AddLine(p0, p1, col, th * 1.6f);
        }
        break;
    }
    case Icon::EdgeSlide: {
        dl->AddLine(ImVec2(c.x - r, c.y + r * 0.45f), ImVec2(c.x + r, c.y + r * 0.45f), Fade(col, 0.5f), th);
        dl->AddLine(ImVec2(c.x - r * 0.35f, c.y - r * 0.45f), ImVec2(c.x - r * 0.35f, c.y + r * 0.45f), col, th * 1.8f);
        Arrow(dl, ImVec2(c.x - r * 0.2f, c.y - r * 0.6f), ImVec2(c.x + r * 0.85f, c.y - r * 0.6f), th, head, col);
        break;
    }
    // ---- The border tools ----
    case Icon::Bridge: {
        // Two separate pieces, and the walls joining them.
        dl->AddRectFilled(ImVec2(c.x - r, c.y - r * 0.6f), ImVec2(c.x - r * 0.55f, c.y + r * 0.6f), col);
        dl->AddRectFilled(ImVec2(c.x + r * 0.55f, c.y - r * 0.6f), ImVec2(c.x + r, c.y + r * 0.6f), col);
        dl->AddLine(ImVec2(c.x - r * 0.55f, c.y - r * 0.6f), ImVec2(c.x + r * 0.55f, c.y - r * 0.6f), Fade(col, 0.7f), th);
        dl->AddLine(ImVec2(c.x - r * 0.55f, c.y + r * 0.6f), ImVec2(c.x + r * 0.55f, c.y + r * 0.6f), Fade(col, 0.7f), th);
        dl->AddLine(ImVec2(c.x, c.y - r * 0.6f), ImVec2(c.x, c.y + r * 0.6f), Fade(col, 0.5f), th * 0.8f);
        break;
    }
    case Icon::CreatePolygon: {
        const ImVec2 poly[4] = {ImVec2(c.x - r, c.y + r * 0.7f), ImVec2(c.x - r * 0.6f, c.y - r * 0.7f),
                                ImVec2(c.x + r * 0.35f, c.y - r * 0.4f), ImVec2(c.x + r * 0.15f, c.y + r * 0.8f)};
        dl->AddConvexPolyFilled(poly, 4, Fade(col, 0.35f));
        dl->AddPolyline(poly, 4, col, ImDrawFlags_Closed, th);
        for (const ImVec2& p : poly)
            dl->AddCircleFilled(p, dot, col);
        dl->AddLine(ImVec2(c.x + r * 0.7f, c.y - r), ImVec2(c.x + r * 0.7f, c.y - r * 0.3f), col, th * 1.3f);
        dl->AddLine(ImVec2(c.x + r * 0.35f, c.y - r * 0.65f), ImVec2(c.x + r * 1.05f, c.y - r * 0.65f), col, th * 1.3f);
        break;
    }
    // ---- Parts and the rest ----
    case Icon::Detach: {
        // A piece pulled off the surface.
        dl->AddQuad(ImVec2(c.x - r, c.y - r * 0.2f), ImVec2(c.x, c.y - r * 0.2f), ImVec2(c.x, c.y + r),
                    ImVec2(c.x - r, c.y + r), Fade(col, 0.5f), th);
        dl->AddRectFilled(ImVec2(c.x + r * 0.15f, c.y - r), ImVec2(c.x + r, c.y - r * 0.15f), col);
        Arrow(dl, ImVec2(c.x - r * 0.3f, c.y + r * 0.2f), ImVec2(c.x + r * 0.05f, c.y - r * 0.15f), th, head * 0.8f, col);
        break;
    }
    case Icon::Symmetrize: {
        // A solid half, its mirror drawn from it across the axis.
        for (i32 k = 0; k < 4; ++k) {
            const f32 y0 = c.y - r + (2.0f * r) * (k / 4.0f);
            dl->AddLine(ImVec2(c.x, y0), ImVec2(c.x, y0 + r * 0.28f), Fade(col, 0.7f), th);
        }
        const ImVec2 left[3] = {ImVec2(c.x - r * 0.15f, c.y - r * 0.7f), ImVec2(c.x - r, c.y + r * 0.1f),
                                ImVec2(c.x - r * 0.15f, c.y + r * 0.7f)};
        dl->AddConvexPolyFilled(left, 3, col);
        const ImVec2 right[3] = {ImVec2(c.x + r * 0.15f, c.y - r * 0.7f), ImVec2(c.x + r, c.y + r * 0.1f),
                                 ImVec2(c.x + r * 0.15f, c.y + r * 0.7f)};
        dl->AddPolyline(right, 3, col, ImDrawFlags_Closed, th * 1.2f);
        break;
    }
    case Icon::Primitive: {
        // A box and a ball: something new to add.
        dl->AddRect(ImVec2(c.x - r, c.y - r * 0.1f), ImVec2(c.x - r * 0.1f, c.y + r * 0.8f), col, 0.0f, 0, th * 1.2f);
        dl->AddCircle(ImVec2(c.x + r * 0.45f, c.y - r * 0.35f), r * 0.5f, col, 0, th * 1.2f);
        dl->AddEllipse(ImVec2(c.x + r * 0.45f, c.y - r * 0.35f), ImVec2(r * 0.5f, r * 0.17f), Fade(col, 0.5f), 0.0f, 0,
                       th * 0.8f);
        break;
    }
    case Icon::SnapVertex: {
        // A point, and the crosshair it snaps into.
        dl->AddCircle(ImVec2(c.x + r * 0.2f, c.y - r * 0.2f), r * 0.55f, col, 0, th);
        dl->AddLine(ImVec2(c.x + r * 0.2f, c.y - r * 0.95f), ImVec2(c.x + r * 0.2f, c.y + r * 0.55f), Fade(col, 0.6f), th * 0.8f);
        dl->AddLine(ImVec2(c.x - r * 0.55f, c.y - r * 0.2f), ImVec2(c.x + r * 0.95f, c.y - r * 0.2f), Fade(col, 0.6f), th * 0.8f);
        dl->AddCircleFilled(ImVec2(c.x + r * 0.2f, c.y - r * 0.2f), dot * 1.3f, col);
        Arrow(dl, ImVec2(c.x - r, c.y + r), ImVec2(c.x - r * 0.25f, c.y + r * 0.25f), th, head * 0.8f, col);
        break;
    }
    case Icon::PreserveUvs: {
        // The texture's checker, pinned under a moved point.
        const f32 h = r * 0.45f;
        for (i32 y = 0; y < 2; ++y)
            for (i32 x = 0; x < 2; ++x) {
                const ImVec2 lo(c.x - r * 0.9f + x * h * 2.0f, c.y - r * 0.9f + y * h * 2.0f);
                const ImVec2 hi(lo.x + h * 2.0f, lo.y + h * 2.0f);
                if ((x + y) % 2 == 0)
                    dl->AddRectFilled(lo, hi, Fade(col, 0.55f));
                else
                    dl->AddRect(lo, hi, Fade(col, 0.55f), 0.0f, 0, th * 0.8f);
            }
        dl->AddCircleFilled(c, dot * 1.6f, col);
        break;
    }
    case Icon::MakePlanar: {
        // Points pressed down onto one line.
        dl->AddLine(ImVec2(c.x - r, c.y + r * 0.55f), ImVec2(c.x + r, c.y + r * 0.55f), col, th * 1.4f);
        const f32 xs[3] = {c.x - r * 0.6f, c.x, c.x + r * 0.6f};
        const f32 ys[3] = {c.y - r * 0.55f, c.y - r * 0.9f, c.y - r * 0.35f};
        for (i32 k = 0; k < 3; ++k) {
            dl->AddCircleFilled(ImVec2(xs[k], ys[k]), dot, Fade(col, 0.7f));
            Arrow(dl, ImVec2(xs[k], ys[k] + r * 0.18f), ImVec2(xs[k], c.y + r * 0.4f), th * 0.9f, head * 0.7f, col);
        }
        break;
    }
    case Icon::Lattice: {
        // A 3x3 lattice of points, its top-right corner pulled out and the two
        // edges into it bent after it.
        const f32 step = r * 0.8f;
        ImVec2 p[3][3];
        for (i32 y = 0; y < 3; ++y)
            for (i32 x = 0; x < 3; ++x)
                p[y][x] = ImVec2(c.x - step + step * static_cast<f32>(x), c.y - step + step * static_cast<f32>(y));
        p[0][2] = ImVec2(c.x + r * 1.05f, c.y - r * 1.05f);
        p[0][1].y -= r * 0.12f;
        p[1][2].x += r * 0.12f;
        for (i32 y = 0; y < 3; ++y)
            for (i32 x = 0; x < 3; ++x) {
                if (x < 2)
                    dl->AddLine(p[y][x], p[y][x + 1], Fade(col, 0.6f), th * 0.9f);
                if (y < 2)
                    dl->AddLine(p[y][x], p[y + 1][x], Fade(col, 0.6f), th * 0.9f);
            }
        for (i32 y = 0; y < 3; ++y)
            for (i32 x = 0; x < 3; ++x)
                dl->AddRectFilled(ImVec2(p[y][x].x - dot, p[y][x].y - dot), ImVec2(p[y][x].x + dot, p[y][x].y + dot),
                                  (x == 2 && y == 0) ? col : Fade(col, 0.8f));
        dl->AddRect(ImVec2(p[0][2].x - dot * 1.8f, p[0][2].y - dot * 1.8f),
                    ImVec2(p[0][2].x + dot * 1.8f, p[0][2].y + dot * 1.8f), col, 0.0f, 0, th);
        break;
    }
    case Icon::Mirror: {
        // Two solid halves facing each other across the axis, and the arrow
        // that carries one onto the other over it.
        for (i32 k = 0; k < 4; ++k) {
            const f32 y0 = c.y - r * 0.55f + (1.55f * r) * (k / 4.0f);
            dl->AddLine(ImVec2(c.x, y0), ImVec2(c.x, y0 + r * 0.22f), Fade(col, 0.7f), th);
        }
        const ImVec2 left[3] = {ImVec2(c.x - r * 0.15f, c.y - r * 0.3f), ImVec2(c.x - r, c.y + r * 0.95f),
                                ImVec2(c.x - r * 0.15f, c.y + r * 0.95f)};
        dl->AddConvexPolyFilled(left, 3, col);
        const ImVec2 right[3] = {ImVec2(c.x + r * 0.15f, c.y - r * 0.3f), ImVec2(c.x + r * 0.15f, c.y + r * 0.95f),
                                 ImVec2(c.x + r, c.y + r * 0.95f)};
        dl->AddConvexPolyFilled(right, 3, Fade(col, 0.55f));
        dl->PathArcTo(ImVec2(c.x, c.y - r * 0.35f), r * 0.6f, 3.14159265f * 1.15f, 3.14159265f * 1.85f, 12);
        dl->PathStroke(col, 0, th);
        const ImVec2 tip(c.x + r * 0.6f * std::cos(3.14159265f * 1.85f),
                         c.y - r * 0.35f + r * 0.6f * std::sin(3.14159265f * 1.85f));
        Arrow(dl, ImVec2(tip.x - r * 0.12f, tip.y - r * 0.08f), tip, th, head * 0.7f, col);
        break;
    }
    // ---- Boolean: two rings, A on the left and B on the right ----
    case Icon::BooleanUnion:
    case Icon::BooleanIntersect:
    case Icon::BooleanSubtract: {
        const f32 R = r * 0.62f;
        const ImVec2 a(c.x - r * 0.32f, c.y);
        const ImVec2 b(c.x + r * 0.32f, c.y);
        // Where the rings cross, as an angle on each: cos = 0.32 / 0.62.
        const f32 t = std::acos(0.32f / 0.62f);
        constexpr f32 kPi = 3.14159265f;
        if (icon == Icon::BooleanUnion) {
            dl->AddCircleFilled(a, R, Fade(col, 0.85f), 24);
            dl->AddCircleFilled(b, R, Fade(col, 0.85f), 24);
        } else if (icon == Icon::BooleanIntersect) {
            dl->PathArcTo(a, R, -t, t, 12);
            dl->PathArcTo(b, R, kPi - t, kPi + t, 12);
            dl->PathFillConvex(col);
        } else {
            // A from the lower crossing round its far side to the upper, then
            // B's near side back down: A with B bitten out.
            dl->PathArcTo(a, R, t, 2.0f * kPi - t, 24);
            dl->PathArcTo(b, R, kPi + t, kPi - t, 12);
            dl->PathFillConcave(col);
        }
        dl->AddCircle(a, R, Fade(col, 0.7f), 24, th);
        dl->AddCircle(b, R, Fade(col, 0.7f), 24, th);
        break;
    }
    // ---- Physics ----
    case Icon::Capsule: {
        const ImVec2 a(c.x - r * 0.55f, c.y + r * 0.55f);
        const ImVec2 b(c.x + r * 0.55f, c.y - r * 0.55f);
        const ImU32 fill = Fade(col, 0.45f);
        dl->AddLine(a, b, fill, r * 0.76f);
        dl->AddCircleFilled(a, r * 0.38f, fill);
        dl->AddCircleFilled(b, r * 0.38f, fill);
        dl->AddLine(a, b, col, th);
        dl->AddCircleFilled(a, dot, col);
        dl->AddCircleFilled(b, dot, col);
        break;
    }
    case Icon::Cloth: {
        const f32 top = c.y - r * 0.8f;
        dl->AddLine(ImVec2(c.x - r, top), ImVec2(c.x + r, top), col, th * 1.4f);
        for (const f32 x : {-0.75f, 0.0f, 0.75f})
            dl->AddCircleFilled(ImVec2(c.x + r * x, top), dot, col);
        // The sides fall straight; the hem blows.
        dl->AddLine(ImVec2(c.x - r * 0.75f, top), ImVec2(c.x - r * 0.75f, c.y + r * 0.7f), col, th);
        dl->AddLine(ImVec2(c.x + r * 0.75f, top), ImVec2(c.x + r * 0.75f, c.y + r * 0.45f), col, th);
        dl->AddBezierCubic(ImVec2(c.x - r * 0.75f, c.y + r * 0.7f), ImVec2(c.x - r * 0.25f, c.y + r * 1.05f),
                           ImVec2(c.x + r * 0.25f, c.y + r * 0.2f), ImVec2(c.x + r * 0.75f, c.y + r * 0.45f), col, th);
        dl->AddLine(ImVec2(c.x, top), ImVec2(c.x, c.y + r * 0.6f), Fade(col, 0.5f), th * 0.8f);
        break;
    }
    case Icon::Pin: {
        dl->AddLine(ImVec2(c.x, c.y - r * 0.1f), ImVec2(c.x, c.y + r), col, th);
        dl->AddCircleFilled(ImVec2(c.x, c.y - r * 0.45f), r * 0.45f, col);
        dl->AddLine(ImVec2(c.x - r * 0.6f, c.y - r * 0.05f), ImVec2(c.x + r * 0.6f, c.y - r * 0.05f), col, th * 1.4f);
        break;
    }
    default:
        break;
    }
}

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

// ---- The gizmo's four spaces, on the side button's bar ----

void DrawSpace(ImDrawList* dl, Icon icon, ImVec2 c, f32 s, ImU32 col) {
    const f32 th = Stroke(s);
    const f32 r = s * kUnit;
    const f32 head = th * 2.2f;
    // Two arrows off @p o: @p along down @p x, and @p up a quarter turn round
    // from it.
    const auto axes = [&](ImVec2 o, ImVec2 x, f32 along, f32 up) {
        Arrow(dl, o, ImVec2(o.x + x.x * along, o.y + x.y * along), th, head, col);
        Arrow(dl, o, ImVec2(o.x + x.y * up, o.y - x.x * up), th, head, col);
    };
    switch (icon) {
    case Icon::SpaceLocal: {
        // A block turned off the screen's axes, arrows out of its middle
        // along its own: plainly not the screen's.
        const ImVec2 x(0.906f, -0.423f);
        const ImVec2 y(x.y, -x.x);
        const ImVec2 o(c.x - r * 0.25f, c.y + r * 0.25f);
        const f32 h = r * 0.5f;
        const ImVec2 q[4] = {
            ImVec2(o.x + (x.x + y.x) * h, o.y + (x.y + y.y) * h), ImVec2(o.x + (x.x - y.x) * h, o.y + (x.y - y.y) * h),
            ImVec2(o.x - (x.x + y.x) * h, o.y - (x.y + y.y) * h), ImVec2(o.x - (x.x - y.x) * h, o.y - (x.y - y.y) * h)};
        dl->AddQuadFilled(q[0], q[1], q[2], q[3], Fade(col, 0.25f));
        dl->AddQuad(q[0], q[1], q[2], q[3], Fade(col, 0.6f), th * 0.85f);
        axes(o, x, r * 1.15f, r * 1.15f);
        break;
    }
    case Icon::SpaceParent: {
        // The node the selection hangs from, upright arrows off it; the
        // selection under it, faint.
        const ImVec2 parent(c.x - r * 0.35f, c.y);
        const ImVec2 child(c.x + r * 0.45f, c.y + r * 0.78f);
        const f32 box = r * 0.26f;
        dl->AddLine(parent, child, Fade(col, 0.55f), th);
        dl->AddRectFilled(ImVec2(child.x - box, child.y - box), ImVec2(child.x + box, child.y + box),
                          Fade(col, 0.55f), s * 0.03f);
        axes(parent, ImVec2(1.0f, 0.0f), r * 1.2f, r * 1.0f);
        dl->AddRectFilled(ImVec2(parent.x - box, parent.y - box), ImVec2(parent.x + box, parent.y + box), col,
                          s * 0.03f);
        break;
    }
    case Icon::SpaceWorld:
        // A globe: the model's axes are the ground's.
        dl->AddCircle(c, r, col, 0, th);
        dl->AddEllipse(c, ImVec2(r, r * 0.36f), Fade(col, 0.7f), 0.0f, 0, th * 0.85f);
        dl->AddEllipse(c, ImVec2(r * 0.42f, r), Fade(col, 0.7f), 0.0f, 0, th * 0.85f);
        break;
    case Icon::SpaceView: {
        // A screen on its stand, the arrows along its right and up.
        const ImVec2 lo(c.x - r, c.y - r * 0.95f);
        const ImVec2 hi(c.x + r, c.y + r * 0.45f);
        dl->AddRect(lo, hi, col, r * 0.12f, ImDrawFlags_None, th);
        dl->AddLine(ImVec2(c.x, hi.y), ImVec2(c.x, c.y + r * 0.8f), col, th);
        dl->AddLine(ImVec2(c.x - r * 0.42f, c.y + r * 0.82f), ImVec2(c.x + r * 0.42f, c.y + r * 0.82f), col, th);
        axes(ImVec2(lo.x + r * 0.38f, hi.y - r * 0.3f), ImVec2(1.0f, 0.0f), r * 1.1f, r * 0.85f);
        break;
    }
    default:
        break;
    }
}

} // namespace

void DrawIcon(ImDrawList* dl, Icon icon, ImVec2 centre, f32 size, ImU32 col) {
    switch (icon) {
    case Icon::None:
        break;
    case Icon::Logo:
        DrawSnowflake(dl, centre, size, col);
        break;
    case Icon::File:
        DrawPage(dl, centre, size, col);
        break;
    case Icon::Open:
        DrawFolder(dl, centre, size, col);
        break;
    case Icon::Save:
        DrawFloppy(dl, centre, size, col);
        break;
    case Icon::Export:
        DrawTray(dl, centre, size, col);
        break;
    case Icon::Frames:
        DrawFrames(dl, centre, size, col);
        break;
    case Icon::Settings:
        DrawGear(dl, centre, size, col);
        break;
    case Icon::Storage:
        DrawStack(dl, centre, size, col);
        break;
    case Icon::Person:
        DrawPerson(dl, centre, size, col);
        break;
    case Icon::Cube:
        DrawCube(dl, centre, size, col);
        break;
    case Icon::Nodes:
        DrawNodes(dl, centre, size, col);
        break;
    case Icon::Edit:
        DrawAnvil(dl, centre, size, col);
        break;
    case Icon::Move:
        DrawMove(dl, centre, size, col);
        break;
    case Icon::Rotate:
        DrawRotate(dl, centre, size, col);
        break;
    case Icon::Undo:
        DrawUndoArrow(dl, centre, size, col, false);
        break;
    case Icon::Redo:
        DrawUndoArrow(dl, centre, size, col, true);
        break;
    case Icon::Delete:
        DrawBin(dl, centre, size, col);
        break;
    case Icon::Link:
    case Icon::Unlink:
        DrawChain(dl, centre, size, col, icon == Icon::Unlink);
        break;
    case Icon::List:
        DrawTreeList(dl, centre, size, col);
        break;
    case Icon::Material:
        DrawSampleSphere(dl, centre, size, col);
        break;
    case Icon::Texture:
        DrawChecker(dl, centre, size, col);
        break;
    case Icon::Copy:
        DrawCopy(dl, centre, size, col);
        break;
    case Icon::Purge:
        DrawPurge(dl, centre, size, col);
        break;
    case Icon::Animation:
        DrawRunner(dl, centre, size, col);
        break;
    case Icon::Scale:
        DrawScaleBoxes(dl, centre, size, col);
        break;
    case Icon::Extents:
        DrawExtents(dl, centre, size, col);
        break;
    case Icon::Transform:
        DrawTransformBox(dl, centre, size, col);
        break;
    case Icon::Mesh:
        DrawMeshQuad(dl, centre, size, col);
        break;
    case Icon::Merge:
        DrawMerge(dl, centre, size, col);
        break;
    case Icon::Skin:
        DrawSkin(dl, centre, size, col);
        break;
    case Icon::Paint:
        DrawPaint(dl, centre, size, col);
        break;
    case Icon::Envelope:
        DrawEnvelope(dl, centre, size, col);
        break;
    case Icon::Pose:
        DrawPose(dl, centre, size, col);
        break;
    case Icon::Rigid:
        DrawRigid(dl, centre, size, col);
        break;
    case Icon::TPose:
        DrawTPose(dl, centre, size, col);
        break;
    case Icon::Rigging:
        DrawRigging(dl, centre, size, col);
        break;
    case Icon::SpaceLocal:
    case Icon::SpaceParent:
    case Icon::SpaceWorld:
    case Icon::SpaceView:
        DrawSpace(dl, icon, centre, size, col);
        break;
    case Icon::Auto:
        DrawAuto(dl, centre, size, col);
        break;
    case Icon::Hidden:
        DrawEye(dl, centre, size, col, /*shut=*/true);
        break;
    case Icon::Frozen:
        DrawPadlock(dl, centre, size, col);
        break;
    case Icon::SeeThrough: {
        // The back square whole, edges and all, and the front one a faint pane
        // over it: the back's corner reads through the glass.
        const f32 th = Stroke(size);
        const f32 r = size * kUnit;
        const ImVec2 back(centre.x - r * 0.3f, centre.y - r * 0.3f);
        const ImVec2 front(centre.x + r * 0.3f, centre.y + r * 0.3f);
        dl->AddRect(ImVec2(back.x - r * 0.62f, back.y - r * 0.62f), ImVec2(back.x + r * 0.62f, back.y + r * 0.62f),
                    col, 0.0f, ImDrawFlags_None, th);
        const ImVec2 lo(front.x - r * 0.62f, front.y - r * 0.62f);
        const ImVec2 hi(front.x + r * 0.62f, front.y + r * 0.62f);
        dl->AddRectFilled(lo, hi, Fade(col, 0.28f));
        dl->AddRect(lo, hi, Fade(col, 0.75f), 0.0f, ImDrawFlags_None, th);
        break;
    }
    case Icon::Profiles:
        DrawProfiles(dl, centre, size, col);
        break;
    case Icon::Curve:
        DrawCurve(dl, centre, size, col);
        break;
    case Icon::Sequences:
        DrawSequences(dl, centre, size, col);
        break;
    case Icon::MoveKeys:
    case Icon::MoveKeysTime:
    case Icon::MoveKeysValue:
    case Icon::AddKey:
    case Icon::ScaleTime:
    case Icon::ScaleValues:
    case Icon::TangentSmooth:
    case Icon::TangentFlat:
    case Icon::TangentLinear:
    case Icon::Normalize:
    case Icon::FrameKeys:
    case Icon::KeyedOnly:
    case Icon::Pointer:
    case Icon::KeyProperties:
    case Icon::CopyKey:
    case Icon::MulticopyKeys:
        DrawCurveTool(dl, icon, centre, size, col);
        break;
    case Icon::Stop:
    case Icon::GoStart:
    case Icon::GoEnd:
    case Icon::StepBack:
    case Icon::StepForward:
    case Icon::PrevKey:
    case Icon::NextKey:
    case Icon::Loop:
    case Icon::Magnet:
    case Icon::Gamepad:
    case Icon::More:
        DrawTimelineTransport(dl, icon, centre, size, col);
        break;
    case Icon::PickPoint:
    case Icon::PickFace:
    case Icon::PickIsland:
    case Icon::PickMesh:
    case Icon::RegionBox:
    case Icon::RegionLasso:
    case Icon::RegionBrush:
    case Icon::Visible:
    case Icon::SelectAll:
    case Icon::SelectNone:
    case Icon::SelectInvert:
    case Icon::Grow:
    case Icon::Shrink:
    case Icon::Islands:
    case Icon::ByBone:
    case Icon::MirrorSelect:
    case Icon::Sets:
    case Icon::Smooth:
    case Icon::RemoveBone:
    case Icon::ReplaceBone:
    case Icon::MirrorWeights:
    case Icon::Soften:
    case Icon::Prune:
    case Icon::Limit:
    case Icon::Unify:
    case Icon::NewPart:
    case Icon::LockPoints:
    case Icon::UnlockPoints:
    case Icon::Unlocked:
    case Icon::Paste:
    case Icon::PasteNearest:
    case Icon::Transfer:
    case Icon::Lods:
    case Icon::Heat:
    case Icon::Geodesic:
    case Icon::BrushAdd:
    case Icon::BrushSubtract:
    case Icon::BrushSet:
    case Icon::BrushSmooth:
    case Icon::BrushSharpen:
    case Icon::Symmetry:
    case Icon::FrontFaces:
    case Icon::Through:
    case Icon::FalloffSmooth:
    case Icon::FalloffLinear:
    case Icon::FalloffConstant:
    case Icon::ViewBone:
    case Icon::ViewInfluences:
    case Icon::ViewCount:
    case Icon::ViewProblems:
    case Icon::ViewStretch:
    case Icon::Stress:
    case Icon::BonesHere:
    case Icon::SetWeight:
    case Icon::Cross:
        DrawSkinGlyph(dl, icon, centre, size, col);
        break;
    case Icon::MeshLevel:
    case Icon::Vertex:
    case Icon::Edge:
    case Icon::Border:
    case Icon::Polygon:
    case Icon::Extrude:
    case Icon::Inset:
    case Icon::Hinge:
    case Icon::Chamfer:
    case Icon::Collapse:
    case Icon::TargetWeld:
    case Icon::Weld:
    case Icon::Remove:
    case Icon::Cap:
    case Icon::Flip:
    case Icon::Turn:
    case Icon::ToQuads:
    case Icon::ToPolygons:
    case Icon::Triangulate:
    case Icon::Retopology:
    case Icon::Hard:
    case Icon::Soft:
    case Icon::SnapVertex:
    case Icon::Connect:
    case Icon::LoopCut:
    case Icon::InsertVertex:
    case Icon::Cut:
    case Icon::Slice:
    case Icon::Bridge:
    case Icon::CreatePolygon:
    case Icon::Detach:
    case Icon::Symmetrize:
    case Icon::Primitive:
    case Icon::PreserveUvs:
    case Icon::EdgeSlide:
    case Icon::MakePlanar:
    case Icon::Lattice:
    case Icon::Mirror:
    case Icon::BooleanUnion:
    case Icon::BooleanIntersect:
    case Icon::BooleanSubtract:
    case Icon::Capsule:
    case Icon::Cloth:
    case Icon::Pin:
        DrawModellingGlyph(dl, icon, centre, size, col);
        break;
    case Icon::Physics:
    case Icon::BodyChain:
    case Icon::Sphere:
    case Icon::PhysBox:
    case Icon::Cylinder:
    case Icon::Hull:
    case Icon::TriMesh:
    case Icon::ConeTwist:
    case Icon::JointHinge:
    case Icon::JointBall:
    case Icon::JointWeld:
    case Icon::JointSlider:
    case Icon::JointDistance:
    case Icon::Padlock:
    case Icon::Ragdoll:
    case Icon::PickBones:
    case Icon::PickBodies:
    case Icon::PickJoints:
    case Icon::Drop:
    case Icon::Tilt:
    case Icon::Kick:
    case Icon::ForceField:
    case Icon::ForceDirectional:
    case Icon::ForceRadial:
    case Icon::ForceDrag:
    case Icon::ForceVortex:
    case Icon::Hemisphere:
    case Icon::Cone:
    case Icon::Wind:
    case Icon::Blast:
    case Icon::Effects:
    case Icon::Fracture:
    case Icon::SoftBody:
        DrawPhysicsGlyph(dl, icon, centre, size, col);
        break;
    default:
        DrawTransport(dl, icon, centre, size, col);
        break;
    }
}

namespace {

/// Every enumerator as written, in the enum's order: the `icons` capture's
/// captions. A value appended to `Icon` appends its name here and moves the
/// assert's last value with it.
constexpr const char* kIconNames[] = {
    "None", "Logo", "File", "Open", "Save", "Export", "Frames", "Play", "Pause", "Restart", "Tracks",
    "Settings", "Storage", "Person", "Cube", "Nodes", "Edit", "Move", "Rotate", "Undo", "Redo", "Delete",
    "Link", "Unlink", "List", "Material", "Texture", "Copy", "Purge", "Animation", "Scale", "Extents",
    "Curve", "MoveKeys", "MoveKeysTime", "MoveKeysValue", "AddKey", "ScaleTime", "ScaleValues",
    "TangentSmooth", "TangentFlat", "TangentLinear", "Normalize", "FrameKeys", "KeyedOnly", "Pointer",
    "KeyProperties", "Stop", "GoStart", "GoEnd", "StepBack", "StepForward", "PrevKey", "NextKey", "Mesh",
    "Merge", "Skin", "Paint", "Envelope", "Pose", "Rigid", "Auto", "Hidden", "Frozen", "SeeThrough", "Profiles",
    "PickPoint", "PickFace", "PickIsland", "PickMesh", "RegionBox", "RegionLasso", "RegionBrush",
    "Visible", "SelectAll", "SelectNone", "SelectInvert", "Grow", "Shrink", "Islands", "ByBone",
    "MirrorSelect", "Sets", "Smooth", "RemoveBone", "ReplaceBone", "MirrorWeights", "Soften", "Prune",
    "Limit", "Unify", "NewPart", "LockPoints", "UnlockPoints", "Unlocked", "Paste", "PasteNearest",
    "Transfer", "Lods", "Heat", "Geodesic", "BrushAdd", "BrushSubtract", "BrushSet", "BrushSmooth",
    "BrushSharpen", "Symmetry", "FrontFaces", "Through", "FalloffSmooth", "FalloffLinear",
    "FalloffConstant", "ViewBone", "ViewInfluences", "ViewCount", "ViewProblems", "ViewStretch", "Stress",
    "BonesHere", "SetWeight", "Cross",
    // The Mesh workspace's levels and tools.
    "MeshLevel", "Vertex", "Edge", "Border", "Polygon", "Extrude", "Inset", "Hinge", "Chamfer", "Collapse", "TargetWeld", "Weld", "Remove", "Cap", "Flip", "Turn", "ToQuads", "ToPolygons", "Triangulate", "Retopology", "Hard", "Soft", "SnapVertex", "Connect", "LoopCut", "InsertVertex", "Cut", "Slice", "Bridge", "CreatePolygon", "Detach", "Symmetrize", "Primitive", "PreserveUvs", "EdgeSlide", "MakePlanar", "TPose",
    "Sequences",
    "Lattice", "Mirror",
    "Physics", "Capsule", "Cloth", "Pin",
    "Sphere", "PhysBox", "Cylinder", "Hull", "TriMesh", "ConeTwist", "JointHinge", "JointBall", "JointWeld",
    "JointSlider", "JointDistance", "Padlock", "Ragdoll", "PickBones", "PickBodies", "PickJoints", "Drop", "Tilt",
    "Kick", "ForceField", "ForceDirectional", "ForceRadial", "ForceDrag", "ForceVortex", "Hemisphere", "Cone",
    "Wind", "Blast", "Effects", "BodyChain", "Fracture",
    "Transform",
    "Loop", "Magnet", "Gamepad", "More",
    "SoftBody",
    "CopyKey", "MulticopyKeys",
    "Rigging",
    "SpaceLocal", "SpaceParent", "SpaceWorld", "SpaceView",
    "BooleanUnion", "BooleanIntersect", "BooleanSubtract",
};
static_assert(sizeof(kIconNames) / sizeof(kIconNames[0]) == static_cast<usize>(Icon::BooleanSubtract) + 1,
              "every Icon needs its name in kIconNames");

} // namespace

i32 IconCount() {
    return static_cast<i32>(sizeof(kIconNames) / sizeof(kIconNames[0]));
}

const char* IconDebugName(Icon icon) {
    const i32 i = static_cast<i32>(icon);
    return i >= 0 && i < IconCount() ? kIconNames[i] : "";
}

PopupAnchor ItemPopupAnchor() {
    return PopupAnchor{ImGui::GetItemRectMin(), ImGui::GetItemRectMax()};
}

void SetNextPopupUnder(const PopupAnchor& anchor) {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const bool flip = anchor.min.x > vp->WorkPos.x + vp->WorkSize.x * 0.5f;
    ImGui::SetNextWindowPos(ImVec2(flip ? anchor.max.x : anchor.min.x, anchor.max.y), ImGuiCond_Always,
                            ImVec2(flip ? 1.0f : 0.0f, 0.0f));
}

RibbonLayout RibbonMetrics() {
    const f32 fh = ImGui::GetFrameHeight();
    RibbonLayout l{};
    l.menuH = fh;
    // Three small rows, which is what a ribbon group is: the tallest stack
    // BeginRibbonRows has to fit, and the height every large button takes.
    l.contentH = std::floor(3.0f * fh + 2.0f * ImGui::GetStyle().ItemSpacing.y);
    l.captionH = std::floor(ImGui::GetTextLineHeight() + fh * 0.2f);
    l.bodyH = l.contentH + l.captionH + std::floor(fh * 0.5f);
    l.topH = l.menuH + l.bodyH;
    l.railW = std::floor(fh * 4.4f);
    // Taller than a mode tab, because it is the application button and not one
    // more mode — but well short of topH, which squared the corner off at the
    // price of a block of solid colour the size of the ribbon beside it.
    l.tileH = std::floor(fh * 3.4f);
    l.tabH = std::floor(fh * 2.9f);
    return l;
}

void SetMotion(bool on) {
    s_motion = on;
}

bool Motion() {
    return s_motion;
}

// ---- The rail ----

bool BeginRibbonRail() {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const RibbonLayout l = RibbonMetrics();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(ImVec2(l.railW, vp->WorkSize.y));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImGui::GetColorU32(ImGuiCol_MenuBarBg));
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                        ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                                        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
                                        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus;
    const bool open = ImGui::Begin("##ribbonrail", nullptr, kFlags);
    // Begin reads the padding and paints the background, so the style goes back
    // immediately: a host popup opened from a rail cell is built inside this
    // window, and would otherwise inherit a chrome meant for the rail.
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(3);

    s_rail.x = vp->WorkPos.x;
    s_rail.y = vp->WorkPos.y;
    s_rail.barSeen = false;
    return open;
}

void EndRibbonRail() {
    const ImVec2 p = ImGui::GetWindowPos();
    const ImVec2 size = ImGui::GetWindowSize();
    const RibbonLayout l = RibbonMetrics();
    const f32 fh = ImGui::GetFrameHeight();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImU32 accent = ImGui::GetColorU32(ImGuiCol_ButtonActive);
    const ImU32 border = ImGui::GetColorU32(ImGuiCol_Border);

    // The selected tab's accent, held off the cell's own edges and rounded at
    // both ends — run the full height it reads as a border between two panes
    // instead. One bar, so it slides to the tab that takes over.
    if (s_rail.barSeen) {
        const f32 gap = s_rail.barTarget - s_rail.barY;
        if (!s_rail.barPlaced || !s_motion || std::abs(gap) < 0.5f)
            s_rail.barY = s_rail.barTarget;
        else
            s_rail.barY += gap * (1.0f - std::exp(-ImGui::GetIO().DeltaTime / 0.05f));
        const f32 inset = std::floor(size.x * 0.08f);
        const f32 bar = std::max(2.0f, std::floor(size.x * 0.04f));
        dl->AddRectFilled(ImVec2(p.x, s_rail.barY + inset), ImVec2(p.x + bar, s_rail.barY + s_rail.barH - inset),
                          accent, bar * 0.5f);
    }
    s_rail.barPlaced = s_rail.barSeen;

    // Where the ribbon's lower edge meets the rail's, the content area's corner
    // is rounded off. That corner is outside this window, hence the clip: the
    // rail was begun first, so it draws over the ribbon and under whatever floats.
    const f32 r = std::floor(fh * 0.34f);
    const f32 x = p.x + size.x - 1.0f;
    const ImVec2 corner(p.x + size.x, p.y + l.topH);
    const ImVec2 centre(corner.x + r, corner.y + r);
    dl->PushClipRectFullScreen();
    dl->PathLineTo(ImVec2(corner.x - 1.0f, corner.y - 1.0f));
    dl->PathArcTo(centre, r + 1.0f, -kPi * 0.5f, -kPi);
    dl->PathFillConcave(ImGui::GetColorU32(ImGuiCol_MenuBarBg));

    // The edge the content area butts against, drawn last so no cell covers it.
    // It starts under the application tile: beside the tile the rail and the
    // ribbon are one surface.
    const f32 top = p.y + l.tileH;
    const f32 fade = std::floor(fh * 0.5f);
    dl->AddRectFilledMultiColor(ImVec2(x, top), ImVec2(x + 1.0f, top + fade), Fade(border, 0.0f), Fade(border, 0.0f),
                                border, border);
    dl->AddRectFilled(ImVec2(x, top + fade), ImVec2(x + 1.0f, p.y + size.y), border);
    dl->PathArcTo(centre, r + 0.5f, -kPi * 0.5f, -kPi);
    dl->PathStroke(border, ImDrawFlags_None, 1.0f);

    // And the accent runs round that corner: along the ribbon and down the
    // rail, fading both ways, so the two read as one frame round the content.
    const ImU32 glow = Fade(accent, 0.85f);
    const ImU32 none = Fade(accent, 0.0f);
    const f32 along = std::min(fh * 22.0f, ImGui::GetMainViewport()->WorkSize.x * 0.45f);
    const f32 down = fh * 5.0f;
    dl->AddRectFilledMultiColor(ImVec2(centre.x, corner.y - 1.0f), ImVec2(centre.x + along, corner.y), glow, none,
                                none, glow);
    dl->AddRectFilledMultiColor(ImVec2(x, centre.y), ImVec2(x + 1.0f, centre.y + down), glow, glow, none, none);
    dl->PathArcTo(centre, r + 0.5f, -kPi * 0.5f, -kPi);
    dl->PathStroke(glow, ImDrawFlags_None, 1.0f);
    dl->PopClipRect();
    ImGui::End();
}

bool RailTile(const char* id, bool open, bool busy) {
    const RibbonLayout l = RibbonMetrics();
    const ImVec2 size(l.railW, l.tileH);
    const ImVec2 p(s_rail.x, s_rail.y);
    s_rail.y += size.y;
    ImGui::SetCursorScreenPos(p);
    const bool clicked = ImGui::InvisibleButton(id, size);
    const bool held = ImGui::IsItemActive();
    const bool lit = ImGui::IsItemHovered() || held || open;

    // The glint crosses once, as the tile lights. The turn is a sixth, which
    // is the mark's own symmetry: it comes to rest looking as it did.
    if (lit && !s_tile.wasLit)
        s_tile.glint = 0.0f;
    s_tile.wasLit = lit;
    s_tile.lit = Approach(s_tile.lit, lit ? 1.0f : 0.0f, kEase);
    s_tile.turn = Approach(s_tile.turn, lit ? 1.0f : 0.0f, kEase * 3.0f);
    s_tile.press = Approach(s_tile.press, held ? 1.0f : 0.0f, kEase * 0.6f);
    s_tile.glint = Approach(s_tile.glint, 1.0f, 0.6f);
    // A busy host keeps it turning, and it runs on to the next sixth to stop.
    constexpr f32 kSixth = kPi / 3.0f;
    const f32 spun = ImGui::GetIO().DeltaTime * 1.6f;
    if (!s_motion) {
        s_tile.spin = 0.0f;
    } else if (busy) {
        s_tile.spin = std::fmod(s_tile.spin + spun, kSixth);
    } else if (s_tile.spin > 0.0f) {
        s_tile.spin += spun;
        if (s_tile.spin >= kSixth)
            s_tile.spin = 0.0f;
    }
    const f32 glow = Smooth(s_tile.lit);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec4 accent = ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive);
    // The accent taken down towards black: the medallion's own ground.
    const auto deep = [&](f32 k, f32 alpha = 1.0f) {
        return ImGui::ColorConvertFloat4ToU32(ImVec4(accent.x * k, accent.y * k, accent.z * k, alpha));
    };
    // And taken up towards white: ice.
    const auto ice = [&](f32 k, f32 alpha = 1.0f) {
        return ImGui::ColorConvertFloat4ToU32(ImVec4(accent.x + (1.0f - accent.x) * k, accent.y + (1.0f - accent.y) * k,
                                                     accent.z + (1.0f - accent.z) * k, alpha));
    };

    // A hexagon standing on a point, because the mark is six-fold: its arms
    // run to the corners.
    constexpr f32 kCos30 = 0.8660254f;
    const ImVec2 c(std::floor(p.x + size.x * 0.5f), std::floor(p.y + size.y * 0.5f));
    const f32 margin = std::floor(size.y * 0.08f);
    const f32 R = std::floor(std::min(size.y * 0.5f - margin, (size.x * 0.5f - margin) / kCos30));
    ImVec2 hex[6];
    ImVec2 halo[6];
    ImU32 hexCol[6];
    for (i32 i = 0; i < 6; ++i) {
        const f32 a = static_cast<f32>(i) * (kPi / 3.0f) - kPi * 0.5f;
        const ImVec2 d(std::cos(a), std::sin(a));
        hex[i] = ImVec2(c.x + d.x * R, c.y + d.y * R);
        halo[i] = ImVec2(c.x + d.x * (R + margin), c.y + d.y * (R + margin));
        // Lit from the upper left, so the six faces differ and it reads as cut.
        hexCol[i] = deep(0.19f + 0.10f * (-0.5f * d.x - 0.866f * d.y) + 0.06f * glow);
    }
    if (glow > 0.0f)
        GradientBand(dl, hex, deep(1.0f, 0.45f * glow), halo, deep(1.0f, 0.0f), 6);
    GradientFan(dl, c, deep(0.42f + 0.16f * glow), hex, hexCol, 6);
    DrawGlow(dl, c, R * kCos30, ice(0.25f, 0.30f + 0.28f * glow));

    // The glint: a band of light, cut to the medallion, crossing it once.
    if (s_tile.glint < 1.0f) {
        const ImVec2 n(0.9119f, 0.4104f);
        const f32 at = c.x * n.x + c.y * n.y + R * (s_tile.glint * 2.8f - 1.4f);
        const f32 half = R * 0.20f;
        ImVec2 cut[8];
        ImVec2 band[8];
        const i32 kept = ClipConvex(hex, 6, n, at + half, cut);
        const i32 count = ClipConvex(cut, kept, ImVec2(-n.x, -n.y), -(at - half), band);
        if (count >= 3)
            dl->AddConvexPolyFilled(band, count, IM_COL32(255, 255, 255, static_cast<i32>(46.0f * std::sin(kPi * s_tile.glint))));
    }

    const f32 rim = std::max(1.5f, R * 0.05f);
    dl->AddPolyline(hex, 6, Mix(deep(0.95f, 0.9f), ice(0.75f), glow), ImDrawFlags_Closed, rim);

    const f32 turn = s_tile.spin + Smooth(s_tile.turn) * kSixth;
    const f32 reach = R * 0.76f * (1.0f - 0.06f * Smooth(s_tile.press));
    DrawCrystalFlake(dl, c, reach, turn, ice(0.93f), ice(0.42f + 0.10f * glow));
    return clicked;
}

bool RailTab(const char* id, Icon icon, const char* label, bool selected) {
    const RibbonLayout l = RibbonMetrics();
    return RailCell(id, icon, label, ImVec2(l.railW, l.tabH), selected);
}

// ---- The ribbon ----

bool BeginRibbon() {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const RibbonLayout l = RibbonMetrics();
    const f32 pad = std::floor(ImGui::GetFrameHeight() * 0.25f);
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + l.railW, vp->WorkPos.y));
    ImGui::SetNextWindowSize(ImVec2(vp->WorkSize.x - l.railW, l.topH));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad, pad));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImGui::GetColorU32(ImGuiCol_MenuBarBg));
    constexpr ImGuiWindowFlags kFlags =
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_MenuBar;
    const bool open = ImGui::Begin("##ribbon", nullptr, kFlags);
    // As in BeginRibbonRail: the ribbon's own chrome must not reach the popups a
    // group's button opens.
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(3);

    s_ribbon = RibbonState{};
    s_ribbon.layout = l;
    s_ribbon.groupGap = std::floor(ImGui::GetFrameHeight() * 0.42f);
    s_ribbon.pad = pad;
    s_thisRow.clear();
    s_collapsingFrom.clear();
    if (open) {
        // The first group starts a gap in, as every later one does: its card
        // grows into that gap, and the window's padding alone is not enough.
        ImVec2 origin = ImGui::GetCursorScreenPos();
        origin.x += std::max(0.0f, s_ribbon.groupGap - pad);
        ImGui::SetCursorScreenPos(origin);
        s_ribbon.bodyOrigin = origin;
        s_ribbon.captionY = origin.y + l.contentH;
        s_ribbon.bodyRight = ImGui::GetWindowPos().x + ImGui::GetWindowWidth() - pad;
    }
    return open;
}

void EndRibbon() {
    // Every group ends by placing the cursor where the next one starts, so the
    // last one leaves a SetCursorScreenPos with no item after it — which ImGui
    // reports as an attempt to grow the window by moving the cursor. A zero-size
    // item is the acknowledgement it asks for.
    ImGui::Dummy(ImVec2(0.0f, 0.0f));
    s_lastRow = s_thisRow;
    s_collapsedFrom = s_collapsingFrom;

    const ImVec2 p = ImGui::GetWindowPos();
    const ImVec2 size = ImGui::GetWindowSize();
    ImGui::GetWindowDrawList()->AddLine(ImVec2(p.x, p.y + size.y - 1.0f),
                                        ImVec2(p.x + size.x, p.y + size.y - 1.0f),
                                        ImGui::GetColorU32(ImGuiCol_Border));
    ImGui::End();
}

bool BeginRibbonMenus() {
    return ImGui::BeginMenuBar();
}

void EndRibbonMenus() {
    ImGui::EndMenuBar();
}

void RibbonMenuStatus(const char* text) {
    const f32 avail = ImGui::GetWindowWidth() - ImGui::GetCursorPosX() - ImGui::GetStyle().FramePadding.x * 2.0f;
    if (avail <= 0.0f)
        return; // the menus already fill the row

    // Trimmed from the FRONT: this is a path, and its tail — the file — is the
    // part worth reading. ASCII dots rather than an ellipsis, which the
    // Latin-only fallback atlas draws as a missing-glyph box. The scan steps
    // over UTF-8 continuation bytes so a trim cannot split a character.
    const char* shown = text;
    std::string elided;
    if (ImGui::CalcTextSize(shown).x > avail) {
        const char* end = text + std::strlen(text);
        const char* cut = text;
        while (cut < end) {
            do {
                ++cut;
            } while (cut < end && (static_cast<u8>(*cut) & 0xC0u) == 0x80u);
            elided = std::string("...") + cut;
            if (ImGui::CalcTextSize(elided.c_str()).x <= avail)
                break;
        }
        if (cut >= end)
            return; // not even the dots fit
        shown = elided.c_str();
    }
    ImGui::SetCursorPosX(ImGui::GetWindowWidth() - ImGui::CalcTextSize(shown).x -
                         ImGui::GetStyle().FramePadding.x * 2.0f);
    ImGui::TextDisabled("%s", shown);
}

namespace {

/// A group's card: the ribbon's ground a shade towards the text. Mixed to an
/// opaque colour rather than washed over the ribbon, as the button grounds on
/// it are — the hosts blend in linear light, where a few percent of white over
/// a dark ground comes out several times that.
ImU32 CardColour() {
    return Mix(ImGui::GetColorU32(ImGuiCol_MenuBarBg), ImGui::GetColorU32(ImGuiCol_Text), 0.035f);
}

/// The card a group stands on, from @p left to @p right of what it draws and
/// out into the gap either side: a rounded panel a shade off the ribbon, which
/// is what parts one group from the next. Its edge takes the accent while the
/// pointer is over it. Returns how far it is lit, for the caption.
f32 GroupCard(ImGuiID id, f32 left, f32 right) {
    const f32 grow = std::floor(s_ribbon.groupGap * 0.5f);
    const f32 lift = std::max(0.0f, s_ribbon.pad - 2.0f);
    const ImVec2 lo(std::floor(left) - grow, s_ribbon.bodyOrigin.y - lift);
    const ImVec2 hi(std::floor(right) + grow, s_ribbon.captionY + s_ribbon.layout.captionH + lift - 1.0f);
    const f32 lit = Ease(id, ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(lo, hi, false), kEase * 1.5f);
    const f32 round = ImGui::GetStyle().FrameRounding * 1.5f;
    const ImU32 edge = Mix(ImGui::GetColorU32(ImGuiCol_MenuBarBg), ImGui::GetColorU32(ImGuiCol_Text), 0.10f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(lo, hi, CardColour(), round);
    dl->AddRect(lo, hi, Mix(edge, ImGui::GetColorU32(ImGuiCol_ButtonActive), lit * 0.65f), round);
    return lit;
}

/// The caption under a group, brighter by @p lit. It goes on the draw list: it
/// may not move the layout cursor, which has to land at the next group's
/// origin, which is what the last line does.
void GroupTail(const char* caption, f32 left, f32 right, f32 lit) {
    if (caption) {
        const f32 captionW = ImGui::CalcTextSize(caption).x;
        ImGui::GetWindowDrawList()->AddText(
            ImVec2(std::floor((left + right - captionW) * 0.5f), s_ribbon.captionY),
            Mix(ImGui::GetColorU32(ImGuiCol_TextDisabled), ImGui::GetColorU32(ImGuiCol_Text), lit * 0.75f), caption);
    }
    ImGui::SetCursorScreenPos(ImVec2(std::floor(right) + 2.0f * s_ribbon.groupGap, s_ribbon.bodyOrigin.y));
}

/// The width RibbonButton gives @p label: known without drawing it.
f32 LargeButtonWidth(const char* label) {
    return std::max(s_ribbon.layout.contentH,
                    ImGui::CalcTextSize(label).x + ImGui::GetStyle().FramePadding.x * 4.0f);
}

/// The group as a drop-down: one large button wearing the group's icon and
/// caption, and the body inside the popup it opens. The caption band under it
/// carries a chevron instead of the caption, which the button already says.
/// @p alsoHolds is a second caption HoldGroupOpen opens it by: the group that
/// shares this drop-down (RibbonGroupPair).
void CollapsedGroup(const char* caption, Icon icon, const std::function<void()>& body,
                    const char* alsoHolds = nullptr) {
    const f32 left = ImGui::GetCursorScreenPos().x;
    const f32 lit = GroupCard(ImGui::GetID("##card"), left, left + LargeButtonWidth(caption));
    s_ribbon.onCard = true;
    const bool clicked = RibbonButton("##drop", icon, caption);
    s_ribbon.onCard = false;
    const PopupAnchor anchor = ItemPopupAnchor();
    const f32 right = anchor.max.x;
    // The `--ui-shot` harness has no pointer, and a group that collapsed is a
    // group no shot can show. Re-requested every frame, because a window
    // appearing takes focus and closes popups.
    const bool held = s_heldGroup != nullptr && (std::strcmp(s_heldGroup, caption) == 0 ||
                                                 (alsoHolds && std::strcmp(s_heldGroup, alsoHolds) == 0));
    if (clicked || held)
        ImGui::OpenPopup("##groupdrop");

    SetNextPopupUnder(anchor);
    if (ImGui::BeginPopup("##groupdrop")) {
        // The body lays itself out against the body origin — the rows centre on
        // it, the large buttons hang from it — so for the length of the popup
        // that origin is the popup.
        const ImVec2 saved = s_ribbon.bodyOrigin;
        s_ribbon.bodyOrigin = ImGui::GetCursorScreenPos();
        body();
        s_ribbon.bodyOrigin = saved;
        ImGui::EndPopup();
    }

    const f32 cx = (left + right) * 0.5f;
    const f32 cy = s_ribbon.captionY + s_ribbon.layout.captionH * 0.35f;
    const f32 w = std::max(3.0f, s_ribbon.layout.captionH * 0.22f);
    ImGui::GetWindowDrawList()->AddTriangleFilled(ImVec2(cx - w, cy - w * 0.6f), ImVec2(cx + w, cy - w * 0.6f),
                                                  ImVec2(cx, cy + w * 0.7f),
                                                  ImGui::GetColorU32(ImGuiCol_TextDisabled));
    GroupTail(nullptr, left, right, lit);
}

/// A group inline on its card, or its drop-down when it would run past the
/// edge or leave less than @p after for what follows it. Inside the caller's
/// PushID.
void InlineOrCollapsed(const char* caption, Icon icon, const std::function<void()>& body, ImGuiID id,
                       f32 after) {
    const f32 left = ImGui::GetCursorScreenPos().x;
    const f32 measured = MeasuredWidth(id);
    // An unmeasured group draws inline and is measured by doing so; a measured
    // one that would run past the edge — or leave no room for the groups after
    // it even collapsed — collapses, and so does everything after it.
    if (s_ribbon.collapsing || (measured > 0.0f && left + measured + after > s_ribbon.bodyRight)) {
        if (!s_ribbon.collapsing)
            s_collapsingFrom = caption;
        s_ribbon.collapsing = true;
        CollapsedGroup(caption, icon, body);
        return;
    }

    // The card is drawn after the group, which is the only way to know how wide
    // to make it, and under it: its own layer, merged beneath the body's.
    ImDrawList* dl = ImGui::GetWindowDrawList();
    s_cardLayers.Split(dl, 2);
    s_cardLayers.SetCurrentChannel(dl, 1);
    s_ribbon.onCard = true;
    ImGui::BeginGroup();
    body();
    ImGui::EndGroup();
    s_ribbon.onCard = false;
    const f32 bodyLeft = ImGui::GetItemRectMin().x;
    const f32 right = ImGui::GetItemRectMax().x;
    s_cardLayers.SetCurrentChannel(dl, 0);
    const f32 lit = GroupCard(id, bodyLeft, right);
    s_cardLayers.Merge(dl);
    RecordWidth(id, right - left);
    GroupTail(caption, bodyLeft, right, lit);
}

} // namespace

void HoldGroupOpen(const char* caption) {
    // Outside `s_ribbon`, which `BeginRibbon` resets every frame: this one is
    // asked for once by a shot hook and has to outlive the reset.
    s_heldGroup = caption;
}

const char* RibbonCollapsedFrom() {
    return s_collapsedFrom.c_str();
}

void RibbonFoldedGroup(const char* caption, Icon icon, const std::function<void()>& body) {
    ImGui::PushID(caption);
    const f32 dropW = LargeButtonWidth(caption);
    // Counted in the row, so the groups before it leave it its room.
    s_thisRow.push_back(GroupSlot{ImGui::GetID("##group"), dropW + 2.0f * s_ribbon.groupGap});
    CollapsedGroup(caption, icon, body);
    ImGui::PopID();
}

void RibbonGroup(const char* caption, Icon icon, const std::function<void()>& body) {
    ImGui::PushID(caption);
    const ImGuiID id = ImGui::GetID("##group");
    // The drop-down this group becomes is RibbonButton at its caption.
    const f32 dropW = LargeButtonWidth(caption);
    s_thisRow.push_back(GroupSlot{id, dropW + 2.0f * s_ribbon.groupGap});
    InlineOrCollapsed(caption, icon, body, id, CollapsedAfter(id));
    ImGui::PopID();
}

void RibbonGroupPair(const char* caption, Icon icon, const std::function<void()>& body,
                     const char* lastCaption, Icon lastIcon, const std::function<void()>& lastBody) {
    const f32 gap = 2.0f * s_ribbon.groupGap;
    const f32 lastSlot = LargeButtonWidth(lastCaption) + gap;
    // The id RibbonGroup gives the last one, so it is measured once however it
    // is drawn.
    ImGui::PushID(lastCaption);
    const ImGuiID lastId = ImGui::GetID("##group");
    ImGui::PopID();
    // One slot for the two, whichever way they draw: what the groups before
    // them reserve must not follow the choice below, or a row that folded for
    // two drop-downs would keep them and stay folded.
    s_thisRow.push_back(GroupSlot{lastId, lastSlot});

    if (ImGui::GetCursorScreenPos().x + LargeButtonWidth(caption) + lastSlot <= s_ribbon.bodyRight) {
        ImGui::PushID(caption);
        InlineOrCollapsed(caption, icon, body, ImGui::GetID("##group"), lastSlot);
        ImGui::PopID();
        ImGui::PushID(lastCaption);
        InlineOrCollapsed(lastCaption, lastIcon, lastBody, lastId, 0.0f);
        ImGui::PopID();
        return;
    }

    if (!s_ribbon.collapsing)
        s_collapsingFrom = caption;
    s_ribbon.collapsing = true;
    ImGui::PushID(lastCaption);
    CollapsedGroup(
        lastCaption, lastIcon,
        [&] {
            // Side by side as on the row, each over its caption, a rule between.
            const f32 top = s_ribbon.bodyOrigin.y;
            const f32 captionY = top + s_ribbon.layout.contentH;
            ImGui::BeginGroup();
            body();
            ImGui::EndGroup();
            const f32 lo = ImGui::GetItemRectMin().x;
            const f32 mid = ImGui::GetItemRectMax().x;
            ImGui::SameLine(0.0f, gap);
            ImGui::BeginGroup();
            lastBody();
            ImGui::EndGroup();
            const f32 lastLo = ImGui::GetItemRectMin().x;
            const f32 hi = ImGui::GetItemRectMax().x;

            ImDrawList* dl = ImGui::GetWindowDrawList();
            const ImU32 ink = ImGui::GetColorU32(ImGuiCol_TextDisabled);
            const auto under = [&](const char* text, f32 from, f32 to) {
                dl->AddText(ImVec2(std::floor((from + to - ImGui::CalcTextSize(text).x) * 0.5f), captionY), ink,
                            text);
            };
            under(caption, lo, mid);
            under(lastCaption, lastLo, hi);
            // Mixed opaque, as a card's edge is: the border colour is lost on a popup.
            const f32 rule = std::floor((mid + lastLo) * 0.5f);
            dl->AddLine(ImVec2(rule, top), ImVec2(rule, captionY + s_ribbon.layout.captionH),
                        Mix(ImGui::GetColorU32(ImGuiCol_PopupBg), ImGui::GetColorU32(ImGuiCol_Text), 0.22f));
            // The captions are on the draw list; this is their band.
            ImGui::SetCursorScreenPos(ImVec2(lo, captionY));
            ImGui::Dummy(ImVec2(hi - lo, s_ribbon.layout.captionH));
        },
        caption);
    ImGui::PopID();
}

namespace {

/// ImGui's button for its behaviour alone. The ribbon paints what it stands on
/// (ButtonGround), which ImGui's three flat colours cannot fade between.
bool BareButton(const char* id, ImVec2 size) {
    ImGui::PushStyleColor(ImGuiCol_Button, 0u);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, 0u);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, 0u);
    const bool clicked = ImGui::Button(id, size);
    ImGui::PopStyleColor(3);
    return clicked;
}

/// The ground under the button just submitted, and how far the pointer has lit
/// it, 0-1. At rest it is the surface the button is on, so a row of them reads
/// as one surface; lit, it takes a part of the accent and an edge of more,
/// faded in, where ImGui's own hover is a slab of the accent at full strength.
/// @p active is a button held on, which keeps the accent whole.
f32 ButtonGround(bool active) {
    const ImVec2 lo = ImGui::GetItemRectMin();
    const ImVec2 hi = ImGui::GetItemRectMax();
    const bool held = ImGui::IsItemActive();
    const f32 lit = Ease(ImGui::GetItemID(), ImGui::IsItemHovered() || held);
    const f32 round = ImGui::GetStyle().FrameRounding;
    const ImU32 rest = active             ? ImGui::GetColorU32(ImGuiCol_ButtonActive)
                       : s_ribbon.onCard ? CardColour()
                                         : ImGui::GetColorU32(ImGuiCol_MenuBarBg);
    // Over the accent itself the accent would not show.
    const ImU32 wash = active ? IM_COL32_WHITE : ImGui::GetColorU32(ImGuiCol_ButtonHovered);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (lit > 0.0f || active || !s_ribbon.onCard)
        dl->AddRectFilled(lo, hi, Mix(rest, wash, lit * (active ? 0.14f : held ? 0.36f : 0.22f)), round);
    if (lit > 0.0f)
        dl->AddRect(lo, hi, Mix(rest, wash, lit * (active ? 0.40f : 0.58f)), round);
    return lit;
}

/// A glyph's colour on such a button: the text colour, towards ice as it lights.
/// BeginDisabled dims items through style.Alpha, which the draw list does not
/// honour, so a disabled glyph's colour carries that instead.
ImU32 GlyphColour(bool enabled, bool active, f32 lit) {
    if (!enabled)
        return ImGui::GetColorU32(ImGuiCol_TextDisabled);
    const ImU32 text = ImGui::GetColorU32(ImGuiCol_Text);
    return active ? text : Mix(text, AccentInk(0.62f), lit);
}

} // namespace

bool RibbonButton(const char* id, Icon icon, const char* label, bool enabled, bool active) {
    const ImGuiStyle& style = ImGui::GetStyle();
    const f32 h = s_ribbon.layout.contentH;
    const f32 textW = ImGui::CalcTextSize(label).x;
    const f32 w = std::max(h, textW + style.FramePadding.x * 4.0f);
    // Hung from the top of the body whatever the item before it did to the
    // cursor, so a group can mix large buttons with a centred stack of rows.
    const ImVec2 p(ImGui::GetCursorScreenPos().x, s_ribbon.bodyOrigin.y);
    ImGui::SetCursorScreenPos(p);

    ImGui::BeginDisabled(!enabled);
    const bool clicked = BareButton(id, ImVec2(w, h));
    ImGui::EndDisabled();
    const f32 lit = ButtonGround(active);

    const ImU32 fg = ImGui::GetColorU32(enabled ? ImGuiCol_Text : ImGuiCol_TextDisabled);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const f32 textH = ImGui::GetTextLineHeight();
    // Capped rather than proportional: a group three rows tall would otherwise
    // give the glyph half the button, which reads as an illustration.
    const f32 iconS = std::floor(std::min((h - textH) * 0.70f, ImGui::GetFrameHeight() * 1.38f));
    // Icon and label are one block, centred in the button. Pinning the label to
    // the bottom edge leaves the glyph adrift in whatever space is left over, and
    // presses the label into the group caption underneath.
    const f32 gap = std::floor(style.ItemInnerSpacing.y * 0.5f);
    const f32 top = p.y + std::floor((h - iconS - gap - textH) * 0.5f);
    // The glyph rises a pixel off its label as the button lights.
    const f32 rise = lit * std::floor(std::max(1.0f, ImGui::GetFrameHeight() * 0.05f));
    DrawIcon(dl, icon, ImVec2(std::floor(p.x + w * 0.5f), top + iconS * 0.5f - rise), iconS,
             GlyphColour(enabled, active, lit));
    dl->AddText(ImVec2(std::floor(p.x + (w - textW) * 0.5f), top + iconS + gap), fg, label);
    ImGui::SameLine();
    return clicked;
}

namespace {

/// The glyph's box inside a one-row button, and the gap after it.
f32 SmallIconSize() {
    return std::floor(ImGui::GetFrameHeight() * 0.62f);
}

} // namespace

f32 RibbonSmallButtonWidth(const char* const* labels, i32 count) {
    f32 text = 0.0f;
    for (i32 i = 0; i < count; ++i)
        text = std::max(text, ImGui::CalcTextSize(labels[i]).x);
    const ImGuiStyle& style = ImGui::GetStyle();
    return std::floor(SmallIconSize() + style.ItemInnerSpacing.x + text +
                      style.FramePadding.x * 3.0f);
}

bool RibbonSmallButton(const char* id, Icon icon, const char* label, bool enabled, bool active,
                       f32 width) {
    const ImGuiStyle& style = ImGui::GetStyle();
    const f32 h = ImGui::GetFrameHeight();
    const f32 iconS = SmallIconSize();
    const f32 w = width > 0.0f ? width : RibbonSmallButtonWidth(&label, 1);
    const ImVec2 p = ImGui::GetCursorScreenPos();

    ImGui::BeginDisabled(!enabled);
    const bool clicked = BareButton(id, ImVec2(w, h));
    ImGui::EndDisabled();
    const f32 lit = ButtonGround(active);

    const ImU32 fg = ImGui::GetColorU32(enabled ? ImGuiCol_Text : ImGuiCol_TextDisabled);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const f32 x = p.x + style.FramePadding.x;
    DrawIcon(dl, icon, ImVec2(x + iconS * 0.5f, p.y + h * 0.5f), iconS, GlyphColour(enabled, active, lit));
    dl->AddText(ImVec2(std::floor(x + iconS + style.ItemInnerSpacing.x),
                       std::floor(p.y + (h - ImGui::GetTextLineHeight()) * 0.5f)),
                fg, label);
    return clicked;
}

namespace {

/// The ▾ that says a control has a menu, centred on @p c.
void DrawCaret(ImDrawList* dl, ImVec2 c, f32 half, ImU32 col) {
    dl->AddTriangleFilled(ImVec2(c.x - half, c.y - half * 0.5f), ImVec2(c.x + half, c.y - half * 0.5f),
                          ImVec2(c.x, c.y + half * 0.6f), col);
}

} // namespace

f32 RibbonIconGap() {
    return std::max(2.0f, std::floor(ImGui::GetStyle().ItemSpacing.x * 0.35f));
}

namespace {
/// The last glyph button's rectangle, taken before its tooltip replaced the
/// last item (RibbonIconAnchor).
PopupAnchor s_iconAnchor{};
} // namespace

PopupAnchor RibbonIconAnchor() {
    return s_iconAnchor;
}

void TooltipText(const char* text) {
    // Light blue: apart from the prose, and from the disabled grey a refusal wears.
    constexpr ImU32 kKeysColour = IM_COL32(125, 195, 255, 255);
    for (const char* line = text; line;) {
        const char* end = std::strchr(line, '\n');
        const bool keys = *line == kTooltipKeysMark;
        if (keys)
            ImGui::PushStyleColor(ImGuiCol_Text, ui::ChromeInk(kKeysColour));
        ImGui::TextUnformatted(line + (keys ? 1 : 0), end);
        if (keys)
            ImGui::PopStyleColor();
        line = end ? end + 1 : nullptr;
    }
}

void Tooltip(const char* text) {
    // Overriding, as SetTooltip does: a later tooltip this frame replaces this one.
    if (!ImGui::BeginTooltipEx(ImGuiTooltipFlags_OverridePrevious, ImGuiWindowFlags_None))
        return;
    TooltipText(text);
    ImGui::EndTooltip();
}

RibbonPress RibbonIconButton(const char* id, Icon icon, const char* tip, bool enabled, bool active,
                             bool menu) {
    const f32 h = ImGui::GetFrameHeight();
    // The ▾ zone is half a square wide: enough to aim at, and a menu button
    // still reads as one button rather than two.
    const f32 caretW = menu ? std::floor(h * 0.5f) : 0.0f;
    const ImVec2 p = ImGui::GetCursorScreenPos();

    ImGui::BeginDisabled(!enabled);
    const bool clicked = BareButton(id, ImVec2(h + caretW, h));
    const bool rightClicked = enabled && menu && ImGui::IsItemClicked(ImGuiMouseButton_Right);
    ImGui::EndDisabled();
    s_iconAnchor = ItemPopupAnchor();
    // Before the tooltip, which becomes the last item.
    const ImU32 fg = GlyphColour(enabled, active, ButtonGround(active));
    if (tip && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        Tooltip(tip);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    // Nearly the whole square: there is no label to leave room for, and the
    // glyph grid keeps the ink inside the middle three fifths of it anyway.
    DrawIcon(dl, icon, ImVec2(std::floor(p.x + h * 0.5f), std::floor(p.y + h * 0.5f)), std::floor(h * 0.95f), fg);
    if (menu)
        DrawCaret(dl, ImVec2(std::floor(p.x + h + caretW * 0.4f), std::floor(p.y + h * 0.55f)),
                  std::max(2.0f, caretW * 0.28f), fg);

    if (rightClicked)
        return RibbonPress::Menu;
    if (!clicked)
        return RibbonPress::None;
    // Which part the press went down on: a click is decided at the release, but
    // the press is where the user aimed.
    return menu && ImGui::GetIO().MouseClickedPos[ImGuiMouseButton_Left].x >= p.x + h ? RibbonPress::Menu
                                                                                       : RibbonPress::Main;
}

RibbonPress RibbonSplitButton(const char* id, Icon icon, const char* label, bool enabled) {
    const ImGuiStyle& style = ImGui::GetStyle();
    const f32 h = s_ribbon.layout.contentH;
    const f32 textW = ImGui::CalcTextSize(label).x;
    const f32 textH = ImGui::GetTextLineHeight();
    const f32 caretW = std::floor(textH * 0.75f);
    const f32 w = std::max(h, textW + caretW + style.FramePadding.x * 4.0f);
    // Hung from the body's top edge, as RibbonButton is.
    const ImVec2 p(ImGui::GetCursorScreenPos().x, s_ribbon.bodyOrigin.y);
    ImGui::SetCursorScreenPos(p);

    ImGui::BeginDisabled(!enabled);
    const bool clicked = BareButton(id, ImVec2(w, h));
    const bool hovered = ImGui::IsItemHovered();
    ImGui::EndDisabled();
    const f32 lit = ButtonGround(false);

    // RibbonButton's block, with the label and its ▾ centred together.
    const ImU32 fg = ImGui::GetColorU32(enabled ? ImGuiCol_Text : ImGuiCol_TextDisabled);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const f32 iconS = std::floor(std::min((h - textH) * 0.70f, ImGui::GetFrameHeight() * 1.38f));
    const f32 gap = std::floor(style.ItemInnerSpacing.y * 0.5f);
    const f32 top = p.y + std::floor((h - iconS - gap - textH) * 0.5f);
    const f32 rise = lit * std::floor(std::max(1.0f, ImGui::GetFrameHeight() * 0.05f));
    DrawIcon(dl, icon, ImVec2(std::floor(p.x + w * 0.5f), top + iconS * 0.5f - rise), iconS,
             GlyphColour(enabled, false, lit));
    const f32 labelX = std::floor(p.x + (w - textW - caretW) * 0.5f);
    dl->AddText(ImVec2(labelX, top + iconS + gap), fg, label);
    DrawCaret(dl, ImVec2(labelX + textW + caretW * 0.6f, top + iconS + gap + textH * 0.5f),
              std::max(2.0f, caretW * 0.3f), fg);
    // Where the two parts meet, drawn while hovered so the split is found by
    // pointing at it and is not a rule across every button at rest.
    const f32 split = top + iconS + gap * 0.5f;
    if (hovered && enabled)
        dl->AddLine(ImVec2(p.x + style.FramePadding.x, split), ImVec2(p.x + w - style.FramePadding.x, split),
                    ImGui::GetColorU32(ImGuiCol_Separator));
    ImGui::SameLine();
    if (!clicked)
        return RibbonPress::None;
    return ImGui::GetIO().MouseClickedPos[ImGuiMouseButton_Left].y >= split ? RibbonPress::Menu
                                                                            : RibbonPress::Main;
}

void BeginRibbonRows(i32 rows, f32 labelWidth) {
    const f32 fh = ImGui::GetFrameHeight();
    const f32 n = static_cast<f32>(std::max(1, rows));
    const f32 used = n * fh + (n - 1.0f) * ImGui::GetStyle().ItemSpacing.y;
    // Centred against the large buttons beside them rather than hung from the
    // top, which is what makes a mixed group read as one row of controls.
    ImGui::SetCursorScreenPos(
        ImVec2(ImGui::GetCursorScreenPos().x,
               s_ribbon.bodyOrigin.y + std::max(0.0f, std::floor((s_ribbon.layout.contentH - used) * 0.5f))));
    s_ribbon.rowLabelW = labelWidth;
    ImGui::BeginGroup();
}

void RibbonRow(const char* label) {
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label);
    ImGui::SameLine(s_ribbon.rowLabelW);
}

void EndRibbonRows() {
    ImGui::EndGroup();
    ImGui::SameLine();
}

} // namespace whiteout::flakes::ui

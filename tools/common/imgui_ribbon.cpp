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

ImU32 Fade(ImU32 col, f32 alpha) {
    const u32 a = static_cast<u32>(static_cast<f32>((col >> IM_COL32_A_SHIFT) & 0xFFu) *
                                   std::clamp(alpha, 0.0f, 1.0f));
    return (col & ~(0xFFu << IM_COL32_A_SHIFT)) | (a << IM_COL32_A_SHIFT);
}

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

/// A button's face at rest or on, taken towards the accent by @p lit. Over the
/// accent itself the accent would not show, so there it is white.
ImU32 FaceColour(ImU32 rest, bool on, bool held, f32 lit) {
    return on ? Mix(ImGui::ColorConvertFloat4ToU32(ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive)), IM_COL32_WHITE,
                    lit * 0.14f)
              : Mix(rest, ImGui::GetColorU32(ImGuiCol_ButtonHovered), lit * (held ? 0.36f : 0.22f));
}
ImU32 FaceEdge(ImU32 rest, bool on, f32 lit) {
    return on ? Mix(ImGui::GetColorU32(ImGuiCol_ButtonActive), IM_COL32_WHITE, lit * 0.40f)
              : Mix(rest, ImGui::GetColorU32(ImGuiCol_ButtonHovered), lit * 0.58f);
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
        // What any button takes under the pointer (ButtonFace), on the rail's
        // ground, and gone by the time the tab is the selected one.
        const ImU32 ground = ImGui::GetColorU32(ImGuiCol_MenuBarBg);
        const f32 show = lit * (1.0f - on);
        const ImVec2 pillLo(p.x + inset, p.y + inset);
        const ImVec2 pillHi(hi.x - inset, hi.y - inset);
        const f32 round = std::floor(size.x * 0.10f);
        dl->AddRectFilled(pillLo, pillHi, Fade(FaceColour(ground, false, held, 1.0f), show), round);
        dl->AddRect(pillLo, pillHi, Fade(FaceEdge(ground, false, 1.0f), show), round);
    }
    const ImU32 fg =
        Mix(ImGui::GetColorU32(ImGuiCol_TextDisabled), ImGui::GetColorU32(ImGuiCol_Text), std::max(lit, on));
    // Selected, the icon is in the accent and the label in plain text: two
    // levels, so the tab still says which mode it is with the rail glanced at
    // rather than read. No mark: a tab is a place, not a command.
    const IconPaint paint = IconPaint::InkOn(
        Mix(ImGui::GetColorU32(ImGuiCol_MenuBarBg), ImGui::GetColorU32(ImGuiCol_WindowBg), on),
        Mix(fg, ImGui::GetColorU32(ImGuiCol_ButtonActive), on));

    // Icon and label are one block, centred in the cell. Hung off the bottom edge
    // instead, the glyph drifts with whatever height the cell happens to have.
    const f32 textH = ImGui::GetTextLineHeight();
    const f32 iconS = IconLarge();
    const f32 gap = std::floor(textH * 0.35f);
    const f32 top = p.y + std::floor((size.y - iconS - gap - textH) * 0.5f);
    DrawIcon(dl, icon, ImVec2((p.x + hi.x) * 0.5f, top + iconS * 0.5f), iconS, paint);
    const f32 textW = ImGui::CalcTextSize(label).x;
    dl->AddText(ImVec2(std::floor((p.x + hi.x - textW) * 0.5f), top + iconS + gap), fg, label);
    return clicked;
}

} // namespace

f32 ButtonFace(ImU32 rest, bool on, bool bare) {
    const ImVec2 lo = ImGui::GetItemRectMin();
    const ImVec2 hi = ImGui::GetItemRectMax();
    const bool held = ImGui::IsItemActive();
    const f32 lit = Ease(ImGui::GetItemID(), ImGui::IsItemHovered() || held);
    const f32 round = ImGui::GetStyle().FrameRounding;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (lit > 0.0f || on || !bare)
        dl->AddRectFilled(lo, hi, FaceColour(rest, on, held, lit), round);
    if (lit > 0.0f)
        dl->AddRect(lo, hi, FaceEdge(rest, on, lit), round);
    return lit;
}

bool SoftButton(const char* label, ImVec2 size, bool on) {
    // ImGui draws the face under its own label, so the face has to be known
    // before the button is: it is lit by what the last frame saw.
    const ImGuiID id = ImGui::GetID(label);
    const f32 was = Smooth(ImGui::GetStateStorage()->GetFloat(ImHashStr("##ease", 0, id), 0.0f));
    const ImU32 rest = ImGui::ColorConvertFloat4ToU32(ImGui::GetStyleColorVec4(ImGuiCol_Button));
    const ImU32 face = FaceColour(rest, on, ImGui::GetActiveID() == id, was);
    ImGui::PushStyleColor(ImGuiCol_Button, face);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, face);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, face);
    const bool clicked = ImGui::Button(label, size);
    ImGui::PopStyleColor(3);
    const f32 lit = Ease(id, ImGui::IsItemHovered() || ImGui::IsItemActive());
    if (lit > 0.0f)
        ImGui::GetWindowDrawList()->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), FaceEdge(rest, on, lit),
                                            ImGui::GetStyle().FrameRounding);
    return clicked;
}

IconPaint SoftButtonPaint(bool on) {
    const ImU32 ground = ImGui::GetColorU32(on ? ImGuiCol_ButtonActive : ImGuiCol_Button);
    if (ImGui::GetItemFlags() & ImGuiItemFlags_Disabled)
        return IconPaint::InkOn(ground,
                                ImGui::ColorConvertFloat4ToU32(ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled)));
    const ImU32 ink = ImGui::GetColorU32(ImGuiCol_Text);
    return on ? IconPaint::InkOn(ground, ink) : IconPaint::On(ground, ink);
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
    const bool clicked = RibbonButton("##drop", icon, caption, true, false, false);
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

/// What a button of the ribbon's stands on at rest: the surface it is on, so a
/// row of them reads as one surface.
ImU32 RestGround() {
    return s_ribbon.onCard ? CardColour() : ImGui::GetColorU32(ImGuiCol_MenuBarBg);
}

/// The face of the button just submitted. On a card nothing is drawn at rest.
f32 ButtonGround(bool active) {
    return ButtonFace(RestGround(), active, s_ribbon.onCard);
}

/// What a glyph on such a button is drawn in: the text colour, towards ice as
/// it lights, and a mark if it is neither lit nor disabled. BeginDisabled dims
/// items through style.Alpha, which the draw list does not honour, so a
/// disabled glyph's colour carries that instead.
IconPaint GlyphPaint(bool enabled, bool active, f32 lit, bool marks = true) {
    const ImU32 ground = active ? ImGui::GetColorU32(ImGuiCol_ButtonActive) : RestGround();
    if (!enabled)
        return IconPaint::InkOn(ground, ImGui::GetColorU32(ImGuiCol_TextDisabled));
    const ImU32 text = ImGui::GetColorU32(ImGuiCol_Text);
    if (active)
        return IconPaint::InkOn(ground, text);
    const ImU32 ink = Mix(text, AccentInk(0.62f), lit);
    return marks ? IconPaint::On(ground, ink) : IconPaint::InkOn(ground, ink);
}

/// Between a large button's icon and the label under it.
f32 LargeIconGap() {
    return std::floor(ImGui::GetFrameHeight() * 0.24f);
}

} // namespace

bool RibbonButton(const char* id, Icon icon, const char* label, bool enabled, bool active, bool marks) {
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
    const f32 iconS = IconLarge();
    // Icon and label are one block, centred in the button. Pinning the label to
    // the bottom edge leaves the glyph adrift in whatever space is left over, and
    // presses the label into the group caption underneath.
    const f32 gap = LargeIconGap();
    const f32 top = p.y + std::floor((h - iconS - gap - textH) * 0.5f);
    // The glyph rises a pixel off its label as the button lights.
    const f32 rise = lit * std::floor(std::max(1.0f, ImGui::GetFrameHeight() * 0.05f));
    DrawIcon(dl, icon, ImVec2(std::floor(p.x + w * 0.5f), top + iconS * 0.5f - rise), iconS,
             GlyphPaint(enabled, active, lit, marks));
    dl->AddText(ImVec2(std::floor(p.x + (w - textW) * 0.5f), top + iconS + gap), fg, label);
    ImGui::SameLine();
    return clicked;
}

namespace {

/// From a one-row button's left edge to its label. The icon has the square an
/// icon button is, so it stands in line with the ones above and below it.
f32 SmallLabelX() {
    return ImGui::GetFrameHeight() + std::floor(ImGui::GetStyle().FramePadding.x * 0.5f);
}

} // namespace

f32 RibbonSmallButtonWidth(const char* const* labels, i32 count) {
    f32 text = 0.0f;
    for (i32 i = 0; i < count; ++i)
        text = std::max(text, ImGui::CalcTextSize(labels[i]).x);
    return std::floor(SmallLabelX() + text + ImGui::GetStyle().FramePadding.x);
}

bool RibbonSmallButton(const char* id, Icon icon, const char* label, bool enabled, bool active,
                       f32 width) {
    const f32 h = ImGui::GetFrameHeight();
    const f32 w = width > 0.0f ? width : RibbonSmallButtonWidth(&label, 1);
    const ImVec2 p = ImGui::GetCursorScreenPos();

    ImGui::BeginDisabled(!enabled);
    const bool clicked = BareButton(id, ImVec2(w, h));
    ImGui::EndDisabled();
    const f32 lit = ButtonGround(active);

    const ImU32 fg = ImGui::GetColorU32(enabled ? ImGuiCol_Text : ImGuiCol_TextDisabled);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    DrawIcon(dl, icon, ImVec2(p.x + h * 0.5f, p.y + h * 0.5f), IconSmall(), GlyphPaint(enabled, active, lit));
    dl->AddText(ImVec2(std::floor(p.x + SmallLabelX()),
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
    for (const char* line = text; line;) {
        const char* end = std::strchr(line, '\n');
        const bool keys = *line == kTooltipKeysMark;
        if (keys)
            ImGui::PushStyleColor(ImGuiCol_Text, ui::ChromeInk(kTooltipKeysColour));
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
    const IconPaint paint = GlyphPaint(enabled, active, ButtonGround(active));
    if (tip && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        Tooltip(tip);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    DrawIcon(dl, icon, ImVec2(p.x + h * 0.5f, p.y + h * 0.5f), IconSmall(), paint);
    if (menu)
        DrawCaret(dl, ImVec2(std::floor(p.x + h + caretW * 0.4f), std::floor(p.y + h * 0.55f)),
                  std::max(2.0f, caretW * 0.28f), paint.ink);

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
    const f32 iconS = IconLarge();
    const f32 gap = LargeIconGap();
    const f32 top = p.y + std::floor((h - iconS - gap - textH) * 0.5f);
    const f32 rise = lit * std::floor(std::max(1.0f, ImGui::GetFrameHeight() * 0.05f));
    DrawIcon(dl, icon, ImVec2(std::floor(p.x + w * 0.5f), top + iconS * 0.5f - rise), iconS,
             GlyphPaint(enabled, false, lit));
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

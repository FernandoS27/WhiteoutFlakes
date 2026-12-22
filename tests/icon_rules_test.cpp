// ============================================================================
// The icons drawn with the pen (tools/common/icons/pen.h), held to the rules
// they are drawn by (ICON_ART_DIRECTION.md): three tones and no others, a mark
// exactly where the icon has a role, the same size as its neighbours, the mark
// the heaviest part and clear of the ink round it, and no two alike once the
// colour is gone.
//
// Each is drawn into a draw list of its own and filled in by a small
// rasteriser that samples as a graphics card does: no window, no GPU.
// ============================================================================

#include "icon_paint.h"
#include "icons/drawings.h"
#include "icons/pen.h"
#include "imgui_ribbon.h"

#include <catch2/catch_test_macros.hpp>

#include <imgui.h>
#include <imgui_internal.h> // ImDrawListSharedData: a list with no context

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
using namespace whiteout::flakes::ui;

namespace {

/// A tone a channel, so what is under a pixel can be told apart.
constexpr ImU32 kInk = IM_COL32(255, 0, 0, 255);
constexpr ImU32 kQuiet = IM_COL32(0, 255, 0, 255);
constexpr ImU32 kMark = IM_COL32(0, 0, 255, 255);

/// How much of each pixel each tone covers, 0-1, in a border of kRoom.
constexpr i32 kRoom = 4;
struct Picture {
    i32 side = 0;
    std::vector<f32> tones;

    explicit Picture(i32 size) : side(size + 2 * kRoom), tones(static_cast<usize>(side * side * 3)) {}
    f32& At(i32 x, i32 y, i32 tone) {
        return tones[static_cast<usize>((y * side + x) * 3 + tone)];
    }
    f32 At(i32 x, i32 y, i32 tone) const {
        return tones[static_cast<usize>((y * side + x) * 3 + tone)];
    }
    f32 Covered(i32 x, i32 y) const {
        return At(x, y, 0) + At(x, y, 1) + At(x, y, 2);
    }
};

/// The list's triangles onto @p out: a pixel is a triangle's when its middle is,
/// its corners on a grid of 1/256 of a pixel, an edge the left or upper one's.
void Fill(const ImDrawList& list, Picture& out) {
    struct Corner {
        i64 x, y;
        ImU32 col;
    };
    const auto corner = [&list](i32 i) {
        const ImDrawVert& v = list.VtxBuffer[list.IdxBuffer[i]];
        return Corner{std::llround(v.pos.x * 256.0f), std::llround(v.pos.y * 256.0f), v.col};
    };
    for (i32 i = 0; i + 2 < list.IdxBuffer.Size; i += 3) {
        Corner a = corner(i), b = corner(i + 1), c = corner(i + 2);
        const auto edge = [](const Corner& p, const Corner& q, i64 x, i64 y) {
            return (q.x - p.x) * (y - p.y) - (q.y - p.y) * (x - p.x);
        };
        const i64 area = edge(a, b, c.x, c.y);
        if (area == 0)
            continue;
        if (area < 0)
            std::swap(b, c);
        const auto inside = [&](const Corner& p, const Corner& q, i64 e) {
            const bool owns = q.y < p.y || (q.y == p.y && q.x > p.x);
            return e > 0 || (e == 0 && owns);
        };
        for (i32 y = 0; y < out.side; ++y)
            for (i32 x = 0; x < out.side; ++x) {
                const i64 px = x * 256 + 128, py = y * 256 + 128;
                const i64 wa = edge(b, c, px, py), wb = edge(c, a, px, py), wc = edge(a, b, px, py);
                if (!inside(b, c, wa) || !inside(c, a, wb) || !inside(a, b, wc))
                    continue;
                const f32 total = static_cast<f32>(wa + wb + wc);
                const auto mix = [&](i32 shift) {
                    const auto part = [&](const Corner& at, i64 w) {
                        return static_cast<f32>((at.col >> shift) & 0xFFu) / 255.0f * static_cast<f32>(w) / total;
                    };
                    return part(a, wa) + part(b, wb) + part(c, wc);
                };
                const f32 alpha = mix(IM_COL32_A_SHIFT);
                for (i32 t = 0; t < 3; ++t)
                    out.At(x, y, t) += (mix(t * 8) - out.At(x, y, t)) * alpha;
            }
    }
}

/// A draw list with nothing behind it: no context, no atlas.
struct Sheet {
    ImDrawListSharedData shared;
    ImDrawList list{&shared};
    Sheet() {
        list._ResetForNewFrame();
        list.Flags = ImDrawListFlags_AntiAliasedLines | ImDrawListFlags_AntiAliasedFill;
        list.PushClipRect(ImVec2(-1000.0f, -1000.0f), ImVec2(1000.0f, 1000.0f));
        list.PushTexture(ImTextureRef());
    }
};

IconPaint Tones() {
    IconPaint paint;
    paint.ink = kInk;
    paint.quiet = kQuiet;
    std::fill(std::begin(paint.mark), std::end(paint.mark), kMark);
    return paint;
}

Picture Drawn(Icon icon, i32 size) {
    Sheet sheet;
    const f32 middle = static_cast<f32>(kRoom + size / 2);
    DrawIcon(&sheet.list, icon, ImVec2(middle, middle), static_cast<f32>(size), Tones());
    Picture picture(size);
    Fill(sheet.list, picture);
    return picture;
}

/// Every icon the pen draws.
std::vector<Icon> Redrawn() {
    std::vector<Icon> icons;
    for (i32 i = 0; i < IconCount(); ++i)
        if (icons::DrawingOf(static_cast<Icon>(i)))
            icons.push_back(static_cast<Icon>(i));
    return icons;
}

bool In(Icon icon, std::initializer_list<Icon> list) {
    return std::find(list.begin(), list.end(), icon) != list.end();
}

/// Both sizes at 100, 125, 150 and 200 %.
constexpr i32 kSizes[] = {16, 20, 24, 30, 32, 36, 48};

/// The longest run of the mark's pixels that is as long both ways through one
/// pixel: how heavy it is at its heaviest.
i32 Heaviest(const Picture& p) {
    i32 best = 0;
    const auto on = [&p](i32 x, i32 y) {
        return x >= 0 && y >= 0 && x < p.side && y < p.side && p.At(x, y, 2) >= 0.5f;
    };
    for (i32 y = 0; y < p.side; ++y)
        for (i32 x = 0; x < p.side; ++x) {
            if (!on(x, y))
                continue;
            const auto run = [&](i32 dx, i32 dy) {
                i32 n = 1;
                for (i32 k = 1; on(x + dx * k, y + dy * k); ++k)
                    ++n;
                for (i32 k = 1; on(x - dx * k, y - dy * k); ++k)
                    ++n;
                return n;
            };
            best = std::max(best, std::min(run(1, 0), run(0, 1)));
        }
    return best;
}

/// How unlike two pictures are with the marks gone to ink, 0-1: 0 the same, 1
/// nothing in common. Quiet counts as half.
f32 Unlike(const Picture& a, const Picture& b) {
    const auto shade = [](const Picture& p, i32 x, i32 y) {
        return p.At(x, y, 0) + p.At(x, y, 2) + p.At(x, y, 1) * 0.5f;
    };
    f32 apart = 0.0f, either = 0.0f;
    for (i32 y = 0; y < a.side; ++y)
        for (i32 x = 0; x < a.side; ++x) {
            const f32 p = shade(a, x, y), q = shade(b, x, y);
            apart += std::abs(p - q);
            either += std::max(p, q);
        }
    return apart / either;
}

} // namespace

TEST_CASE("an icon is drawn in its three tones and no other colour", "[icons]") {
    for (const Icon icon : Redrawn()) {
        CAPTURE(IconDebugName(icon));
        Sheet sheet;
        // Every role's mark but its own is a colour the icon must not touch.
        IconPaint paint = Tones();
        std::fill(std::begin(paint.mark), std::end(paint.mark), IM_COL32(255, 255, 255, 255));
        paint.mark[static_cast<usize>(IconRoleOf(icon))] = kMark;
        DrawIcon(&sheet.list, icon, ImVec2(20.0f, 20.0f), 16.0f, paint);
        bool strays = false, marked = false;
        for (const ImDrawVert& v : sheet.list.VtxBuffer) {
            const ImU32 col = v.col | IM_COL32_A_MASK;
            strays |= col != kInk && col != kQuiet && col != kMark;
            marked |= col == kMark;
        }
        CHECK_FALSE(strays);
        CHECK(marked == (IconRoleOf(icon) != IconRole::None));
    }
}

TEST_CASE("every icon fills the same box", "[icons]") {
    for (const Icon icon : Redrawn())
        for (const i32 size : kSizes) {
            CAPTURE(IconDebugName(icon), size);
            const Picture p = Drawn(icon, size);
            i32 x0 = p.side, y0 = p.side, x1 = -1, y1 = -1;
            for (i32 y = 0; y < p.side; ++y)
                for (i32 x = 0; x < p.side; ++x)
                    if (p.Covered(x, y) > 0.35f) {
                        x0 = std::min(x0, x);
                        y0 = std::min(y0, y);
                        x1 = std::max(x1, x);
                        y1 = std::max(y1, y);
                    }
            const f32 unit = static_cast<f32>(size) / 16.0f;
            // A square's 14 units, on whole pixels. An x and a solid square look
            // bigger than they are.
            if (!In(icon, {Icon::Cross, Icon::Stop}))
                CHECK(static_cast<f32>(std::max(x1 - x0, y1 - y0) + 1) >= 13.8f * unit);
            CHECK(std::min(x0, y0) >= kRoom);
            CHECK(std::max(x1, y1) < kRoom + size);
            const auto off = [&](i32 lo, i32 hi) {
                return std::abs(static_cast<f32>(lo + hi + 1 - p.side)) * 0.5f;
            };
            CHECK(off(x0, x1) <= unit);
            CHECK(off(y0, y1) <= unit);
        }
}

TEST_CASE("an icon is a line round open ground and not a slab", "[icons]") {
    // Solid shapes close up their insides and swell to the button's edges. The
    // fullest here are the polygon and mesh levels, which are a face and a cube.
    for (const Icon icon : Redrawn())
        for (const i32 size : kSizes) {
            CAPTURE(IconDebugName(icon), size);
            const Picture p = Drawn(icon, size);
            f32 covered = 0.0f;
            for (i32 y = 0; y < p.side; ++y)
                for (i32 x = 0; x < p.side; ++x)
                    covered += p.Covered(x, y);
            const bool level = In(icon, {Icon::Polygon, Icon::MeshLevel, Icon::PickMesh});
            CHECK(covered <= (level ? 0.6f : 0.5f) * static_cast<f32>(size * size));
        }
}

TEST_CASE("a mark is the heaviest part of its icon and not all of it", "[icons]") {
    for (const Icon icon : Redrawn()) {
        if (IconRoleOf(icon) == IconRole::None)
            continue;
        for (const i32 size : kSizes) {
            CAPTURE(IconDebugName(icon), size);
            const Picture p = Drawn(icon, size);
            f32 mark = 0.0f, all = 0.0f;
            for (i32 y = 0; y < p.side; ++y)
                for (i32 x = 0; x < p.side; ++x) {
                    mark += p.At(x, y, 2);
                    all += p.Covered(x, y);
                }
            const f32 share = mark / all;
            // The mesh level is the whole mesh, the border and the envelope go
            // all the way round, a union is both its shapes, and the gizmo's
            // tools wear their key's colour, which names them rather than points.
            if (!In(icon, {Icon::MeshLevel, Icon::PickMesh, Icon::Border, Icon::Envelope, Icon::BooleanUnion, Icon::Move, Icon::Rotate,
                           Icon::Scale})) {
                CHECK(share >= 0.17f);
                CHECK(share <= 0.70f);
            }
            CHECK(Heaviest(p) >= size / 8);
        }
    }
}

TEST_CASE("a mark keeps clear of the ink round it", "[icons]") {
    constexpr i32 kBeside[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
    for (const Icon icon : Redrawn())
        for (const i32 size : kSizes) {
            CAPTURE(IconDebugName(icon), size);
            const Picture p = Drawn(icon, size);
            i32 touching = 0;
            for (i32 y = 1; y + 1 < p.side; ++y)
                for (i32 x = 1; x + 1 < p.side; ++x) {
                    if (p.At(x, y, 2) < 0.6f)
                        continue;
                    for (const auto& [dx, dy] : kBeside)
                        if (p.At(x + dx, y + dy, 0) + p.At(x + dx, y + dy, 1) > 0.6f)
                            ++touching;
                }
            CHECK(touching == 0);
        }
}

TEST_CASE("no two icons are alike once the colour is gone", "[icons]") {
    const std::vector<Icon> icons = Redrawn();
    std::vector<Picture> pictures;
    for (const Icon icon : icons)
        pictures.push_back(Drawn(icon, 16));
    for (usize a = 0; a < icons.size(); ++a)
        for (usize b = a + 1; b < icons.size(); ++b) {
            // One drawing under two names, the two that fill the same tile, one
            // solid and one with a grid, and the brush's plus and minus.
            if (icons::DrawingOf(icons[a]) == icons::DrawingOf(icons[b]) ||
                (icons[a] == Icon::Polygon && icons[b] == Icon::GridFill) ||
                (icons[a] == Icon::BrushAdd && icons[b] == Icon::BrushSubtract))
                continue;
            CAPTURE(IconDebugName(icons[a]), IconDebugName(icons[b]));
            // Many share the same thin outline of a tile, which is a good part of each.
            CHECK(Unlike(pictures[a], pictures[b]) >= 0.25f);
        }
}

TEST_CASE("an icon lands on whole pixels wherever its button is", "[icons]") {
    for (const Icon icon : Redrawn()) {
        CAPTURE(IconDebugName(icon));
        Sheet whole, between;
        DrawIcon(&whole.list, icon, ImVec2(20.0f, 20.0f), 16.0f, Tones());
        // The centre of a button an odd number of pixels either way.
        DrawIcon(&between.list, icon, ImVec2(20.5f, 19.5f), 15.6f, Tones());
        REQUIRE(whole.list.VtxBuffer.Size == between.list.VtxBuffer.Size);
        bool same = true;
        for (i32 i = 0; i < whole.list.VtxBuffer.Size; ++i)
            same &= whole.list.VtxBuffer[i].pos.x == between.list.VtxBuffer[i].pos.x &&
                    whole.list.VtxBuffer[i].pos.y == between.list.VtxBuffer[i].pos.y;
        CHECK(same);
    }
}

TEST_CASE("the ground a button has picks an icon's marks", "[icons]") {
    IconMarks marks{};
    for (usize r = 1; r < static_cast<usize>(IconRole::Count); ++r) {
        marks.dark[r] = IM_COL32(200, 200, static_cast<i32>(r), 255);
        marks.light[r] = IM_COL32(50, 50, static_cast<i32>(r), 255);
    }
    SetIconMarks(marks);
    constexpr ImU32 kDark = IM_COL32(31, 42, 48, 255), kPale = IM_COL32(233, 237, 241, 255);
    const auto add = static_cast<usize>(IconRole::Add);
    CHECK(IconPaint::On(kDark, kInk).mark[add] == marks.dark[add]);
    CHECK(IconPaint::On(kPale, kInk).mark[add] == marks.light[add]);
    // Lit or disabled, and with the switch off, a mark is the ink.
    CHECK(IconPaint::InkOn(kDark, kInk).mark[add] == kInk);
    SetColouredIcons(false);
    CHECK(IconPaint::On(kDark, kInk).mark[add] == kInk);
    SetColouredIcons(true);
    // A mark fades with its button.
    CHECK(IconPaint::On(kDark, IM_COL32(255, 255, 255, 128)).mark[add] >> IM_COL32_A_SHIFT == 128);
    CHECK(IconPaint::On(kDark, kInk).Faded(0.5f).mark[add] >> IM_COL32_A_SHIFT == 128);
}

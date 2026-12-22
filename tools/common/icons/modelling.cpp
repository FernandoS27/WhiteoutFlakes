// What makes, cuts and takes away faces. Seen flat from the front, but for the
// tools whose point is depth, and those from one corner.

#include "drawings.h"
#include "pen.h"

#include <cmath>

namespace whiteout::flakes::ui::icons {

using enum Tone;

void Extrude(Pen& p) {
    p.Fill({{8, 0.2f}, {14.8f, 3.9f}, {8, 7.6f}, {1.2f, 3.9f}}, Mark, 0.6f);
    p.Path({{2.0f, 6.4f}, {2.0f, 11.6f}, {8, 14.9f}, {14.0f, 11.6f}, {14.0f, 6.4f}}, Ink, 0.7f);
    p.Path({{8, 9.6f}, {8, 14.6f}}, Ink);
}

void Inset(Pen& p) {
    p.Frame(1, 1, 15, 15, Ink);
    p.Box(5.4f, 5.4f, 10.6f, 10.6f, Mark, 0.5f);
    for (const f32 x : {-1.0f, 1.0f})
        for (const f32 y : {-1.0f, 1.0f})
            p.Curve({{8 + x * 6, 8 + y * 6}, {8 + x * 3.7f, 8 + y * 3.7f}}, Ink);
}

void Hinge(Pen& p) {
    p.Fill({{0.6f, 1.0f}, {11.0f, 1.0f}, {15.2f, 7.0f}, {4.8f, 7.0f}}, Mark);
    p.Loop({{4.8f, 9.1f}, {14.8f, 9.1f}, {11.2f, 14.35f}, {1.2f, 14.35f}}, Ink, 0.7f);
}

void Bridge(Pen& p) {
    p.Path({{1.65f, 1}, {1.65f, 15}}, Ink);
    p.Path({{14.35f, 1}, {14.35f, 15}}, Ink);
    p.Box(4, 5, 12, 11, Mark);
}

void Collapse(Pen& p) {
    p.Path({{4.7f, 0.8f}, {4.7f, 4.7f}, {0.8f, 4.7f}}, Ink, 0.3f);
    p.Path({{11.3f, 0.8f}, {11.3f, 4.7f}, {15.2f, 4.7f}}, Ink, 0.3f);
    p.Path({{4.7f, 15.2f}, {4.7f, 11.3f}, {0.8f, 11.3f}}, Ink, 0.3f);
    p.Path({{11.3f, 15.2f}, {11.3f, 11.3f}, {15.2f, 11.3f}}, Ink, 0.3f);
    p.Dot(8, 8, 2.5f, Mark);
}

void Delete(Pen& p) {
    p.Path({{1, 3.4f}, {15, 3.4f}}, Ink);
    p.Path({{5.4f, 3.2f}, {5.4f, 1.2f}, {10.6f, 1.2f}, {10.6f, 3.2f}}, Ink, 0.9f);
    p.Path({{2.8f, 3.6f}, {3.5f, 14.8f}, {12.5f, 14.8f}, {13.2f, 3.6f}}, Ink, 1.2f);
    p.Fill({{5.2f, 5.8f}, {10.8f, 5.8f}, {10.4f, 12.6f}, {5.6f, 12.6f}}, Mark);
}

void Flip(Pen& p) {
    p.Path({{0.5f, 8}, {15.5f, 8}}, Ink);
    p.Arrow({8, 6.0f}, {8, 0.4f}, Quiet, 2.4f);
    p.Path({{8, 9.8f}, {8, 13}}, Mark, 0, kBold);
    p.Wedge({8, 16}, 0, 1, Mark, 7.0f, 4.0f);
}

void Cut(Pen& p) {
    p.Path({{1.65f, 5.6f}, {1.65f, 1.65f}, {14.35f, 1.65f}, {14.35f, 3.2f}}, Ink, kCorner);
    p.Path({{14.35f, 10.4f}, {14.35f, 14.35f}, {1.65f, 14.35f}, {1.65f, 12.8f}}, Ink, kCorner);
    p.Path({{0.6f, 9.8f}, {5.6f, 6.0f}, {10.4f, 10.0f}, {15.4f, 6.2f}}, Mark, 0.5f, kBold);
}

void LoopSegment(Pen& p) {
    p.Path({{4.4f, 1.65f}, {1.65f, 1.65f}, {1.65f, 14.35f}, {4.4f, 14.35f}}, Ink, kCorner);
    p.Path({{11.6f, 1.65f}, {14.35f, 1.65f}, {14.35f, 14.35f}, {11.6f, 14.35f}}, Ink, kCorner);
    p.Box(5.8f, 0.5f, 10.2f, 15.5f, Mark);
}

void Slice(Pen& p) {
    p.Path({{1.65f, 8.4f}, {1.65f, 1.65f}, {13.4f, 1.65f}}, Ink, kCorner);
    p.Path({{14.35f, 7.6f}, {14.35f, 14.35f}, {2.6f, 14.35f}}, Ink, kCorner);
    p.Path({{0.6f, 12.0f}, {15.4f, 4.0f}}, Mark, 0, kBold);
}

void Detach(Pen& p) {
    p.Loop({{1.65f, 4.5f},
            {6.6f, 4.5f},
            {6.6f, 9.4f},
            {11.5f, 9.4f},
            {11.5f, 14.35f},
            {1.65f, 14.35f}},
           Ink, 1.0f);
    p.Box(9, 1, 15, 7, Mark);
}

void Duplicate(Pen& p) {
    p.Path({{5.4f, 10.2f}, {1.65f, 10.2f}, {1.65f, 1.65f}, {10.2f, 1.65f}, {10.2f, 5.4f}}, Ink,
           kCorner);
    p.Box(7.2f, 7.2f, 15, 15, Mark, 1.0f);
}

void Symmetrize(Pen& p) {
    p.Path({{8, 0.4f}, {8, 15.6f}}, Quiet);
    p.Arc(5.9f, 8, 5.2f, 6.2f, 90, 270, Ink);
    p.Path({{5.7f, 1.8f}, {5.7f, 14.2f}}, Ink);
    p.Fill({{10, 1.2f},
            {12.4f, 2.0f},
            {14.6f, 4.4f},
            {15.6f, 8},
            {14.6f, 11.6f},
            {12.4f, 14.0f},
            {10, 14.8f}},
           Mark, 1.6f);
}

void Primitive(Pen& p) {
    // The box from its corner, open where the plus stands.
    p.Path({{7.8f, 4.0f},
            {6.6f, 3.4f},
            {1.3f, 6.3f},
            {1.3f, 12.3f},
            {6.6f, 15.2f},
            {11.9f, 12.3f},
            {11.9f, 8.2f}},
           Ink, 0.7f);
    p.Path({{1.6f, 6.5f}, {6.6f, 9.3f}, {9.6f, 7.6f}}, Ink, 0.2f);
    p.Path({{6.6f, 9.3f}, {6.6f, 15.0f}}, Ink);
    p.Plus(12.6f, 3.6f, Mark);
}

void ToQuads(Pen& p) {
    // The diagonal goes.
    p.Frame(1, 1, 15, 15, Ink);
    p.Path({{3.9f, 12.1f}, {7.2f, 8.8f}}, Mark, 0, 2.1f);
    p.Path({{8.8f, 7.2f}, {12.1f, 3.9f}}, Mark, 0, 2.1f);
}

void ToPolygons(Pen& p) {
    // As ToQuads, in a face of more sides.
    p.Loop({{8, 0.9f}, {14.4f, 4.5f}, {14.4f, 11.5f}, {8, 15.1f}, {1.6f, 11.5f}, {1.6f, 4.5f}}, Ink,
           0.7f);
    p.Path({{3.9f, 5.9f}, {7.2f, 7.6f}}, Mark, 0, 2.1f);
    p.Path({{8.8f, 8.4f}, {12.1f, 10.1f}}, Mark, 0, 2.1f);
}

void Triangulate(Pen& p) {
    p.Loop({{8, 1.2f}, {15.2f, 6.4f}, {12.5f, 14.6f}, {3.5f, 14.6f}, {0.8f, 6.4f}}, Ink, 0.6f);
    p.Path({{7.3f, 4.2f}, {5.2f, 12.4f}}, Mark, 0, 2.1f);
    p.Path({{8.7f, 4.2f}, {10.8f, 12.4f}}, Mark, 0, 2.1f);
}

void EditTriangulation(Pen& p) {
    p.Path({{5.2f, 1.65f}, {14.35f, 1.65f}, {14.35f, 10.8f}}, Ink, kCorner);
    p.Path({{1.65f, 5.2f}, {1.65f, 14.35f}, {10.8f, 14.35f}}, Ink, kCorner);
    p.Dot(2.1f, 2.1f, 1.8f, Ink);
    p.Dot(13.9f, 13.9f, 1.8f, Ink);
    p.Path({{4.6f, 4.6f}, {11.4f, 11.4f}}, Mark, 0, kBold);
}

void Retriangulate(Pen& p) {
    // A triangle, made again.
    p.Arc(8, 8, 6.6f, 6.6f, 190, 325, Ink);
    p.Path({{14.35f, 0.9f}, {14.35f, 4.7f}, {10.5f, 4.7f}}, Ink, 0.2f);
    p.Arc(8, 8, 6.6f, 6.6f, 10, 145, Ink);
    p.Path({{1.65f, 15.1f}, {1.65f, 11.3f}, {5.5f, 11.3f}}, Ink, 0.2f);
    p.Fill({{8, 5.0f}, {10.9f, 10.0f}, {5.1f, 10.0f}}, Mark, 0.3f);
}

void Bevel(Pen& p) {
    p.Path({{2.9f, 6.6f}, {1.2f, 14.35f}, {14.8f, 14.35f}, {13.1f, 6.6f}}, Ink, 0.8f);
    p.Box(3, 1.6f, 13, 4.6f, Mark);
}

void Array(Pen& p) {
    p.Frame(0.5f, 7, 9, 15.5f, Ink);
    p.Path({{4.6f, 4.6f}, {11.4f, 4.6f}, {11.4f, 11.4f}}, Mark, 1.0f, 2.1f);
    p.Path({{8, 1.4f}, {14.6f, 1.4f}, {14.6f, 8}}, Mark, 1.0f, 2.1f);
}

void Poke(Pen& p) {
    // Stood on its corner, so the new edges run level and upright.
    p.Loop({{8, 0.9f}, {15.1f, 8}, {8, 15.1f}, {0.9f, 8}}, Ink, 0.8f);
    p.Path({{8, 1.2f}, {8, 4.2f}}, Ink);
    p.Path({{8, 11.8f}, {8, 14.8f}}, Ink);
    p.Path({{1.2f, 8}, {4.2f, 8}}, Ink);
    p.Path({{11.8f, 8}, {14.8f, 8}}, Ink);
    p.Dot(8, 8, 2.5f, Mark);
}

void CreatePolygon(Pen& p) {
    for (const Pt& at :
         {Pt{8, 1.65f}, Pt{14.4f, 6.5f}, Pt{12.0f, 14.2f}, Pt{4.0f, 14.2f}, Pt{1.6f, 6.5f}})
        p.Dot(at.x, at.y, 1.6f, Ink);
    p.Fill({{8, 4.6f}, {11.8f, 7.4f}, {10.4f, 11.9f}, {5.6f, 11.9f}, {4.2f, 7.4f}}, Mark);
}

void Solidify(Pen& p) {
    // One skin outside the bend, one inside it, and the ends between them open.
    p.Path({{1.65f, 15.4f}, {1.65f, 1.65f}, {15.4f, 1.65f}}, Ink, 3.4f);
    p.Path({{6.2f, 15.4f}, {6.2f, 6.2f}, {15.4f, 6.2f}}, Mark, 1.6f, kBold);
}

void Cap(Pen& p) {
    p.Oval(8, 3.2f, 6.4f, 2.9f, Mark);
    p.Arc(8, 11.7f, 7.2f, 3.5f, 0, 360, Ink);
}

void GridFill(Pen& p) {
    p.Frame(1, 1, 15, 15, Ink);
    for (const f32 a : {6.1f, 9.9f}) {
        p.Path({{a, 3.5f}, {a, 12.5f}}, Mark, 0, 1.7f);
        p.Path({{3.5f, a}, {12.5f, a}}, Mark, 0, 1.7f);
    }
}

void Mirror(Pen& p) {
    // Symmetry on its side: the copy lies under the line, as a reflection does.
    p.Loop({{2.4f, 5.3f}, {13.0f, 5.3f}, {13.0f, 1.1f}}, Ink, 0.4f);
    for (const f32 x : {0.8f, 6.6f, 12.4f})
        p.Path({{x, 8}, {x + 2.8f, 8}}, Quiet);
    p.Fill({{0.8f, 10}, {13.7f, 10}, {13.7f, 15.7f}}, Mark, 0.8f);
}

void Radial(Pen& p) {
    p.Frame(5.5f, 0, 10.5f, 5, Ink, 0.6f);
    p.Box(11.4f, 5.8f, 15.8f, 10.2f, Mark);
    p.Box(5.8f, 11.4f, 10.2f, 15.8f, Mark);
    p.Box(0.2f, 5.8f, 4.6f, 10.2f, Mark);
    p.Dot(8, 8, 1.9f, Ink);
}

namespace {

/// Two discs side by side, which every boolean starts from.
constexpr f32 kDisc = 5.3f, kLeft = 5.3f, kRight = 10.7f;
/// Where they cross: the half angle at either centre.
const f32 kCross = std::acos((kRight - kLeft) * 0.5f / kDisc);

/// @p out from @p at on: an arc on a disc of @p radius about @p x, from @p from to @p to.
template <usize N>
void Round(Pt (&out)[N], usize at, usize count, f32 x, f32 radius, f32 from, f32 to) {
    for (usize i = 0; i < count; ++i) {
        const f32 a = from + (to - from) * static_cast<f32>(i) / static_cast<f32>(count - 1);
        out[at + i] = {x + std::cos(a) * radius, 8 + std::sin(a) * radius};
    }
}

} // namespace

void BooleanUnion(Pen& p) {
    // The rim they share is the mark, and what it swallowed is what is left of each.
    Pt rim[40];
    const f32 r = kDisc - kBold * 0.5f, cross = std::acos((kRight - kLeft) * 0.5f / r);
    Round(rim, 0, 20, kLeft, r, cross, 6.2831853f - cross);
    Round(rim, 20, 20, kRight, r, 3.1415927f + cross, 9.424778f - cross);
    p.Loop(rim, Mark, 0, kBold);
    p.Arc(kLeft, 8, r, r, -17, 17, Ink);
    p.Arc(kRight, 8, r, r, 163, 197, Ink);
}

void BooleanIntersect(Pen& p) {
    Pt lens[24];
    Round(lens, 0, 12, kLeft, kDisc, -kCross, kCross);
    Round(lens, 12, 12, kRight, kDisc, 3.1415927f - kCross, 3.1415927f + kCross);
    p.Fill(lens, Mark, 0);
    p.Arc(kLeft, 8, 4.6f, 4.6f, 82, 278, Ink);
    p.Arc(kRight, 8, 4.6f, 4.6f, -98, 98, Ink);
}

void BooleanSubtract(Pen& p) {
    Pt left[32];
    // The bite is the other disc and the gap round it.
    const f32 bite = kDisc + 1.0f, apart = kRight - kLeft;
    const f32 x = (apart * apart + kDisc * kDisc - bite * bite) / (2 * apart);
    const f32 out = std::acos(x / kDisc), in = std::acos((apart - x) / bite);
    Round(left, 0, 20, kLeft, kDisc, out, 6.2831853f - out);
    Round(left, 20, 12, kRight, bite, 3.1415927f + in, 3.1415927f - in);
    p.Fill(left, Mark, 0.3f);
    p.Ring(kRight, 8, 4.6f, Ink);
}

void Merge(Pen& p) {
    p.Dot(2.1f, 2.6f, 2.0f, Ink);
    p.Dot(2.1f, 13.4f, 2.0f, Ink);
    p.Path({{2.1f, 2.6f}, {6.8f, 2.6f}, {6.8f, 8}, {10, 8}}, Ink, 3);
    p.Path({{2.1f, 13.4f}, {6.8f, 13.4f}, {6.8f, 8}, {10, 8}}, Ink, 3);
    p.Arrow({8, 8}, {15.8f, 8}, Ink, 3.4f);
}

void Retopology(Pen& p) {
    p.Ring(8, 8, 7.2f, Ink);
    for (const f32 x : {-1.0f, 1.0f})
        for (const f32 y : {-1.0f, 1.0f}) {
            Pt quarter[9] = {{8 + x * 0.8f, 8 + y * 0.8f}};
            for (int i = 0; i < 8; ++i) {
                const f32 a = 0.17f + static_cast<f32>(i) / 7.0f * 1.23f;
                quarter[i + 1] = {8 + x * std::cos(a) * 4.9f, 8 + y * std::sin(a) * 4.9f};
            }
            p.Fill(quarter, Mark, 0.4f);
        }
}

void Lods(Pen& p) {
    p.Loop({{4.4f, 1.6f}, {7.9f, 14.35f}, {0.9f, 14.35f}}, Ink, 0.5f);
    p.Fill({{10.9f, 7.4f}, {13.0f, 15}, {8.8f, 15}}, Ink, 0.4f);
    p.Fill({{14.9f, 11.0f}, {16.0f, 15}, {13.8f, 15}}, Quiet, 0.2f);
}

} // namespace whiteout::flakes::ui::icons

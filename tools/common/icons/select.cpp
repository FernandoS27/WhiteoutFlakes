// The mesh levels and the selection's commands. A level shows one tile and
// marks the part of it that level picks.

#include "drawings.h"
#include "pen.h"

namespace whiteout::flakes::ui::icons {

using enum Tone;

void Vertex(Pen& p) {
    p.Path({{8.4f, 3.2f}, {1.65f, 3.2f}, {1.65f, 14.35f}, {12.8f, 14.35f}, {12.8f, 7.6f}}, Ink,
           kCorner);
    p.Dot(12.8f, 3.2f, 3.0f, Mark);
}

void Edge(Pen& p) {
    p.Path({{2.2f, 6}, {2.2f, 14.35f}, {13.8f, 14.35f}, {13.8f, 6}}, Ink, kCorner);
    p.Box(0.6f, 1, 15.4f, 4, Mark, 1.5f);
}

void Border(Pen& p) {
    // The rim alone, and nothing inside it: a hole.
    p.Frame(1, 1, 15, 15, Mark, kCorner, 2.8f);
}

void Polygon(Pen& p) {
    p.Frame(1, 1, 15, 15, Ink);
    p.Box(3.7f, 3.7f, 12.3f, 12.3f, Mark);
}

void MeshLevel(Pen& p) {
    p.Fill({{8, 0.2f}, {14.6f, 3.9f}, {8, 7.6f}, {1.4f, 3.9f}}, Mark, 0.6f);
    p.Fill({{1.2f, 5.4f}, {7.3f, 8.9f}, {7.3f, 15.8f}, {1.2f, 12.2f}}, Mark, 0.6f);
    p.Fill({{14.8f, 5.4f}, {8.7f, 8.9f}, {8.7f, 15.8f}, {14.8f, 12.2f}}, Mark, 0.6f);
}

void SelectAll(Pen& p) {
    p.Marquee(Ink);
    for (const f32 x : {4.2f, 8.6f})
        for (const f32 y : {4.2f, 8.6f})
            p.Box(x, y, x + 3.2f, y + 3.2f, Mark, 0.6f);
}

void SelectNone(Pen& p) {
    p.Marquee(Ink);
}

void SelectInvert(Pen& p) {
    // Empty and full, changing places.
    p.Loop({{1.65f, 1.65f}, {11.4f, 1.65f}, {1.65f, 11.4f}}, Ink, 0.8f);
    p.Fill({{15, 4.2f}, {15, 15}, {4.2f, 15}}, Mark, 0.8f);
}

void Grow(Pen& p) {
    p.Box(5.6f, 5.6f, 10.4f, 10.4f, Mark);
    p.Head({8, 0.2f}, 0, -1, Ink, 2.7f);
    p.Head({15.8f, 8}, 1, 0, Ink, 2.7f);
    p.Head({8, 15.8f}, 0, 1, Ink, 2.7f);
    p.Head({0.2f, 8}, -1, 0, Ink, 2.7f);
}

void Shrink(Pen& p) {
    p.Box(5.5f, 5.5f, 10.5f, 10.5f, Mark);
    p.Head({8, 4}, 0, 1, Ink, 2.6f);
    p.Head({12, 8}, -1, 0, Ink, 2.6f);
    p.Head({8, 12}, 0, -1, Ink, 2.6f);
    p.Head({4, 8}, 1, 0, Ink, 2.6f);
}

void Islands(Pen& p) {
    p.Frame(0.5f, 0.5f, 8, 8, Ink);
    p.Dot(11.3f, 11.3f, 4.2f, Mark);
}

void SelectLoop(Pen& p) {
    for (const f32 x : {3.2f, 8.0f, 12.8f}) {
        p.Path({{x, 1}, {x, 5.2f}}, Ink);
        p.Path({{x, 10.8f}, {x, 15}}, Ink);
    }
    p.Box(0.5f, 6.5f, 15.5f, 9.5f, Mark, 1.5f);
}

void SelectRing(Pen& p) {
    p.Path({{0.5f, 2.2f}, {15.5f, 2.2f}}, Ink);
    p.Path({{0.5f, 13.8f}, {15.5f, 13.8f}}, Ink);
    for (const f32 x : {1.7f, 6.7f, 11.7f})
        p.Box(x, 4.2f, x + 2.6f, 11.8f, Mark, 1.3f);
}

void ShortestPath(Pen& p) {
    // From one point to the other, past two it does not need.
    p.Dot(2.4f, 13.4f, 2.1f, Ink);
    p.Dot(13.6f, 2.6f, 2.1f, Ink);
    p.Dot(2.4f, 2.6f, 1.2f, Quiet);
    p.Dot(13.6f, 13.4f, 1.2f, Quiet);
    p.Path({{5.7f, 13.4f}, {8, 13.4f}, {8, 2.6f}, {10.3f, 2.6f}}, Mark, 2.0f, kBold);
}

void SoftSelection(Pen& p) {
    // A sheet lifted by its middle, the rest following less and less.
    p.Curve({{0.7f, 12.9f}, {2.5f, 12.3f}, {4.2f, 9.8f}}, Ink);
    p.Curve({{5.6f, 6.9f}, {6.7f, 4.5f}, {8, 3.6f}, {9.3f, 4.5f}, {10.4f, 6.9f}}, Mark, kBold);
    p.Curve({{11.8f, 9.8f}, {13.5f, 12.3f}, {15.3f, 12.9f}}, Ink);
}

void Transfer(Pen& p) {
    // A point picked, and the face it becomes.
    p.Dot(2.4f, 8, 2.2f, Ink);
    p.Head({9.0f, 8}, 1, 0, Ink, 2.7f);
    p.Box(10.4f, 5, 16, 11, Mark);
}

void RegionBox(Pen& p) {
    p.Path({{1.65f, 5.1f}, {1.65f, 1.65f}, {5.1f, 1.65f}}, Ink, kCorner);
    p.Path({{6.4f, 1.65f}, {9.6f, 1.65f}}, Ink);
    p.Path({{10.9f, 1.65f}, {14.35f, 1.65f}, {14.35f, 5.1f}}, Ink, kCorner);
    p.Path({{1.65f, 6.4f}, {1.65f, 9.6f}}, Ink);
    p.Path({{1.65f, 10.9f}, {1.65f, 14.35f}, {5.1f, 14.35f}}, Ink, kCorner);
    p.Cursor({7, 6.2f});
}

void RegionLasso(Pen& p) {
    p.Arc(8, 6, 6.8f, 4.7f, 140, 474, Ink);
    p.Ring(4.0f, 10.2f, 1.6f, Ink);
    p.Curve({{4.0f, 11.8f}, {4.4f, 13.6f}, {3.0f, 15.4f}}, Ink);
}

void Through(Pen& p) {
    // Out of the far side of a pane.
    p.Loop({{4.7f, 1.2f}, {10.3f, 4.0f}, {10.3f, 14.8f}, {4.7f, 12.0f}}, Quiet, 0.8f);
    p.Path({{0.4f, 8}, {3, 8}}, Ink);
    p.Arrow({7.2f, 8}, {15.6f, 8}, Ink);
}

void PartialLoop(Pen& p) {
    p.Arc(8, 8, 6.7f, 6.7f, 2, 118, Quiet);
    p.Dot(13.8f, 4.6f, 2.0f, Ink);
    p.Dot(4.6f, 13.8f, 2.0f, Ink);
    p.Arc(8, 8, 6.6f, 6.6f, 151, 299, Mark, kBold);
}

void SelectSharp(Pen& p) {
    p.Marquee(Ink);
    p.Path({{4.3f, 10.9f}, {8, 5.0f}, {11.7f, 10.9f}}, Mark, 0, kBold);
}

void PickPoint(Pen& p) {
    p.Path({{5.7f, 7.4f}, {1.8f, 14.35f}, {14.2f, 14.35f}, {10.3f, 7.4f}}, Ink, 0.9f);
    p.Dot(8, 3.1f, 3.0f, Mark);
}

void PickFace(Pen& p) {
    p.Loop({{3.3f, 5.0f}, {6.5f, 13.9f}, {0.9f, 13.9f}}, Ink, 0.5f);
    p.Loop({{12.7f, 5.0f}, {15.1f, 13.9f}, {9.5f, 13.9f}}, Ink, 0.5f);
    p.Fill({{4.4f, 1.4f}, {11.6f, 1.4f}, {8, 11.6f}}, Mark, 0.6f);
}

void RegionBrush(Pen& p) {
    // The box's pointer again, in a round of dashes.
    for (const f32 a : {100.0f, 145.0f, 190.0f, 235.0f, 280.0f, 325.0f})
        p.Arc(8, 8, 7.0f, 7.0f, a, a + 30, Ink);
    p.Cursor({7, 6.2f});
}

void ByBone(Pen& p) {
    p.Bone({1.4f, 14.6f}, {14.6f, 1.4f}, Ink, 1.6f);
    for (const Pt& at : {Pt{2.9f, 6.9f}, Pt{6.9f, 2.9f}, Pt{9.1f, 13.1f}, Pt{13.1f, 9.1f}})
        p.Dot(at.x, at.y, 2.0f, Mark);
}

void MirrorSelect(Pen& p) {
    for (const f32 y : {0.8f, 6.6f, 12.4f})
        p.Path({{8, y}, {8, y + 2.8f}}, Quiet);
    for (const Pt& at : {Pt{4.2f, 2.5f}, Pt{2.1f, 8}, Pt{4.2f, 13.5f}}) {
        p.Ring(at.x, at.y, 1.4f, Ink);
        p.Dot(16 - at.x, at.y, 2.0f, Mark);
    }
}

void BonesHere(Pen& p) {
    p.Bone({0.7f, 3.0f}, {15.3f, 3.0f}, Mark, 1.6f);
    p.Cursor({5.4f, 6.6f});
}

void SelectSmooth(Pen& p) {
    p.Marquee(Ink);
    p.Path({{4.6f, 11.2f}, {4.6f, 5.4f}, {11.4f, 5.4f}, {11.4f, 11.2f}}, Mark, 3.4f, kBold);
}

void Sets(Pen& p) {
    p.Frame(2, 0.6f, 14, 15.4f, Ink);
    p.Fill({{7.2f, 1}, {11.4f, 1}, {11.4f, 8.6f}, {9.3f, 6.7f}, {7.2f, 8.6f}}, Ink, 0.2f);
    p.Path({{4.8f, 11.9f}, {11.2f, 11.9f}}, Ink);
}

} // namespace whiteout::flakes::ui::icons

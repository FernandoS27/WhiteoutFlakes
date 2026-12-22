// What is done to an edge, a loop of them or the points at their ends.

#include "drawings.h"
#include "pen.h"

namespace whiteout::flakes::ui::icons {

using enum Tone;

void LoopCut(Pen& p) {
    // Cut's and Slice's quad again, with a level line and the ring it runs through.
    p.Path({{1.65f, 5.4f}, {1.65f, 1.65f}, {14.35f, 1.65f}, {14.35f, 5.4f}}, Ink, kCorner);
    p.Path({{1.65f, 10.6f}, {1.65f, 14.35f}, {14.35f, 14.35f}, {14.35f, 10.6f}}, Ink, kCorner);
    p.Path({{8, 1.65f}, {8, 5.4f}}, Ink);
    p.Path({{8, 10.6f}, {8, 14.35f}}, Ink);
    p.Path({{0.4f, 8}, {15.6f, 8}}, Mark, 0, kBold);
}

void SwiftLoop(Pen& p) {
    p.Path({{3.0f, 1.65f}, {1.65f, 1.65f}, {1.65f, 14.35f}, {3.0f, 14.35f}}, Ink, kCorner);
    p.Path({{8.0f, 1.65f}, {14.35f, 1.65f}, {14.35f, 6.4f}}, Ink, kCorner);
    p.Box(4.1f, 0.4f, 6.7f, 15.6f, Mark, 1.2f);
    p.Cursor({7.7f, 6.8f});
}

void DissolveLoop(Pen& p) {
    for (const f32 y : {1.65f, 14.35f}) {
        const f32 to = y < 8 ? 5.0f : 11.0f;
        p.Path({{1.65f, to}, {1.65f, y}, {14.35f, y}, {14.35f, to}}, Ink, kCorner);
        p.Path({{5.9f, y}, {5.9f, to}}, Ink);
        p.Path({{10.1f, y}, {10.1f, to}}, Ink);
    }
    for (const f32 x : {0.4f, 6.1f, 11.8f})
        p.Box(x, 6.6f, x + 3.8f, 9.4f, Mark, 1.4f);
}

void Connect(Pen& p) {
    for (const f32 x : {2.4f, 13.6f}) {
        p.Path({{x, 0.8f}, {x, 4.8f}}, Ink);
        p.Path({{x, 11.2f}, {x, 15.2f}}, Ink);
        p.Dot(x, 8, 2.2f, Mark);
    }
    p.Path({{2, 8}, {14, 8}}, Mark, 0, 2.0f);
}

void InsertVertex(Pen& p) {
    p.Dot(2.2f, 13.8f, 1.9f, Ink);
    p.Dot(13.8f, 2.2f, 1.9f, Ink);
    p.Path({{2.2f, 13.8f}, {5.6f, 10.4f}}, Ink);
    p.Path({{10.4f, 5.6f}, {13.8f, 2.2f}}, Ink);
    p.Dot(8, 8, 2.9f, Mark);
}

void Divide(Pen& p) {
    p.Path({{0.9f, 4.6f}, {0.9f, 11.4f}}, Ink);
    p.Path({{15.1f, 4.6f}, {15.1f, 11.4f}}, Ink);
    p.Path({{0.6f, 8}, {3.0f, 8}}, Ink);
    p.Path({{6.7f, 8}, {9.3f, 8}}, Ink);
    p.Path({{13.0f, 8}, {15.4f, 8}}, Ink);
    p.Path({{4.8f, 2.4f}, {4.8f, 13.6f}}, Mark, 0, 2.1f);
    p.Path({{11.2f, 2.4f}, {11.2f, 13.6f}}, Mark, 0, 2.1f);
}

void Turn(Pen& p) {
    p.Arc(8, 8, 5.6f, 5.6f, -80, 5, Ink);
    p.Head({13.0f, 10.6f}, -0.12f, 1, Ink, 2.4f);
    p.Arc(8, 8, 5.6f, 5.6f, 100, 185, Ink);
    p.Head({3.0f, 5.4f}, 0.12f, -1, Ink, 2.4f);
    p.Path({{4.3f, 4.3f}, {11.7f, 11.7f}}, Mark, 0, 2.6f);
}

void Hard(Pen& p) {
    p.Path({{0.6f, 15.2f}, {3.9f, 9.5f}}, Ink);
    p.Path({{15.4f, 15.2f}, {12.1f, 9.5f}}, Ink);
    p.Path({{4.8f, 8.0f}, {8, 2.6f}, {11.2f, 8.0f}}, Mark, 0, kBold);
}

void Soft(Pen& p) {
    p.Path({{2.3f, 8.0f}, {2.3f, 15.8f}}, Ink);
    p.Path({{13.7f, 8.0f}, {13.7f, 15.8f}}, Ink);
    p.Arc(8, 7.0f, 5.7f, 5.7f, 190, 350, Mark, kBold);
}

void Chamfer(Pen& p) {
    p.Path({{7.0f, 1.65f}, {1.65f, 1.65f}, {1.65f, 14.35f}, {14.35f, 14.35f}, {14.35f, 9.0f}}, Ink,
           kCorner);
    p.Path({{8.6f, 1.2f}, {14.8f, 7.4f}}, Mark, 0, 2.8f);
}

void Remove(Pen& p) {
    p.Path({{5.0f, 1.65f}, {1.65f, 1.65f}, {1.65f, 14.35f}, {5.0f, 14.35f}}, Ink, kCorner);
    p.Path({{11.0f, 1.65f}, {14.35f, 1.65f}, {14.35f, 14.35f}, {11.0f, 14.35f}}, Ink, kCorner);
    for (const f32 y : {0.6f, 6.2f, 11.8f})
        p.Box(6.7f, y, 9.3f, y + 3.6f, Mark, 1.2f);
}

void TargetWeld(Pen& p) {
    p.Dot(2.1f, 13.9f, 1.9f, Ink);
    p.Arrow({4.6f, 11.4f}, {9.0f, 7.0f}, Ink, 3.8f);
    p.Dot(12.5f, 3.5f, 3.4f, Mark);
}

void CollapseFirst(Pen& p) {
    p.Dot(3.4f, 8, 3.4f, Mark);
    p.Arrow({12.1f, 8}, {7.6f, 8}, Ink, 3.2f);
    p.Dot(14.6f, 8, 1.4f, Quiet);
}

void CollapseLast(Pen& p) {
    p.Dot(1.4f, 8, 1.4f, Quiet);
    p.Arrow({3.9f, 8}, {8.4f, 8}, Ink, 3.2f);
    p.Dot(12.6f, 8, 3.4f, Mark);
}

void Stitch(Pen& p) {
    p.Path({{1.65f, 0.8f}, {1.65f, 15.2f}}, Ink);
    p.Path({{14.35f, 0.8f}, {14.35f, 15.2f}}, Ink);
    p.Path({{4.2f, 2.2f}, {11.8f, 5.4f}, {4.2f, 10.6f}, {11.8f, 13.8f}}, Mark, 0.6f, 2.1f);
}

} // namespace whiteout::flakes::ui::icons

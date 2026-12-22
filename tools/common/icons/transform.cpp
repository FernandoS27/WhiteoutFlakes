// What moves points and leaves the faces as they are.

#include "drawings.h"
#include "pen.h"

namespace whiteout::flakes::ui::icons {

using enum Tone;

void Move(Pen& p) {
    p.Dot(8, 8, 1.5f, Ink);
    for (const auto& [x, y] : {Pt{0, -1}, Pt{1, 0}, Pt{0, 1}, Pt{-1, 0}}) {
        p.Path({{8 + x * 3, 8 + y * 3}, {8 + x * 5.6f, 8 + y * 5.6f}}, Mark, 0, 2.0f);
        p.Wedge({8 + x * 8, 8 + y * 8}, x, y, Mark, 5.8f, 3.4f);
    }
}

void Rotate(Pen& p) {
    // The axis stands in front of the ring's far side and behind its near one.
    p.Path({{8, 0.4f}, {8, 9.0f}}, Ink);
    p.Path({{8, 13.4f}, {8, 15.7f}}, Ink);
    p.Arc(7.8f, 7.9f, 6.2f, 3.4f, -22, 214, Mark, 2.0f);
    p.Wedge({10.5f, 2.8f}, -0.64f, -0.77f, Mark, 5.4f, 4.6f);
}

void Scale(Pen& p) {
    p.Path({{1.65f, 6.4f}, {1.65f, 1.65f}, {7.4f, 1.65f}}, Quiet, kCorner);
    p.Path({{14.35f, 8.6f}, {14.35f, 14.35f}, {9.6f, 14.35f}}, Quiet, kCorner);
    p.Frame(1, 9, 7, 15, Ink, 1.0f);
    p.Path({{8.2f, 7.8f}, {14.0f, 2.0f}}, Mark, 0, 2.1f);
    p.Path({{9.8f, 1.6f}, {14.4f, 1.6f}, {14.4f, 6.2f}}, Mark, 0.3f, 2.1f);
}

void SnapVertex(Pen& p) {
    p.Path({{8, 0.4f}, {8, 3.6f}}, Ink);
    p.Path({{8, 12.4f}, {8, 15.6f}}, Ink);
    p.Path({{0.4f, 8}, {3.6f, 8}}, Ink);
    p.Path({{12.4f, 8}, {15.6f, 8}}, Ink);
    p.Dot(8, 8, 2.9f, Mark);
}

void EdgeSlide(Pen& p) {
    p.Path({{0.5f, 1.65f}, {15.5f, 1.65f}}, Quiet);
    p.Path({{0.5f, 14.35f}, {15.5f, 14.35f}}, Quiet);
    p.Box(1.4f, 3.6f, 4.4f, 12.4f, Mark, 1.2f);
    p.Arrow({6.4f, 8}, {14.8f, 8}, Ink);
}

void MakePlanar(Pen& p) {
    p.Path({{0.4f, 14.35f}, {15.6f, 14.35f}}, Ink);
    p.Path({{2.6f, 4.4f}, {2.6f, 7.2f}}, Quiet);
    p.Path({{8, 1.0f}, {8, 7.2f}}, Quiet);
    p.Path({{13.4f, 5.4f}, {13.4f, 7.2f}}, Quiet);
    for (const f32 x : {2.6f, 8.0f, 13.4f})
        p.Dot(x, 10.4f, 2, Mark);
}

void PreserveUvs(Pen& p) {
    // The point moves and the checks under it stay.
    p.Fill({{1, 1}, {7.2f, 1}, {7.2f, 3.4f}, {3.4f, 7.2f}, {1, 7.2f}}, Quiet, 0.5f);
    p.Fill({{15, 15}, {8.8f, 15}, {8.8f, 12.6f}, {12.6f, 8.8f}, {15, 8.8f}}, Quiet, 0.5f);
    p.Path({{9.2f, 1.65f}, {14.35f, 1.65f}, {14.35f, 6.8f}}, Ink, kCorner);
    p.Path({{1.65f, 9.2f}, {1.65f, 14.35f}, {6.8f, 14.35f}}, Ink, kCorner);
    p.Dot(8, 8, 2.8f, Mark);
}

void Symmetry(Pen& p) {
    p.Loop({{5.3f, 2.4f}, {5.3f, 13.0f}, {1.1f, 13.0f}}, Ink, 0.4f);
    for (const f32 y : {0.8f, 6.6f, 12.4f})
        p.Path({{8, y}, {8, y + 2.8f}}, Quiet);
    p.Fill({{10, 0.8f}, {10, 13.7f}, {15.7f, 13.7f}}, Mark, 0.8f);
}

void Lattice(Pen& p) {
    for (const f32 x : {1.9f, 7.5f, 13.1f})
        for (const f32 y : {2.9f, 8.5f, 14.1f})
            if (x < 13 || y > 3)
                p.Dot(x, y, 1.4f, Ink);
    p.Dot(12.9f, 3.1f, 2.9f, Mark);
}

void Weld(Pen& p) {
    p.Head({4.1f, 8}, 1, 0, Ink, 2.9f);
    p.Head({11.9f, 8}, -1, 0, Ink, 2.9f);
    p.Dot(8, 8, 2.9f, Mark);
}

void RecomputeNormals(Pen& p) {
    p.Arc(8, 19.6f, 8.4f, 8.4f, 212, 328, Ink);
    p.Path({{8, 9.4f}, {8, 3}}, Mark, 0, 2.0f);
    p.Wedge({8, 0.2f}, 0, -1, Mark, 6.0f, 3.6f);
    p.Curve({{3.2f, 10.2f}, {1.4f, 6.4f}}, Mark, 2.0f);
    p.Curve({{12.8f, 10.2f}, {14.6f, 6.4f}}, Mark, 2.0f);
}

void Smooth(Pen& p) {
    // A hard peak, and the round one it becomes.
    p.Path({{1.0f, 10.2f}, {8, 1.4f}, {15.0f, 10.2f}}, Ink, 0.2f);
    p.Path({{2.6f, 14.8f}, {8, 5.6f}, {13.4f, 14.8f}}, Mark, 5, kBold);
}

void Conform(Pen& p) {
    p.Path({{0.6f, 1.65f}, {15.4f, 1.65f}}, Quiet);
    p.Arc(8, 17, 9.6f, 9.6f, 222, 318, Mark, kBold);
    p.Arc(8, 17, 5.6f, 5.6f, 195, 345, Ink);
}

void SpaceEvenly(Pen& p) {
    for (const f32 x : {2.2f, 8.0f, 13.8f})
        p.Dot(x, 4.2f, 2, Mark);
    p.Path({{1, 11.4f}, {15, 11.4f}}, Ink);
    p.Head({0.4f, 11.4f}, -1, 0, Ink, 2.7f);
    p.Head({15.6f, 11.4f}, 1, 0, Ink, 2.7f);
}

void Circularize(Pen& p) {
    // Square on the one side, round on the other.
    p.Path({{6.4f, 1.65f}, {1.65f, 1.65f}, {1.65f, 14.35f}, {6.4f, 14.35f}}, Ink, 0.3f);
    p.Arc(8, 8, 6.4f, 6.4f, -90, 90, Mark, kBold);
}

void Straighten(Pen& p) {
    p.Path({{0.7f, 7.0f}, {5.0f, 1.6f}, {10.2f, 7.4f}, {15.3f, 2.0f}}, Ink, 0.5f);
    p.Box(0.5f, 11, 15.5f, 14, Mark, 1.5f);
}

void Flow(Pen& p) {
    const auto wave = [&p](f32 y, Tone tone, f32 width) {
        p.Curve({{1.0f, y + 1.2f}, {4.6f, y - 0.9f}, {11.4f, y + 0.9f}, {15.0f, y - 1.2f}}, tone,
                width);
    };
    wave(2.6f, Ink, kLine);
    wave(8, Mark, kBold);
    wave(13.4f, Ink, kLine);
}

void Aim(Pen& p) {
    p.Arc(6, 10, 5.3f, 5.3f, -8, 278, Ink);
    p.Dot(6, 10, 1.7f, Ink);
    p.Path({{15.7f, 0.3f}, {11.4f, 4.6f}}, Mark, 0, 2.1f);
    p.Wedge({8.4f, 7.6f}, -1, 1, Mark, 5.8f, 4.0f);
}

} // namespace whiteout::flakes::ui::icons

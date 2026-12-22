// The UV workspace: seams, laying an island flat, and putting islands in their
// place.

#include "drawings.h"
#include "pen.h"

namespace whiteout::flakes::ui::icons {

using enum Tone;

namespace {

/// Two faces seen from the edge they share, each standing back from it.
void Faces(Pen& p) {
    p.Path({{5.6f, 4.0f}, {1.2f, 1.6f}, {1.2f, 12.0f}, {5.6f, 14.4f}}, Ink);
    p.Path({{10.4f, 4.0f}, {14.8f, 1.6f}, {14.8f, 12.0f}, {10.4f, 14.4f}}, Ink);
}

/// A checker two cells across, by its corner, one cell's size and its rows.
void Checker(Pen& p, f32 x, f32 y, f32 cell, int rows, Tone tone) {
    for (int row = 0; row < rows; ++row) {
        const f32 left = x + cell * static_cast<f32>(row % 2),
                  top = y + cell * static_cast<f32>(row);
        p.Box(left, top, left + cell, top + cell, tone, 0.2f);
    }
}

} // namespace

void SeamMark(Pen& p) {
    Faces(p);
    p.Path({{8, 2.6f}, {8, 16}}, Mark, 0, 2.6f);
}

void SeamClear(Pen& p) {
    // One sheet again, and what is left of the seam across it.
    p.Path({{6.2f, 4.1f},
            {1.2f, 1.6f},
            {1.2f, 11.6f},
            {8, 15.0f},
            {14.8f, 11.6f},
            {14.8f, 1.6f},
            {9.8f, 4.1f}},
           Ink);
    for (const f32 y : {1.4f, 5.6f, 9.8f})
        p.Path({{8, y}, {8, y + 2.4f}}, Mark, 0, 2.4f);
}

void SeamBrush(Pen& p) {
    // Scissors, and the line they cut along.
    p.Ring(2.8f, 3.8f, 2.1f, Ink);
    p.Ring(2.8f, 12.2f, 2.1f, Ink);
    p.Path({{4.5f, 5.1f}, {9.6f, 10.0f}}, Ink, 0, 1.6f);
    p.Path({{4.5f, 10.9f}, {9.6f, 6.0f}}, Ink, 0, 1.6f);
    p.Path({{10.6f, 8}, {16, 8}}, Mark, 0, 3.0f);
}

void AutoSeams(Pen& p) {
    // A ball, and the seams it is sewn along.
    p.Ring(8, 8, 7.3f, Ink);
    p.Arc(-0.6f, 8, 5.6f, 6.0f, -38, 38, Mark, 2.2f);
    p.Arc(16.6f, 8, 5.6f, 6.0f, 142, 218, Mark, 2.2f);
}

void Unwrap(Pen& p) {
    // A box with its four sides folded down.
    p.Frame(4.4f, 4.4f, 11.6f, 11.6f, Ink, 0.6f, 1.6f);
    p.Fill({{4.8f, 3.2f}, {11.2f, 3.2f}, {10.0f, 0.2f}, {6.0f, 0.2f}}, Mark, 0.4f);
    p.Fill({{4.8f, 12.8f}, {11.2f, 12.8f}, {10.0f, 15.8f}, {6.0f, 15.8f}}, Mark, 0.4f);
    p.Fill({{3.2f, 4.8f}, {3.2f, 11.2f}, {0.2f, 10.0f}, {0.2f, 6.0f}}, Mark, 0.4f);
    p.Fill({{12.8f, 4.8f}, {12.8f, 11.2f}, {15.8f, 10.0f}, {15.8f, 6.0f}}, Mark, 0.4f);
}

void Project(Pen& p) {
    // A light, its rays, and the sheet they fall on.
    p.Box(4.8f, 0.6f, 11.2f, 3.8f, Ink, 0.8f);
    p.Path({{4.2f, 5.4f}, {2.2f, 9.6f}}, Ink);
    p.Path({{11.8f, 5.4f}, {13.8f, 9.6f}}, Ink);
    p.Fill({{3.8f, 11.2f}, {15.4f, 11.2f}, {12.2f, 15.4f}, {0.6f, 15.4f}}, Mark, 0.6f);
}

void Pack(Pen& p) {
    // Two pieces, one lying in the other's corner.
    p.Loop({{1.65f, 1.65f},
            {6.0f, 1.65f},
            {6.0f, 10.0f},
            {14.35f, 10.0f},
            {14.35f, 14.35f},
            {1.65f, 14.35f}},
           Ink, 0.7f);
    p.Box(8.6f, 1, 15, 7.4f, Mark);
}

void Orient(Pen& p) {
    p.Loop({{6.2f, 1.0f}, {15.0f, 6.2f}, {9.8f, 15.0f}, {1.0f, 9.8f}}, Ink, 0.8f);
    p.Box(5.4f, 5.4f, 10.6f, 10.6f, Mark);
}

void Rectify(Pen& p) {
    p.Curve({{1.4f, 1.6f},
             {8, 3.0f},
             {14.6f, 1.2f},
             {13.4f, 8},
             {14.8f, 14.8f},
             {8, 13.4f},
             {1.2f, 14.4f},
             {2.4f, 8},
             {1.4f, 1.6f}},
            Ink);
    p.Box(5.2f, 5.4f, 10.8f, 10.6f, Mark);
}

void Align(Pen& p) {
    p.Path({{1.7f, 0.8f}, {1.7f, 15.2f}}, Ink);
    p.Frame(4.2f, 1.9f, 15.4f, 7.1f, Ink, 0.8f);
    p.Box(4.2f, 9.0f, 11.4f, 14.0f, Mark);
}

void FlipIsland(Pen& p) {
    // The piece turned over the line, and where it lay.
    p.Path({{8, 0.6f}, {8, 15.4f}}, Ink);
    p.Loop({{5.1f, 3.4f}, {5.1f, 12.6f}, {1.1f, 8}}, Quiet, 0.5f);
    p.Fill({{10.2f, 2.4f}, {10.2f, 13.6f}, {15.8f, 8}}, Mark, 0.8f);
}

void DensityMatch(Pen& p) {
    Checker(p, 0.6f, 1.0f, 3.5f, 4, Ink);
    Checker(p, 8.6f, 1.0f, 3.5f, 4, Mark);
}

void DensitySet(Pen& p) {
    // One cell, and the length that is set for it.
    Checker(p, 3.6f, 0.4f, 4.4f, 2, Ink);
    p.Path({{4, 13.4f}, {12, 13.4f}}, Mark, 0, 2.0f);
    p.Wedge({0.4f, 13.4f}, -1, 0, Mark, 5.2f, 3.6f);
    p.Wedge({15.6f, 13.4f}, 1, 0, Mark, 5.2f, 3.6f);
}

void Overlaps(Pen& p) {
    p.Frame(1, 1, 10.4f, 10.4f, Quiet);
    p.Frame(5.6f, 5.6f, 15, 15, Quiet);
    p.Box(5.6f, 5.6f, 10.4f, 10.4f, Ink, 0.4f);
}

void Transform(Pen& p) {
    // The box a drag takes by its corners, and turns by its knob.
    p.Path({{5.0f, 6.0f}, {11.0f, 6.0f}}, Ink);
    p.Path({{5.0f, 14.0f}, {11.0f, 14.0f}}, Ink);
    p.Path({{2.0f, 9.0f}, {2.0f, 11.0f}}, Ink);
    p.Path({{14.0f, 9.0f}, {14.0f, 11.0f}}, Ink);
    p.Path({{8, 6.0f}, {8, 3.0f}}, Ink);
    p.Dot(8, 1.8f, 1.7f, Ink);
    for (const f32 x : {0.4f, 12.4f})
        for (const f32 y : {4.4f, 12.4f})
            p.Box(x, y, x + 3.2f, y + 3.2f, Mark, 0.5f);
}

} // namespace whiteout::flakes::ui::icons

// The strip under the view cube, and the spaces a gizmo can stand in. All ink:
// they turn the view and never the model.

#include "drawings.h"
#include "pen.h"

#include <cmath>

namespace whiteout::flakes::ui::icons {

using enum Tone;

namespace {

/// The four corners of a view, round what it is to show.
void Corners(Pen& p) {
    constexpr f32 lo = 1.1f, hi = 14.9f, arm = 3.6f;
    p.Path({{lo, lo + arm}, {lo, lo}, {lo + arm, lo}}, Ink, kCorner);
    p.Path({{hi - arm, lo}, {hi, lo}, {hi, lo + arm}}, Ink, kCorner);
    p.Path({{hi, hi - arm}, {hi, hi}, {hi - arm, hi}}, Ink, kCorner);
    p.Path({{lo + arm, hi}, {lo, hi}, {lo, hi - arm}}, Ink, kCorner);
}

/// A path round the middle, tipped up to the right, open where its head comes
/// round to its start.
void Round(Pen& p, Tone tone) {
    constexpr f32 kFrom = 0.36f, kSpan = 4.85f;
    const f32 along = std::cos(-0.34f), up = std::sin(-0.34f);
    Pt at[21];
    for (int i = 0; i < 21; ++i) {
        const f32 a = kFrom + kSpan * static_cast<f32>(i) / 20.0f;
        const f32 x = std::cos(a) * 7.5f, y = std::sin(a) * 4.9f;
        at[i] = {8 + x * along - y * up, 8.7f + x * up + y * along};
    }
    p.Curve(at, tone);
    p.Head({at[20].x + 0.9f, at[20].y - 0.1f}, 1, -0.06f, tone, 2.6f);
}

} // namespace

void Extents(Pen& p) {
    Corners(p);
    p.Fill({{8, 3.4f}, {11.6f, 5.4f}, {8, 7.4f}, {4.4f, 5.4f}}, Ink, 0.3f);
    p.Fill({{4.0f, 6.4f}, {7.5f, 8.4f}, {7.5f, 12.6f}, {4.0f, 10.5f}}, Ink, 0.3f);
    p.Fill({{12.0f, 6.4f}, {8.5f, 8.4f}, {8.5f, 12.6f}, {12.0f, 10.5f}}, Ink, 0.3f);
}

void FrameSelected(Pen& p) {
    Corners(p);
    p.Fill({{8, 4.0f}, {12, 8}, {8, 12}, {4, 8}}, Ink, 0.5f);
}

void Home(Pen& p) {
    p.Path({{0.8f, 7.6f}, {8, 1.3f}, {15.2f, 7.6f}}, Ink, 0.5f);
    p.Path({{3.0f, 7.6f}, {3.0f, 14.6f}, {13.0f, 14.6f}, {13.0f, 7.6f}}, Ink, 0.9f);
    p.Path({{6.3f, 14.4f}, {6.3f, 10.0f}, {9.7f, 10.0f}, {9.7f, 14.4f}}, Ink, 0.4f);
}

void Orbit(Pen& p) {
    Round(p, Ink);
    p.Dot(8, 8.8f, 1.9f, Ink);
}

void OrbitSelected(Pen& p) {
    Round(p, Quiet);
    p.Fill({{8, 5.6f}, {11.2f, 8.8f}, {8, 12.0f}, {4.8f, 8.8f}}, Ink, 0.4f);
}

void Pan(Pen& p) {
    p.Path({{5.4f, 3.0f}, {5.4f, 10}}, Ink, 0, 2.0f);
    p.Path({{8.3f, 0.8f}, {8.3f, 10}}, Ink, 0, 2.0f);
    p.Path({{11.2f, 1.8f}, {11.2f, 10}}, Ink, 0, 2.0f);
    p.Path({{14.1f, 4.0f}, {14.1f, 11}}, Ink, 0, 2.0f);
    p.Path({{1.0f, 7.6f}, {5.4f, 12.4f}}, Ink, 0, 2.2f);
    p.Fill(
        {{4.6f, 9.0f}, {15.1f, 9.0f}, {15.1f, 11.6f}, {12.4f, 15.5f}, {7.2f, 15.5f}, {4.4f, 12.2f}},
        Ink, 1.4f);
}

void Zoom(Pen& p) {
    p.Ring(6.5f, 6.5f, 5.5f, Ink);
    p.Path({{10.6f, 10.6f}, {15.6f, 15.6f}}, Ink, 0, 2.2f);
}

void Perspective(Pen& p) {
    p.Path({{8, 2.9f}, {8, 13.6f}}, Quiet);
    p.Path({{2.8f, 7.4f}, {13.2f, 7.4f}}, Quiet);
    p.Loop({{4.6f, 2.6f}, {11.4f, 2.6f}, {15.1f, 13.6f}, {0.9f, 13.6f}}, Ink, 0.7f);
}

void Orthographic(Pen& p) {
    p.Path({{9.8f, 2.9f}, {6.2f, 13.4f}}, Quiet);
    p.Path({{3.0f, 8}, {13.0f, 8}}, Quiet);
    p.Loop({{4.9f, 2.6f}, {15.0f, 2.6f}, {11.1f, 13.6f}, {1.0f, 13.6f}}, Ink, 0.7f);
}

void SpaceLocal(Pen& p) {
    p.Fill({{6.9f, 9.8f}, {11.4f, 7.7f}, {9.3f, 3.2f}, {4.8f, 5.3f}}, Quiet, 0.6f);
    p.Path({{2.2f, 5.0f}, {5.8f, 12.9f}, {13.5f, 9.3f}}, Ink, 0.2f);
    p.Head({1.4f, 2.8f}, -0.42f, -0.91f, Ink, 2.5f);
    p.Head({15.4f, 8.4f}, 0.91f, -0.42f, Ink, 2.5f);
}

void SpaceParent(Pen& p) {
    p.Path({{5.0f, 9.8f}, {10.4f, 13.4f}}, Quiet);
    p.Dot(12.2f, 13.6f, 2.0f, Quiet);
    p.Dot(3.4f, 8.6f, 2.2f, Ink);
    p.Arrow({3.4f, 8}, {3.4f, 0.3f}, Ink);
    p.Arrow({4, 8.6f}, {15.4f, 8.6f}, Ink);
}

void SpaceWorld(Pen& p) {
    p.Arc(8, 8, 3.1f, 7.0f, 0, 360, Quiet, 1.2f);
    p.Path({{1.4f, 8}, {14.6f, 8}}, Quiet, 0, 1.2f);
    p.Ring(8, 8, 7.2f, Ink);
}

void SpaceView(Pen& p) {
    p.Frame(0.6f, 0.8f, 15.4f, 12.6f, Ink);
    p.Path({{4.6f, 15.1f}, {11.4f, 15.1f}}, Ink);
    p.Path({{4.6f, 4.4f}, {4.6f, 9.4f}, {10.6f, 9.4f}}, Ink, 0.2f);
    p.Head({4.6f, 3.2f}, 0, -1, Ink, 1.6f);
    p.Head({12.0f, 9.4f}, 1, 0, Ink, 1.6f);
}

void PlacePoint(Pen& p) {
    p.Arc(8, 6.2f, 5.4f, 5.4f, 148, 392, Ink);
    p.Path({{3.4f, 9.0f}, {8, 15.2f}, {12.6f, 9.0f}}, Ink, 0.6f);
    p.Dot(8, 6.2f, 2.4f, Mark);
}

void CameraAdd(Pen& p) {
    p.Plus(5.6f, 3.4f, Mark, 2.9f);
    p.Frame(0.6f, 7.4f, 10.8f, 15.4f, Ink);
    p.Path({{10.6f, 10.0f}, {15.1f, 7.8f}, {15.1f, 15.0f}, {10.6f, 12.8f}}, Ink, 0.5f);
}

void Level(Pen& p) {
    p.Frame(0.4f, 3.4f, 15.6f, 12.6f, Ink, 4.4f);
    for (const f32 x : {3.7f, 12.3f})
        p.Path({{x, 4.6f}, {x, 11.4f}}, Ink);
    p.Dot(8, 8, 2.4f, Mark);
}

} // namespace whiteout::flakes::ui::icons

// Keys and the curves through them: the timeline's, the Curve Editor's, and what
// else the Animations and Nodes workspaces have. A key is a diamond where the
// timeline draws one and a dot where the graph does.

#include "drawings.h"
#include "pen.h"

namespace whiteout::flakes::ui::icons {

using enum Tone;

namespace {

void Key(Pen& p, f32 x, f32 y, f32 reach, Tone tone) {
    p.Fill({{x, y - reach}, {x + reach, y}, {x, y + reach}, {x - reach, y}}, tone, 0.6f);
}

/// The same in outline.
void Slot(Pen& p, f32 x, f32 y, f32 reach, Tone tone) {
    const f32 r = reach - 0.9f;
    p.Loop({{x, y - r}, {x + r, y}, {x, y + r}, {x - r, y}}, tone, 0.5f);
}

/// A motion, over what is done with it.
void Motion(Pen& p) {
    p.Curve({{0.7f, 6.4f}, {2.6f, 2.2f}, {5.2f, 1.4f}, {8, 4.0f}, {10.8f, 6.6f}, {13.4f, 5.8f}, {15.3f, 1.6f}}, Ink);
}

} // namespace

void Curve(Pen& p) {
    p.Curve({{0.9f, 14.6f}, {4.4f, 13.0f}, {8, 8}, {11.6f, 3.0f}, {15.1f, 1.4f}}, Ink, 1.6f);
    p.Dot(8, 8, 2.5f, Ink);
}

void MoveKeys(Pen& p) {
    Key(p, 8, 8, 4.2f, Mark);
    p.Head({8, 0.3f}, 0, -1, Ink, 2.4f);
    p.Head({15.7f, 8}, 1, 0, Ink, 2.4f);
    p.Head({8, 15.7f}, 0, 1, Ink, 2.4f);
    p.Head({0.3f, 8}, -1, 0, Ink, 2.4f);
}

void MoveKeysTime(Pen& p) {
    Key(p, 8, 8, 4.4f, Mark);
    p.Head({0.4f, 8}, -1, 0, Ink, 3.2f);
    p.Head({15.6f, 8}, 1, 0, Ink, 3.2f);
}

void MoveKeysValue(Pen& p) {
    Key(p, 8, 8, 4.4f, Mark);
    p.Head({8, 0.4f}, 0, -1, Ink, 3.2f);
    p.Head({8, 15.6f}, 0, 1, Ink, 3.2f);
}

void AddKey(Pen& p) {
    Slot(p, 5.8f, 5.8f, 5.8f, Ink);
    p.Plus(12.4f, 12.4f, Mark, 3.4f);
}

void CopyKey(Pen& p) {
    p.Path({{4.6f, 9.8f}, {1.0f, 6.0f}, {6.0f, 1.0f}, {9.8f, 4.6f}}, Ink, 0.5f);
    Key(p, 10.6f, 10.6f, 5.1f, Mark);
}

void MulticopyKeys(Pen& p) {
    Slot(p, 3.4f, 4.0f, 3.6f, Ink);
    Key(p, 7.0f, 11.0f, 3.2f, Mark);
    Key(p, 12.8f, 11.0f, 3.2f, Mark);
}

void ScaleTime(Pen& p) {
    Key(p, 2.9f, 3.6f, 2.8f, Ink);
    Key(p, 13.1f, 3.6f, 2.8f, Ink);
    p.Path({{4, 11.6f}, {12, 11.6f}}, Mark, 0, 2.0f);
    p.Wedge({0.3f, 11.6f}, -1, 0, Mark, 6.0f, 3.8f);
    p.Wedge({15.7f, 11.6f}, 1, 0, Mark, 6.0f, 3.8f);
}

void ScaleValues(Pen& p) {
    Key(p, 3.6f, 2.9f, 2.8f, Ink);
    Key(p, 3.6f, 13.1f, 2.8f, Ink);
    p.Path({{11.6f, 4}, {11.6f, 12}}, Mark, 0, 2.0f);
    p.Wedge({11.6f, 0.3f}, 0, -1, Mark, 6.0f, 3.8f);
    p.Wedge({11.6f, 15.7f}, 0, 1, Mark, 6.0f, 3.8f);
}

void TangentSmooth(Pen& p) {
    p.Dot(8, 8, 2.5f, Ink);
    p.Curve({{1.2f, 13.4f}, {3.4f, 13.0f}, {5.3f, 11.2f}}, Mark, 2.2f);
    p.Curve({{10.7f, 4.8f}, {12.6f, 3.0f}, {14.8f, 2.6f}}, Mark, 2.2f);
}

void TangentFlat(Pen& p) {
    // The handle lies level on top of the curve.
    p.Path({{1.4f, 4.0f}, {14.6f, 4.0f}}, Ink);
    p.Dot(8, 4.0f, 2.5f, Ink);
    p.Arc(8, 15.6f, 6.6f, 7.0f, 190, 350, Mark, 2.2f);
}

void TangentLinear(Pen& p) {
    p.Dot(8, 11.9f, 2.5f, Ink);
    p.Path({{1.2f, 2.0f}, {5.7f, 8.8f}}, Mark, 0, 2.2f);
    p.Path({{10.3f, 8.8f}, {14.8f, 2.0f}}, Mark, 0, 2.2f);
}

void FrameKeys(Pen& p) {
    constexpr f32 lo = 1.1f, hi = 14.9f, arm = 3.4f;
    p.Path({{lo, lo + arm}, {lo, lo}, {lo + arm, lo}}, Ink, kCorner);
    p.Path({{hi - arm, lo}, {hi, lo}, {hi, lo + arm}}, Ink, kCorner);
    p.Path({{hi, hi - arm}, {hi, hi}, {hi - arm, hi}}, Ink, kCorner);
    p.Path({{lo + arm, hi}, {lo, hi}, {lo, hi - arm}}, Ink, kCorner);
    p.Curve({{3.6f, 11.4f}, {5.8f, 10.8f}, {8, 8}, {10.2f, 5.2f}, {12.4f, 4.6f}}, Ink, 2.0f);
}

void KeyedOnly(Pen& p) {
    Key(p, 8, 8, 7.4f, Ink);
}

void KeyProperties(Pen& p) {
    Key(p, 4.2f, 4.4f, 4.0f, Ink);
    p.Path({{10.4f, 2.6f}, {15.4f, 2.6f}}, Ink);
    p.Path({{10.4f, 6.4f}, {15.4f, 6.4f}}, Ink);
    p.Path({{0.6f, 11.0f}, {15.4f, 11.0f}}, Ink);
    p.Path({{0.6f, 14.6f}, {10.4f, 14.6f}}, Ink);
}

void Switch(Pen& p) {
    p.Arrow({0.8f, 4.4f}, {15.4f, 4.4f}, Ink, 3.4f);
    p.Arrow({15.2f, 11.6f}, {0.6f, 11.6f}, Ink, 3.4f);
}

void Sequences(Pen& p) {
    p.Box(0.6f, 1.2f, 7.4f, 4.8f, Ink, 0.9f);
    p.Box(4.6f, 6.2f, 11.4f, 9.8f, Ink, 0.9f);
    p.Box(8.6f, 11.2f, 15.4f, 14.8f, Ink, 0.9f);
}

void Purge(Pen& p) {
    // A broom, and what it sweeps away.
    p.Path({{14.6f, 0.8f}, {11.4f, 6.0f}}, Ink, 0, 1.8f);
    p.Loop({{8.2f, 6.2f}, {14.2f, 8.2f}, {14.6f, 14.6f}, {5.6f, 14.6f}}, Ink, 0.8f);
    p.Path({{10.0f, 11.2f}, {10.0f, 14.4f}}, Ink);
    p.Dot(1.9f, 13.4f, 1.7f, Mark);
    p.Dot(2.6f, 8.6f, 1.4f, Mark);
}

void Add(Pen& p) {
    p.Path({{0.6f, 2.0f}, {15.4f, 2.0f}}, Ink);
    p.Path({{0.6f, 7.0f}, {7.0f, 7.0f}}, Ink);
    p.Path({{0.6f, 12.0f}, {7.0f, 12.0f}}, Ink);
    p.Plus(12.0f, 10.6f, Mark, 3.9f);
}

void TPose(Pen& p) {
    p.Dot(8, 2.2f, 2.0f, Ink);
    p.Path({{0.6f, 6.4f}, {15.4f, 6.4f}}, Ink, 0, 2.0f);
    p.Path({{8, 6.4f}, {8, 10.4f}}, Ink, 0, 3.4f);
    p.Path({{7.2f, 9.8f}, {6.2f, 15.8f}}, Ink, 0, 2.0f);
    p.Path({{8.8f, 9.8f}, {9.8f, 15.8f}}, Ink, 0, 2.0f);
}

void Rigging(Pen& p) {
    // The joint lifted off its place, and the bone left lying where it was.
    p.Ring(3.9f, 12.2f, 2.5f, Ink);
    p.Path({{7.0f, 12.2f}, {12.0f, 12.2f}}, Ink, 0, 1.6f);
    p.Dot(13.3f, 12.2f, 2.4f, Ink);
    p.Dot(3.9f, 4.0f, 3.5f, Mark);
}

void Bake(Pen& p) {
    Motion(p);
    for (const f32 x : {2.9f, 8.0f, 13.1f})
        p.Fill({{x, 9.0f}, {x + 2.5f, 12.2f}, {x, 15.4f}, {x - 2.5f, 12.2f}}, Mark, 0.4f);
}

void Unbake(Pen& p) {
    Motion(p);
    p.Box(2.6f, 11.6f, 13.4f, 14.6f, Mark, 1.2f);
}

void AtPlayhead(Pen& p) {
    p.Fill({{4.8f, 0.4f}, {11.2f, 0.4f}, {11.2f, 3.0f}, {8, 6.2f}, {4.8f, 3.0f}}, Ink, 0.5f);
    p.Path({{0.6f, 11.8f}, {3.0f, 11.8f}}, Ink);
    p.Path({{13.0f, 11.8f}, {15.4f, 11.8f}}, Ink);
    p.Fill({{8, 8.0f}, {11.8f, 11.8f}, {8, 15.6f}, {4.2f, 11.8f}}, Mark);
}

void FitSpan(Pen& p) {
    // From stop to stop, and the bar that fills it.
    p.Path({{1.3f, 0.8f}, {1.3f, 7.4f}}, Ink);
    p.Path({{14.7f, 0.8f}, {14.7f, 7.4f}}, Ink);
    p.Path({{3.8f, 4.1f}, {12.2f, 4.1f}}, Ink);
    p.Head({3.2f, 4.1f}, -1, 0, Ink, 2.2f);
    p.Head({12.8f, 4.1f}, 1, 0, Ink, 2.2f);
    p.Box(0.6f, 9.8f, 15.4f, 14.8f, Mark);
}

} // namespace whiteout::flakes::ui::icons

// A timeline's buttons. All ink, and solid, which is how every player draws them.

#include "drawings.h"
#include "pen.h"

namespace whiteout::flakes::ui::icons {

using enum Tone;

namespace {

/// A solid triangle pointing at @p tip, its back @p length behind it.
void Triangle(Pen& p, f32 tip, f32 length, f32 half) {
    p.Fill({{tip, 8}, {tip + length, 8 - half}, {tip + length, 8 + half}}, Ink, 0.7f);
}

void Key(Pen& p, f32 x) {
    p.Fill({{x, 1.8f}, {x + 4.2f, 8}, {x, 14.2f}, {x - 4.2f, 8}}, Ink, 0.6f);
}

} // namespace

void Play(Pen& p) {
    Triangle(p, 15.4f, -12.6f, 7.4f);
}

void Pause(Pen& p) {
    p.Box(2.4f, 1, 6.2f, 15, Ink, 0.9f);
    p.Box(9.8f, 1, 13.6f, 15, Ink, 0.9f);
}

void Stop(Pen& p) {
    p.Box(2.6f, 2.6f, 13.4f, 13.4f, Ink, 1.1f);
}

void GoStart(Pen& p) {
    p.Box(0.6f, 2, 2.8f, 14, Ink, 0.7f);
    Triangle(p, 3.4f, 6.2f, 6.0f);
    Triangle(p, 9.4f, 6.2f, 6.0f);
}

void GoEnd(Pen& p) {
    p.Box(13.2f, 2, 15.4f, 14, Ink, 0.7f);
    Triangle(p, 12.6f, -6.2f, 6.0f);
    Triangle(p, 6.6f, -6.2f, 6.0f);
}

void StepBack(Pen& p) {
    Triangle(p, 1.2f, 9.4f, 7.0f);
    p.Box(12.0f, 1, 14.8f, 15, Ink, 0.8f);
}

void StepForward(Pen& p) {
    p.Box(1.2f, 1, 4.0f, 15, Ink, 0.8f);
    Triangle(p, 14.8f, -9.4f, 7.0f);
}

void PrevKey(Pen& p) {
    Triangle(p, 0.2f, 6.2f, 5.4f);
    Key(p, 11.6f);
}

void NextKey(Pen& p) {
    Triangle(p, 15.8f, -6.2f, 5.4f);
    Key(p, 4.4f);
}

void Loop(Pen& p) {
    p.Path({{1.1f, 8.4f}, {1.1f, 4.0f}, {13.8f, 4.0f}}, Ink, 3.2f);
    p.Head({14.9f, 4.0f}, 1, 0, Ink, 2.9f);
    p.Path({{14.9f, 7.6f}, {14.9f, 12.0f}, {2.2f, 12.0f}}, Ink, 3.2f);
    p.Head({1.1f, 12.0f}, -1, 0, Ink, 2.9f);
}

void Magnet(Pen& p) {
    for (const f32 x : {1.0f, 11.4f}) {
        p.Box(x, 0.8f, x + 3.6f, 3.6f, Ink, 0.4f);
        p.Box(x, 5.0f, x + 3.6f, 8.6f, Ink, 0.4f);
    }
    p.Path({{2.8f, 5.6f}, {2.8f, 13.4f}, {13.2f, 13.4f}, {13.2f, 5.6f}}, Ink, 5.2f, 3.6f);
}

void Gamepad(Pen& p) {
    p.Loop({{3.4f, 3.1f},
            {12.6f, 3.1f},
            {14.2f, 5.0f},
            {15.3f, 12.4f},
            {13.2f, 13.6f},
            {10.4f, 10.7f},
            {5.6f, 10.7f},
            {2.8f, 13.6f},
            {0.7f, 12.4f},
            {1.8f, 5.0f}},
           Ink, 1.3f);
    p.Path({{5.4f, 4.9f}, {5.4f, 8.9f}}, Ink);
    p.Path({{3.4f, 6.9f}, {7.4f, 6.9f}}, Ink);
    p.Dot(11.0f, 6.9f, 1.3f, Ink);
}

} // namespace whiteout::flakes::ui::icons

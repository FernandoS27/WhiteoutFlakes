// What a brush does under its ring, and how its strength falls off to the rim.

#include "drawings.h"
#include "pen.h"

namespace whiteout::flakes::ui::icons {

using enum Tone;

namespace {

void Brush(Pen& p) {
    p.Ring(8, 8, 7.2f, Quiet);
}

void Axes(Pen& p) {
    p.Path({{1.65f, 0.6f}, {1.65f, 14.35f}, {15.4f, 14.35f}}, Ink, 0.9f);
}

} // namespace

void BrushAdd(Pen& p) {
    Brush(p);
    p.Plus(8, 8, Mark, 4.0f);
}

void BrushSubtract(Pen& p) {
    Brush(p);
    p.Box(3.8f, 6.6f, 12.2f, 9.4f, Mark, 1.0f);
}

void BrushSet(Pen& p) {
    Brush(p);
    p.Box(4.2f, 4.6f, 11.8f, 7.0f, Mark, 0.8f);
    p.Box(4.2f, 9.0f, 11.8f, 11.4f, Mark, 0.8f);
}

void BrushSmooth(Pen& p) {
    Brush(p);
    p.Curve({{3.6f, 9.6f}, {6.0f, 6.1f}, {10.0f, 9.9f}, {12.4f, 6.4f}}, Mark, kBold);
}

void BrushSharpen(Pen& p) {
    Brush(p);
    p.Path({{4.3f, 11.0f}, {8, 4.4f}, {11.7f, 11.0f}}, Mark, 0, kBold);
}

void FalloffSmooth(Pen& p) {
    Axes(p);
    p.Curve({{4.2f, 2.4f}, {7.0f, 3.6f}, {10.6f, 10.0f}, {15.0f, 11.6f}}, Mark, kBold);
}

void FalloffLinear(Pen& p) {
    Axes(p);
    p.Path({{4.2f, 1.6f}, {14.6f, 11.8f}}, Mark, 0, kBold);
}

void FalloffConstant(Pen& p) {
    Axes(p);
    p.Path({{4.2f, 3.0f}, {12.0f, 3.0f}, {12.0f, 12.2f}}, Mark, 0.6f, kBold);
}

} // namespace whiteout::flakes::ui::icons

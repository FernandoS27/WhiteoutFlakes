// Joints: two bodies in ink, and how the one moves on the other as the mark.

#include "drawings.h"
#include "pen.h"

namespace whiteout::flakes::ui::icons {

using enum Tone;

void ConeTwist(Pen& p) {
    p.Path({{2.4f, 7.0f}, {8, 15.3f}, {13.6f, 7.0f}}, Ink, 0.4f);
    p.Arc(7.8f, 3.4f, 6.2f, 2.3f, 60, 330, Mark, 2.0f);
    p.Wedge({14.2f, 5.4f}, 0.2f, 1, Mark, 4.8f, 3.4f);
}

void JointHinge(Pen& p) {
    p.Ring(3.0f, 13.0f, 2.3f, Ink);
    p.Path({{6.4f, 13.0f}, {15.4f, 13.0f}}, Ink, 0, 1.8f);
    p.Path({{3.0f, 9.6f}, {3.0f, 0.6f}}, Ink, 0, 1.8f);
    p.Arc(3.0f, 13.0f, 9.0f, 9.0f, -68, -22, Mark, 2.2f);
}

void JointBall(Pen& p) {
    // A ball in the cup of one body, on the rod of the other.
    p.Arc(8.6f, 7.4f, 5.6f, 5.6f, 60, 210, Ink);
    p.Path({{4.2f, 11.8f}, {0.8f, 15.2f}}, Ink, 0, 1.8f);
    p.Path({{11.8f, 4.2f}, {15.2f, 0.8f}}, Ink, 0, 1.8f);
    p.Dot(8.6f, 7.4f, 3.0f, Mark);
}

void JointWeld(Pen& p) {
    p.Frame(0.4f, 3.6f, 5.4f, 12.4f, Ink, 0.8f);
    p.Frame(10.6f, 3.6f, 15.6f, 12.4f, Ink, 0.8f);
    p.Path({{8, 2.0f}, {8, 14.0f}}, Mark, 0, 2.8f);
}

void JointSlider(Pen& p) {
    p.Path({{0.6f, 11.9f}, {3.6f, 11.9f}}, Ink);
    p.Path({{12.4f, 11.9f}, {15.4f, 11.9f}}, Ink);
    p.Frame(4.4f, 8.4f, 11.6f, 15.4f, Ink, 0.8f);
    p.Path({{4, 3.6f}, {12, 3.6f}}, Mark, 0, 2.0f);
    p.Wedge({0.3f, 3.6f}, -1, 0, Mark, 6.0f, 3.8f);
    p.Wedge({15.7f, 3.6f}, 1, 0, Mark, 6.0f, 3.8f);
}

void JointDistance(Pen& p) {
    p.Dot(2.0f, 14.0f, 1.9f, Ink);
    p.Dot(14.0f, 2.0f, 1.9f, Ink);
    p.Path({{4.6f, 11.4f}, {4.4f, 7.4f}, {8.6f, 11.6f}, {7.4f, 4.4f}, {11.6f, 8.6f}, {11.4f, 4.6f}},
           Mark, 0.3f, 1.8f);
}

} // namespace whiteout::flakes::ui::icons

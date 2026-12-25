// What can be so about a node or a mesh: seen, locked, on its own. All ink.

#include "drawings.h"
#include "pen.h"

namespace whiteout::flakes::ui::icons {

using enum Tone;

void Visible(Pen& p) {
    p.Arc(8, 11.0f, 7.9f, 7.9f, 203, 337, Ink);
    p.Arc(8, 5.0f, 7.9f, 7.9f, 23, 157, Ink);
    p.Dot(8, 8, 2.4f, Ink);
}

void Hidden(Pen& p) {
    p.Arc(8, 11.0f, 7.9f, 7.9f, 203, 285, Quiet);
    p.Arc(8, 11.0f, 7.9f, 7.9f, 313, 337, Quiet);
    p.Arc(8, 5.0f, 7.9f, 7.9f, 23, 105, Quiet);
    p.Arc(8, 5.0f, 7.9f, 7.9f, 133, 157, Quiet);
    p.Path({{2.0f, 14.0f}, {14.0f, 2.0f}}, Ink, 0, 1.7f);
}

void Padlock(Pen& p) {
    p.Path({{4.4f, 7.4f}, {4.4f, 1.0f}, {11.6f, 1.0f}, {11.6f, 7.4f}}, Ink, 3.6f);
    p.Frame(1.6f, 6.8f, 14.4f, 15.6f, Ink);
    p.Dot(8, 11.2f, 1.5f, Ink);
}

void Unlocked(Pen& p) {
    // Its shackle swung out over the side.
    p.Path({{8.2f, 7.4f}, {8.2f, 1.0f}, {14.9f, 1.0f}, {14.9f, 6.2f}}, Ink, 3.3f);
    p.Frame(0.6f, 6.8f, 11.6f, 15.6f, Ink);
    p.Dot(6.1f, 11.2f, 1.5f, Ink);
}

void SeeThrough(Pen& p) {
    // The near one is glass.
    p.Box(5.8f, 5.8f, 15, 15, Quiet, 1.1f);
    p.Frame(1, 1, 10.4f, 10.4f, Ink);
}

void Isolate(Pen& p) {
    p.Box(4.4f, 4.4f, 11.6f, 11.6f, Ink, 1.0f);
    for (const f32 x : {1.9f, 14.1f})
        for (const f32 y : {1.9f, 14.1f})
            p.Dot(x, y, 1.6f, Quiet);
}

void Nothing(Pen& p) {
    p.Ring(8, 8, 6.6f, Quiet);
    p.Path({{3.4f, 12.6f}, {12.6f, 3.4f}}, Ink, 0, 1.7f);
}

} // namespace whiteout::flakes::ui::icons

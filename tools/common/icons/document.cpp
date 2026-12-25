// Files, undo and the tools every workspace has. All ink: none of them acts on
// the model.

#include "drawings.h"
#include "pen.h"

#include <cmath>

namespace whiteout::flakes::ui::icons {

using enum Tone;

void Open(Pen& p) {
    // One line: the back of the folder with its tab, then the front leaning out.
    p.Path({{13.2f, 7},
            {13.2f, 4.7f},
            {7.6f, 4.7f},
            {5.8f, 2.7f},
            {1.65f, 2.7f},
            {1.65f, 13.3f},
            {12.9f, 13.3f},
            {15.3f, 6.9f},
            {4.7f, 6.9f},
            {2.3f, 12.9f}},
           Ink, 1.0f);
}

void Save(Pen& p) {
    p.Loop({{1.65f, 1.65f}, {11.3f, 1.65f}, {14.35f, 4.7f}, {14.35f, 14.35f}, {1.65f, 14.35f}}, Ink,
           kCorner);
    p.Path({{5.0f, 2}, {5.0f, 5.7f}, {10.2f, 5.7f}, {10.2f, 2}}, Ink, 0.4f);
    p.Path({{4.6f, 14}, {4.6f, 9.5f}, {11.4f, 9.5f}, {11.4f, 14}}, Ink, 0.4f);
}

void Export(Pen& p) {
    p.Path({{1.65f, 10.5f}, {1.65f, 14.35f}, {14.35f, 14.35f}, {14.35f, 10.5f}}, Ink, kCorner);
    p.Arrow({8, 11}, {8, 0.6f}, Ink, 3.6f);
}

void Frames(Pen& p) {
    p.Path({{5, 1.65f}, {14.35f, 1.65f}, {14.35f, 11}}, Quiet, kCorner);
    p.Frame(1, 5, 11, 15, Ink);
}

void Restart(Pen& p) {
    p.Arc(8, 8.3f, 6.3f, 6.3f, 5, 325, Ink);
    p.Path({{14.35f, 0.9f}, {14.35f, 5.3f}, {9.9f, 5.3f}}, Ink, 0.2f);
}

void Undo(Pen& p) {
    p.Path({{1.4f, 5.7f}, {14.5f, 5.7f}, {14.5f, 14.0f}, {6.5f, 14.0f}}, Ink, 4.1f);
    p.Head({0.7f, 5.7f}, -1, 0, Ink, 3.8f);
}

void Redo(Pen& p) {
    p.Path({{14.6f, 5.7f}, {1.5f, 5.7f}, {1.5f, 14.0f}, {9.5f, 14.0f}}, Ink, 4.1f);
    p.Head({15.3f, 5.7f}, 1, 0, Ink, 3.8f);
}

void Storage(Pen& p) {
    p.Arc(8, 3.2f, 5.7f, 2.2f, 0, 360, Ink);
    p.Path({{2.3f, 3.2f}, {2.3f, 12.8f}}, Ink);
    p.Path({{13.7f, 3.2f}, {13.7f, 12.8f}}, Ink);
    for (const f32 y : {8.0f, 12.8f})
        p.Arc(8, y, 5.7f, 2.2f, 0, 180, Ink);
}

void Settings(Pen& p) {
    // Six teeth: more of them close up at 16 pixels, and spokes make a sun of it.
    constexpr f32 kTurn = 3.14159265f / 180.0f;
    Pt cog[24];
    for (int i = 0; i < 24; ++i) {
        const int corner = i % 4;
        const f32 from = corner == 0 ? -19.0f : corner == 1 ? -11.0f : corner == 2 ? 11.0f : 19.0f;
        const f32 a = (60.0f * static_cast<f32>(i / 4) - 90.0f + from) * kTurn;
        const f32 r = corner == 1 || corner == 2 ? 7.2f : 5.3f;
        cog[i] = {8 + std::cos(a) * r, 8 + std::sin(a) * r};
    }
    p.Loop(cog, Ink, 0.8f);
    p.Ring(8, 8, 2.1f, Ink);
}

void Pointer(Pen& p) {
    p.Fill({{3, 0.6f},
            {3, 13.4f},
            {6.2f, 10.5f},
            {8.2f, 15.2f},
            {10.4f, 14.2f},
            {8.4f, 9.7f},
            {12.8f, 9.4f}},
           Ink, 0.5f);
}

void File(Pen& p) {
    p.Loop({{2.65f, 0.65f}, {9.2f, 0.65f}, {13.35f, 4.8f}, {13.35f, 15.35f}, {2.65f, 15.35f}}, Ink,
           1.1f);
    p.Path({{8.6f, 1.0f}, {8.6f, 5.4f}, {13.0f, 5.4f}}, Ink, 0.4f);
    p.Path({{5.2f, 8.8f}, {10.8f, 8.8f}}, Ink);
    p.Path({{5.2f, 11.9f}, {10.8f, 11.9f}}, Ink);
}

void Copy(Pen& p) {
    p.Path({{10.6f, 1.1f}, {1.65f, 1.1f}, {1.65f, 11.8f}}, Ink, kCorner);
    p.Frame(4.8f, 4, 14.8f, 15.6f, Ink);
}

void Paste(Pen& p) {
    p.Path(
        {{4.0f, 2.8f}, {2.2f, 2.8f}, {2.2f, 15.3f}, {13.8f, 15.3f}, {13.8f, 2.8f}, {12.0f, 2.8f}},
        Ink, 1.1f);
    p.Box(5.2f, 0.4f, 10.8f, 4.4f, Ink, 1.0f);
    p.Path({{5.2f, 8.0f}, {10.8f, 8.0f}}, Ink);
    p.Path({{5.2f, 11.4f}, {10.8f, 11.4f}}, Ink);
}

void List(Pen& p) {
    p.Box(0.6f, 0.8f, 4.8f, 5.0f, Ink, 0.6f);
    p.Path({{7.0f, 2.9f}, {15.4f, 2.9f}}, Ink);
    p.Path({{2.7f, 6.6f}, {2.7f, 13.6f}, {6.8f, 13.6f}}, Ink, 0.9f);
    p.Path({{2.7f, 8.4f}, {6.8f, 8.4f}}, Ink);
    p.Path({{8.8f, 8.4f}, {15.4f, 8.4f}}, Ink);
    p.Path({{8.8f, 13.6f}, {15.4f, 13.6f}}, Ink);
}

void Tracks(Pen& p) {
    p.Box(0.6f, 1.6f, 10.2f, 4.6f, Ink, 1.3f);
    p.Box(5.4f, 6.5f, 15.4f, 9.5f, Ink, 1.3f);
    p.Box(2.6f, 11.4f, 9.2f, 14.4f, Ink, 1.3f);
}

void Link(Pen& p) {
    p.Path({{6.8f, 4.1f}, {1.1f, 4.1f}, {1.1f, 11.9f}, {6.8f, 11.9f}}, Ink, 3.9f);
    p.Path({{9.2f, 4.1f}, {14.9f, 4.1f}, {14.9f, 11.9f}, {9.2f, 11.9f}}, Ink, 3.9f);
    p.Path({{4.6f, 8}, {11.4f, 8}}, Ink);
}

void Unlink(Pen& p) {
    p.Path({{5.4f, 4.1f}, {1.1f, 4.1f}, {1.1f, 11.9f}, {5.4f, 11.9f}}, Ink, 3.9f);
    p.Path({{10.6f, 4.1f}, {14.9f, 4.1f}, {14.9f, 11.9f}, {10.6f, 11.9f}}, Ink, 3.9f);
    p.Path({{8, 1.0f}, {8, 4.4f}}, Ink);
    p.Path({{8, 11.6f}, {8, 15.0f}}, Ink);
}

void Person(Pen& p) {
    p.Ring(8, 4.2f, 3.3f, Ink);
    p.Path({{1.65f, 15.6f}, {1.65f, 10.4f}, {14.35f, 10.4f}, {14.35f, 15.6f}}, Ink, 4.4f);
}

void Cross(Pen& p) {
    p.Path({{2.2f, 2.2f}, {13.8f, 13.8f}}, Ink, 0, 1.8f);
    p.Path({{13.8f, 2.2f}, {2.2f, 13.8f}}, Ink, 0, 1.8f);
}

void More(Pen& p) {
    for (const f32 x : {2.2f, 8.0f, 13.8f})
        p.Dot(x, 8, 1.8f, Ink);
}

void PopOut(Pen& p) {
    p.Path({{7.4f, 3.0f}, {1.65f, 3.0f}, {1.65f, 14.35f}, {13.0f, 14.35f}, {13.0f, 8.6f}}, Ink,
           kCorner);
    p.Path({{7.2f, 8.8f}, {14.4f, 1.6f}}, Ink);
    p.Path({{9.8f, 1.1f}, {14.9f, 1.1f}, {14.9f, 6.2f}}, Ink, 0.3f);
}

void Voice(Pen& p) {
    p.Loop({{1.2f, 5.4f}, {3.9f, 5.4f}, {7.6f, 1.8f}, {7.6f, 14.2f}, {3.9f, 10.6f}, {1.2f, 10.6f}},
           Ink, 0.6f);
    p.Arc(8.2f, 8, 2.8f, 2.8f, -52, 52, Ink);
    p.Arc(8.2f, 8, 6.4f, 6.4f, -46, 46, Ink);
}

void Edit(Pen& p) {
    // The hammer coming down on the anvil.
    p.Path({{15.4f, 1.0f}, {7.6f, 4.0f}}, Ink, 0, 1.7f);
    p.Fill({{4.6f, 1.6f}, {7.2f, 0.6f}, {9.4f, 6.2f}, {6.8f, 7.2f}}, Ink, 0.5f);
    p.Fill({{0.4f, 8.9f},
            {15, 8.9f},
            {15, 11.0f},
            {11.4f, 11.8f},
            {10.8f, 13.4f},
            {13.2f, 15.6f},
            {4.8f, 15.6f},
            {7.2f, 13.4f},
            {6.6f, 11.8f},
            {3.2f, 11.2f}},
           Ink, 0.4f);
}

void PasteNearest(Pen& p) {
    p.Path({{2.8f, 2.7f}, {1.1f, 2.7f}, {1.1f, 15.1f}, {6.6f, 15.1f}}, Ink, 1.1f);
    p.Path({{9.6f, 2.7f}, {11.3f, 2.7f}, {11.3f, 6.6f}}, Ink, 1.1f);
    p.Box(3.7f, 0.4f, 8.7f, 4.3f, Ink, 0.9f);
    p.Path({{4.0f, 7.8f}, {8.0f, 7.8f}}, Ink);
    p.Path({{4.0f, 11.0f}, {6.4f, 11.0f}}, Ink);
    p.Ring(12.0f, 12.0f, 3.3f, Ink);
    p.Dot(12.0f, 12.0f, 1.1f, Ink);
}

void Dice(Pen& p) {
    p.Frame(1, 1, 15, 15, Ink, 2.4f);
    p.Dot(8, 8, 1.4f, Ink);
    for (const f32 x : {4.8f, 11.2f})
        for (const f32 y : {4.8f, 11.2f})
            p.Dot(x, y, 1.4f, Ink);
}

} // namespace whiteout::flakes::ui::icons

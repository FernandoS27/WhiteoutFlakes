// Forces: the Physics workspace's fields, and what a blast or a wind does.

#include "drawings.h"
#include "pen.h"

#include <cmath>

namespace whiteout::flakes::ui::icons {

using enum Tone;

void ForceField(Pen& p) {
    // A region, and the way it pushes what is inside.
    p.Ring(8, 8, 7.2f, Quiet);
    p.Arrow({3.6f, 8}, {12.8f, 8}, Ink, 3.6f, 1.6f);
}

void ForceDirectional(Pen& p) {
    for (const f32 x : {2.7f, 8.0f, 13.3f})
        p.Arrow({x, 0.6f}, {x, 15.4f}, Ink, 2.4f);
}

void ForceRadial(Pen& p) {
    p.Dot(8, 8, 1.6f, Ink);
    for (const f32 x : {-1.0f, 1.0f})
        for (const f32 y : {-1.0f, 1.0f}) {
            p.Path({{8 + x * 2.9f, 8 + y * 2.9f}, {8 + x * 6.6f, 8 + y * 6.6f}}, Ink, 0, 1.2f);
            p.Path({{8 + x * 2.6f, 8 + y * 7.0f},
                    {8 + x * 7.0f, 8 + y * 7.0f},
                    {8 + x * 7.0f, 8 + y * 2.6f}},
                   Ink, 0.2f, 1.2f);
        }
}

void ForceDrag(Pen& p) {
    // An arrow running into what slows it.
    p.Arrow({0.4f, 8}, {9.6f, 8}, Ink, 3.6f, 1.6f);
    p.Path({{12.0f, 2.0f}, {12.0f, 14.0f}}, Ink);
    p.Path({{14.8f, 2.0f}, {14.8f, 14.0f}}, Quiet);
}

void ForceVortex(Pen& p) {
    p.Curve({{9.2f, 8.6f},
             {10.8f, 8.4f},
             {10.4f, 10.6f},
             {7.6f, 11.0f},
             {6.0f, 8.2f},
             {8.2f, 5.0f},
             {12.4f, 5.6f},
             {14.4f, 9.8f},
             {11.2f, 14.4f},
             {5.6f, 13.9f},
             {2.4f, 9.4f},
             {3.4f, 4.6f}},
            Ink);
    p.Head({4.8f, 1.6f}, 0.42f, -0.91f, Ink, 3.2f);
}

void Wind(Pen& p) {
    p.Path({{0.6f, 5.0f}, {8.6f, 5.0f}}, Ink);
    p.Arc(8.6f, 3.0f, 2.2f, 2.0f, 190, 450, Ink);
    p.Path({{0.6f, 8.4f}, {12.6f, 8.4f}}, Ink);
    p.Arc(12.6f, 5.9f, 2.4f, 2.5f, 200, 450, Ink);
    p.Path({{0.6f, 11.8f}, {7.6f, 11.8f}}, Ink);
    p.Arc(7.6f, 13.5f, 2.0f, 1.7f, -90, 160, Ink);
}

void Blast(Pen& p) {
    Pt star[16];
    for (int i = 0; i < 16; ++i) {
        const f32 angle = 0.3926991f * static_cast<f32>(i), reach = i % 4 == 0   ? 8.2f
                                                                    : i % 2 == 0 ? 7.6f
                                                                                 : 3.8f;
        star[i] = {8 + std::cos(angle) * reach, 8 + std::sin(angle) * reach};
    }
    p.Fill(star, Ink, 0.2f);
}

void Taper(Pen& p) {
    // A strip widening from its tip, and the handles at its wide end.
    p.Path({{10.6f, 2.8f}, {0.8f, 8}, {10.6f, 13.2f}}, Ink, 0.5f);
    p.Path({{5.4f, 8}, {15.4f, 8}}, Quiet);
    p.Box(11.6f, 0.6f, 15.8f, 4.8f, Mark);
    p.Box(11.6f, 11.2f, 15.8f, 15.4f, Mark);
}

void Fracture(Pen& p) {
    // A block, and the shard come off it.
    p.Loop({{1.65f, 1.65f},
            {8.0f, 1.65f},
            {7.2f, 5.8f},
            {10.4f, 7.0f},
            {10.2f, 9.4f},
            {14.35f, 9.8f},
            {14.35f, 14.35f},
            {1.65f, 14.35f}},
           Ink, 0.4f);
    p.Fill(
        {{10.4f, 0.4f}, {15.7f, 0.4f}, {15.7f, 7.6f}, {12.4f, 7.2f}, {12.6f, 5.2f}, {9.8f, 4.2f}},
        Mark, 0.4f);
}

void SliceAdd(Pen& p) {
    p.Plus(8, 3.7f, Mark, 3.3f);
    p.Loop({{1.0f, 14.6f}, {4.6f, 9.4f}, {15.0f, 9.4f}, {11.4f, 14.6f}}, Ink, 0.5f);
}

void SliceSpread(Pen& p) {
    // The block shows between the planes, as Slice's does beside its one.
    p.Path({{3.0f, 2.2f}, {3.0f, 0.65f}, {13.0f, 0.65f}, {13.0f, 2.2f}}, Ink, 0.4f);
    p.Path({{0.6f, 4.6f}, {15.4f, 4.6f}}, Mark, 0, 2.2f);
    for (const f32 x : {3.0f, 13.0f})
        p.Path({{x, 7.2f}, {x, 8.8f}}, Ink);
    p.Path({{0.6f, 11.4f}, {15.4f, 11.4f}}, Mark, 0, 2.2f);
    p.Path({{3.0f, 13.8f}, {3.0f, 15.35f}, {13.0f, 15.35f}, {13.0f, 13.8f}}, Ink, 0.4f);
}

void PieceStatic(Pen& p) {
    p.Fill({{4.4f, 9.6f}, {3.2f, 4.4f}, {7.0f, 0.7f}, {12.4f, 2.4f}, {12.8f, 9.6f}}, Mark);
    p.Path({{0.6f, 11.9f}, {15.4f, 11.9f}}, Ink);
    for (const f32 x : {4.2f, 9.0f, 13.8f})
        p.Path({{x, 12.2f}, {x - 2.2f, 15.6f}}, Ink);
}

void PieceDynamic(Pen& p) {
    p.Fill({{7.4f, 2.0f}, {13.0f, 0.5f}, {15.6f, 5.4f}, {12.4f, 9.6f}, {7.0f, 7.4f}}, Mark);
    p.Path({{4.6f, 6.0f}, {0.9f, 9.7f}}, Ink);
    p.Path({{6.2f, 9.8f}, {1.2f, 14.8f}}, Ink);
    p.Path({{10.2f, 11.2f}, {6.3f, 15.1f}}, Ink);
}

void BelowHeight(Pen& p) {
    p.Frame(5.0f, 0.4f, 11.0f, 5.2f, Ink, 0.8f);
    p.Path({{0.6f, 7.2f}, {3.8f, 7.2f}}, Ink);
    p.Path({{6.2f, 7.2f}, {9.8f, 7.2f}}, Ink);
    p.Path({{12.2f, 7.2f}, {15.4f, 7.2f}}, Ink);
    p.Box(4.0f, 9.4f, 12.0f, 15.6f, Mark);
}

void OutsideRadius(Pen& p) {
    p.Ring(5.9f, 5.9f, 5.1f, Ink);
    p.Dot(5.9f, 5.9f, 1.4f, Ink);
    p.Box(10.9f, 10.9f, 15.7f, 15.7f, Mark);
}

void OnGround(Pen& p) {
    p.Frame(9.2f, 1.2f, 15.0f, 7.0f, Ink, 0.8f);
    p.Box(1.4f, 6.4f, 8.0f, 13.0f, Mark);
    p.Path({{0.6f, 14.9f}, {15.4f, 14.9f}}, Ink);
}

void AllDynamic(Pen& p) {
    // PieceDynamic's shard three times over, thrown up from one place.
    p.Fill({{0.4f, 5.4f}, {3.2f, 3.6f}, {5.0f, 6.0f}, {2.8f, 8.4f}}, Mark, 0.4f);
    p.Fill({{5.8f, 1.6f}, {8.6f, 0.4f}, {10.2f, 3.0f}, {7.2f, 5.0f}}, Mark, 0.4f);
    p.Fill({{11.0f, 6.0f}, {13.0f, 3.4f}, {15.6f, 5.6f}, {13.0f, 8.4f}}, Mark, 0.4f);
    p.Path({{4.2f, 10.0f}, {6.0f, 15.0f}}, Ink);
    p.Path({{8, 6.8f}, {8, 15.6f}}, Ink);
    p.Path({{11.8f, 10.0f}, {10.0f, 15.0f}}, Ink);
}

void Slump(Pen& p) {
    p.Loop({{3.0f, 0.65f}, {13.0f, 0.65f}, {13.0f, 8.8f}, {10.4f, 6.6f}, {8.0f, 9.4f}, {5.6f, 6.6f}, {3.0f, 8.8f}},
           Ink, 0.4f);
    p.Fill({{1.6f, 13.4f}, {3.6f, 10.6f}, {5.6f, 13.4f}}, Ink, 0.3f);
    p.Fill({{6.4f, 13.4f}, {8.2f, 11.2f}, {10.0f, 13.4f}}, Ink, 0.3f);
    p.Fill({{10.6f, 13.4f}, {12.6f, 10.4f}, {14.6f, 13.4f}}, Ink, 0.3f);
    p.Path({{0.6f, 15.1f}, {15.4f, 15.1f}}, Ink);
}

void Crumble(Pen& p) {
    p.Loop({{1.1f, 5.4f}, {3.6f, 7.8f}, {6.0f, 4.6f}, {9.2f, 8.4f}, {9.2f, 14.9f}, {1.1f, 14.9f}}, Ink, 0.4f);
    p.Fill({{8.4f, 1.2f}, {11.4f, 0.4f}, {12.2f, 3.4f}, {9.4f, 4.4f}}, Ink, 0.4f);
    p.Fill({{12.4f, 6.4f}, {15.4f, 6.0f}, {15.2f, 9.2f}, {12.2f, 9.0f}}, Ink, 0.4f);
    p.Fill({{11.6f, 12.4f}, {14.2f, 11.8f}, {15.2f, 15.4f}, {11.2f, 15.4f}}, Ink, 0.4f);
}

void Implosion(Pen& p) {
    p.Fill({{4.0f, 0.4f}, {12.0f, 0.4f}, {8, 6.6f}}, Ink, 0.4f);
    p.Fill({{15.6f, 4.0f}, {15.6f, 12.0f}, {9.4f, 8}}, Ink, 0.4f);
    p.Fill({{12.0f, 15.6f}, {4.0f, 15.6f}, {8, 9.4f}}, Ink, 0.4f);
    p.Fill({{0.4f, 12.0f}, {0.4f, 4.0f}, {6.6f, 8}}, Ink, 0.4f);
}

void ForceInward(Pen& p) {
    // ForceRadial's arrows, turned round.
    p.Dot(8, 8, 1.5f, Ink);
    for (const f32 x : {-1.0f, 1.0f})
        for (const f32 y : {-1.0f, 1.0f}) {
            p.Path({{8 + x * 7.4f, 8 + y * 7.4f}, {8 + x * 3.6f, 8 + y * 3.6f}}, Ink, 0, 1.2f);
            p.Path({{8 + x * 3.0f, 8 + y * 6.8f}, {8 + x * 3.0f, 8 + y * 3.0f}, {8 + x * 6.8f, 8 + y * 3.0f}}, Ink,
                   0.2f, 1.2f);
        }
}

} // namespace whiteout::flakes::ui::icons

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

} // namespace whiteout::flakes::ui::icons

// Skin: what binds points to bones, and what is done to their weights.

#include "drawings.h"
#include "pen.h"

namespace whiteout::flakes::ui::icons {

using enum Tone;

void Paint(Pen& p) {
    p.Path({{15.3f, 0.7f}, {9.4f, 6.6f}}, Ink, 0, 2.0f);
    p.Fill({{8.0f, 5.6f}, {10.4f, 8.0f}, {9.2f, 10.2f}, {4.4f, 11.6f}, {5.8f, 6.8f}}, Ink, 0.9f);
    p.Path({{0.6f, 14.3f}, {15.4f, 14.3f}}, Mark, 0, 2.6f);
}

void Envelope(Pen& p) {
    p.Capsule({5.3f, 10.7f}, {10.7f, 5.3f}, 5.3f, Mark, 2.2f);
    p.Bone({4.0f, 12.0f}, {12.0f, 4.0f}, Ink, 1.15f);
}

void Pose(Pen& p) {
    p.Bone({2.4f, 0.6f}, {4.6f, 8.8f}, Ink, 1.6f);
    p.Bone({6.4f, 10.0f}, {15.4f, 12.8f}, Mark, 1.7f);
}

void Rigid(Pen& p) {
    p.Box(4, 0.8f, 12, 8, Mark);
    p.Bone({0.4f, 12.4f}, {15.6f, 12.4f}, Ink, 1.8f);
}

void Auto(Pen& p) {
    p.Path({{0.6f, 15.4f}, {7.8f, 8.2f}}, Ink, 0, 2.0f);
    p.Spark(10.6f, 5.4f, 5.1f, Mark);
    p.Dot(3.4f, 4.6f, 0.9f, Ink);
    p.Dot(12.8f, 13.0f, 0.9f, Ink);
}

void SetWeight(Pen& p) {
    p.Box(0.5f, 9.4f, 8.2f, 14, Mark, 1.2f);
    p.Path({{9.8f, 11.7f}, {15.5f, 11.7f}}, Ink);
    p.Fill({{5.6f, 2}, {12.0f, 2}, {8.8f, 7.2f}}, Ink, 0.7f);
}

void Normalize(Pen& p) {
    p.Path({{0.5f, 1.65f}, {15.5f, 1.65f}}, Ink);
    p.Path({{0.5f, 14.35f}, {15.5f, 14.35f}}, Ink);
    p.Curve({{1.2f, 8.4f}, {4.6f, 5.0f}, {11.4f, 11.0f}, {14.8f, 7.6f}}, Mark, kBold);
}

void RemoveBone(Pen& p) {
    p.Bone({1.5f, 14.5f}, {9.6f, 6.4f}, Ink, 1.6f);
    p.Box(9.4f, 0.8f, 15.8f, 3.6f, Mark);
}

void NewPart(Pen& p) {
    p.Bone({1.5f, 14.5f}, {9.0f, 7.0f}, Ink, 1.6f);
    p.Plus(12.4f, 3.6f, Mark, 3.4f);
}

void ReplaceBone(Pen& p) {
    p.Bone({0.7f, 3.2f}, {9.4f, 3.2f}, Quiet, 1.5f);
    p.Path({{11.0f, 3.2f}, {13.2f, 3.2f}, {13.2f, 8.0f}}, Ink, 1.6f);
    p.Head({13.2f, 9.0f}, 0, 1, Ink, 2.4f);
    p.Bone({2.0f, 12.8f}, {15.3f, 12.8f}, Mark, 1.7f);
}

void MirrorWeights(Pen& p) {
    p.Box(0.4f, 9, 2.8f, 15, Ink, 0.6f);
    p.Box(3.8f, 1, 6.2f, 15, Ink, 0.6f);
    for (const f32 y : {0.8f, 6.6f, 12.4f})
        p.Path({{8, y}, {8, y + 2.8f}}, Quiet);
    p.Box(9.8f, 1, 12.2f, 15, Mark, 0.6f);
    p.Box(13.2f, 9, 15.6f, 15, Mark, 0.6f);
}

void Soften(Pen& p) {
    // From the one bone's full weight down to the other's, and no step.
    p.Path({{0.5f, 2.6f}, {4.7f, 2.6f}}, Ink, 0, 2.1f);
    p.Path({{11.3f, 13.4f}, {15.5f, 13.4f}}, Ink, 0, 2.1f);
    p.Curve({{6.6f, 3.2f}, {7.7f, 5.7f}, {8.3f, 10.3f}, {9.4f, 12.8f}}, Mark, 2.5f);
}

void Prune(Pen& p) {
    p.Box(0.6f, 1, 3.4f, 15, Ink, 0.6f);
    p.Box(4.7f, 4, 7.5f, 15, Ink, 0.6f);
    p.Path({{8.8f, 7.7f}, {15.6f, 7.7f}}, Quiet);
    p.Box(8.8f, 10, 11.6f, 15, Mark, 0.6f);
    p.Box(12.8f, 11.4f, 15.6f, 15, Mark, 0.6f);
}

void Limit(Pen& p) {
    // The fifth of what a point may hold four of.
    f32 to = 14.6f;
    for (const f32 y : {1.5f, 4.6f, 7.7f, 10.8f}) {
        p.Path({{0.6f, y}, {to, y}}, Ink, 0, 1.7f);
        to -= 2.3f;
    }
    p.Box(0.5f, 12.8f, 4.0f, 15.8f, Mark, 1.0f);
    p.Box(5.2f, 12.8f, 8.7f, 15.8f, Mark, 1.0f);
}

void Unify(Pen& p) {
    p.Dot(2.2f, 2.6f, 2.0f, Ink);
    p.Dot(2.2f, 13.4f, 2.0f, Ink);
    p.Path({{2.2f, 2.6f}, {8.2f, 6.2f}}, Ink);
    p.Path({{2.2f, 13.4f}, {8.2f, 9.8f}}, Ink);
    p.Dot(12.4f, 8, 3.3f, Mark);
}

void LockPoints(Pen& p) {
    p.Path({{5.4f, 5}, {5.4f, 0.9f}, {10.6f, 0.9f}, {10.6f, 5}}, Ink, 2.5f);
    p.Box(3.6f, 4.4f, 12.4f, 10.2f, Ink, 0.9f);
    for (const f32 x : {2.4f, 8.0f, 13.6f})
        p.Dot(x, 13.8f, 1.9f, Mark);
}

void UnlockPoints(Pen& p) {
    p.Path({{9.6f, 5}, {9.6f, 0.9f}, {14.6f, 0.9f}, {14.6f, 4.4f}}, Ink, 2.4f);
    p.Frame(2.2f, 4.4f, 11.6f, 10.4f, Ink, 0.9f);
    for (const f32 x : {2.4f, 8.0f, 13.6f})
        p.Dot(x, 13.8f, 1.9f, Mark);
}

void Heat(Pen& p) {
    p.Fill({{8.2f, 0.1f},
            {9.4f, 2.6f},
            {11.7f, 5.0f},
            {12.2f, 7.4f},
            {10.8f, 9.8f},
            {8, 10.6f},
            {5.2f, 9.8f},
            {3.8f, 7.4f},
            {4.4f, 4.8f},
            {6.2f, 5.6f},
            {6.9f, 3.0f}},
           Mark, 0.9f);
    p.Bone({1.0f, 13.6f}, {15.0f, 13.6f}, Ink, 1.4f);
}

void Geodesic(Pen& p) {
    for (int i = 0; i < 9; ++i) {
        const f32 x = 2.6f + 5.4f * static_cast<f32>(i % 3),
                  y = 2.6f + 5.4f * static_cast<f32>(i / 3);
        if (i == 2 || i == 4 || i == 6)
            p.Box(x - 2.2f, y - 2.2f, x + 2.2f, y + 2.2f, Mark, 0.6f);
        else
            p.Dot(x, y, 1.5f, Ink);
    }
}

void FrontFaces(Pen& p) {
    p.Path(
        {{6.0f, 9.2f}, {4.4f, 9.2f}, {0.9f, 14.6f}, {11.6f, 14.6f}, {15.1f, 9.2f}, {10.0f, 9.2f}},
        Ink, 0.6f);
    p.Arrow({8, 12.4f}, {8, 0.4f}, Ink, 3.2f);
}

void ViewBone(Pen& p) {
    p.Box(0.5f, 3.8f, 5.0f, 12.2f, Ink, 0.8f);
    p.Box(5.8f, 3.8f, 10.2f, 12.2f, Quiet, 0.8f);
    p.Frame(11.0f, 3.8f, 15.5f, 12.2f, Ink, 0.8f);
}

void ViewInfluences(Pen& p) {
    p.Ring(8, 5.0f, 4.1f, Ink);
    p.Ring(4.9f, 10.6f, 4.1f, Ink);
    p.Ring(11.1f, 10.6f, 4.1f, Ink);
}

void ViewCount(Pen& p) {
    for (int column = 0; column < 3; ++column)
        for (int row = 0; row <= column; ++row)
            p.Dot(2.2f + 5.8f * static_cast<f32>(column), 13.8f - 5.8f * static_cast<f32>(row),
                  2.0f, Ink);
}

void ViewProblems(Pen& p) {
    p.Loop({{8, 1.2f}, {15.3f, 14.35f}, {0.7f, 14.35f}}, Ink, 1.3f);
    p.Path({{8, 5.9f}, {8, 10.0f}}, Ink, 0, 1.6f);
    p.Dot(8, 11.9f, 0.95f, Ink);
}

void ViewStretch(Pen& p) {
    p.Path({{0.9f, 2.4f}, {0.9f, 13.6f}}, Ink);
    p.Path({{15.1f, 2.4f}, {15.1f, 13.6f}}, Ink);
    p.Path({{3.4f, 8}, {12.6f, 8}}, Ink);
    p.Head({2.9f, 8}, -1, 0, Ink, 2.8f);
    p.Head({13.1f, 8}, 1, 0, Ink, 2.8f);
}

void Stress(Pen& p) {
    p.Fill({{9.8f, 0.3f}, {2.6f, 9.4f}, {7.2f, 9.4f}, {6.2f, 15.7f}, {13.4f, 6.4f}, {8.8f, 6.4f}},
           Ink, 0.5f);
}

} // namespace whiteout::flakes::ui::icons

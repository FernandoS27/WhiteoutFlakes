// The rail: a picture for each workspace. All ink, since each names a place.

#include "drawings.h"
#include "pen.h"

namespace whiteout::flakes::ui::icons {

using enum Tone;

void Cube(Pen& p) {
    p.Loop({{8, 0.9f}, {14.4f, 4.5f}, {14.4f, 11.5f}, {8, 15.1f}, {1.6f, 11.5f}, {1.6f, 4.5f}}, Ink,
           0.7f);
    p.Path({{1.9f, 4.7f}, {8, 8}, {14.1f, 4.7f}}, Ink, 0.2f);
    p.Path({{8, 8}, {8, 14.8f}}, Ink);
}

void Nodes(Pen& p) {
    p.Path({{3.2f, 10.5f}, {3.2f, 8}, {12.8f, 8}, {12.8f, 10.5f}}, Ink, 0.8f);
    p.Path({{8, 5}, {8, 8}}, Ink);
    p.Frame(5.4f, 0.4f, 10.6f, 5.6f, Ink, 0.8f);
    p.Frame(0.4f, 10.4f, 5.6f, 15.6f, Ink, 0.8f);
    p.Frame(10.4f, 10.4f, 15.6f, 15.6f, Ink, 0.8f);
}

void Mesh(Pen& p) {
    p.Path({{4.4f, 4.4f}, {11.6f, 11.6f}}, Quiet);
    p.Path({{11.6f, 4.4f}, {4.4f, 11.6f}}, Quiet);
    p.Frame(1.6f, 1.6f, 14.4f, 14.4f, Ink, 0);
    for (const f32 x : {2.3f, 13.7f})
        for (const f32 y : {2.3f, 13.7f})
            p.Dot(x, y, 1.9f, Ink);
}

void Texture(Pen& p) {
    p.Box(1, 1, 7.6f, 7.6f, Ink, 0.9f);
    p.Box(8.4f, 8.4f, 15, 15, Ink, 0.9f);
    p.Path({{9.2f, 1.65f}, {14.35f, 1.65f}, {14.35f, 6.8f}}, Ink, kCorner);
    p.Path({{1.65f, 9.2f}, {1.65f, 14.35f}, {6.8f, 14.35f}}, Ink, kCorner);
}

void Skin(Pen& p) {
    p.Capsule({5, 11}, {11, 5}, 4.8f, Quiet);
    p.Bone({3.7f, 12.3f}, {12.3f, 3.7f}, Ink, 1.3f);
}

void Physics(Pen& p) {
    p.Path({{2.4f, 1.65f}, {15.6f, 1.65f}}, Ink);
    p.Path({{5.6f, 1.8f}, {2.6f, 9.6f}}, Ink);
    p.Path({{8.8f, 1.8f}, {8.8f, 11}}, Ink);
    p.Path({{13.7f, 1.8f}, {13.7f, 11}}, Ink);
    p.Dot(2.3f, 10.8f, 2.0f, Ink);
    p.Dot(8.8f, 12.7f, 2.0f, Ink);
    p.Dot(13.7f, 12.7f, 2.0f, Ink);
}

void Material(Pen& p) {
    p.Ring(8, 8, 7.2f, Ink);
    p.Arc(8, 8, 4.0f, 4.0f, 180, 270, Ink);
}

void Effects(Pen& p) {
    p.Spark(6.9f, 9.1f, 6.6f, Ink);
    p.Spark(13.2f, 3.0f, 2.7f, Ink);
}

void Animation(Pen& p) {
    constexpr f32 kLimb = 1.9f;
    p.Dot(10.8f, 2.2f, 1.9f, Ink);
    p.Path({{9.2f, 5.2f}, {7.0f, 9.6f}}, Ink, 0, 2.3f);
    p.Path({{8.8f, 5.2f}, {11.5f, 7.6f}, {14.6f, 5.4f}}, Ink, 0.4f, kLimb);
    p.Path({{9.2f, 5.2f}, {5.4f, 5.8f}, {3.0f, 8.6f}}, Ink, 0.4f, kLimb);
    p.Path({{6.8f, 8.8f}, {10.9f, 10.9f}, {10.3f, 15.7f}}, Ink, 0.4f, kLimb);
    p.Path({{7.2f, 8.6f}, {5.6f, 12.6f}, {1.0f, 13.6f}}, Ink, 0.4f, kLimb);
}

void Profiles(Pen& p) {
    p.Fill({{8, 0.4f}, {15.6f, 4.4f}, {8, 8.4f}, {0.4f, 4.4f}}, Ink, 0.6f);
    p.Path({{0.7f, 8.0f}, {8, 11.8f}, {15.3f, 8.0f}}, Ink, 0.4f);
    p.Path({{0.7f, 11.6f}, {8, 15.4f}, {15.3f, 11.6f}}, Quiet, 0.4f);
}

} // namespace whiteout::flakes::ui::icons

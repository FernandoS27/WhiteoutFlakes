// The Physics workspace's bodies: the shapes one can be, what several make
// together, and picking them.

#include "drawings.h"
#include "pen.h"

namespace whiteout::flakes::ui::icons {

using enum Tone;

void Capsule(Pen& p) {
    p.Capsule({8, 5.0f}, {8, 11.0f}, 4.9f, Ink);
    p.Arc(8, 5.0f, 3.6f, 1.6f, 0, 180, Quiet, 1.2f);
}

void Sphere(Pen& p) {
    p.Ring(8, 8, 7.2f, Ink);
    p.Arc(8, 8, 6.6f, 2.7f, 0, 180, Ink);
    p.Arc(8, 8, 6.0f, 2.5f, 195, 345, Quiet, 1.2f);
}

void PhysBox(Pen& p) {
    p.Frame(0.7f, 4.7f, 11.3f, 15.3f, Ink, 0.8f);
    p.Path({{1.2f, 4.6f}, {4.8f, 1.2f}, {14.8f, 1.2f}, {14.8f, 11.2f}, {11.4f, 14.8f}}, Ink, 0.6f);
    p.Path({{11.0f, 5.0f}, {14.6f, 1.4f}}, Quiet);
}

void Cylinder(Pen& p) {
    p.Arc(8, 3.6f, 5.9f, 2.6f, 0, 360, Ink);
    p.Path({{2.1f, 3.6f}, {2.1f, 12.4f}}, Ink);
    p.Path({{13.9f, 3.6f}, {13.9f, 12.4f}}, Ink);
    p.Arc(8, 12.4f, 5.9f, 2.6f, 0, 180, Ink);
}

void Hemisphere(Pen& p) {
    p.Arc(8, 10.6f, 7.0f, 7.8f, 180, 360, Ink);
    p.Arc(8, 10.6f, 7.0f, 2.8f, 0, 180, Ink);
    p.Arc(8, 10.6f, 6.4f, 2.4f, 190, 350, Quiet, 1.2f);
}

void Cone(Pen& p) {
    p.Path({{1.8f, 12.2f}, {8, 0.9f}, {14.2f, 12.2f}}, Ink, 0.6f);
    p.Arc(8, 12.2f, 6.2f, 2.6f, 0, 180, Ink);
    p.Arc(8, 12.2f, 5.6f, 2.2f, 195, 345, Quiet, 1.2f);
}

void Hull(Pen& p) {
    p.Loop({{6.0f, 1.2f}, {13.0f, 3.0f}, {15.0f, 9.6f}, {9.6f, 14.8f}, {2.6f, 12.8f}, {1.0f, 6.0f}},
           Ink, 0.6f);
    p.Path({{6.2f, 2.4f}, {7.6f, 8.0f}, {13.8f, 9.4f}}, Quiet, 0, 1.2f);
    p.Path({{7.6f, 8.0f}, {3.4f, 11.8f}}, Quiet, 0, 1.2f);
}

void TriMesh(Pen& p) {
    p.Loop({{8, 1.2f}, {15.2f, 14.35f}, {0.8f, 14.35f}}, Ink, 0.8f);
    p.Path({{4.7f, 8.2f}, {11.3f, 8.2f}, {8, 14.0f}, {4.7f, 8.2f}}, Ink, 0.2f);
}

void Cloth(Pen& p) {
    // A sheet hung from a rod.
    p.Path({{0.4f, 1.65f}, {15.6f, 1.65f}}, Ink);
    p.Path({{2.2f, 1.8f}, {2.2f, 13.2f}}, Ink);
    p.Path({{13.8f, 1.8f}, {13.8f, 13.2f}}, Ink);
    p.Curve({{2.2f, 13.0f},
             {4.1f, 14.8f},
             {6.1f, 13.0f},
             {8.0f, 14.8f},
             {9.9f, 13.0f},
             {11.9f, 14.8f},
             {13.8f, 13.0f}},
            Ink);
    p.Path({{6.1f, 3.0f}, {6.1f, 11.6f}}, Quiet, 0, 1.2f);
    p.Path({{9.9f, 3.0f}, {9.9f, 11.6f}}, Quiet, 0, 1.2f);
}

void Pin(Pen& p) {
    p.Path({{3.6f, 1.2f}, {12.4f, 1.2f}}, Ink);
    p.Loop(
        {{5.4f, 1.2f}, {5.4f, 6.0f}, {2.6f, 10.0f}, {13.4f, 10.0f}, {10.6f, 6.0f}, {10.6f, 1.2f}},
        Ink, 0.6f);
    p.Path({{8, 10.4f}, {8, 15.8f}}, Ink);
}

void SoftBody(Pen& p) {
    // A blob, and the light on its skin.
    p.Curve({{8.6f, 1.4f},
             {13.6f, 3.8f},
             {13.0f, 8.4f},
             {14.8f, 12.6f},
             {9.6f, 14.6f},
             {3.6f, 13.8f},
             {1.2f, 9.2f},
             {3.4f, 3.6f},
             {8.6f, 1.4f}},
            Ink);
    p.Curve({{4.6f, 8.0f}, {5.8f, 5.6f}, {8.2f, 4.6f}}, Ink);
}

void Ragdoll(Pen& p) {
    // Limp: one arm hanging from its elbow, the other flung up.
    constexpr f32 kLimb = 1.8f;
    p.Dot(8, 2.2f, 1.95f, Ink);
    p.Path({{8, 6.6f}, {8, 9.4f}}, Ink, 0, 2.8f);
    p.Path({{1.0f, 9.8f}, {3.6f, 6.0f}, {8, 5.9f}, {12.4f, 6.0f}, {15.0f, 2.6f}}, Ink, 0.3f, kLimb);
    p.Path({{3.4f, 15.6f}, {5.2f, 12.0f}, {8, 9.6f}, {11.4f, 11.4f}, {14.2f, 14.6f}}, Ink, 0.3f,
           kLimb);
}

void BodyChain(Pen& p) {
    p.Capsule({3.6f, 3.6f}, {5.0f, 5.0f}, 3.4f, Ink);
    p.Dot(8, 8, 1.3f, Ink);
    p.Capsule({11.0f, 11.0f}, {12.4f, 12.4f}, 3.4f, Ink);
}

void PickBones(Pen& p) {
    p.Bone({1.9f, 2.0f}, {14.1f, 2.0f}, Ink, 1.1f);
    p.Bone({2.2f, 8}, {13.8f, 8}, Mark, 1.6f);
    p.Bone({1.9f, 14.0f}, {14.1f, 14.0f}, Ink, 1.1f);
}

void PickBodies(Pen& p) {
    p.Capsule({4.0f, 4.4f}, {4.0f, 11.6f}, 3.5f, Ink);
    p.Path({{12.2f, 4.4f}, {12.2f, 11.6f}}, Mark, 0, 6.4f);
}

void PickJoints(Pen& p) {
    p.Arc(0.4f, 8, 3.4f, 5.4f, -90, 90, Ink);
    p.Arc(15.6f, 8, 3.4f, 5.4f, 90, 270, Ink);
    p.Dot(8, 8, 2.6f, Mark);
}

void Separate(Pen& p) {
    // Two bodies, and the way they were pushed.
    p.Path({{1.4f, 2.9f}, {14.6f, 2.9f}}, Ink);
    p.Head({0.7f, 2.9f}, -1, 0, Ink, 2.5f);
    p.Head({15.3f, 2.9f}, 1, 0, Ink, 2.5f);
    p.Ring(3.9f, 11.6f, 3.0f, Ink);
    p.Dot(12.0f, 11.6f, 3.6f, Mark);
}

void Drop(Pen& p) {
    p.Path({{0.6f, 14.9f}, {15.4f, 14.9f}}, Ink);
    p.Path({{4.2f, 0.6f}, {4.2f, 5.0f}}, Ink);
    p.Path({{8, 0.6f}, {8, 3.4f}}, Ink);
    p.Path({{11.8f, 0.6f}, {11.8f, 5.0f}}, Ink);
    p.Dot(8, 8.7f, 3.4f, Mark);
}

void Tilt(Pen& p) {
    p.Path({{0.6f, 14.9f}, {15.4f, 14.9f}}, Ink);
    p.Fill({{8.0f, 12.8f}, {14.8f, 9.0f}, {11.6f, 3.2f}, {4.8f, 7.0f}}, Mark);
    p.Arc(8, 9.0f, 7.0f, 7.6f, 190, 262, Ink);
}

} // namespace whiteout::flakes::ui::icons

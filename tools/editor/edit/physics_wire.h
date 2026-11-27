#pragma once

// ============================================================================
// The Physics workspace's wireframe as lines (MCP_NEXT_PLAN.md 4.1): a body's
// shapes, a force field's volume and push, a joint's range, a cloth collider
// and a cage, in model space. The view draws them (ui/physics_overlay) and so
// does `render {shading: "physics"}`; each line goes to a sink, so neither
// needs the other's renderer. Device-free.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/nodes/fields.h>
#include <whiteout/models/wem/physics/physics.h>

#include <functional>
#include <span>

namespace whiteout::flakes::edit::wire {

namespace wem = ::whiteout::models::wem;

/// One line, model space, in @p rgba (ImGui's packing: red in the low byte).
using Sink = std::function<void(const Vector3f& a, const Vector3f& b, u32 rgba)>;

constexpr u32 Rgba(u32 r, u32 g, u32 b) {
    return 0xFF000000u | (b << 16) | (g << 8) | r;
}

// What each record is drawn in until a state repaints it.
inline constexpr u32 kDynamic = Rgba(90, 170, 255);
inline constexpr u32 kKinematic = Rgba(210, 200, 120);
inline constexpr u32 kStatic = Rgba(140, 140, 146);
// A joint's axes, Blizzard's (R§12.2): +Z the axis, +X the zero spoke, +Y up.
inline constexpr u32 kAxisX = Rgba(230, 80, 80);
inline constexpr u32 kAxisY = Rgba(110, 220, 110);
inline constexpr u32 kAxisZ = Rgba(80, 140, 255);
inline constexpr u32 kJoint = Rgba(120, 220, 120);
inline constexpr u32 kCollider = Rgba(230, 110, 230);
inline constexpr u32 kCage = Rgba(80, 200, 200);
/// A force field, and one that pushes no body (drag, vortex, particles only).
inline constexpr u32 kField = Rgba(90, 200, 220);
inline constexpr u32 kFieldIdle = Rgba(96, 128, 136);
/// The world's forces while the test plays.
inline constexpr u32 kWorld = Rgba(240, 190, 80);
/// What a plan would remove (R§8.1).
inline constexpr u32 kRemoved = Rgba(150, 50, 44);
/// Where a joint's bone stands in the preview, and past a limit.
inline constexpr u32 kLive = Rgba(245, 245, 245);
inline constexpr u32 kPast = Rgba(235, 70, 60);

void Circle(const Sink& sink, const Vector3f& centre, const Vector3f& u, const Vector3f& v, f32 radius, u32 rgba,
            f32 from = 0.0f, f32 to = 6.2831853f);
/// A capsule from @p a to @p b, model space.
void Capsule(const Sink& sink, const Vector3f& a, const Vector3f& b, f32 radius, u32 rgba);
/// @p shape on a node at @p node, model space.
void Shape(const Sink& sink, const wem::PhysicsShape& shape, const Matrix44f& node, u32 rgba);
/// A line from @p a to @p b with a head at @p b.
void Arrow(const Sink& sink, const Vector3f& a, const Vector3f& b, u32 rgba);
/// @p field's volume at @p frame (model space, its own turn included), as the
/// Art Tools draw it, with a Directional field's arrow up +Z.
void Field(const Sink& sink, const wem::ForceFieldPayload& field, const Matrix44f& frame, u32 rgba);
/// @p joint's range at @p frame (its holder's side, model space), @p reach
/// long: a cone and its twist, a hinge's axis and arc, a slider's track, a
/// weld's cross, a ball's two rings.
void JointRange(const Sink& sink, const wem::PhysicsJoint& joint, const Matrix44f& frame, f32 reach, u32 rgba);
/// @p collider at @p frame (its own frame through its node's, model space).
void Collider(const Sink& sink, const wem::ClothCollider& collider, const Matrix44f& frame, u32 rgba);
/// @p cloth's cage faces of @p mesh, each edge once, at @p positions.
void Cage(const Sink& sink, const wem::Mesh& mesh, const wem::Cloth& cloth, std::span<const Vector3f> positions,
          u32 rgba);

/// A body's colour at rest, by its state as the driver resolves it: @p moves
/// is `BodyMoves`' byte for it.
u32 BodyColour(const wem::PhysicsBody& body, bool moves);

/// Everything of @p model's physics at @p frames (model space, by node), as
/// the view draws it with nothing picked: bodies by state, every joint's range
/// @p jointReach long, colliders, force fields and cages.
void Physics(const Sink& sink, const wem::Model& model, std::span<const Matrix44f> frames, f32 jointReach);

} // namespace whiteout::flakes::edit::wire

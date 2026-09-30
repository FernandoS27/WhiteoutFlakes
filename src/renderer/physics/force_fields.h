#pragma once
// ============================================================================
// Force fields on rigid bodies, as StarCraft II pushes them (5.0 client,
// EDIT_MODE_PHYSICS_REDESIGN.md §25.1).
//
// Once a frame, before the step, each dynamic body takes at most eight fields
// that share one of its channels: its model's own first, then the world's --
// other models' fields, near enough -- when it has a World channel. Each gives
// an acceleration at the body's centre of mass (the kernel at 0x102a1aca0,
// which particles share); the body takes it times its mass, at the point of
// its first fixture nearest the field, and wakes. Drag and Vortex hand back a
// velocity the body path never reads, so they push particles alone.
// ============================================================================
#include "whiteout/flakes/types.h"
#include "snowball/scene.h"
#include "snowball/shape.h"
#include <span>

namespace whiteout::flakes::renderer::physics {

/// `FOR_`'s numbers.
enum class FieldKind : u8 { Directional, Radial, Drag, Vortex };
enum class FieldVolume : u8 { Sphere, Cylinder, Box, Hemisphere, Cone };

/// A field at one moment, in the scene's units: its frame (rows 0-2 its axes,
/// row 3 its origin), its strength an acceleration and its sizes lengths.
struct ForceField {
    FieldKind kind = FieldKind::Radial;
    FieldVolume volume = FieldVolume::Sphere;
    bool falloff = false;
    bool heightGradient = false;
    bool unbounded = false;
    bool affectsBodies = true;
    u32 channels = 0;
    f32 strength = 0.0f;
    f32 width = 0.0f;
    /// A cone's is the cosine of its half angle.
    f32 height = 0.0f;
    f32 length = 0.0f;
    Matrix44f frame = Matrix44f::identity();
    /// Another model's: it reaches a body only through a World channel, and
    /// only within its width and ten units of the body's bounds.
    bool world = false;
};

/// The acceleration @p field gives a centre of mass at @p at; zero outside it
/// and for the kinds that move no body.
Vector3f FieldAcceleration(const ForceField& field, const Vector3f& at);

/// The most fields one body takes a step.
inline constexpr u32 kMaxFieldsPerBody = 8;
/// A world field's reach past its width, in scene units (metres).
inline constexpr f32 kWorldFieldReach = 10.0f;

/// One step's field forces: each of @p bodies with channels @p channels (a
/// `forceChannels` word each; 0 feels nothing) pushed by @p fields, the local
/// ones first. Accumulated for the next `Step`.
void ApplyFields(::snowball::Scene& scene, const ::snowball::ShapeStore& shapes,
                 std::span<const ::snowball::BodyId> bodies, std::span<const u32> channels,
                 std::span<const ForceField> fields);

} // namespace whiteout::flakes::renderer::physics

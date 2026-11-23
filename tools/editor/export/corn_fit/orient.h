#pragma once

// A quad off the camera's axes as a StarCraft II instance type (D§10.4).

#include "fit_common.h"

namespace whiteout::flakes::corn_fit {

/// An axial quad over this many of its record's mean sizes long shows its
/// length before its width (a beam, a streak): where StarCraft II ties the
/// two, the length is the one kept.
constexpr f64 kLengthFirst = 16.0;

/// What `Orient` draws an axial quad as whose axis is along its velocity at a
/// length of its own (`StreamReading::alongRows`): whether Axis0 is with the
/// velocity (`along` > 0) or against it, and the ledger's line.
struct OwnLength {
    f64 along = 0.0;
    std::string said;
};

/// @p record's one tail nearest @p axis's length over the sampled rows, by
/// least squares against `key(t)·T·max(1, |v|)`. A streak (`kLengthFirst`)
/// one tail misses past Rule A has its size take the length's curve, its
/// mean width where it is longest, so it grows and shrinks as the source's.
/// None where the rows hold no length. @p mode: the renderer's billboard mode.
std::optional<OwnLength> FitOwnLength(const corn_dag::StreamReading& axis, u32 mode,
                                      m3::ParticleEmitter& record);

/// An axial quad's texture the source's way up (F1), once @p spec has its
/// instance type: a single image through its layers' transform
/// (`AxialTiling`, @p along as there). An atlas no transform reaches; a
/// capsule's caps read the sprite's corners, which no tiling lays along a quad.
void MirrorAxial(u32 mode, cross::Sc2ParticleSpec& spec, f64 along,
                 const std::function<void(std::string)>& ledger);

/// A quad off the camera's axes (D§10.4) as StarCraft II's instance type.
/// - An axial quad (axis, spheroid, capsule) whose Axis0 is along the
///   velocity is a Tail: centred, stretched on the velocity,
///   `key·T·max(1, |v|)` long, or `key·T` with a fixed tail. The source's is
///   `|Axis0|`, plus a size at each end for the spheroid's and the capsule's
///   caps.
/// - A plane on constant axes is fixed in the world: FaceWorldDir on its
///   normal (Axis1), turned about it onto the source's width axis.
/// What has no type yet faces the camera, with a ledger line naming how its
/// axes read.
/// @p frame: the effect's in the model (`FitOptions::frame`), which an axis
/// read at rest turns by into the world; @p framed is set when one does.
void Orient(const corn_read::Renderer& r, const corn_dag::LayerReading& reading,
            cross::Sc2ParticleSpec& spec, const std::function<void(std::string)>& ledger,
            const std::array<std::array<f64, 3>, 3>& frame, bool& framed);

} // namespace whiteout::flakes::corn_fit

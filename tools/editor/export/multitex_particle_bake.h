#pragma once

// ============================================================================
// World of Warcraft multi-texture particles, baked into a sheet PRE2 plays.
//
// A multi-texture particle multiplies three maps in one draw
// (`particle_multitex.slang`): its sheet cell, and two layers that span a set
// number of tiles across the quad from an origin drawn at birth and scroll
// while it lives. PRE2 samples one texture through its sheet's cells, so the
// product is evaluated here, one frame per step of the particle's life, into a
// sheet of its own. The emitter becomes a single-texture WoW particle whose
// cell curve walks the frames, and the emitter crossing writes it as it writes
// any flipbook.
//
// One particle stands in for all of them: its layers scroll at the middle of
// their rate range, from the pair of origins whose frames carry the light the
// random origins carry on average. What those vary from one particle to the
// next, PRE2 has no per-particle draw for.
// ============================================================================

#include "baked_texture.h"
#include "export_options.h"

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/textures/texture.h>

#include <array>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace whiteout::flakes {

namespace io {
class IContentProvider;
}

/// How one particle is baked; `BakeMultiTexParticles` fills it from the export
/// options and the model's texel budget.
struct MultiTexParticleBakeSettings {
    /// A frame per step of the life; otherwise the layers hold where they are
    /// at the middle segment, and only the particle's own cells get frames.
    bool flipbook = true;
    f32 framesPerSecond = 12.0f;
    u32 minFrames = 4;
    u32 maxFrames = 32;
    /// Every frame of the sheet together.
    u64 texels = 1u << 20;
    /// Each frame at half the width and height.
    bool halve = false;
    /// For a particle that becomes a PopcornFX effect (M2_CORN_EMITTER_DESIGN.md
    /// §7): up to this many variants, each its own draw of the layers' origins
    /// and rates, a power of two the budget halves until every frame keeps
    /// 32x32 texels. Variant 0 is the representative, so an emitter that
    /// falls back to PRE2 plays what it always did.
    u32 maxVariants = 1;
    /// The colour gain past one rides the curve unclamped (PopcornFX's
    /// `Color` is float) instead of clamping in the sheet: on for a CORN
    /// export, off for PRE2, whose colour has nowhere to put it. Light that is
    /// added never rides it whatever this says (an add's alpha, or the colour
    /// of blends 3 and 7 under `ownBlends`): nothing caps it, and it drew 2.4x
    /// native (M2_CORN_EMITTER_DESIGN.md §18).
    bool floatCurves = false;
    /// What plays the sheet draws it with the record's own blend, as PopcornFX
    /// can: blends 3 (One, One) and 7 (One, InvSrcAlpha) add their colour
    /// whatever the alpha, so the two are baked apart. PRE2's one add weighs
    /// colour by alpha, and its sheets hold that product; blend 7's become
    /// blend 4's or 2's (`premultiplied_bake.h`).
    bool ownBlends = false;
    /// The two layers come to one colour (`FlatMultiTexLayers`): a frame takes
    /// its detail from the first map alone.
    bool flatLayers = false;
    /// The colour curve goes into the frames, each at its own time, where the
    /// client's clamp follows it: for a product the clamp cuts (`SheetClampMiss`).
    /// A curve that changes takes frames of its own, whatever @ref flipbook says.
    bool tinted = false;
    /// A blend 7 restated for a scene of linear light (`OverLinear`), as
    /// Reforged's is.
    bool linear = false;
};

/// A particle's baked sheet and how its emitter plays it.
struct MultiTexParticleSheet {
    /// RGBA8, frames in rows of `columns`, with its whole chain: each level is
    /// averaged from the unclamped product and only then clamped, as the
    /// client filters its maps before it multiplies them.
    ::whiteout::textures::Texture pixels;
    u32 rows = 1;
    u32 columns = 1;
    /// A run's frames. A tail whose cells are not the head's has a second run
    /// after the first.
    u32 frames = 1;
    bool tailRun = false;
    /// Variants, each `frames` times the runs, one after another: a particle
    /// adds `v * frames * runs` to its cell.
    u32 variants = 1;
    bool floatCurves = false;
    /// The M2 blend the sheet is drawn with.
    u32 blend = 0;
    /// The life fraction each frame of a run starts at; the one at the
    /// crossing's middle time is exactly that time.
    std::vector<f32> frameStarts;
    u32 frameWidth = 0;
    u32 frameHeight = 0;
    /// What the colour and alpha curves are multiplied by, the texels divided
    /// by: the ×2 and ×4 gains a texel cannot hold ride the vertex colour where
    /// it has room. The colour's is a channel's own: the client clamps each by
    /// itself, so an orange curve's green has room its red has not.
    Vector3f colorScale{1.0f, 1.0f, 1.0f};
    f32 alphaScale = 1.0f;
    /// The frames hold the colour curve, which plays white over them.
    bool tinted = false;
    /// `BakedTexture::glow` of a picture laid over linear light.
    f32 glow = 0.0f;
};

/// How far a sheet that holds the product alone is from what the client draws,
/// a share of its light: it multiplies the maps by 2 or 4 and clamps after its
/// colour curve, where a texel clamps before it. A flame of three maps past one
/// under an orange that darkens came out flat.
f32 SheetClampMiss(const ::whiteout::models::wem::M2ParticleEmitterPayload& emitter,
                   const std::array<const ::whiteout::textures::Texture*, 3>& maps,
                   const MultiTexParticleBakeSettings& settings);

/// Bake @p emitter from its three maps (RGBA8; `maps` are its `texture`,
/// `texture2` and `texture3`). Nothing, with @p whyNot, when a map is missing.
std::optional<MultiTexParticleSheet> BakeMultiTexParticle(
    const ::whiteout::models::wem::M2ParticleEmitterPayload& emitter,
    const std::array<const ::whiteout::textures::Texture*, 3>& maps,
    const MultiTexParticleBakeSettings& settings, std::string& whyNot);

/// @p emitter as the single-texture particle that plays @p sheet, which is
/// document texture @p texture: one map, the sheet's grid, a cell key a frame,
/// its curves scaled and the multi-texture bits cleared.
void PlayMultiTexSheet(::whiteout::models::wem::M2ParticleEmitterPayload& emitter,
                       const MultiTexParticleSheet& sheet, u32 texture);

/// Two scrolling layers that come to one colour and alpha, wherever they start.
struct FlatLayers {
    /// That colour and alpha, times the combiner's gains.
    std::array<f32, 4> gain{1.0f, 1.0f, 1.0f, 1.0f};
    /// The first map times it and the curves stays inside the one that WoW
    /// clamps at and PopcornFX does not, so no sheet has to hold the clamp.
    bool insideOne = false;
};

/// What @p emitter's two layers come to, when its first map times that is what
/// it draws, to 5%. Nothing where it is not, or where an alpha is tested.
std::optional<FlatLayers> FlatMultiTexLayers(
    const ::whiteout::models::wem::M2ParticleEmitterPayload& emitter,
    const std::array<const ::whiteout::textures::Texture*, 3>& maps);

/// @p emitter as the single-texture particle that plays its first map, its
/// curves times @p gain (`FlatLayers`).
void PlayFirstMap(::whiteout::models::wem::M2ParticleEmitterPayload& emitter,
                  const std::array<f32, 4>& gain);

/// The node native entries a variant sheet leaves for the CORN writer: how
/// many variants, and how many frames apart.
inline constexpr const char* kM2CornVariantsNative = "m2CornVariants";
inline constexpr const char* kM2CornVariantStrideNative = "m2CornVariantStride";
/// Set on an alpha-keyed (blend 1) particle whose map's alpha is already the
/// key's 0 or 1, so the CORN writer can draw it unblended.
inline constexpr const char* kM2CornAlphaKeyedNative = "m2CornAlphaKeyed";

/// @p source (RGBA8) with its alpha keyed at the client's 128/255: every level
/// box-filtered from the unkeyed level above it, then keyed to 0 or 255, the
/// colour kept.
::whiteout::textures::Texture KeyAlphaChain(const ::whiteout::textures::Texture& source);

/// For an export that writes PopcornFX effects: each alpha-keyed single-texture
/// WoW particle's map, keyed at the client's 128/255 (retail's `discard(tex.a
/// - 0.50196 < 0)`, on the texture alpha alone) into a copy of its own. Every
/// level of the copy's chain is keyed from the filtered original, as the
/// client keys what its sampler filtered. The emitter points at the copy and
/// its node says so; a PRE2 fallback's alpha key reads the copy the same.
void BakeAlphaKeyParticles(::whiteout::models::wem::Document& document, io::IContentProvider* provider,
                           std::map<u32, BakedTexture>& baked,
                           ::whiteout::models::wem::Diagnostics& diagnostics);

/// Bake every multi-texture `M2ParticleEmitter` of @p document, as @p options'
/// `effectCards`, `flipbookRate` and `bakeQuality` ask. Runs before the MDX
/// conversion; nothing without a provider or with the mode `Off`, and a
/// particle it refuses keeps its three maps for the crossing's mean fold. With
/// @p forCorn (the export writes PopcornFX effects) each
/// sheet holds variants, and its nodes say so; a particle whose layers are flat
/// keeps its first map, or shares a still of it.
void BakeMultiTexParticles(::whiteout::models::wem::Document& document,
                           io::IContentProvider* provider, const MdxExportOptions& options,
                           std::map<u32, BakedTexture>& baked,
                           ::whiteout::models::wem::Diagnostics& diagnostics, bool forCorn = false);

} // namespace whiteout::flakes

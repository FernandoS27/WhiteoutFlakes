#pragma once

// ============================================================================
// One layer of a StarCraft II material as `m3_standard.slang` reads it: what
// it resolves to (`m3_surface_table.cpp`), `M3LayerValue` and `M3ApplyBlendOp`
// on raw 8-bit values. The sheet bake (`sc2_corn_sheet.cpp`) and the plan of a
// material's motion (`sc2_corn_gains.cpp`) shade with it.
// ============================================================================

#include "sc2_corn_sheet.h"

#include <array>
#include <optional>
#include <string>
#include <vector>

namespace whiteout::flakes::sc2sheet {

namespace nat = ::whiteout::models::wem::native;
namespace tx = ::whiteout::textures;

using Rgba = std::array<f32, 4>;

// MAT_ bits: additionalFlags, then flags.
inline constexpr u32 kMatVertexColour = 0x4;
inline constexpr u32 kMatVertexAlpha = 0x8;
inline constexpr u32 kMatUnshaded = 0x10;
inline constexpr u32 kMatDisableSoft = 0x40000;
inline constexpr u32 kMatClampOutput = 0x40000000;
/// The UVMappingMode that walks a particle's flip-book.
inline constexpr u32 kUvFlipbook = 6;

u32 Bits(auto e) {
    return static_cast<u32>(e);
}

std::string CleanPath(const std::string& raw);

/// The note of a layer whose fresnel is baked facing the camera, but for what
/// the material's normal map tilts.
inline constexpr const char* kFresnelFacing = "its fresnel layer is baked at a facing view";

/// `M3ComposeUvTransform` (m3_model_adapter.cpp): about the centre, the
/// offset in source space ahead of the rotation; only angle.z reaches 2D. A
/// tiling of 0 is none.
Sc2UvRows UvRows(const Vector2f& offset, const Vector3f& angle, const Vector2f& tiling);

/// The rows of a layer that shows one frame of a flip-book of its own (`LAYR`'s
/// grid, not the particle's): the cell of @p frame, which takes the place of its
/// offset, angle and tiling (`EvaluateMaterialUvTransforms`). Nothing where it
/// has no grid.
std::optional<Sc2UvRows> CellRows(const nat::M3TextureLayer& layer, u32 frame);

/// One resolved layer.
struct Layer {
    const nat::M3TextureLayer* src = nullptr;
    const tx::Texture* image = nullptr;
    bool active = false;
    /// Its colour stands where a texel would.
    bool solid = false;
    bool mask = false;
    u32 channels = 0;
    bool team = false;
    Rgba colour{1, 1, 1, 1};
    f32 multiply = 1.0f;
    f32 add = 0.0f;
    f32 mapAlpha = 1.0f;
    bool invert = false;
    bool clamp = false;
    bool wrapU = true;
    bool wrapV = true;
    u32 mapping = 0;
    bool randomOffset = false;
    /// A planar or screen mapping: it reads the world's position, a tile per
    /// ten units or so, and stands in here by its texture's mean.
    bool flat = false;
    Rgba mean{1, 1, 1, 1};
    /// The rest UV transform, `u' = r0·(u, v, 1)`; identity when none.
    std::array<f32, 3> r0{1, 0, 0};
    std::array<f32, 3> r1{0, 1, 0};
    /// The fresnel term, which scales the whole value (@ref Face), and the eye
    /// it looks from, across the quad and out of it: straight ahead, unless the
    /// layer leans it.
    f32 fresnel = 1.0f;
    Vector2f eye{0.0f, 1.0f};
    /// It masks the material's environment, whose value this is, its share in
    /// the alpha (@ref EnvironmentShades); and it is laid over the colour rather
    /// than added to it or multiplied into it.
    std::optional<Rgba> environment;
    bool covers = false;
};

/// The mappings that read a quad's own UV.
bool ReadsQuad(const Layer& layer);

/// @p m's environment layer shades it. It is one colour through its mask, on
/// what the emissives left, and so stands in the second one's slot, which no
/// shipped material uses beside it.
bool EnvironmentShades(const nat::M3Standard& m);

/// @p m's layer in slot @p which: for the environment, its mask.
const std::optional<nat::M3TextureLayer>& LayerIn(const nat::M3Standard& m, Sc2SheetLayer which);

/// The op of the first or the second emissive slot.
u32 EmissiveOp(const nat::M3Standard& m, Sc2SheetLayer which);

/// That layer at @p pose, its fresnel the mean over the material's normal map.
Layer Resolve(const nat::M3Standard& m, Sc2SheetLayer which, const Sc2LayerPose& pose,
              const Sc2CornTextureFetch& fetch, std::vector<std::string>& notes);

/// The normal map's layer: its texture and its UVs.
Layer ResolveNormal(const nat::M3Standard& m, const Sc2CornTextureFetch& fetch);

/// Puts @p layer's keyed values at @p pose.
void Pose(Layer& layer, const Sc2LayerPose& pose);

/// Turns @p layer to a surface whose normal is at @p facing to the camera, the
/// cosine of the two: 1 facing it, as a quad does, and under 0 facing away.
void Face(Layer& layer, f32 facing);

/// Whether that says anything to @p layer.
bool Turns(const Layer& layer);

/// How the normal a normal map's texel stands for faces a quad's own way.
f32 FacingOf(const Rgba& normal);

/// The mean texel of an RGBA8 image.
Rgba MeanTexel(const tx::Texture& image);

/// `M3LayerValue` on @p texel, at the player's colour @p team.
Rgba Value(const Layer& layer, const Rgba& texel, const Vector3f& team);

/// `M3ApplyBlendOp` on the rgb. Warcraft III sends one team colour, so the
/// emissive one is the diffuse (as SC2's are for 9 of its 16 players).
void ApplyOp(std::array<f32, 3>& base, const Rgba& layer, u32 op, const Vector3f& team);

/// An emissive's op folds into the colour: Mod, Mod2x or Lerp. The others add.
bool ModFamily(u32 op);

/// The colour layers that make up the colour, and those added to it: a Mod
/// emissive after an added one folds into the added sum, an environment that is
/// not added takes the whole colour into one.
struct ColourTerms {
    std::array<bool, 4> base{};
    std::array<bool, 4> add{};
};
ColourTerms TermsOf(const nat::M3Standard& m, const std::array<bool, 4>& active);

/// One texel's colour at a black team colour, and what a white one adds:
/// `base + team · TeamColor`, channel by channel.
struct TeamSplit {
    std::array<f32, 3> base{0.0f, 0.0f, 0.0f};
    std::array<f32, 3> team{0.0f, 0.0f, 0.0f};
};

/// The colour from the colour layers' texels (diffuse, decal, emissive 1,
/// emissive 2) that @p on takes: the albedo, the decal over it by its alpha,
/// then the emissives, Mod-family into the colour and the Add family
/// accumulated and scaled (psmaterial.fx:240-276), then the environment
/// (281-338).
TeamSplit Compose(const nat::M3Standard& m, const Layer* const (&layers)[4], const Rgba (&texels)[4],
                  const std::array<bool, 4>& on);

} // namespace whiteout::flakes::sc2sheet

#pragma once

// ============================================================================
// A StarCraft II particle's material baked for a PopcornFX billboard
// (SC2_CORN_EXPORT_DESIGN.md §7).
//
// An SC2 particle draws the full standard material — up to two colour layers,
// two emissive ones and two alpha masks on two UV sources — and the Warcraft
// III billboard samples one map. So the unlit half of `ShadeM3`
// (`m3_standard.slang`) is evaluated per texel into a sheet of cells, one per
// flip-book frame and random-offset variant, on raw 8-bit values (SC2 shades
// in gamma, U1), then kept as Warcraft III's display wants them
// (@ref kSc2SheetPower). The particle's own colour rides the vertex colour, which SC2
// multiplies in after everything else; an emissive gain past 1 is divided out
// of the sheet and handed to the vertex colour (@ref Sc2CornSheet::gain). The
// player's colour splits off (@ref Sc2CornTeam), and so do the emissives where
// they move or are lit apart from the colour (@ref Sc2SheetPlan).
//
// Pure: textures in, a sheet out.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/native/m3_native.h>
#include <whiteout/textures/texture.h>

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace whiteout::flakes {

/// How steeply what Warcraft III has to draw rises with a texel of StarCraft
/// II's: the slope of `sc2.shown` over the shades a sheet holds, fitted to what
/// both games display. A sheet keeps each shade to this over the sRGB step's
/// 2.2; the colour it is multiplied by goes through the curve itself, at the
/// sheet's @ref Sc2CornSheet::level.
inline constexpr f32 kSc2SheetPower = 1.4f;

/// The `PAR_`'s flip-book grid, which the layers on its UV mapping walk.
struct Sc2CornFlipbook {
    u32 columns = 0;
    u32 rows = 0;
    /// The authored cell size, not `1 / columns`.
    f32 columnFraction = 0.0f;
    f32 rowFraction = 0.0f;
    /// `RandomUvOffset` (rotation flag 0x1): each particle draws the random
    /// tile its LAYR 0x2000 layers add.
    bool randomUv = false;
};

/// How the player's colour, `Game.TeamColor`, reaches a sheet (§7.6). Every
/// layer takes it linearly, so the colour is `A + B·team` texel by texel, A
/// baked at a black team colour and B what a white one adds.
enum class Sc2CornTeam : u8 {
    /// B is black: nothing follows the player.
    None,
    /// A is black: the sheet is B, its colour times the team colour.
    Whole,
    /// The sheet is A, and a second renderer adds the team sheet B times the
    /// team colour over it, in the same coverage.
    Added,
};

/// The layers the unlit half reads, in the order a bake takes them.
enum class Sc2SheetLayer : u8 { Diffuse, Decal, Emissive1, Emissive2, Alpha1, Alpha2, Count };
inline constexpr std::size_t kSc2SheetLayers = static_cast<std::size_t>(Sc2SheetLayer::Count);

/// A layer's keyed values where the bake takes it, at face value: a keyed 0 is
/// 0. Empty where nothing keys it, which reads the rest by the viewer's rules.
struct Sc2LayerPose {
    std::optional<f32> multiply;
    std::optional<f32> add;
    std::optional<f32> mapAlpha;
    std::optional<std::array<f32, 4>> colour;
};

/// How a material goes into sheets (`PlanSc2Material`).
struct Sc2SheetPlan {
    std::array<Sc2LayerPose, kSc2SheetLayers> pose;
    /// The colour layers of the sheet, and those of a second one, drawn unlit
    /// and additively over it in the same coverage; none, one sheet holds all.
    std::array<bool, 4> base{true, true, true, true};
    std::array<bool, 4> add{};
    /// SC2 lights the first sheet.
    bool lit = false;
    /// Something moves the alpha under the masks beside the vertex alpha.
    bool alphaMoves = false;

    bool split() const {
        return add[0] || add[1] || add[2] || add[3];
    }
};

/// How a particle reads its sheet, and what the sheet leaves to the effect.
struct Sc2CornSheet {
    /// The atlas, `columns × rows ≥ frames × variants`; cell `f·variants + v`.
    u32 columns = 1;
    u32 rows = 1;
    /// Flip-book frames baked: the grid's cells (one when no layer walks it),
    /// every `frameStep`th.
    u32 frames = 1;
    u32 frameStep = 1;
    /// The grid's cells, which a walk past the last wraps onto.
    u32 gridCells = 1;
    /// Random UV-offset variants (one when none).
    u32 variants = 1;
    /// What the sheet's colour was divided by: the vertex colour takes it back.
    f32 gain = 1.0f;
    /// The shade most of the sheet's light is at, of its brightest: there it
    /// shows exactly what StarCraft II shows. At the brightest itself a strong
    /// colour is white in both games, and every darker texel would keep that
    /// white's hue.
    f32 level = 1.0f;
    /// The material takes the particle's colour / alpha (`b_useVertexColors`,
    /// `b_useVertexAlpha`).
    bool vertexColour = false;
    bool vertexAlpha = false;
    /// The draw's blend after `M3EffectiveBlend`, raw 0-7, and PopcornFX's for
    /// it (empty for `Additive`, the default).
    u8 blend = 1;
    std::string transparentType;
    /// SC2 fades the colour by the vertex alpha alone (blend 7, `b_iModAlpha`).
    bool premultiplied = false;
    /// `b_useDepthBlend`'s falloff, sim units; 0 for none.
    f32 softness = 0.0f;
    /// The alpha test's reference, 0-1; 0 for none, or cut into a sheet whose
    /// blend does not weigh the alpha.
    f32 alphaTest = 0.0f;
    /// The masks go past 1, which a fading vertex alpha brings back: the
    /// sheet's alpha was divided by `2^alphaSteps`, and the renderer's alpha
    /// map gives it back after the vertex alpha, clamped as the ROP clamps it.
    u32 alphaSteps = 0;
    /// The masks are in the sheet's colour, and the vertex alpha goes there too.
    bool alphaInColour = false;
    /// SC2 lights it.
    bool lit = false;
    /// `ClampOutput`: SC2 saturates after the vertex colour.
    bool clampOutput = false;
    /// The material's render priority (`DrawOrder` groups by it).
    i32 priority = 0;
    /// How the team colour takes part; for `Added`, the team sheet's gain, its
    /// level and its blend (empty for `Additive`).
    Sc2CornTeam team = Sc2CornTeam::None;
    f32 teamGain = 1.0f;
    f32 teamLevel = 1.0f;
    std::string teamType;
    /// Why it cannot be drawn (the emitter is refused), or empty.
    std::string refusal;
    /// What the bake only approximates, one line each.
    std::vector<std::string> notes;
};

/// A texture by its source path, decoded RGBA8, or null when it does not.
using Sc2CornTextureFetch = std::function<const ::whiteout::textures::Texture*(const std::string& path)>;

struct Sc2CornSheetBake {
    std::optional<::whiteout::textures::Texture> pixels;
    Sc2CornSheet sheet;
    /// The team sheet, laid out as the sheet, for `Sc2CornTeam::Added`.
    std::optional<::whiteout::textures::Texture> teamPixels;
    /// The added sheet of a split plan, laid out as the first, and its team's.
    std::optional<::whiteout::textures::Texture> addPixels;
    std::optional<Sc2CornSheet> add;
    std::optional<::whiteout::textures::Texture> addTeamPixels;
    /// The normal map of a lit sheet, laid out as it: x red, y green. None
    /// where the material has none.
    std::optional<::whiteout::textures::Texture> normalPixels;
};

/// Bakes @p material for a particle with @p flipbook.
Sc2CornSheetBake BakeSc2CornSheet(const ::whiteout::models::wem::native::M3Standard& material,
                                  const Sc2CornFlipbook& flipbook, const Sc2SheetPlan& plan,
                                  const Sc2CornTextureFetch& fetch);

// ============================================================================
// A ribbon's material, laid along its strip (SC2_RIBBON_CORN_EXPORT_DESIGN.md
// §8). SC2 lays a ribbon's UV0 as (across, along), along being the strip's V
// (a trail's age, a spline's 1 − t); the game's own U runs along the strip. So
// the sheet is baked with x along and y across, one period of what repeats
// along, and `TextureU = along / period − shift` reads it, the shift being a
// scroll's offset along the strip.
// ============================================================================

/// What a layer's `uvOffset` does to the strip.
struct Sc2RibbonLayerScroll {
    bool active = false;
    /// Its `uvOffset` stream (the WEM channel of that id), 0 when unanimated.
    u32 animId = 0;
    /// Which of the offset's components runs along the strip (1 for the UV0 and
    /// UV1 mappings, whose v is along; 0 for UV2 and UV3).
    u32 along = 1;
    /// The offset the sheet is baked at.
    Vector2f rest{0.0f, 0.0f};
};

/// Each layer's scroll, by @ref Sc2SheetLayer.
std::array<Sc2RibbonLayerScroll, kSc2SheetLayers>
Sc2RibbonLayerScrolls(const ::whiteout::models::wem::native::M3Standard& material);

/// One sheet of a ribbon, and how the strip reads it.
struct Sc2RibbonSheet {
    /// The blend, the gain past 1, the vertex colour, the lighting, the
    /// softness and the alpha test, as a particle's (its atlas stays 1×1).
    Sc2CornSheet look;
    /// The strip coordinate the sheet spans along.
    f32 period = 1.0f;
    /// It repeats along the strip: `TextureRepeat`. Off, it clamps.
    bool repeat = false;
    /// It slides by the scroll lane.
    bool scrolls = false;
    /// What the strip multiplies its colour and alpha by at `along = k / (n − 1)`:
    /// the along half of a still layer the sheet keeps only across (§8.3).
    /// Empty when none.
    std::vector<std::array<f32, 4>> fold;
    /// The team sheet's, where its colour folds apart from the rest's; empty
    /// when it is `fold`.
    std::vector<std::array<f32, 4>> teamFold;
};

struct Sc2RibbonSheetBake {
    std::optional<::whiteout::textures::Texture> pixels;
    Sc2RibbonSheet sheet;
    /// The added sheet: a split plan's, or the emissives of a strip where they
    /// scroll and the colour holds, or the other way round (§8.3).
    std::optional<::whiteout::textures::Texture> addPixels;
    std::optional<Sc2RibbonSheet> add;
    /// Each one's team sheet, for `Sc2CornTeam::Added`.
    std::optional<::whiteout::textures::Texture> teamPixels;
    std::optional<::whiteout::textures::Texture> addTeamPixels;
    /// The normal map of a lit strip that holds still, laid out as its sheet.
    std::optional<::whiteout::textures::Texture> normalPixels;
    /// A see-through tube's far wall, which shows behind the near one: the same
    /// sheets baked from the faces behind. Null for a flat strip or an opaque tube.
    std::unique_ptr<Sc2RibbonSheetBake> far;
};

/// Bakes @p material for a ribbon whose layers marked in @p scrolling slide
/// together along the strip and whose others hold still. A strip that stands
/// for a tube whose ring has @p ring edges shows across it the faces a camera
/// square on to one of them sees, and a see-through tube's far wall beside
/// them; 0 for a flat strip.
Sc2RibbonSheetBake BakeSc2RibbonSheet(const ::whiteout::models::wem::native::M3Standard& material,
                                      const Sc2SheetPlan& plan, const std::array<bool, kSc2SheetLayers>& scrolling,
                                      u32 ring, const Sc2CornTextureFetch& fetch);

} // namespace whiteout::flakes

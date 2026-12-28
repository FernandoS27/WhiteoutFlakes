#pragma once

// What an Overwatch material asks for. The game's answer is a compiled shader for
// each group of materials; this is a description of what those shaders do, which
// OwSurfaceTable draws and the exports write (specs/OVERWATCH_MATERIAL_PLAN.md
// §3.1). ow_families.cpp fills it, by what the shader is made from.

#include "whiteout/flakes/types.h"

#include <whiteout/models/ow/guid.h>
#include <whiteout/models/ow/material.h>
#include <whiteout/models/ow/shader.h>

#include <array>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::io {

struct OwGraph;

/// What of a shader group says how its materials are read.
struct OwProgram {
    u32 flags = 0; ///< ShaderGroup's.
    /// Ours for the pixel program, which then names its textures' registers too; null
    /// for none.
    const OwGraph* graph = nullptr;
    /// Of the programs that draw the colour. A map or a constant that neither names
    /// does nothing: materials carry many of those.
    models::ow::ShaderReflection pixel;
    models::ow::ShaderReflection vertex;
    /// A bit per UV set the depth program reads, the first the lowest. It reads
    /// no map but the opacity; only hair and fur need to know.
    u32 opacityUvSets = 0;
    /// A bit per channel of the vertices' colour its colour's program reads. Known of
    /// decals, and where a second colour lies over all: some take their occlusion from
    /// there.
    u8 vertexColor = 0;

    bool blended() const;
    bool reads(u32 slot) const {
        return pixel.reads(slot);
    }
    bool sets(u32 constant) const {
        return pixel.constant(constant) || vertex.constant(constant);
    }
};

/// A material, the file that holds its textures and constants, and how they are used.
struct OwMaterial {
    models::ow::Material material;
    models::ow::MaterialData data;
    /// Null when the install cannot say; every map then counts, as what its slot
    /// usually is.
    std::shared_ptr<const OwProgram> program;
    /// The map likeliest to be its colour, where no slot that is known to be one has
    /// any: an artist's graph names its maps as it likes. 0 for none.
    models::ow::Guid picture = 0;
};

/// The pictures of a surface's small patterns, each once, and which of them each of the eight
/// is, -1 for one that is not there or counts for nothing.
struct OwPatternStack {
    std::vector<models::ow::Guid> pictures;
    std::array<i32, 8> layers{-1, -1, -1, -1, -1, -1, -1, -1};
};

/// @p reads is the pixel program that draws them; null where it is not known.
OwPatternStack OwPatternStackOf(const models::ow::MaterialData& data, const models::ow::ShaderReflection* reads);

/// @brief What @p reads finds in its constant @p id; empty where @p data has none. That is
///        the material's but for the places of the patterns in their stack, which the game
///        writes there when it makes one.
std::vector<f32> OwConstantFor(const models::ow::MaterialData& data, const models::ow::ShaderReflection& reads,
                               u32 id);

/// Light reflected off strands and through them, and what a dye makes of it.
struct OwHairDesc {
    /// The first and the second highlight's width, then how far each is along
    /// the strand.
    Vector4f highlights{0.12f, 0.35f, 0.1f, -0.1f};
    std::array<Vector3f, 2> highlightColor{Vector3f{0.1f, 0.1f, 0.1f}, Vector3f{0.1f, 0.1f, 0.1f}};
    f32 surroundings = 0.0f;        ///< How much of them the strands reflect,
    f32 surroundingsFalloff = 1.2f; ///< how sharply that narrows across a strand,
    f32 surroundingsGloss = 0.4f;   ///< and how sharp they are.
    /// Whether both are dimmed between the strands, by the occlusion map's green.
    bool occluded = false;
    f32 noise = 0.7f;               ///< How far the strand noise shifts the highlights.
    Vector4f scatter{0.5f, 0.4f, 0.3f, 0.5f}; ///< Its colour, and how far light wraps.

    /// Finer strands, OwSurfaceDesc::kStrandTile where kStrandDetail has them.
    struct Detail {
        f32 repeats = 0.0f; ///< 0 for none.
        f32 occlusion = 0.0f;
        f32 highlights = 0.0f; ///< Their occlusion.
        f32 shift = 0.0f;
        std::array<f32, 2> range{0.0f, 0.0f}; ///< In metres; where they fade.
    };
    Detail detail;

    /// How much of the glow comes and goes with OwSurfaceDesc::kGlowNoise, which moves so far
    /// a second.
    f32 flicker = 0.0f;
    Vector2f glowDrift{0.0f, 0.0f};

    /// Fur trims are painted at their roots, by the vertices' colour.
    enum class Roots : u8 {
        None,
        Overlay, ///< As the blend mode does, by the red under a half or over it.
        Darken,  ///< Only its lower half.
    };
    Roots roots = Roots::None;
    Vector3f rim{0.0f, 0.0f, 0.0f}; ///< What they go over to away from the eye.
    f32 rimPower = 0.0f;

    /// An animal's, which has one highlight, wider across its strands than along them.
    struct Fur {
        bool on = false;
        /// The highlight's colour where it faces the eye, and the power it goes to white by.
        Vector4f highlight{1.0f, 1.0f, 1.0f, 4.0f};
        f32 lean = 0.0f; ///< Of all strands; OwHairDesc::noise is of each.
        f32 edge = 0.0f; ///< How much of the scatter's colour the edge has, and
        f32 through = 0.0f; ///< how much light comes through there, by the noise's green.
    };
    Fur fur;

    /// How a dye turns the grey of the base colour, its green, into a colour:
    /// `saturate(grey * slope.w + offset.w) * slope.xyz + offset.xyz`, linear.
    struct Ramp {
        Vector4f offset{0.0f, 0.0f, 0.0f, 0.0f};
        Vector4f slope{0.0f, 0.0f, 0.0f, 0.0f};
    };
    struct Dye {
        f32 kink = 0.0f;
        std::array<Ramp, 2> ramps; ///< Up to the kink, and over it.
        std::array<Vector3f, 2> highlightColor{};
        Vector4f scatter{0.0f, 0.0f, 0.0f, 0.0f};
        /// How much of its own first highlight, second, scatter colour and wrap
        /// it brings.
        Vector4f weights{0.0f, 0.0f, 0.0f, 0.0f};
    };
    enum class Dyeing : u8 {
        None,
        Whole, ///< With the first dye.
        Mask,  ///< With all three, each by its channel of the dye mask.
    };
    Dyeing dyeing = Dyeing::None;
    std::array<Dye, 3> dyes;
};

/// @brief @p color, linear, as @p hair is dyed where the dye mask is @p mask.
Vector3f OwDyedColor(const OwHairDesc& hair, const Vector3f& color, const Vector3f& mask);
/// @brief What OwDyedColor reads of @p hair as text, for a document's mark;
///        empty without a dye.
std::string OwDyeText(const OwHairDesc& hair);
/// @brief The reverse; no dye for any other text.
OwHairDesc OwDyeOfText(std::string_view text);

/// What an unlit surface has where it is a sky, besides its picture.
struct OwSkyDesc {
    /// Clouds over the sky, which move.
    struct Clouds {
        bool grey = false; ///< By the red of their map, and as thick as its green.
        /// Along U and V: how far they drift a second, how far they swing, and how fast.
        Vector2f drift{0.0f, 0.0f};
        Vector2f swing{0.0f, 0.0f};
        Vector2f swingRate{0.0f, 0.0f};
        f32 flow = 0.0f; ///< How far along kCloudFlow, back to the start
        f32 flowRate = 0.0f; ///< so many times a second.
        /// The sun through them: how strong, and how close around it.
        f32 sunlight = 0.0f;
        f32 sunFocus = 1.0f;
    };
    Clouds clouds;
    f32 starScale = 0.0f; ///< Of the stars' noise,
    f32 twinkle = 0.0f;   ///< and how fast they do.
    /// models::ow::constants::kAir's rows; without a radius there is none.
    std::array<Vector4f, 9> air{};
    bool hasAir() const {
        return air[3].y > 0.0f;
    }
};

/// A team's eight dyes. The index map says which of them a texel has, whole numbers and up to
/// four at once; the shares map how much there is of each; the shade map the grey, its red, that
/// a dye turns into a colour, and how far that goes over to the dye's own shade, its green.
struct OwTeamDyes {
    struct Dye {
        std::array<OwHairDesc::Ramp, 2> ramps; ///< Up to the kink, and over it.
        f32 kink = 0.0f;
        Vector3f shade{0.0f, 0.0f, 0.0f};
        f32 reflectance = 0.5f;
        /// Of both tints of gear it is on, and of their cloth's sheen.
        Vector3f tint{0.0f, 0.0f, 0.0f};
        Vector3f sheen{0.0f, 0.0f, 0.0f};
    };
    bool on = false;
    std::array<Dye, 8> dyes;
};

/// The wet layer over an eye.
struct OwShellDesc {
    f32 gloss = 0.92f;
    f32 reflectance = 0.035f; ///< Seen straight on.
    f32 surroundings = 1.0f;  ///< How much of them it reflects.
    f32 opacity = 1.0f;       ///< Where no map says so. Its square counts.
};

/// An eyeball: a white, and behind a cornea that bends the view an iris, whose colours the
/// base colour has both, one over the other. Its alpha is where the iris is.
struct OwEyeDesc {
    /// In the model's rest pose and the game's space, which has the first eye at +X and the
    /// second at -X.
    struct Frame {
        Vector3f right{1.0f, 0.0f, 0.0f};
        Vector3f up{0.0f, 1.0f, 0.0f};
    };
    std::array<Frame, 2> frames;
    f32 depth = 0.16f; ///< Of the iris, as a share of the picture.
    f32 reach = 0.21f; ///< How far from its middle the iris is seen.
    f32 refraction = 1.38f;
    /// The pupil's stretch along U and V, then the scales it goes between.
    Vector4f pupil{1.0f, 1.0f, 1.0f, 0.0f};
    f32 pupilStrength = 0.0f; ///< How much of that there is where kPupilMask is full.
    std::array<f32, 2> gloss{0.8f, 0.9f}; ///< The white's and the iris's.
    f32 reflectance = 0.7f;               ///< As the packed map's red.
    f32 highlight = 0.1f;                 ///< The least of a light that its highlight has.
    Vector2f wrap{0.5f, 1.0f}; ///< How far light wraps on the white, and how sharply it ends.
    f32 irisGlow = 1.0f;       ///< The emission's scale there; the white's is @ref OwSurfaceDesc's.
};

/// Glass colours what is behind it, mirrors what is around it, and may have paint or
/// dirt on it, which alone is lit.
struct OwGlassDesc {
    Vector3f reflectance{0.04f, 0.04f, 0.04f}; ///< Seen straight on.
    bool mirrors = true; ///< Without it there is no highlight either.
    /// The cosines between which it goes from mirroring none of the surroundings to all.
    Vector2f mirrorsFacing{-1.0f, 0.0f};
    f32 thickness = 1.0f; ///< Straight on; at one the tint counts in full.
    /// What the kGlassRamp's red, green and blue go over to at the edge.
    Vector3f edgeTint{1.0f, 1.0f, 1.0f};
    Vector3f edgeLight{0.0f, 0.0f, 0.0f};
    Vector4f edgePaint{0.0f, 0.0f, 0.0f, 0.0f};
    Vector2f bumpDrift{0.0f, 0.0f}; ///< Of kGlassBump, along U and V a second.

    /// A team's glass: kGlassPaint is no paint then but its grey, in red, which a ramp makes
    /// the tint of, and how much there is of the team's paint: its green, or the mean of that
    /// and its blue.
    enum class Team : u8 { None, ByGreen, ByBoth };
    Team team = Team::None;
    std::array<OwHairDesc::Ramp, 2> ramps; ///< Up to the kink, and over it.
    f32 kink = 0.0f;
    Vector3f paint{0.0f, 0.0f, 0.0f};
};

/// The light a plain Standard surface has besides the usual one, or in its place.
/// ow_own_light.slang says how each shines.
struct OwOwnLightDesc {
    enum class Of : u8 {
        Nothing,
        Leaves,   ///< Light comes through them, of @ref color times theirs, as their alpha lets it.
        Cloth,    ///< It reflects @ref color times the packed map's red.
        Backdrop, ///< Far scenery: a shadow is baked for it, and it mirrors @ref cube.
        Glints,   ///< Crystals in one or in both of its layers, by Desc::kGlints.
    };
    Of of = Of::Nothing;
    Vector3f color{0.0f, 0.0f, 0.0f};
    bool wraps = false; ///< Light wraps around the cloth,
    f32 gloss = 0.0f;   ///< which is about as glossy.
    models::ow::Guid cube = 0; ///< What it mirrors; crystals do besides the surroundings.
    /// The upper layer's crystals and the lower's.
    struct Glints {
        bool on = false;
        f32 ambient = 1.0f; ///< What is left there of the light around.
        f32 mirrors = 0.0f; ///< How strongly they mirror the cube.
    };
    std::array<Glints, 2> glints;
    f32 glintGloss = 0.0f; ///< How sharply.
};

/// A room behind a pane, which is two pictures: the room, and before it a curtain with
/// holes. Where the eye sees each depends on the way it looks.
struct OwWindowDesc {
    struct Layer {
        /// How far the view's way along U and V moves the picture, and how far the bend
        /// of the pane's normal does.
        Vector2f depth{0.0f, 0.0f};
        Vector2f refraction{0.0f, 0.0f};
        Vector3f tint{1.0f, 1.0f, 1.0f};
        f32 glow = 0.0f; ///< Where @ref lightByRoom: how much of the light is on it.
    };
    bool pane = false; ///< There is one, where the base colour's alpha, the frame's, is under 1.
    Layer room;
    Layer curtain;
    Layer light; ///< The emission, which may lie behind the pane too.
    /// The pane goes over to the base colour by its facing to this power, and its light
    /// fades by its own.
    f32 facing = 0.0f;
    f32 lightFacing = 0.0f;
    bool lightByRoom = false; ///< Only the pane has light, as much as the room there is bright.
};

/// What a hero wears or carries has over its plain maps. ow_gear.slang says how each is
/// drawn, and in which order.
struct OwGearDesc {
    bool dressed = false; ///< There is any of it, or a small pattern.

    /// A colour by the angle it is seen at, where the mask has it.
    struct Tint {
        Vector3f color{0.0f, 0.0f, 0.0f};
        /// Of the facing, times the glossiness; under 0 what faces the eye is tinted.
        f32 power = 0.0f;
        f32 glow = 0.0f; ///< The least it glows.
        f32 more = 0.0f; ///< Added to its weight.
        bool cloth = false; ///< It makes cloth, which light wraps around or not, and which
        bool wraps = false;
        Vector3f sheen{0.0f, 0.0f, 0.0f}; ///< reflects this and
        f32 clothGloss = 0.0f; ///< is about as glossy.
    };
    std::array<Tint, 2> tints;
    bool tintByMap = false;  ///< Both have kTintColor's colour,
    bool sheenByMap = false; ///< and their cloth kClothColor's.
    f32 oneRim = 0.0f; ///< Over 0, one tint all around by this power, instead of the two.

    f32 shimmer = 0.0f; ///< How strong; 0 for none.
    f32 shimmerShift = 0.0f; ///< How far its noise shifts the colour.
    f32 glitter = 0.0f; ///< In the shimmer; 0 for none.
    f32 glitterSharpness = 0.0f;
    Vector3f glitterColor{0.0f, 0.0f, 0.0f};
    Vector4f glitterMoves{0.0f, 0.0f, 0.0f, 0.0f}; ///< A second, then its scale.

    struct Relief {
        bool on = false;
        Vector2f repeats{1.0f, 1.0f};
        Vector2f layers{1.0f, 1.0f}; ///< Seen from the side, and straight on.
        f32 depth = 0.0f;
        f32 glowRise = 0.0f;
        f32 glow = 0.0f;
        Vector3f low{1.0f, 1.0f, 1.0f}; ///< Times the base colour, as the
        Vector3f high{1.0f, 1.0f, 1.0f}; ///< top's is only where
        bool highTimesBase = false;      ///< this is so.
        bool movesNormal = true;
    };
    Relief relief;

    struct Coat {
        bool on = false; ///< Its glossiness is kCoatGloss.
        Vector4f turn{1.0f, 0.0f, 0.0f, 1.0f}; ///< Of its normal's map: the images of u and of v,
        Vector2f offset{0.0f, 0.0f};
        f32 ownNormal = 0.0f; ///< and how much it has of that map's normal, or of none.
    };
    Coat coat;

    bool dyed = false;    ///< With three dyes, by the channels of kGearDyes.
    bool palette = false; ///< By a team's palette.
    /// A dye's twelve rows each, or the shade of a row of the palette each.
    std::vector<Vector4f> dyes;
};

/// What a decal does to the surface it lies on, before that one is lit.
struct OwDecalDesc {
    /// models::ow::ShaderGroup's kDecal... bits: what of the surface, and how.
    u32 changes = 0;
    bool clamps = false;         ///< Its maps end at the edge of the picture.
    bool vertexAlpha = false;    ///< The vertices' alpha thins it.
    bool normalByRed = false;    ///< Its normal is where its colour is; else by the opacity's green.
    bool reflectsByGloss = false; ///< Its reflectance is its glossiness.

    bool multiplies() const {
        return (changes & models::ow::ShaderGroup::kDecalMultiplies) != 0;
    }
    /// It has a colour that covers, and so can be drawn as a sheet over the surface.
    bool covers() const {
        return (changes & models::ow::ShaderGroup::kDecalColor) != 0 && !multiplies();
    }
};

/// A texture and where on the surface it is looked up: at one of the mesh's UV
/// sets, scaled and then moved.
struct OwMap {
    models::ow::Guid texture = 0; ///< 0 for none.
    u8 uvSet = 0;                 ///< The first is 0.
    bool color = false;           ///< Else numbers, and never sRGB.
    Vector2f scale{1.0f, 1.0f};
    Vector2f offset{0.0f, 0.0f};

    explicit operator bool() const {
        return texture != 0;
    }
};

/// How much there is of what is seen through, by the angle it is seen at: its opacity
/// times the first of the two parts, and the second.
struct OwSeenThroughDesc {
    struct Part {
        f32 least = 0.0f;  ///< Seen from the side, and
        f32 facing = 0.0f; ///< how much more straight on.
        /// How much of each of four curves by that angle, a row of kFacingCurves.
        Vector4f curves{0.0f, 0.0f, 0.0f, 0.0f};
        u32 row = 0;
    };
    bool on = false;
    Part times{.least = 1.0f};
    Part plus;

    bool curved() const {
        const auto any = [](const Vector4f& v) { return v.x != 0.0f || v.y != 0.0f || v.z != 0.0f || v.w != 0.0f; };
        return on && (any(times.curves) || any(plus.curves));
    }
};

/// What a material hands a shader of ours for a program an artist put together
/// (ow_graphs.h).
struct OwGraphDesc {
    static constexpr usize kMaps = 13;
    static constexpr usize kRows = 132;

    const OwGraph* of = nullptr; ///< Null for none.
    std::array<models::ow::Guid, kMaps> maps{}; ///< In the program's order.
    std::vector<Vector4f> rows;                 ///< Its numbers.
    /// A bit for each of the values the game changes as it plays that rests at 1.
    u32 atOne = 0;
    /// What is added to the V of each UV set.
    std::array<f32, 3> down{};

    explicit operator bool() const {
        return of != nullptr;
    }
};

struct OwSurfaceDesc {
    using Guid = models::ow::Guid;

    enum class Kind : u8 {
        Standard,
        Hair,  ///< Strands on cards, seen from both sides. Fur too.
        Eye,   ///< OwEyeDesc.
        Glass, ///< Colours what is behind it; OwGlassDesc.
        Shell, ///< The wet layer over an eye: a highlight and nothing else.
        Skin,  ///< Light spreads in it, and reddens where it ends.
        /// Made of maps only its own shader understands, and not drawn.
        Effect,
        Unlit, ///< Its emission and nothing else.
        Decal, ///< Changes the surface it lies on; OwDecalDesc.
    };
    enum class Alpha : u8 {
        Opaque,
        Cutout, ///< By the opacity.
        Blend,  ///< Over what is behind as @ref over says, without writing depth.
        /// Both: solid where the opacity is full, then blended where it is less.
        Strands,
    };
    /// How a blended surface goes over what is behind it.
    enum class Over : u8 {
        Alpha,         ///< By the opacity.
        Add,           ///< Light and nothing else.
        Premultiplied, ///< Its colour as it is, over what the opacity leaves of the rest.
        Tint,          ///< Each of the colours behind by one of its own, and its light on top.
    };
    /// Where the opacity is.
    enum class Opacity : u8 {
        None,
        Map,       ///< The red of @ref opacity.
        BaseAlpha, ///< The base colour's alpha.
        Emission,  ///< The emission's: its alpha, or of grey clouds the green.
    };
    /// The places of @ref maps. From kExtra on they are the kind's own.
    enum Map : u8 {
        kBaseColor,
        kNormal,
        kPacked, ///< Reflectance and glossiness; models::ow::slots says how.
        kOcclusion,
        kEmission,
        kOpacity,
        kExtra,

        kRimMask = kExtra, ///< Standard: where the two rim tints are, the red and the green.

        kStrandDirection = kExtra, ///< Hair: which way the strands run,
        kStrandNoise,              ///< their noise,
        kDyeMask,                  ///< how much of each dye it takes,
        kGlowNoise,                ///< what its glow comes and goes by,
        kHighlightMask,            ///< how much there is of the highlights; and where
        kStrandDetail,             ///< finer strands are, models::ow::slots says how,
        kStrandTile,               ///< and what they look like.

        kSkinColor = kExtra, ///< Skin: a second colour, added to the first;
        kSkinCurvature,      ///< how sharply the skin bends;
        kSkinTable,          ///< what light does in it, by its angle and that bend.

        kIrisNormal = kExtra, ///< Eye; the other normal is the cornea's.
        kPupilMask,           ///< Where the pupil stretches.

        kCloudGlow = kExtra, ///< Unlit, a sky: in red how the sun shines through its clouds,
        kCloudFlow,          ///< and which way they flow.
        kStars = kExtra,     ///< Or its stars; models::ow::slots says how,
        kStarMask,           ///< where they are,
        kStarColors,         ///< and the colours they have.

        kRoom = kExtra, ///< Standard, a window: OwWindowDesc's two pictures.
        kCurtain,

        kGlassRamp = kExtra, ///< Glass: models::ow::slots says how these are.
        kGlassPaint,
        kGlassBump,

        kOverlayColor = kExtra, ///< @ref Layers: a colour, counted twice, over all;
        kOverlayNormal,         ///< its normal;
        kLayerColor,            ///< the upper layer;
        kLayerNormal,
        kLayerPacked,
        kGlossFactor, ///< in red what the glossiness is multiplied by;
        kDetailMask,  ///< how much there is of each small pattern; and
        kDetail,      ///< the patterns, @ref detailStack: a normal, occlusion, glossiness.
        /// Nothing in two layers is cut out: where the upper one starts, in red.
        kLayerHeight = kOpacity,
        kGlints = kEmission, ///< Nor does it glow: @ref ownLight's crystals.
        kOwnShadow = kExtra, ///< @ref ownLight's shadow, in red.

        kTintMask = kExtra, ///< Gear, OwGearDesc: where its two tints are, in red and green;
        kShimmerColors,     ///< the shimmer's colours in a row,
        kShimmerCurve,      ///< how much of it by the angle, in another,
        kShimmerNoise,      ///< what shifts it,
        kShimmerMask,       ///< and where it is;
        /// the relief's height, or without one the glitter's grains, or without either the
        /// second coat's normal.
        kGearExtra,
        kGearDyes = kExtra + 1, ///< Where each of three dyes is,
        kDyeShades,             ///< and the greys it goes by.
        kPaletteIndex = kExtra + 1, ///< models::ow::slots says how a palette's four are.
        kPalette,
        kPaletteTiles,
        kPaletteShade,
        kTintColor,
        kTeamIndex = kExtra + 3, ///< Gear or skin with @ref team: its three.
        kTeamShade,
        kTeamShares,
        /// Its occlusion is never a map of its own, and what is cut out has no coat.
        kClothColor = kOcclusion,
        kFacingCurves = kOcclusion, ///< @ref seenThrough's.
        kCoatGloss = kOpacity,

        kMaps = kExtra + 8,
    };

    /// How the packed map holds what it does.
    enum class Packing : u8 {
        Usual,  ///< Reflectance, then glossiness in the other two.
        League, ///< models::ow::slots::kPackedLeague's.
        Water,  ///< Glossiness alone; water reflects what water does.
    };

    /// The opacity a cutout is cut at, as the game cuts it.
    static constexpr f32 kCutOff = 0.5f;
    /// The same of strands where they are cut and not blended, as a shadow is: thin
    /// ones keep their width in the mips.
    static constexpr f32 kStrandCutOff = 0.4f;
    /// From here on a strand is solid. The game asks for all of it; filtering
    /// takes a little off.
    static constexpr f32 kSolid = 0.98f;

    Kind kind = Kind::Standard;
    Alpha alpha = Alpha::Opaque;
    Over over = Over::Alpha;
    Opacity opacityFrom = Opacity::None;
    bool twoSided = false;
    bool castsShadow = true; ///< A sky would put all below it in the dark.
    /// The base colour's alpha is occlusion, as a `basecolor` texture's is.
    bool baseAlphaIsOcclusion = false;
    /// The emission map scales the base colour; else it is the colour emitted.
    bool emissionIsMask = false;
    /// As a mask it is linear; else it has a gamma of 2.2.
    bool emissionIsLinear = false;
    Packing packing = Packing::Usual;

    /// By @ref Map. Occlusion that is the base colour's alpha has no texture in its
    /// own place, only where that is looked up again.
    std::array<OwMap, kMaps> maps;

    Guid texture(Map map) const {
        return maps[map].texture;
    }

    /// Where the surface turns away its colour goes over to this one.
    struct RimTint {
        Vector3f color{0.0f, 0.0f, 0.0f};
        f32 exponent = 0.0f; ///< 0 for no tint.
    };
    std::array<RimTint, 2> rim;

    /// What a Standard surface has over its plain maps.
    struct Layers {
        enum class Overlay : u8 { None, Both, First, Second };
        /// Which of the two layers the overlay is on; Both where there is one.
        Overlay overlay = Overlay::None;
        f32 overlayNormal = 0.0f; ///< How strong its normal is.
        /// There is an upper layer, where the vertices' alpha and the height say so,
        /// with an edge as soft as their green.
        bool upper = false;
        f32 brightness = 1.0f; ///< Of its colour.
        /// It also lies on what faces @ref liesToward, in the game's space: .x times
        /// the cosine, plus .y, adds to the height; or, .x under 0, takes away.
        Vector3f liesToward{0.0f, 0.0f, 0.0f};
        Vector2f lies{0.0f, 0.0f};
        f32 glossFactor = 1.0f; ///< Times @ref kGlossFactor,
        bool glossFactorIsGamma = false; ///< which has a gamma of 2.2.
    };
    Layers layers;
    /// A small pattern, seen close up only.
    struct Detail {
        u32 layer = 0; ///< Of @ref detailStack.
        /// How much its normal, occlusion and glossiness count; a normal or a
        /// glossiness under 0 is turned over.
        Vector3f weights{0.0f, 0.0f, 0.0f};
        Vector4f turn{1.0f, 0.0f, 0.0f, 1.0f}; ///< The images of u and of v, about its middle.
        Vector2f offset{0.0f, 0.0f};           ///< On top of @ref kDetail's.
    };
    /// Up to three, by the channels of the mask; or a texel has one of the eight, whose
    /// number is in the mask's three colours, each on or off, and how much in its alpha.
    std::array<Detail, 8> details;
    bool detailByNumber = false;
    std::vector<Guid> detailStack; ///< Their pictures, each once.
    f32 detailFades = 0.0f; ///< From here, in metres, to
    f32 detailEnds = 0.0f;  ///< here.
    bool vertexOcclusion = false; ///< The red of the vertices' colour.
    /// The UV set, from 1, that is the place in the world, its x and z; 0 for none.
    u8 placeUvSet = 0;

    /// Whether @ref kEmission is one,
    bool emits() const {
        return maps[kEmission] && !layers.upper;
    }
    /// and @ref kOcclusion.
    bool occludes() const {
        return maps[kOcclusion] && !gear.sheenByMap && !seenThrough.curved();
    }
    /// The bend is three times the second colour's red, not the map.
    bool curvatureFromColor = false;
    OwSeenThroughDesc seenThrough;
    OwHairDesc hair;
    OwShellDesc shell;
    OwEyeDesc eye;
    OwSkyDesc sky;
    OwGlassDesc glass;
    OwWindowDesc window;
    OwOwnLightDesc ownLight;
    OwGearDesc gear;
    OwDecalDesc decal;
    OwTeamDyes team;
    /// The shader that draws it where the backend has one. All else but how it goes over
    /// what is behind stands in for that elsewhere, and in the exports.
    OwGraphDesc graph;

    f32 emissionScale = 0.0f;
    /// Of a mask: the glow is of this colour, and so is the surface where it glows.
    std::optional<Vector3f> glowColor;
    Vector3f emissionTint{1.0f, 1.0f, 1.0f}; ///< Of an unlit one.
    f32 emissionFacing = 0.0f; ///< An unlit one fades by its facing to this power.
    /// Its map covers a sky, where a texel is large: they are not mixed in a straight line.
    bool emissionIsSmoothed = false;
};

/// @brief @p rim as text, for a document's mark; empty without a tint.
std::string OwRimText(const std::array<OwSurfaceDesc::RimTint, 2>& rim);
/// @brief The reverse; no tint for anything else.
std::array<OwSurfaceDesc::RimTint, 2> OwRimOfText(std::string_view text);

/// @brief A rim's weight, 1 - facing^power, over all that is seen of a sphere:
///        its mean, and the @ref flat + @ref edge * (1 - facing)^2 nearest to it
///        (least squares), the second part being how Warcraft III and StarCraft
///        II draw a rim.
struct OwRimParts {
    f32 mean = 0.0f;
    f32 flat = 0.0f;
    f32 edge = 0.0f;
};
/// @p power is the tint's exponent times the gloss.
OwRimParts OwRimPartsOf(f32 power);

OwSurfaceDesc OwDescribeMaterial(const OwMaterial& material);

/// @brief Where OwMaterial::picture may be, best first; none for a material that needs
///        none. The first to pass OwIsPicture is it.
std::vector<models::ow::Guid> OwPictureCandidates(const OwMaterial& material);
/// @brief Whether the texture with @p header is a colour of some size, and no ramp.
bool OwIsPicture(std::span<const u8> header);

} // namespace whiteout::flakes::io

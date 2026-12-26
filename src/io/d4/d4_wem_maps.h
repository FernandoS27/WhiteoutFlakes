#pragma once

// The maps a Diablo IV export composes (d4_wem_export.h): each read once from
// storage and sampled as the game's programs sample it, then combined as the
// actor, environment and layered programs combine them.

#include "io/wem/uv_raster.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/materials/common.h>
#include <whiteout/textures/texture.h>

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace whiteout::flakes::renderer::model {
struct TextureData;
}
namespace whiteout::flakes::renderer::profiles::diablo4 {
struct D4Surface;
struct D4ActorAppearance;
} // namespace whiteout::flakes::renderer::profiles::diablo4

namespace whiteout::flakes::io {
class IContentProvider;
}

namespace whiteout::flakes::io::d4_export {

/// A map's mip 0 as RGBA8, and whether its colour is sRGB.
struct Map8 {
    u32 width = 0;
    u32 height = 0;
    bool srgb = false;
    std::vector<u8> texels;
};

/// Bilinear in linear values, wrapping or clamped to the edge: what the sampler
/// hands the program.
Vector4f Sample(const Map8& map, Vector2f uv, bool clamp = false);

/// HLSL's saturate, NaN to 0.
f32 Saturate(f32 v);
/// The programs' `powExp2`: 0 to a positive power is 0.
f32 PowExp2(f32 base, f32 power);
/// math/color.slang's, the hue 0..1.
Vector3f RgbToHsv(const Vector3f& c);
Vector3f HsvToRgb(const Vector3f& hsv);

/// A @p width by @p height RGBA8 image, @p shade giving each texel's linear
/// value at its centre: the colour stored as sRGB when @p srgb, the alpha as it
/// is. @p shade is called from several threads.
::whiteout::textures::Texture MakeImage(u32 width, u32 height, bool srgb,
                                        const std::function<Vector4f(Vector2f)>& shade);

/// The maps one export reads, each once.
class MapCache {
public:
    /// Null @p provider reads nothing.
    explicit MapCache(IContentProvider* provider) : provider_(provider) {}

    /// The map at storage path @p path; null when it does not read.
    const Map8* Get(const std::string& path);

private:
    std::optional<Map8> Read(const std::string& path);

    IContentProvider* provider_;
    std::map<std::string, std::optional<Map8>> maps_;
};

/// One of a surface's maps: its texture (into GetTextures(), -1 for its
/// constant), its UV transform, and the constant it reads without one.
struct MapRef {
    i32 texture = -1;
    ::whiteout::models::wem::Matrix3x2f uv;
    Vector4f absent{0, 0, 0, 0};
};

MapRef MapOf(const renderer::profiles::diablo4::D4Surface& s, u32 map);
bool SameUv(const ::whiteout::models::wem::Matrix3x2f& a, const ::whiteout::models::wem::Matrix3x2f& b);
/// The game's G-buffer metal: three bits.
f32 QuantisedMetal(f32 metal);

/// Where a composed map's maps come from.
struct Composer {
    const std::vector<renderer::model::TextureData>& textures;
    MapCache& maps;

    const Map8* MapFor(const MapRef& ref) const;
    /// @p ref at the albedo's @p uv0, through its own transform; its constant without @p map.
    static Vector4f Read(const Map8* map, const MapRef& ref, Vector2f uv0);
};

/// What a material's programs make of its maps, all laid out as its albedo is.
/// One it has nothing to say with is left out.
struct ComposedMaps {
    std::optional<::whiteout::textures::Texture> albedo; ///< sRGB, the albedo's alpha kept
    std::optional<::whiteout::textures::Texture> orm;    ///< linear: occlusion, roughness, metal
    std::optional<::whiteout::textures::Texture> normal; ///< x right, y up the image, z
    std::optional<::whiteout::textures::Texture> glow;   ///< sRGB; times @ref glowScale it is the light given
    f32 glowScale = 0.0f;
};

/// Which of them to make.
struct ComposeWants {
    bool albedo = false;
    bool orm = false;
    bool normal = false;
    bool glow = false;
};

/// What the actor program does to its maps that no slot of a material says.
ComposeWants ActorComposes(const renderer::profiles::diablo4::D4Surface& s,
                           const renderer::profiles::diablo4::D4ActorAppearance& dye);
/// The same of the environment program.
ComposeWants EnvironmentComposes(const renderer::profiles::diablo4::D4Surface& s);
/// Whether a program reads a map at the second UV set, so its maps need the
/// geometry's raster.
bool ReadsSecondUv(const renderer::profiles::diablo4::D4Surface& s);

/// @p raster may be null where the program reads one UV set.
ComposedMaps ComposeActor(const renderer::profiles::diablo4::D4Surface& s,
                          const renderer::profiles::diablo4::D4ActorAppearance& dye, const Composer& composer,
                          const ComposeWants& wants, const UvRaster* raster);
/// No ORM without a roughness, metal or AO map.
ComposedMaps ComposeEnvironment(const renderer::profiles::diablo4::D4Surface& s, const Composer& composer,
                                const ComposeWants& wants, const UvRaster* raster);
/// The layered program (d4_layered.slang): both layers, their edges and
/// cavities, over the mesh's own UVs. Every map of it is made.
ComposedMaps ComposeLayered(const renderer::profiles::diablo4::D4Surface& s, const Composer& composer,
                            const UvRaster& raster);

} // namespace whiteout::flakes::io::d4_export

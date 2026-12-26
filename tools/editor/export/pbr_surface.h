#pragma once

// ============================================================================
// A metallic-roughness material of a WEM document as the surface it lights as:
// diffuse, reflectance, roughness, occlusion, emission and coverage at any
// place on its map, in linear light. What an encoder for a game (pbr_encode.h)
// writes its own maps from.
//
// The slots of a material may each have their own transform, UV set, wrapping
// and size. They are read here as one map laid out by one transform, which is
// what a target with a single set of coordinates needs.
// ============================================================================

#include "baked_texture.h"

#include "io/wem/uv_raster.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/document.h>

#include <array>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes {

namespace io {
class IContentProvider;
}

/// @brief One place of a surface, in linear light.
struct PbrTexel {
    Vector3f albedo{1, 1, 1}; ///< The base colour as it is stated.
    Vector3f diffuse{1, 1, 1};
    Vector3f f0{0, 0, 0}; ///< What it reflects head-on.
    f32 roughness = 1.0f;
    f32 occlusion = 1.0f;
    f32 coverage = 1.0f;
};

/// @brief One level of a texture, read bilinearly.
class PbrImage {
public:
    /// @p texture is RGBA8.
    PbrImage(std::shared_ptr<const ::whiteout::textures::Texture> texture, u32 mip, bool srgb);
    PbrImage(const PbrImage&) = delete;
    PbrImage& operator=(const PbrImage&) = delete;

    /// At half the size, averaged in linear light.
    std::shared_ptr<const PbrImage> Halved() const;

    u32 width() const {
        return width_;
    }
    u32 height() const {
        return height_;
    }
    /// Linear, 0..1; the alpha is never a colour.
    Vector4f At(Vector2f uv, ::whiteout::models::wem::WrapMode u, ::whiteout::models::wem::WrapMode v) const;

private:
    PbrImage() = default;
    Vector4f Texel(u32 x, u32 y) const;

    std::shared_ptr<const ::whiteout::textures::Texture> texture_; ///< Holds @ref texels_, unless halved.
    std::vector<u8> own_;
    const u8* texels_ = nullptr;
    u32 width_ = 1;
    u32 height_ = 1;
    bool srgb_ = false;
};

/// @brief A surface ready to be read.
class PbrSurface {
public:
    struct Size {
        u32 width = 4;
        u32 height = 4;
    };

    /// How the maps made of it are laid out: the coordinates and wrapping every
    /// slot of the target takes. Its texture is none.
    ::whiteout::models::wem::TextureInput layout;
    Size size;         ///< What its colour, reflectance and occlusion need.
    Size normalSize;   ///< And its normal map.
    Size emissiveSize; ///< And its emission.
    bool hasNormal = false;
    bool hasEmission = false;
    /// All it is made of: surfaces of one recipe are one.
    std::string recipe;
    std::string normalRecipe;
    /// The texture its maps are named after, or kInvalidIndex.
    u32 named = ::whiteout::models::wem::kInvalidIndex;

    PbrTexel At(Vector2f place) const;
    Vector3f EmissionAt(Vector2f place) const;
    /// The normal map there: x right and y up the image, 0..1 as stored.
    Vector2f NormalAt(Vector2f place) const;

private:
    friend class PbrSurfaceReader;

    struct Map {
        std::shared_ptr<const PbrImage> image; ///< Null for none.
        std::shared_ptr<const io::UvRaster> raster;
        /// From a place on the layout (or, with a raster, from the other UV
        /// set) to the map.
        ::whiteout::models::wem::Matrix3x2f to;
        ::whiteout::models::wem::WrapMode wrapU = ::whiteout::models::wem::WrapMode::Repeat;
        ::whiteout::models::wem::WrapMode wrapV = ::whiteout::models::wem::WrapMode::Repeat;

        explicit operator bool() const {
            return image != nullptr;
        }
        Vector4f At(Vector2f place) const;
    };

    Map base_, normal_, orm_, roughness_, metallic_, occlusion_, emissive_;
    Vector4f baseFactor_{1, 1, 1, 1};
    Vector3f emissiveFactor_{0, 0, 0};
    f32 roughnessFactor_ = 1.0f;
    f32 metallicFactor_ = 1.0f;
    /// The ORM's alpha is what a dielectric reflects, over io::kOwReflectanceRange.
    bool reflectanceInAlpha_ = false;
    bool steppedMetal_ = false; ///< Diablo IV's own metal map.
};

/// @brief Reads the materials of one document, a texture once while it is in use.
class PbrSurfaceReader {
public:
    /// @p baked are textures of @p document that have no file; both outlive this.
    /// No map is asked larger than @p maxSize.
    PbrSurfaceReader(const ::whiteout::models::wem::Document& document, io::IContentProvider* provider,
                     const std::map<u32, BakedTexture>& baked, u32 maxSize,
                     ::whiteout::models::wem::Diagnostics& diagnostics);

    /// @brief Material @p material of @p set, which belongs to @p model; nothing
    ///        when its body is not a metallic-roughness one.
    std::optional<PbrSurface> Read(const ::whiteout::models::wem::Model& model,
                                   const ::whiteout::models::wem::ProfileMaterialSet& set, u32 material);

    /// @brief Only what tells one surface from another, with no texture read.
    std::string RecipeOf(const ::whiteout::models::wem::Material& material, u32 index) const;

private:
    using TextureInput = ::whiteout::models::wem::TextureInput;

    /// A texture decoded, its levels past maxSize_ dropped.
    struct Decoded {
        std::shared_ptr<const ::whiteout::textures::Texture> texture;
        u32 first = 0; ///< The largest level kept.
        u32 levels = 1;
        usize bytes = 0;
    };
    Decoded Decode(u32 texture);
    std::shared_ptr<const PbrImage> Level(const Decoded& decoded, u32 down, bool srgb) const;

    using Corners = std::map<u32, std::vector<io::UvCorner>>; ///< By material slot.
    const Corners& CornersOf(const ::whiteout::models::wem::Model& model, u32 setA, u32 setB);

    const ::whiteout::models::wem::Document& document_;
    io::IContentProvider* provider_;
    const std::map<u32, BakedTexture>& baked_;
    u32 maxSize_;
    ::whiteout::models::wem::Diagnostics& diagnostics_;
    std::list<std::pair<u32, Decoded>> decoded_; ///< The last used first.
    std::map<std::array<u32, 3>, Corners> corners_;
};

} // namespace whiteout::flakes

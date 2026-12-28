#pragma once

// ============================================================================
// What a surface of Overwatch's has besides its plain maps that ends in its
// colour: dyes, an overlay, the room behind a window. An export says it as a
// mark of a section, and the maps made for a file have it worked in.
// ============================================================================

#include "io/ow/ow_material.h"
#include "whiteout/flakes/types.h"

#include <array>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::io {

namespace ow_maps {
struct Image;
}

struct OwColorWork {
    enum class Does : u8 {
        Nothing,
        Dyes,    ///< OwGearDesc::dyed: where each of three dyes is, and the greys.
        Palette, ///< OwGearDesc::palette: its index, its colours, its tiles and the greys.
        Team,    ///< OwTeamDyes: which dyes there are, the greys, and how much of each.
        Overlay, ///< A colour counted twice, and what the glossiness is multiplied by.
        Room,    ///< OwWindowDesc: the room and the curtain, as seen straight on.
        Glass,   ///< OwGlassDesc::Team: the grey a ramp makes the tint of.
    };
    struct Map {
        std::string path; ///< Empty for none.
        /// Where it lies on the picture that is made, by whole repeats.
        Vector2f scale{1.0f, 1.0f};
        Vector2f offset{0.0f, 0.0f};
        /// It does not lie on it so: its mean counts.
        bool apart = false;
    };
    Does does = Does::Nothing;
    std::array<Map, 4> maps;
    std::vector<f32> numbers; ///< What each does with them is ow_color_work.cpp's.

    explicit operator bool() const {
        return does != Does::Nothing;
    }
    /// It changes how the surface shines, too.
    bool shines() const {
        return does == Does::Dyes || does == Does::Palette || does == Does::Team ||
               (does == Does::Overlay && !maps[1].path.empty());
    }
};

/// @brief The part of a surface's two layers an export draws a triangle with.
enum class OwLayerPart : u8 { Lower, Upper };

/// @brief What @p desc has, or its upper layer has, to work into a colour that lies as its
///        @p base does. @p pathOf names the file of one of its maps, empty for none.
OwColorWork OwColorWorkOf(const OwSurfaceDesc& desc, OwLayerPart part, OwSurfaceDesc::Map base,
                          const std::function<std::string(OwSurfaceDesc::Map)>& pathOf);

/// @brief @p work as text, for a document's mark; empty for nothing.
std::string OwColorWorkText(const OwColorWork& work);
/// @brief The reverse; nothing for any other text.
OwColorWork OwColorWorkOfText(std::string_view text);

/// @brief A texel of a surface on its way into the maps that are made.
struct OwWorkedTexel {
    Vector3f color{0.0f, 0.0f, 0.0f}; ///< Linear.
    f32 alpha = 1.0f;                 ///< The base colour's.
    f32 reflectance = 0.5f;
    f32 gloss = 0.3f;
    f32 light = 1.0f; ///< How much of the glow there is.
};

/// @brief Does a work to one texel after another.
class OwColorWorker {
public:
    using Read = std::function<std::shared_ptr<const ow_maps::Image>(const std::string&)>;

    OwColorWorker(OwColorWork work, const Read& read);
    ~OwColorWorker();
    OwColorWorker(OwColorWorker&&) noexcept;
    OwColorWorker& operator=(OwColorWorker&&) noexcept;

    /// Whether every map it needs could be read.
    bool ready() const {
        return ready_;
    }
    /// The largest of the maps that lie on the picture, for how large that has to be.
    u32 width() const;
    u32 height() const;
    /// @p uv is over the picture; called from several threads.
    void Do(const Vector2f& uv, OwWorkedTexel& texel) const;

private:
    struct Dye;
    void WearDyes(const Vector2f& uv, OwWorkedTexel& texel) const;
    void WearPalette(const Vector2f& uv, OwWorkedTexel& texel) const;
    void WearTeam(const Vector2f& uv, OwWorkedTexel& texel) const;
    std::array<f32, 4> See(usize map, const Vector2f& uv) const;
    Vector4f Row(usize row) const;

    OwColorWork work_;
    std::array<std::shared_ptr<const ow_maps::Image>, 4> images_;
    std::array<std::array<f32, 4>, 4> means_{};
    bool ready_ = false;
};

} // namespace whiteout::flakes::io

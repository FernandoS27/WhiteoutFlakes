#pragma once

// ============================================================================
// The print colour of a surface point (PRINT_EXPORT_DESIGN.md §7): what the
// material gives it before lighting, every layer folded in the order and the
// space the game folds it in, the team colour in, light left out.
// ============================================================================

#include "../interchange_export.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/textures/texture.h>

#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes::print {

/// Every texture the evaluators sample, decoded once: the staging's bake where
/// it made one, the provider's file otherwise.
class PrintTextures {
public:
    PrintTextures(const StagedInterchange& staged, io::IContentProvider* provider)
        : staged_(staged), provider_(provider) {}

    /// Document texture @p texture as RGBA8, or null when it will not decode.
    const ::whiteout::textures::Texture* get(u32 texture);
    /// The file at @p path (a replaceable's stock texture), the same way.
    const ::whiteout::textures::Texture* byPath(const std::string& path);
    /// True the first time it is asked about @p texture: a failure is said once.
    bool firstFailure(u32 texture) {
        return failed_.insert(texture).second;
    }

private:
    const StagedInterchange& staged_;
    io::IContentProvider* provider_;
    std::map<u32, std::optional<::whiteout::textures::Texture>> byIndex_;
    std::map<std::string, std::optional<::whiteout::textures::Texture>> byPath_;
    std::set<u32> failed_;
};

struct PrintColourAt {
    u32 model = 0;
    u32 slot = 0;
    ::whiteout::models::wem::ProfileId profile = ::whiteout::models::wem::ProfileId::Generic;
    /// The team colour on screen, sRGB 0..1.
    Vector3f teamColour{1.0f, 0.0f, 0.0f};
    bool glowAsColour = true;
    /// The vertex colour is baked light, not pigment: a map object's. Diablo
    /// III's always is, and is never asked.
    bool tintIsLight = false;
    /// The clip and time drawn: layer alphas, flipbooks and moving UVs are read
    /// there, and at their rests without one.
    std::optional<::whiteout::models::wem::PoseAt> pose;
};

/// One material's print colour, its inputs resolved once.
class MaterialColour {
public:
    /// The material bound to `at.slot` in the profile's default look.
    MaterialColour(const ::whiteout::models::wem::Document& document, const PrintColourAt& at,
                PrintTextures& textures, ::whiteout::models::wem::Diagnostics& diagnostics);
    /// One colour everywhere, sRGB.
    explicit MaterialColour(const Vector4f& srgb);

    /// rgb in sRGB 0..1 and coverage in a, at a point whose UV sets read @p uv
    /// and whose vertex colour is @p tint (0..1).
    Vector4f at(std::span<const Vector2f> uv, const Vector4f& tint) const;

    enum class Source : u8 { Constant, Image, Mean, Team, Light, Missing };
    struct Input {
        Source source = Source::Constant;
        const ::whiteout::textures::Texture* image = nullptr;
        Vector4f constant{1.0f, 1.0f, 1.0f, 1.0f};
        Vector4f mean{1.0f, 1.0f, 1.0f, 1.0f};
        f32 weight = 1.0f;
        u32 uvSet = 0;
        f32 transform[2][3] = {{1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}};
        bool transformed = false;
        bool wrapU = true;
        bool wrapV = true;
        /// Data, not colour: never linearised (an ORM's mask).
        bool data = false;
    };
    /// How a step meets the register (`CompositeOp` and `CombinerOp` in one).
    enum class Fold : u8 { Set, Key, Blend, Mod, Mod2x, Decal, Fade, MaskedMod, MaskedMod2x, Keep };
    struct Step {
        Input input;
        Fold rgb = Fold::Set;
        Fold alpha = Fold::Set;
    };

private:
    Vector4f sample(const Input& input, std::span<const Vector2f> uv) const;
    Vector4f folded(std::span<const Vector2f> uv) const;
    Vector4f reforged(std::span<const Vector2f> uv) const;

    bool glow_ = true;
    bool tintIsLight_ = false;
    bool linear_ = false;
    bool pbr_ = false;
    Vector3f team_{1.0f, 0.0f, 0.0f}; ///< In the blend space.
    f32 keyThreshold_ = 0.75f;
    std::vector<Step> steps_;
    std::vector<Input> coverage_;
    std::vector<Input> emissive_;
    Vector4f factor_{1.0f, 1.0f, 1.0f, 1.0f};
    Vector3f emissiveFactor_{0.0f, 0.0f, 0.0f};
    // Reforged's material (PbrDeferred): base, ORM (its alpha the team weight), team.
    std::optional<Input> base_;
    std::optional<Input> orm_;
    std::optional<Input> teamInput_;
};

} // namespace whiteout::flakes::print

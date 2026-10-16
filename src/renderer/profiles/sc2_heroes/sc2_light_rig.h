#pragma once

// The light rig a StarCraft II / Heroes frame shades and tonemaps with: the
// game's DefaultLight (LightingMode::InGame) or GlueBackground (Glue), read
// from the install the last `.m3` came from (io/sc2/sc2_light_data.h), and
// the transcribed core rigs when there is no install to read.
//
// Colours are display-referred editor picks, used as written: the game shades
// in gamma space. The multipliers apply after any de-gamma a linear profile
// makes. Directions are the direction the light TRAVELS, z-up world.

#include "whiteout/flakes/types.h"

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes::io {
class IContentProvider;
struct Sc2LightInfo;
} // namespace whiteout::flakes::io

namespace whiteout::flakes::renderer::profiles::sc2_heroes {

struct Sc2LightRig {
    Vector3f ambient{0.0f, 0.0f, 0.0f};
    Vector3f keyDir{0.0f, 0.0f, -1.0f};
    Vector3f keyColor{0.0f, 0.0f, 0.0f};
    f32 keyMul = 0.0f;
    Vector3f keySpecColor{0.0f, 0.0f, 0.0f};
    f32 keySpecMul = 0.0f;
    Vector3f fillDir{0.0f, 0.0f, -1.0f};
    Vector3f fillColor{0.0f, 0.0f, 0.0f};
    f32 fillMul = 0.0f;
    Vector3f backDir{0.0f, 0.0f, -1.0f};
    Vector3f backColor{0.0f, 0.0f, 0.0f};
    f32 backMul = 0.0f;
    // The HDR multipliers, by name: ambient, the three lights' diffuse, the
    // key's specular, additive emissive.
    f32 hdrAmbientMul = 1.0f;
    f32 hdrDiffuseMul = 1.0f;
    f32 hdrSpecMul = 1.0f;
    f32 hdrEmisMul = 1.0f;
    // The tonemap (pstonemap.fx): b_iOperator and its constants.
    u8 tonemapOperator = 1;
    f32 exposure = 1.0f;
    f32 whitePoint = 1.0f;
    f32 bloomThreshold = 1.0f;
    // Read for the phases that use them: CorrectGamma (off on every shipped
    // rig), the key's shadows, the screen-space AO, the ambient cube.
    bool correctGamma = false;
    bool keyShadows = true;
    f32 shadowPenumbraSize = 0.05f;
    f32 aoRadius = 0.1f;
    f32 aoNoOcclusion = 0.02f;
    f32 aoPower = 1.97f;
    f32 ambientEnvMul = 1.0f;
    std::string ambientEnvMap;
};

Sc2LightRig RigFromLightInfo(const io::Sc2LightInfo& info);

/// The core rigs as transcribed from StarCraft II's lightdata.xml.
const Sc2LightRig& FallbackRig(bool glue);

/// The two rigs of the install the last `.m3` was read from. Kept per install,
/// as Sc2ModelCatalog keeps its index, so alternating providers reads each
/// install's files once.
class Sc2LightRigs {
public:
    /// @p heroes picks Heroes' mods over StarCraft II's; an install that has
    /// only the other game's answers with the other game's rigs.
    void SetContentProvider(io::IContentProvider* provider, bool heroes);

    const Sc2LightRig& Rig(bool glue) const;

    /// Whether Rig answers from the game's data rather than FallbackRig.
    bool FromGame() const noexcept {
        return current_ != nullptr;
    }

private:
    struct Set {
        Sc2LightRig inGame;
        Sc2LightRig glue;
    };
    io::IContentProvider* provider_ = nullptr;
    std::string key_;
    std::shared_ptr<const Set> current_;
    std::vector<std::pair<std::string, std::shared_ptr<const Set>>> cache_;
};

} // namespace whiteout::flakes::renderer::profiles::sc2_heroes

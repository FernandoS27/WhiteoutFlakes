#pragma once

// The light rig a StarCraft II / Heroes frame shades and tonemaps with: a
// tileset light of the game (LightingMode::InGame) or GlueBackground (Glue),
// read from the install the last `.m3` came from (io/sc2/sc2_light_data.h),
// and the transcribed core rigs when there is no install to read.
//
// Colours are display-referred editor picks, used as written: the game shades
// in gamma space. The multipliers apply after any de-gamma a linear profile
// makes. Directions are the direction the light TRAVELS, z-up world.

#include "core/sc2_display.h"
#include "io/install_ref.h"
#include "io/sc2/sc2_terrain_data.h"
#include "renderer/sc2/sc2_ssao_service.h"
#include "whiteout/flakes/types.h"

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace whiteout::flakes::io {
class IContentProvider;
class Sc2LightCatalog;
struct Sc2LightInfo;
} // namespace whiteout::flakes::io

namespace whiteout::flakes::renderer {
class RenderSettings;
}

namespace whiteout::flakes::renderer::profiles::sc2_heroes {

/// A scene light of the game. The directions are where the light travels, on
/// the renderer's axes.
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
    // The colour map the frame ends in.
    core::Sc2Grade grade;
    // Read for the phases that use them: CorrectGamma (off on every shipped
    // rig), the key's shadows, the ambient cube.
    bool correctGamma = false;
    bool keyShadows = true;
    f32 shadowPenumbraSize = 0.05f;
    renderer::sc2::Sc2SsaoLight ao;
    f32 ambientEnvMul = 1.0f;
    std::string ambientEnvMap;
};

Sc2LightRig RigFromLightInfo(const io::Sc2LightInfo& info);

/// @p t of the way from @p a to @p b, as an `Evt_Light` blends the scene: the
/// values in between, a direction turned between the two, and what cannot be
/// in between (the operator, the grading's kind, the shadow switch, the
/// ambient map) @p b's from halfway.
Sc2LightRig BlendSc2LightRigs(const Sc2LightRig& a, const Sc2LightRig& b, f32 t);

/// The rig @p id is @p minutes into the day: the entries on either side of it,
/// blended by how far it stands between them, over midnight too. Nothing for an
/// id @p catalog lacks.
std::optional<Sc2LightRig> Sc2RigAt(const io::Sc2LightCatalog& catalog, std::string_view id, u32 minutes);

struct Sc2EventData;

/// The tileset light InGame shades with when the host names none. Heroes'
/// heroesdata rewrites DefaultLight as a media rig (a key low from the side,
/// specular x2.05), so Heroes takes King's Crest, which is what its core
/// mod's DefaultLight was.
std::string_view DefaultTileset(bool heroes);

/// The core rigs as transcribed from the game's lightdata.xml: DefaultTileset's
/// and StarCraft II's GlueBackground, which Heroes' Glue falls back to as well.
const Sc2LightRig& FallbackRig(bool glue, bool heroes = false);

/// The rigs of the install the last `.m3` was read from, both games'. Kept per
/// install, as Sc2ModelCatalog keeps its index, so alternating providers reads
/// each install's files once.
class Sc2LightRigs {
    struct Install;

public:
    /// @p heroes picks Heroes' rigs over StarCraft II's to light with; an
    /// install that has only the other game's answers with the other game's.
    void SetContentProvider(io::IContentProvider* provider, bool heroes);

    /// The read SetContentProvider makes for an install it has not seen, for a
    /// task thread: @ref Read there, @ref Adopt on the thread that draws.
    struct Prepared {
        io::InstallRef from;
        std::shared_ptr<const Install> install; ///< Null when it has no rigs.
    };
    static Prepared Read(io::IContentProvider& provider);
    void Adopt(Prepared&& prepared);

    /// GlueBackground, or the tileset light @p tileset names; an id the
    /// install lacks, or none, is DefaultTileset's.
    const Sc2LightRig& Rig(bool glue, std::string_view tileset = {}) const;

    /// The rig @p settings asks for: its LightingMode, and its tileset light
    /// for this game.
    const Sc2LightRig& Rig(const RenderSettings& settings) const;

    /// @p event where a model's `Evt_Light` keys light the scene
    /// (SceneManager::Sc2EventLight), else the rig @p settings asks for.
    const Sc2LightRig& Rig(const RenderSettings& settings, const Sc2LightRig* event) const {
        return event ? *event : Rig(settings);
    }

    /// The rig an `Evt_Light` names, @p minutes into the day: any CLight of
    /// @p data's (this game's first), not only a tileset light; null for an id
    /// neither game has.
    const Sc2LightRig* EventRig(std::string_view id, const Sc2EventData* data, u32 minutes) const;

    /// Whether the rigs are Heroes': the game asked for, or the other when
    /// the install has only that one.
    bool Heroes() const noexcept;

    /// A game's tileset lights in the install, sorted; empty when it has none
    /// of that game's.
    const std::vector<std::string>& Tilesets(bool heroes) const;

    /// The textures and the fog of the map lit by @p lighting; with none, the
    /// default ones. Null where the install has no maps of the game.
    const io::Sc2Terrain* Terrain(std::string_view lighting) const;

    /// Whether @p id is one of this game's that changes over the day.
    bool Daily(std::string_view id) const;

    /// Whether Rig answers from the game's data rather than FallbackRig.
    bool FromGame() const noexcept {
        return install_ != nullptr;
    }

private:
    struct Set {
        Sc2LightRig glue;
        Sc2LightRig inGame; ///< DefaultTileset's
        std::vector<std::string> ids;
        std::vector<Sc2LightRig> tilesets; ///< by ids' index
        std::vector<std::string> daily;
        std::vector<io::Sc2Terrain> terrains;
    };
    /// By game: [0] StarCraft II's, [1] Heroes'. Either may be absent.
    struct Install {
        std::shared_ptr<const Set> games[2];
    };
    static std::shared_ptr<const Set> ReadSet(io::IContentProvider& provider, bool heroes);
    const Set* Served() const;

    io::InstallRef from_;
    bool heroes_ = false;
    std::shared_ptr<const Install> install_;
    std::vector<std::pair<std::string, std::shared_ptr<const Install>>> cache_;
    // EventRig's answers, for the data they were read from.
    mutable const Sc2EventData* eventData_ = nullptr;
    mutable u32 eventMinutes_ = 0;
    mutable std::unordered_map<std::string, std::optional<Sc2LightRig>> eventRigs_;
};

} // namespace whiteout::flakes::renderer::profiles::sc2_heroes

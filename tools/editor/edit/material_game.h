#pragma once

// ============================================================================
// The Materials workspace's per-game part (EDIT_MODE_SC2_PROFILE_PLAN.md S4.5):
// what New and Add to <profile> make in a set, and what a texture's edit does
// to a material, for the game the set is written for. A table chosen by the
// profile, as `TvGame` is (tvanim.h); the forms are the UI's, chosen the same
// way.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/fwd.h>
#include <whiteout/models/wem/profile.h>

#include <string>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

/// What a new material is for: a surface, or an emitter Create makes, which
/// draws additive and unlit and may have no texture yet.
enum class MaterialUse : u8 { Surface, Particles };

struct MaterialGame {
    /// @p profile's default material for @p use over document texture
    /// @p colourMap, appended to its set of @p model and bound at @p slot as
    /// @p name: its index in the set, or `kInvalidIndex`. Textures it needs
    /// are appended.
    u32 (*append)(wem::Document& document, u32 model, wem::ProfileId profile, u32 slot, const std::string& name,
                  u32 colourMap, MaterialUse use);
    /// Whether @p material's block names document texture @p texture.
    bool (*names)(const wem::Document& document, const wem::Material& material, u32 texture);
    /// @p material re-derived after document texture @p texture changed from
    /// @p before: a block that names its textures by path follows the path.
    void (*retextured)(wem::Document& document, u32 model, wem::ProfileId profile, u32 material, u32 texture,
                       const wem::TextureRef& before);
};

/// StarCraft II's and Heroes' arm (material_sc2.cpp).
extern const MaterialGame kStarCraftMaterials;

/// The game @p profile's set is written for, or null where the workspace edits
/// none.
const MaterialGame* MaterialGameOf(wem::ProfileId profile);

} // namespace whiteout::flakes::edit

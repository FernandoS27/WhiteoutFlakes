#pragma once

// ============================================================================
// OwAssembly — what an Overwatch file puts on screen: a model and what it
// carries.
//
// An entity has other entities on its hardpoints: a hero's weapons, a turret's
// ammunition. Each says whether it starts hidden. In a match every weapon does
// and a script brings them out, so a hero opened by its file takes its answer
// from the entities the menus show it with (Hero::otherEntities). Its idle is
// theirs too (OwAnimation::PickRest), and so is what only they have it carry.
//
// A skin is its hero read with other files (ow_skins.h). So are the models that
// only a skin has: opened by itself, a body of one is that skin's hero, as the
// body of the hero is the hero.
//
// Clips have effects, and one may have a child play a clip of its own while it
// lasts: a reload opens the weapon too.
// ============================================================================

#include "io/ow/ow_material.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/ow/cloth.h>
#include <whiteout/models/ow/model.h>

#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace whiteout::flakes {
struct ContentRef;
}

namespace whiteout::flakes::io {

class OwAnimation;
class OwAssetCache;

/// @brief How a look has one of its model's material keys drawn.
struct OwSurface {
    bool drawn = true;
    OwSurfaceDesc desc;
};

/// @brief A model and where it hangs.
struct OwPiece {
    using Guid = models::ow::Guid;

    models::ow::Model model;
    std::vector<OwSurface> surfaces; ///< One for each of the model's material keys.
    /// Of the model's parts, those shown to begin with; all of them without a look.
    std::optional<std::vector<u32>> shownParts;
    /// Per cloth of the model, its settings; absent, it is not simulated.
    std::vector<std::optional<models::ow::ClothSettings>> cloth;
    std::shared_ptr<OwAnimation> animation; ///< What it plays; null for nothing.

    // Of a piece that is carried:
    Guid entity = 0;
    Guid identifier = 0; ///< What the body's clips call it by.
    /// The place it hangs from: in this bone of the body, or in the body's space for -1.
    i32 bone = -1;
    models::ow::BoneTransform place;
    bool shown = true;
    /// It is at the body's own place, and only a clip that has it play puts it beside
    /// the body: D.Va's mech. Not drawn while the body plays any other.
    bool beside = false;
};

struct OwAssembly {
    std::vector<OwPiece> pieces; ///< The first is the body, and the only one always there.
};

/// @brief Read @p ref, whose bytes the caller has: a hero, a skin, an entity or a model.
///        Nothing, with the reason on stderr, when that draws nothing.
std::optional<OwAssembly> OwAssemble(const ContentRef& ref, std::span<const u8> bytes,
                                     OwAssetCache& cache);

} // namespace whiteout::flakes::io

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
#include <whiteout/models/ow/ragdoll.h>

#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes {
struct ContentRef;
}

namespace whiteout::flakes::io {

class OwAnimation;
class OwAssetCache;
struct OwGameMaterial;

/// @brief How a look has one of its model's material keys drawn.
struct OwSurface {
    /// Why it is not drawn, if it is not.
    enum class Left : u8 {
        No,
        ByLook,   ///< The look has no material for it, so it is no part of the model.
        Unseen,   ///< Drawn into shadows alone: collision, volumes.
        NoShader, ///< By a shader of its own that we have no counterpart of.
    };
    Left left = Left::No;
    OwSurfaceDesc desc;
    /// What the game draws it with; null unless that was asked for.
    std::shared_ptr<const OwGameMaterial> game;

    bool drawn() const {
        return left == Left::No;
    }
};

/// @brief A model and where it hangs.
struct OwPiece {
    using Guid = models::ow::Guid;

    models::ow::Model model;
    Guid file = 0; ///< The model's own; in a skin, that skin's.
    /// What the listfile calls the model beyond whose it is, `pulse_pistol`, and each of
    /// its Model::partIds. Empty for nothing.
    std::string name;
    std::vector<std::string> partNames;
    std::vector<OwSurface> surfaces; ///< One for each of the model's material keys.
    /// Of the model's parts, those shown to begin with; all of them without a look.
    std::optional<std::vector<u32>> shownParts;
    /// Per cloth of the model, its settings; absent, it is not simulated.
    std::vector<std::optional<models::ow::ClothSettings>> cloth;
    /// How its entity uses the model's rig, which here swings whenever there is one.
    models::ow::RagdollSettings ragdoll;
    models::ow::Guid clipSkeleton = 0; ///< What the clips it has played were made for.
    std::shared_ptr<OwAnimation> animation; ///< What it plays; null for nothing.

    // Of a piece that is carried:
    Guid entity = 0;
    Guid identifier = 0; ///< What the body's clips call it by.
    /// The place it hangs from: in this bone of the body, or in the body's space for -1.
    i32 bone = -1;
    models::ow::BoneTransform place;
    bool shown = true;
    /// It is at the body's own place, and only a clip that has it play puts it beside
    /// the body: D.Va's mech, Bastion's bird. Not drawn while the body plays any other.
    bool beside = false;
};

struct OwAssembly {
    std::vector<OwPiece> pieces; ///< The first is the body, and the only one always there.
    /// The body's model as the catalog knows it (in a skin, the one it stands for),
    /// and the look it wears.
    OwPiece::Guid model = 0;
    OwPiece::Guid look = 0;
    /// What was opened, by which a skin is chosen for it (OwAssetCache::ChooseSkin); the skin
    /// that is worn; and the model that skin puts in @ref model's place. 0 without a skin.
    OwPiece::Guid opened = 0;
    OwPiece::Guid skin = 0;
    OwPiece::Guid skinModel = 0;
    std::string locale; ///< Of the textures with words in them, where there are any.
};

/// @brief Read @p ref, whose bytes the caller has: a hero, a skin, an entity or a model.
///        Nothing, with the reason on stderr, when that draws nothing.
std::optional<OwAssembly> OwAssemble(const ContentRef& ref, std::span<const u8> bytes,
                                     OwAssetCache& cache);

} // namespace whiteout::flakes::io

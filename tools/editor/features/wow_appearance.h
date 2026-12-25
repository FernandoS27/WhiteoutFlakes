#pragma once

// ============================================================================
// World of Warcraft looks on the active `.m2` or `.wmo`: a creature's skin and
// a map object's furniture. A character's are features/wow_wardrobe.h's.
//
// Both are host decisions: a skin is a property of the display record a
// creature was spawned with, not of the model. Changing it restyles the actor
// where it stands (see DocumentLoader::RestyleOrReload).
//
// Abstract so a build without `.m2` support has no implementation to link:
// MakeWowAppearance returns null there.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <memory>
#include <string>
#include <vector>

namespace whiteout::flakes::renderer {
class RenderService;
}

namespace whiteout::flakes {

class DocumentLoader;
class DocumentManager;

class WowAppearance {
public:
    virtual ~WowAppearance() = default;

    /// The skins the active model can wear. Empty when it is not a creature.
    virtual std::vector<std::string> SkinNames() const = 0;
    virtual u32 Skin() const = 0;
    virtual void SetSkin(u32 skin) = 0;

    /// One MODS doodad set of the active world map object. Set 0 comes first
    /// and is always on; the others are the placement's choice.
    struct DoodadSet {
        std::string name;
        bool active = false;
    };
    /// Empty when the active model is not a `.wmo` or has no second set.
    virtual std::vector<DoodadSet> DoodadSets() const = 0;
    virtual void SetDoodadSetActive(u32 set, bool active) = 0;

    /// Re-apply the look passes to the active document's model, when the client
    /// databases land behind a model spawned before them. The ACTIVE document
    /// only: the restyle resolves its actor through the active scene, so
    /// background tabs pick the tables up on their next restyle instead.
    virtual void RestyleActiveModel() = 0;
};

/// Null without `.m2` support.
std::unique_ptr<WowAppearance> MakeWowAppearance(renderer::RenderService& service, DocumentManager& documents,
                                                 DocumentLoader& loader);

} // namespace whiteout::flakes

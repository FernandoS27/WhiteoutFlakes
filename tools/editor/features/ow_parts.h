#pragma once

// ============================================================================
// What an Overwatch model on screen shows: the things it carries (its weapons
// are models of their own), the parts of its own mesh, where a newer hero has
// its weapons instead, and what is left out of it. The files name none of them:
// the listfile does, and what it has no name for is numbered. And the look it
// wears, of those the game has it in.
//
// Addressed through the focus actor, as Diablo III's wardrobe is. Abstract so a
// build without Overwatch has no implementation to link: MakeOwParts returns
// null there.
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

class OwParts {
public:
    virtual ~OwParts() = default;

    struct Row {
        i32 number = 0; ///< In its list, from 1.
        std::string id; ///< The game's number: of a carried thing's file, or of the part.
        std::string name;   ///< By the listfile; empty for none. No two in a list are the same.
        std::string listed; ///< What a listfile calls it by.
        bool shown = true;
        u32 part = 0; ///< Into the adapter's.
    };
    struct Look {
        std::string id;  ///< The game's number.
        u32 onMaps = 0;  ///< How often the model stands on the game's maps with it.
        bool worn = false;
        u64 guid = 0;
    };
    struct Skin {
        std::string name; ///< By the listfile, else the game's number.
        bool worn = false;
        u64 guid = 0;
    };
    struct Rows {
        std::vector<Row> carried;
        std::vector<Row> groups; ///< But for a part all of the mesh belongs to.
        std::vector<Row> unseen;   ///< Collision and volumes; @ref Row::id is empty.
        std::vector<Row> noShader; ///< What Flakes cannot draw yet; the same.
        std::vector<Look> looks; ///< Empty with fewer than two to choose from.
        std::vector<Skin> skins; ///< Those that use the same model; the same.
        bool empty() const {
            return carried.empty() && groups.empty() && unseen.empty() && noShader.empty() &&
                   looks.empty() && skins.empty();
        }
    };
    /// Empty unless the focus actor is an Overwatch model.
    virtual Rows List() const = 0;
    virtual void SetShown(const Row& row, bool shown) = 0;
    /// Opens the model again with it.
    virtual void Wear(const Look& look) = 0;
    virtual void Wear(const Skin& skin) = 0;
};

/// Null without Overwatch support.
std::unique_ptr<OwParts> MakeOwParts(renderer::RenderService& service, DocumentManager& documents,
                                     DocumentLoader& loader);

} // namespace whiteout::flakes

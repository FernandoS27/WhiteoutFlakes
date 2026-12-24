#pragma once

// ============================================================================
// What an Overwatch model on screen shows: the things it carries (its weapons
// are models of their own) and the parts of its own mesh, where a newer hero has
// its weapons instead. The files name neither, so both are numbered.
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

class DocumentManager;

class OwParts {
public:
    virtual ~OwParts() = default;

    struct Row {
        i32 number = 0; ///< In its list, from 1.
        std::string id; ///< The game's number: of a carried thing's file, or of the part.
        bool shown = true;
        u32 part = 0; ///< Into the adapter's.
    };
    struct Rows {
        std::vector<Row> carried;
        std::vector<Row> groups; ///< But for a part all of the mesh belongs to.
    };
    /// Empty unless the focus actor is an Overwatch model.
    virtual Rows List() const = 0;
    virtual void SetShown(const Row& row, bool shown) = 0;
};

/// Null without Overwatch support.
std::unique_ptr<OwParts> MakeOwParts(renderer::RenderService& service, DocumentManager& documents);

} // namespace whiteout::flakes

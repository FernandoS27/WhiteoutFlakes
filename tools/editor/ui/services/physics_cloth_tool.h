#pragma once

// ============================================================================
// Physics ▸ Create ▸ Cloth's *Choose faces* (EDIT_MODE_PHYSICS_CLOTH_DESIGN.md
// §4.2): the Mesh workspace's own polygon selection, picked in the Physics
// view through the element levels' views -- a click, a marquee or a lasso, a
// double-click's connected part, a brush -- under the editor's one modifier
// rule, and shown as the Mesh workspace shows it. Beside it, the cloth the
// faces would make: the pins Blizzard's rule gives and the hang line, and the
// readout's counts.
//
// The overlay owns it and runs it while it is armed, before its own picks;
// the verbs are `edit/physics_cloth`'s.
// ============================================================================

#include "edit/element_selection.h"
#include "edit/physics_cloth.h"
#include "edit/session_key.h"
#include "ui/drag_select.h"
#include "whiteout/flakes/types.h"

#include <imgui.h>

#include <vector>

namespace whiteout::flakes {

struct UiContext;
class ElementOverlay;

namespace edit {
class EditSession;
}

class ClothFaceTool {
public:
    ClothFaceTool(UiContext& ctx, ElementOverlay& elements);

    /// One frame while armed. True when the left button is the tool's. With
    /// @p wholeMeshes a pick takes every face of the mesh it lands on, as one
    /// thing under the same modifiers, a drag catches the meshes behind as
    /// well, and there is no brush: the Soft Body tool's *Meshes*.
    bool Run(edit::EditSession& session, bool blocked, bool wholeMeshes = false);
    /// Put down: nothing in hand outlives it.
    void Cancel() {
        drag_.Cancel();
        brushing_ = false;
        hoverMesh_ = ~0u;
    }
    /// The mesh a click would take from, or none.
    u32 HoveredMesh() const {
        return hoverMesh_;
    }

    /// The faces chosen, in the document's numbering, and the cloth they
    /// would make with the view's form; made again when either moves.
    const edit::ChosenFaces& Chosen(edit::EditSession& session);
    const edit::wem::ClothPreview& Preview(edit::EditSession& session);
    /// The recipe *Make cloth* takes: the view's form, named, with the
    /// proposal's bones when it names none.
    edit::wem::ClothRecipe Recipe(edit::EditSession& session);

    // The ways to choose (§4.2), over every mesh the levels offer.
    /// *By bone*: the faces whose vertices take at least half their weight
    /// from @p bones, replacing the choice unless @p add.
    void ByBone(edit::EditSession& session, std::span<const u32> bones, bool add);
    /// Grow, Shrink, All, None, Invert, Linked.
    void Command(edit::EditSession& session, edit::ElementCommand command);
    /// *Faces…*: cloth @p cloth's faces, chosen.
    void ChooseCloth(edit::EditSession& session, u32 cloth);

private:
    void Publish(edit::EditSession& session);

    UiContext& ctx_;
    ElementOverlay& elements_;
    ui::DragSelect drag_;
    bool brushing_ = false;
    u32 hoverMesh_ = ~0u;
    std::vector<u32> hover_;
    /// Every face of the mesh last asked whole, until the document moves.
    u32 wholeMesh_ = ~0u;
    edit::KeyMark wholeFor_;
    std::vector<u32> whole_;

    struct Key {
        u64 session = 0;
        u32 generation = ~0u;
        u32 selection = ~0u;
        std::vector<u8> form;
        bool operator==(const Key&) const = default;
    };
    Key chosenKey_, previewKey_;
    edit::ChosenFaces chosen_;
    edit::wem::ClothPreview preview_;
};

} // namespace whiteout::flakes

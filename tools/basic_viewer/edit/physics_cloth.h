#pragma once

// ============================================================================
// Physics ▸ Cloth's edits (EDIT_MODE_PHYSICS_CLOTH_DESIGN.md §4, §6): a cloth
// made from faces, made again, given other faces and deleted, each one journal
// entry that keeps the meshes whole, and the clips when a split carries a
// section's channels. The geometry is the library's (`wem/physics/
// cloth_cage.h`); this is the journal's half and the Mesh selection's.
//
// Device-free and UI-free, as physics_edits.h is.
// ============================================================================

#include "edit/physics_edits.h"

#include <whiteout/models/wem/physics/cloth_cage.h>

#include <span>
#include <vector>

namespace whiteout::flakes::edit {

struct ElementSelections;
struct ElementViews;
struct PreparedMesh;

/// The faces *Choose faces* holds (§4.2): the Mesh workspace's polygon
/// selection in document numbering, on one mesh.
struct ChosenFaces {
    u32 mesh = wem::kInvalidIndex;
    std::vector<u32> faces;
    /// The selection spans more than one mesh: a cloth is one mesh's.
    bool split = false;

    bool empty() const {
        return faces.empty();
    }
};

/// The document face each prepared face of @p view stands for: the weld
/// drops no face, so its report's `faceOf` is inverted.
std::vector<u32> DocumentFacesOf(const PreparedMesh& view);

/// @p picks' polygons in document numbering, through @p views' reports. The
/// primary mesh's when several have some.
ChosenFaces ChosenFacesOf(const wem::Model& model, const ElementSelections& picks, const ElementViews& views);

/// @p faces of @p mesh as the polygon selection of its view (@p views), for
/// *Faces…*: the inverse of `ChosenFacesOf`. Leaves @p picks' other meshes.
void ChooseFaces(ElementSelections& picks, const ElementViews& views, u32 mesh, std::span<const u32> faces);

/// Why @p faces cannot be made a cloth, as a catalog key; null when they can.
const char* CanMakeClothFrom(const wem::Document& document, u32 model, const ChosenFaces& faces);

/// *Make cloth* (§6.1) from @p faces with @p recipe; *From other faces* takes
/// @p cageFaces, of the same mesh, as the cage. @p made receives the cloth's id.
PhysicsEdit MakeClothFrom(wem::Document& document, u32 model, const ChosenFaces& faces,
                          const wem::ClothRecipe& recipe, std::vector<u32>* made,
                          std::span<const u32> cageFaces = {});

/// *Remake* (§6.2): cloth @p cloth made again from its own faces with
/// @p recipe; or, with @p faces, *Update cloth* onto those.
PhysicsEdit RemakeCloth(wem::Document& document, u32 model, u32 cloth, const wem::ClothRecipe& recipe,
                        const ChosenFaces* faces = nullptr);

/// *Delete cloth* (§6.2): its faces back where they came from, its cage gone.
PhysicsEdit DeleteCloth(wem::Document& document, u32 model, u32 cloth);

/// *Cloth collider* on a body's shape (§7): @p on adds a collider following
/// it, offered to every cloth; off removes it.
PhysicsEdit SetShapeCollider(wem::Document& document, u32 model, u32 body, u32 shape, bool on);

} // namespace whiteout::flakes::edit

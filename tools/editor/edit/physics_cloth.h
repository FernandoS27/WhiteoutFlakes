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
#include <string>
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

/// What was changed on one of several picked cloths, given to them all: each
/// field of @p edited that is not what its own record in @p document holds goes
/// onto each of @p ids, and a collider or cloth bone added to it or taken from
/// it likewise. A field one of them has none of -- a recipe, StarCraft II's own
/// -- is left there. The records as they become, @p edited's among them.
std::vector<wem::Cloth> SpreadCloth(const wem::Document& document, u32 model, std::span<const u32> ids,
                                    const wem::Cloth& edited);
/// The same for a cloth collider; one that follows a body's shape stays as its
/// shape makes it.
std::vector<wem::ClothCollider> SpreadCollider(const wem::Document& document, u32 model, std::span<const u32> ids,
                                               const wem::ClothCollider& edited);
/// @p cloths, or @p colliders, put in place by id, as one entry.
PhysicsEdit SetCloths(wem::Document& document, u32 model, std::span<const wem::Cloth> cloths);
PhysicsEdit SetColliders(wem::Document& document, u32 model, std::span<const wem::ClothCollider> colliders);

/// *Remake* (§6.2): cloth @p cloth made again from its own faces with
/// @p recipe; or, with @p faces, *Update cloth* onto those.
PhysicsEdit RemakeCloth(wem::Document& document, u32 model, u32 cloth, const wem::ClothRecipe& recipe,
                        const ChosenFaces* faces = nullptr);

/// *Delete cloth* (§6.2): its faces back where they came from, its cage gone.
PhysicsEdit DeleteCloth(wem::Document& document, u32 model, u32 cloth);

/// Which of a cloth's rows need its recipe (EDIT_MODE_PHYSICS_MODES_REDESIGN.md
/// §6.2): a cloth that came with the file has none of them, and keeps its
/// brushes, Collide, Feel and Active.
struct ClothRows {
    bool update = false;
    bool threshold = false;
    bool bones = false;
    bool pinsByRule = false;
    bool bakeInto = false;
    bool simulationMesh = false;
    bool remake = false;
    bool rename = false;
};
ClothRows ClothRowsOf(const wem::Cloth& cloth);

/// What Cloth's steps say of a cloth (§6.3): the faces it draws, its
/// particles and how many are pinned, and the bone it hangs from -- the
/// parent of its cloth bones' first root, `kInvalidNode` with no recipe.
struct ClothCounts {
    u32 faces = 0;
    u32 particles = 0;
    u32 pinned = 0;
    u32 hangsFrom = wem::kInvalidNode;
};
ClothCounts ClothCountsOf(const wem::Model& model, const wem::Cloth& cloth);

/// The clips of @p model whose keys switch cloth @p cloth's *Active* (§6.2),
/// in the document's order.
std::vector<u32> ClipsKeyingActive(const wem::Document& document, u32 model, u32 cloth);

/// The bones an Alt+click on @p bone names in Faces (§6.4): it alone, or with
/// @p chain, a double-click, its chain as `ChainOf` walks it.
std::vector<u32> BonesOfClick(const wem::Model& model, u32 bone, bool chain);
/// What *By bone* chooses for @p bones: the faces of the one mesh they carry
/// the most faces of, since a cloth is one mesh's -- or of @p within, the mesh
/// already chosen when adding, where they carry any. `mesh` is
/// `kInvalidIndex` where they carry none.
struct BoneFaces {
    u32 mesh = wem::kInvalidIndex;
    std::vector<u32> faces;
};
BoneFaces FacesOfBones(const wem::Model& model, std::span<const u32> bones, u32 within = wem::kInvalidIndex);

/// *Pins by the rule* (§6.3): the recipe's pins again, the painted ones taken
/// back. One entry; nothing for a cloth with no recipe.
PhysicsEdit PinsByRule(wem::Document& document, u32 model, u32 cloth);

/// *Rename*: the recipe's name, which is also the prefix of the bones an
/// export makes (EDIT_MODE_PHYSICS_MODES_PLAN.md P9). Nothing for a cloth with
/// no recipe, an empty name or the same one.
PhysicsEdit RenameCloth(wem::Document& document, u32 model, u32 cloth, const std::string& name);

/// *Cloth collider* on a body's shape (§7): @p on adds a collider following
/// it, offered to every cloth; off removes it.
PhysicsEdit SetShapeCollider(wem::Document& document, u32 model, u32 body, u32 shape, bool on);

} // namespace whiteout::flakes::edit

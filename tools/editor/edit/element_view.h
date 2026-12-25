#pragma once

// ============================================================================
// The element levels' view of a mesh (EDIT_MODE_MODELLING_DESIGN.md §4.2): the
// prepared mesh a level picks and selects in, what it is keyed on, and the maps
// from its elements to the drawn ones the renderer's flags name.
//
// Entering a level writes nothing (D1). An unmodelled mesh is prepared on a
// COPY, and the view's numbering is the weld's; a modelled one is its own
// view. The chain to the picture is prepared element -> document element
// (`PrepareReport`) -> drawn element (`wem::DrawnElements`, the export's own
// slicing), never a position match.
//
// Device-free.
// ============================================================================

#include "edit/element_pick.h"
#include "edit/element_selection.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/fwd.h>
#include <whiteout/models/wem/geometry/mesh.h>
#include <whiteout/models/wem/geometry/prepare.h>
#include <whiteout/models/wem/model.h>
#include <whiteout/models/wem/skinning/points.h>

#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace whiteout::flakes::edit {

/// Everything a prepared view depends on (§4.2): a move of any part makes it
/// again.
struct ViewKey {
    u32 meshNumbering = ~0u;
    u32 topology = ~0u;
    u32 positions = ~0u;
    u64 skinPrint = 0; ///< `SkinPrint`: the weld's rule 1 reads bindings.
    /// Moves with anything else of an unmodelled mesh, its name too: the view's
    /// copy holds all of it (`ElementViews::contents`).
    u32 content = 0;

    bool operator==(const ViewKey&) const = default;
};

/// One offered mesh as the element levels see it.
struct PreparedMesh {
    /// The mesh of a file, and what preparing made of it. Kept once the first
    /// edit has written it to the document, whose undo is then this again.
    struct Origin {
        wem::Mesh source;
        wem::Mesh copy;
        wem::geom::PrepareReport report;
    };
    std::shared_ptr<const Origin> origin;
    /// Unmodelled: the prepared copy, the origin's. Modelled: null, and the
    /// view reads the document's mesh by index -- never by pointer, since the
    /// model's vector reallocates on a merge or an undo.
    std::shared_ptr<const wem::Mesh> copy;
    /// Modelled: whether its elements are still numbered as the copy's.
    bool asCopy = false;
    wem::geom::PrepareReport report; ///< Identity maps when modelled.
    wem::skinning::PointTable points;
    wem::skinning::PointJoins joins; ///< Whether a move left `points` standing.
    ElementCast cast;
    ViewKey key;
    /// The `ViewPose::key` the cast's positions are posed at; 0 is rest, which
    /// is where a view is made and a live drag refits it (mesh_pose.h).
    u64 posedAt = 0;

    const wem::Mesh& View(const wem::Model& model, u32 mesh) const {
        return copy ? *copy : model.meshes[mesh];
    }
    /// What preparing @p document would make, where it has been: null for
    /// another mesh than the one the copy was made from.
    const wem::Mesh* PreparedOf(const wem::Mesh& document) const;
};

/// @p document prepared on a copy (§2.2), with its point table and cast. Pure,
/// so it runs on a task; the copy is made by the caller.
PreparedMesh PrepareView(wem::Mesh document, const ViewKey& key);
/// A modelled mesh's view: its connectivity built (a cache, not a write), its
/// point table and cast, and identity maps.
PreparedMesh ModelledView(wem::Mesh& document, const ViewKey& key);

/// Whether the vertices, half-edges and faces of @p a and @p b are numbered
/// alike, one without its connectivity as building it would number them.
bool SameNumbering(const wem::Mesh& a, const wem::Mesh& b);
/// @p view of an unmodelled mesh made @p document's own, which a first edit
/// wrote the copy to: nothing is built again. False, and nothing done, when
/// the edit left other elements than the copy's.
bool TakeOver(PreparedMesh& view, const wem::Mesh& document);
/// The way back: @p view reads its copy again, for a document that holds the
/// file's mesh once more. Its cast and points are the copy's after it.
void GiveBack(PreparedMesh& view);

/// A drawn part of the file's mesh by the elements of the copy prepared from
/// it. Preparing joins points and never parts one, so what is drawn of the file
/// is a picture of the copy too, and the first edit needs no other.
struct PreparedElements {
    std::shared_ptr<const wem::DrawnElements> drawn;
    /// Every drawn vertex and triangle has its element. Preparing can leave a
    /// broken face out, and what drew it is then of nothing.
    bool whole = true;
};
/// @p drawn of `origin.source` as elements of @p copy, which @p report made.
PreparedElements AsPrepared(const wem::DrawnElements& drawn, const wem::Mesh& copy,
                            const wem::geom::PrepareReport& report);

/// Per drawn geoset of a mesh, its elements as the prepared view's (§4.2).
struct DrawnMap {
    u32 geoset = 0;
    /// The elements the spans are of.
    std::shared_ptr<const wem::DrawnElements> of;
    std::span<const u32> vertexOf; ///< Per drawn vertex: the prepared vertex.
    std::span<const u32> faceOf;   ///< Per drawn triangle: the prepared face.
    /// Per drawn edge, in the renderer's list (`core::BuildMeshEdges` over
    /// the drawn triangles): the prepared edge, or `kInvalidIndex` for a
    /// diagonal, which no prepared edge is.
    std::vector<u32> edgeOf;
    /// Per drawn edge, its two ends as prepared vertices: what names a
    /// diagonal, which has no edge id (Turn's hover, §3.4).
    std::vector<u32> edgeEnds;
};

/// @p drawn, geoset @p geoset's, whose elements are @p viewMesh's:
/// `view.View(...)`, with its connectivity built.
DrawnMap MapDrawn(u32 geoset, std::shared_ptr<const wem::DrawnElements> drawn, const wem::Mesh& viewMesh);

/// The element levels' cache, one per document, held by the session
/// (`EditSession::ElementCache`, plan C56).
struct ElementViews {
    /// Per document mesh; null for one not built.
    std::vector<std::unique_ptr<PreparedMesh>> views;
    /// Per document mesh, its drawn maps, made when the maps or the view moved.
    std::vector<std::vector<DrawnMap>> drawn;
    /// What the drawn maps were made from: the drawn file's serial, and each
    /// view's key but for its positions, none for a mesh not offered.
    u32 drawnGeneration = ~0u;
    std::vector<std::optional<ViewKey>> drawnKeys;
    /// Meshes a task is preparing, and the key it is preparing them at; and
    /// the key each offered mesh wants now, which a finished task is checked
    /// against, so a result made for a key that has since moved is dropped.
    std::vector<ViewKey> pending;
    std::vector<u8> preparing;
    std::vector<ViewKey> wanted;
    u32 meshNumbering = ~0u;
    /// `SkinPrint` per mesh, taken once per session generation.
    std::vector<u64> prints;
    /// Per unmodelled mesh, what it held at that generation, and how often that
    /// changed. The arrays are shared with the document's.
    std::vector<wem::Mesh> seen;
    std::vector<u32> contents;
    u32 printGeneration = ~0u;

    const PreparedMesh* Of(u32 mesh) const {
        return mesh < views.size() ? views[mesh].get() : nullptr;
    }
};

/// Whether a selection made in a view at @p have survives the view being made
/// again at @p want (§4.3's retention):
/// - never across a mesh numbering move;
/// - always when a geometry step set it at @p want's counters (@p stamped,
///   `EditSession::SelectionStamp`): the step chose it for that numbering;
/// - otherwise, on a modelled mesh, always: its numbering is its own, and
///   only geometry steps move it, each carrying its selection;
/// - on an unmodelled one only when nothing the weld reads has moved, since its
///   numbering is the weld's: the bindings and positions, but no name and no
///   material (`ViewKey::content`).
bool SelectionSurvives(const ViewKey& have, const ViewKey& want, bool modelled, bool stamped);

/// When element flags are sent (§6.2): when the selection's serial, the maps
/// or the level moved, and again every frame until every geoset has taken
/// them (Skin's `landed`: a geoset not yet uploaded refuses).
struct FlagPublisher {
    u32 serial = ~0u;
    u32 maps = ~0u;
    MeshLevel level = MeshLevel::Mesh;
    bool landed = false;

    bool Needs(u32 serialNow, u32 mapsNow, MeshLevel levelNow) const {
        return serialNow != serial || mapsNow != maps || levelNow != level || !landed;
    }
    void Sent(u32 serialNow, u32 mapsNow, MeshLevel levelNow, bool allLanded) {
        serial = serialNow;
        maps = mapsNow;
        level = levelNow;
        landed = allLanded;
    }
};

} // namespace whiteout::flakes::edit

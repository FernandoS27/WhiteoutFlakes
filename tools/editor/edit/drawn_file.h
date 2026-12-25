#pragma once

// ============================================================================
// The file the actor on screen was built from, as the document reaches it
// (EDIT_MODE_SC2_PROFILE_PLAN.md S2, P10).
//
// The editor edits a `wem::Document` and draws it as a native actor: an
// `.mdx`, which `toMdx` numbers in its own way, or an `.m3`, which `toM3`
// does. Every host path that crosses from the document to what is drawn -- a
// node to the renderer's hierarchy, a mesh to its geosets, a clip to its
// sequence, a vertex to a drawn vertex -- asks this one object, so each drawn
// format is an arm here rather than a branch at each of them. Each document
// has one (`DocumentState::drawn`) and a Workshop preview that draws its own
// nodes and meshes has another.
//
// Both arms read the map of the conversion the actor was built from, which its
// adapter keeps (P11): `Map` with that actor. Without one a document is
// numbered afresh, and nothing is known of the drawn elements; the `.m3` arm
// has no parts then either.
//
// The maps are the last build's, and so is the mesh each part was drawn from:
// a caller names the mesh whose numbering it reads the elements in, and one
// that is of another numbering reads nothing, which is the truth until the
// redraw lands. The numbering of the copy a mesh was prepared as for the
// levels that edit inside one (element_view.h) is known beside the file's own
// (`FollowPrepared`), so their first edit, which writes the copy to the
// document, and its undo keep the actor.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/geometry/mesh.h>
#include <whiteout/models/wem/profile.h>

#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace whiteout::models::wem {
struct Document;
struct Model;
struct DrawnElements; // converters.h
struct WrittenSkin;   // converters.h
struct M3ExportMap;   // converters.h
struct MdxExportMap;  // converters.h
namespace geom {
struct PrepareReport; // geometry/modelling.h
}
} // namespace whiteout::models::wem

namespace whiteout::flakes {
struct NodeOverride;      // whiteout/flakes/pose_request.h
enum class DrawnAs : u8; // documents/workspace_traits.h
}

namespace whiteout::flakes::renderer {
class RenderService;
}
namespace whiteout::flakes::renderer::model {
struct Actor;
class IAnimationSource;
} // namespace whiteout::flakes::renderer::model

namespace whiteout::flakes::edit {

class EditSession;
struct NodePose;     // anim_sample.h
struct PreparedMesh; // element_view.h

/// The format the actor was built as.
enum class DrawnArm : u8 { Mdx, M3 };

/// What an edit writes onto the actor without a rebuild (the plan's V7). Where
/// the arm takes none, the write is skipped and the rebuild shows the edit.
/// `Deforms` is the host cloth's, which an `.m3` actor leaves to the game's own
/// cloth stage; `SoftDeforms` the soft bodies', which no game runs.
enum class LiveKind : u8 { Cameras, LayerUv, Tint, Geometry, Skin, Deforms, SoftDeforms };

class DrawnFile {
public:
    // Out of line (drawn_file.cpp): the elements are a type of `converters.h`.
    DrawnFile();
    DrawnFile(DrawnFile&&) noexcept;
    DrawnFile& operator=(DrawnFile&&) noexcept;
    ~DrawnFile();

    DrawnArm Arm() const {
        return arm_;
    }
    /// Whether @p kind reaches this arm's actor without a rebuild.
    bool Live(LiveKind kind) const;

    // ---- meshes: per document mesh, the actor's part (MDX: geoset) of each section drawn ----

    const std::vector<std::vector<u32>>& Parts() const {
        return parts_;
    }
    /// Parallel to `Parts()`: the section of its mesh each part draws. A part
    /// is not a section's index: a section the profile leaves out has none,
    /// and a cut or composite section has several.
    const std::vector<std::vector<u32>>& PartSections() const {
        return partSections_;
    }
    /// The session's `MeshNumbering()` the parts were made at.
    u32 MeshNumbering() const {
        return meshNumbering_;
    }
    void SetMeshNumbering(u32 numbering) {
        meshNumbering_ = numbering;
    }

    // ---- nodes: per document node, the actor's handle for it (MDX: its objectId) ----

    std::span<const u32> NodeHandles() const {
        return nodes_;
    }
    /// The session's node `Numbering()` the handles were made at.
    u32 NodeNumbering() const {
        return nodeNumbering_;
    }
    void SetNodes(std::vector<u32> handles) {
        nodes_ = std::move(handles);
    }
    void SetNodeNumbering(u32 numbering) {
        nodeNumbering_ = numbering;
    }
    /// @p node's place in @p actor's hierarchy, or -1 when it has none.
    i32 RendererNode(const renderer::model::Actor& actor, u32 node) const;
    /// `RendererNode` of every node the handles name.
    std::vector<i32> Targets(const renderer::model::Actor& actor) const;
    /// The pose feed's overrides that pose the actor as @p pose: a `replace`
    /// per node of @p model, onto the hierarchy index @p targets gives it.
    /// @p bodies: an `.m3` actor's own rigid stage waits, so the bones bodies
    /// sit on are fed too (`M3PoseOverrides`).
    std::vector<NodeOverride> PoseOverrides(const ::whiteout::models::wem::Document& document, u32 model,
                                            const NodePose& pose, std::span<const i32> targets,
                                            bool bodies = false) const;

    // ---- elements: per part, each drawn vertex's and triangle's element of the mesh drawn ----

    /// Part @p part's of mesh @p mesh, naming the vertices, corners and faces of
    /// @p as, one state of that mesh. Null where the actor kept no map, or was
    /// drawn from a mesh numbered in another way. The object stands while the
    /// part is drawn as it was.
    std::shared_ptr<const ::whiteout::models::wem::DrawnElements>
    Elements(u32 mesh, u32 part, const ::whiteout::models::wem::Mesh& as) const;
    /// Whether mesh @p mesh was drawn from one numbered as @p as is.
    bool IsOf(u32 mesh, const ::whiteout::models::wem::Mesh& as) const;
    /// Whether its elements can be named as @p as numbers them: that, or @p as
    /// is numbered as the copy prepared from it.
    bool Reads(u32 mesh, const ::whiteout::models::wem::Mesh& as) const;
    /// `Reads`, of every drawn vertex, so that @p as can be written onto the actor.
    bool Writes(u32 mesh, const ::whiteout::models::wem::Mesh& as) const;
    /// @p copy, which @p report made of @p source, a mesh numbered as the one
    /// mesh @p mesh is drawn from: its numbering is known from here on.
    void FollowPrepared(u32 mesh, const ::whiteout::models::wem::Mesh& source,
                        const ::whiteout::models::wem::Mesh& copy,
                        const ::whiteout::models::wem::geom::PrepareReport& report);
    /// Per part, the vertex of @p model's mesh each of its vertices is; empty
    /// for a mesh `Reads` says no to.
    std::vector<std::vector<u32>> Vertices(const ::whiteout::models::wem::Model& model) const;
    /// Document-space points or directions, in place, in the basis the arm's
    /// records hold: an `.m3`'s is StarCraft II's.
    void ToDrawnBasis(std::span<Vector3f> vectors) const;
    /// Part @p part of mesh @p mesh in @p actor rewritten in place from @p from,
    /// a state of the mesh, in the arm's own basis and vertex records
    /// (EDIT_MODE_LIVE_GEOMETRY_DESIGN.md §4.2). @p secondSet is the set an
    /// `.mdx` part's second stream carries; an `.m3` record holds every set.
    /// False where the renderer refused it, or `Writes` does.
    bool WriteGeometry(renderer::RenderService& service, u32 actor, u32 mesh, u32 part,
                       const ::whiteout::models::wem::Mesh& from, u32 secondSet = 1) const;
    /// Every part of it.
    bool WriteMesh(renderer::RenderService& service, u32 actor, u32 mesh, const ::whiteout::models::wem::Mesh& from,
                   u32 secondSet = 1) const;
    /// Moved every time a part is drawn from another mesh.
    u32 Serial() const {
        return serial_;
    }

    // ---- the arm's numbering of a document, made apart from any build ----

    /// Parts, elements and node handles for @p model of @p document drawn as
    /// @p profile. @p actor is the one built from it, or from @p staged: the
    /// copy of the document the build converted, where that is another's.
    void Map(const ::whiteout::models::wem::Document& document, u32 model,
             ::whiteout::models::wem::ProfileId profile, const renderer::model::Actor* actor = nullptr,
             const ::whiteout::models::wem::Document* staged = nullptr);
    /// The same from the source an actor would be spawned from.
    void MapSource(const ::whiteout::models::wem::Document& document, u32 model,
                   ::whiteout::models::wem::ProfileId profile, const renderer::model::IAnimationSource* source,
                   const ::whiteout::models::wem::Document* staged = nullptr);
    /// Everything of @p built, the file a rebuild just drew.
    void Land(DrawnFile built);
    /// Whether @p redrawn has the parts of each of @p meshes that this has, so
    /// that they can take these' place in the actor (T1).
    bool SameParts(const DrawnFile& redrawn, std::span<const u32> meshes) const;
    /// @p meshes as @p redrawn drew them, in the parts they are in here.
    void LandMeshes(const DrawnFile& redrawn, std::span<const u32> meshes);
    /// The node handles alone.
    void MapNodes(const ::whiteout::models::wem::Document& document, u32 model,
                  ::whiteout::models::wem::ProfileId profile);
    /// Per document clip, the actor's sequence for it; `kInvalidIndex` for a
    /// clip it does not play as one (a global loop, another model's).
    std::vector<u32> Sequences(const ::whiteout::models::wem::Document& document, u32 model,
                               ::whiteout::models::wem::ProfileId profile) const;
    /// @p clip's alone, or -1.
    i32 Sequence(const ::whiteout::models::wem::Document& document, u32 model,
                 ::whiteout::models::wem::ProfileId profile, u32 clip) const;
    /// @p mesh's skin as the drawn file holds it, written as @p skinAs when
    /// given (EDIT_MODE_SKIN_DESIGN.md §12.6).
    ::whiteout::models::wem::WrittenSkin
    WrittenSkin(const ::whiteout::models::wem::Document& document, u32 model, ::whiteout::models::wem::ProfileId profile,
                u32 mesh, std::optional<::whiteout::models::wem::ProfileId> skinAs) const;

    /// Everything dropped, the serial moved: a preview that draws nothing of
    /// its own.
    void Clear();

private:
    /// The `.m3` arm's map, the drawn conversion's or one made for it.
    std::shared_ptr<const ::whiteout::models::wem::M3ExportMap>
    M3Map(const ::whiteout::models::wem::Document& document, ::whiteout::models::wem::ProfileId profile) const;

    using ElementsOf = std::shared_ptr<const ::whiteout::models::wem::DrawnElements>;
    /// A mesh's elements in one numbering, per part as `parts_` lists them, and
    /// a mesh numbered so.
    struct Numbered {
        ::whiteout::models::wem::Mesh mesh;
        std::vector<ElementsOf> parts;
        /// Every drawn vertex has its element.
        bool whole = false;
    };
    /// Mesh @p mesh's, drawn or prepared, numbered as @p as; null for neither.
    const Numbered* In(u32 mesh, const ::whiteout::models::wem::Mesh& as) const;

    DrawnArm arm_ = DrawnArm::Mdx;
    std::shared_ptr<const ::whiteout::models::wem::M3ExportMap> m3_;
    /// Per drawn part, the `REGN` it draws (`M3ModelAdapter::EmittedRegions`).
    std::vector<u32> m3Regions_;
    std::vector<std::vector<u32>> parts_;
    std::vector<std::vector<u32>> partSections_;
    std::vector<u32> nodes_;
    u32 nodeNumbering_ = 0;
    u32 meshNumbering_ = ~0u;
    /// Per mesh, as it was drawn; empty where the actor kept no map.
    std::vector<Numbered> drawn_;
    /// Per mesh, as the copy prepared from that; empty until followed.
    std::vector<Numbered> prepared_;
    u32 serial_ = 0;
};

/// Whether something took mesh @p mesh's rest at the spawn, which a live write
/// and a redraw in place never reach: a cloth's cage or bound section, a soft
/// body, a mesh emitter's shape (EDIT_MODE_LIVE_GEOMETRY_DESIGN.md Q2).
bool MeshFeedsTheSpawn(const ::whiteout::models::wem::Model& model, u32 mesh);

/// Whether @p from and @p to, two states of mesh @p mesh of @p model, are drawn
/// as the same vertices and triangles in the file @p profile writes, with only
/// the values a live write carries told apart: positions, normals, tangents and
/// UVs (EDIT_MODE_LIVE_GEOMETRY_DESIGN.md §4.3, T0). Asked of the export's own
/// render view of each, so an attribute that splits or joins a drawn vertex, or
/// a polygon whose cut moved, says no. So does a mesh something took its rest
/// from at the spawn -- a cloth's, a soft body's, one a mesh emitter samples.
/// @p secondUvSet is the `.mdx` build's (`WemMdxOptions::secondUvSet`).
bool DrawnElementsStand(const ::whiteout::models::wem::Model& model, u32 mesh,
                        ::whiteout::models::wem::ProfileId profile, std::optional<u32> secondUvSet,
                        const ::whiteout::models::wem::Mesh& from, const ::whiteout::models::wem::Mesh& to);

/// @p mesh, a state of the document's mesh @p index, as the actor of @p drawn
/// can be read where @p wants is asked: itself, or the copy @p view prepared
/// from it. Null for a state the mesh has to be drawn again for.
const ::whiteout::models::wem::Mesh* AsDrawn(DrawnFile& drawn, const PreparedMesh* view, DrawnAs wants, u32 index,
                                             const ::whiteout::models::wem::Mesh& mesh);

/// Whether the actor of @p drawn, built at @p from, stays for @p to, two states
/// of the document's mesh @p index: `AsDrawn` reads the second, and
/// `DrawnElementsStand` through the step. A mesh and the copy @p view prepared
/// from it draw the same, so each state is compared as prepared.
bool ActorStands(DrawnFile& drawn, const PreparedMesh* view, DrawnAs wants, const ::whiteout::models::wem::Model& model,
                 u32 index, ::whiteout::models::wem::ProfileId profile, std::optional<u32> secondUvSet,
                 const ::whiteout::models::wem::Mesh& from, const ::whiteout::models::wem::Mesh& to);

/// The runtime emitter @p map numbers document node @p node as
/// (`M3ExportMap::nodeEmitter`): its `PAR_`, its source's for a `PARC`, its
/// `RIB_`. `kInvalidIndex` for any other node, or no map.
u32 M3DrawnEmitter(const ::whiteout::models::wem::M3ExportMap* map, u32 node);

// ---- What a profile's file can do, asked of the format it is drawn as rather than of the
// game (MAINTAINABILITY_REDESIGN.md §4.10). By profile, since one being staged or added
// has no drawn file yet: `Arm()` is the last build's.
/// Whether its format has level ladders at all: an `.mdx`'s (a classic version of one
/// writes none, which `io::MdxVersionForWemProfile` says).
bool WritesLevelLadder(::whiteout::models::wem::ProfileId profile);
/// Whether converting to it reads the document alone, so a worker can: an `.mdx` and an `.m3`.
bool ConvertsOffFrame(::whiteout::models::wem::ProfileId profile);
/// Whether one mesh of a document converts as it does among the others (`.mdx`): an `.m3`'s
/// regions share its vertex pool and its bone lookup.
bool ConvertsMeshesAlone(::whiteout::models::wem::ProfileId profile);

} // namespace whiteout::flakes::edit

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
// The `.mdx` arm numbers a document afresh whenever asked. The `.m3` arm reads
// the map of the conversion the actor was built from, which its adapter keeps
// (P11): `Map` with that actor. Without one it numbers nodes and clips by a
// conversion of its own, and has no parts.
//
// The maps are the last build's, and say so: a caller whose numbering has
// moved since reads nothing, which is the truth until the rebuild lands.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/profile.h>

#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace whiteout::models::wem {
class Mesh;
struct Document;
struct Model;
struct DrawnElements; // converters.h
struct WrittenSkin;   // converters.h
struct M3ExportMap;   // converters.h
} // namespace whiteout::models::wem

namespace whiteout::flakes {
struct NodeOverride; // whiteout/flakes/pose_request.h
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
struct NodePose; // anim_sample.h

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
    void SetParts(std::vector<std::vector<u32>> parts, std::vector<std::vector<u32>> sections) {
        parts_ = std::move(parts);
        partSections_ = std::move(sections);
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

    // ---- vertices: per part, the document vertex of each of its vertices ----

    const std::vector<std::vector<u32>>& Vertices() const {
        return vertices_;
    }
    void ClearVertices() {
        vertices_.clear();
    }

    // ---- elements: per part, each drawn vertex's and triangle's document element ----

    const std::vector<::whiteout::models::wem::DrawnElements>& Elements() const {
        return elements_;
    }
    /// Document-space points or directions, in place, in the basis the arm's
    /// records hold: an `.m3`'s is StarCraft II's.
    void ToDrawnBasis(std::span<Vector3f> vectors) const;
    /// Part @p part of @p actor rewritten in place from @p mesh through its
    /// elements, in the arm's own basis and vertex records
    /// (EDIT_MODE_LIVE_GEOMETRY_DESIGN.md §4.2). @p secondSet is the set an
    /// `.mdx` part's second stream carries; an `.m3` record holds every set.
    /// False where the renderer refused it, or the part has no elements.
    bool WriteGeometry(renderer::RenderService& service, u32 actor, u32 part,
                       const ::whiteout::models::wem::Mesh& mesh, u32 secondSet = 1) const;
    void ClearElements();
    /// Moved every time the elements are made or dropped.
    u32 ElementsSerial() const {
        return elementsSerial_;
    }
    void TouchElements() {
        ++elementsSerial_;
    }
    /// What the elements were made from (EDIT_MODE_MODELLING_DESIGN.md §6.1):
    /// the session's mesh numbering and each mesh's topology counter then.
    u32 ElementsMeshNumbering() const {
        return elementsMeshNumbering_;
    }
    const std::vector<u32>& ElementsTopology() const {
        return elementsTopology_;
    }
    void StampElements(const EditSession& session);

    // ---- the arm's numbering of a document, made apart from any build ----

    /// Parts and node handles for @p model of @p document drawn as @p profile.
    /// @p actor is the one built from it: the `.m3` arm reads its numbering
    /// there, and has no parts without it.
    void Map(const ::whiteout::models::wem::Document& document, u32 model,
             ::whiteout::models::wem::ProfileId profile, const renderer::model::Actor* actor = nullptr);
    /// The same from the source an actor would be spawned from.
    void MapSource(const ::whiteout::models::wem::Document& document, u32 model,
                   ::whiteout::models::wem::ProfileId profile, const renderer::model::IAnimationSource* source);
    /// Whether @p other numbers the parts as this does: the same geosets of
    /// each mesh, an `.m3`'s drawing the same regions.
    bool SameParts(const DrawnFile& other) const;
    /// Part @p part's elements and vertices made again, as a mesh redrawn in
    /// place has them (EDIT_MODE_LIVE_GEOMETRY_DESIGN.md §4.3, T1). A map not
    /// made is left unmade.
    void ReplacePart(u32 part, ::whiteout::models::wem::DrawnElements elements);
    /// The arm and the drawn map of @p built, the file a rebuild just drew:
    /// what the maps below are read from.
    void AdoptArm(const DrawnFile& built);
    /// The node handles alone.
    void MapNodes(const ::whiteout::models::wem::Document& document, u32 model,
                  ::whiteout::models::wem::ProfileId profile);
    void MapVertices(const ::whiteout::models::wem::Document& document, u32 model,
                     ::whiteout::models::wem::ProfileId profile);
    /// @p secondUvSet is the second set the actor was drawn with, if any.
    void MapElements(const ::whiteout::models::wem::Document& document, u32 model,
                     ::whiteout::models::wem::ProfileId profile, std::optional<u32> secondUvSet = std::nullopt);
    /// Per document clip, the actor's sequence for it; `kInvalidIndex` for a
    /// clip it does not play as one (a global loop, another model's).
    std::vector<u32> Sequences(const ::whiteout::models::wem::Document& document, u32 model,
                               ::whiteout::models::wem::ProfileId profile) const;
    /// @p clip's alone, or -1.
    i32 Sequence(const ::whiteout::models::wem::Document& document, u32 model,
                 ::whiteout::models::wem::ProfileId profile, u32 clip) const;
    /// The elements and vertices above made fresh, for a caller that keeps
    /// its own copy (the cloth and soft deforms, Reduce Keys' marks).
    std::vector<::whiteout::models::wem::DrawnElements>
    ElementsOf(const ::whiteout::models::wem::Document& document, u32 model,
               ::whiteout::models::wem::ProfileId profile) const;
    std::vector<std::vector<u32>> VerticesOf(const ::whiteout::models::wem::Document& document, u32 model,
                                             ::whiteout::models::wem::ProfileId profile) const;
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

    DrawnArm arm_ = DrawnArm::Mdx;
    std::shared_ptr<const ::whiteout::models::wem::M3ExportMap> m3_;
    /// Per drawn part, the `REGN` it draws (`M3ModelAdapter::EmittedRegions`).
    std::vector<u32> m3Regions_;
    std::vector<std::vector<u32>> parts_;
    std::vector<std::vector<u32>> partSections_;
    std::vector<u32> nodes_;
    u32 nodeNumbering_ = 0;
    std::vector<std::vector<u32>> vertices_;
    std::vector<::whiteout::models::wem::DrawnElements> elements_;
    u32 elementsSerial_ = 0;
    u32 elementsMeshNumbering_ = ~0u;
    std::vector<u32> elementsTopology_;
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
/// Whether a mesh's elements are made on their own (`.mdx`), rather than read out of the
/// whole model's (`.m3`).
bool MapsElementsPerMesh(::whiteout::models::wem::ProfileId profile);

} // namespace whiteout::flakes::edit

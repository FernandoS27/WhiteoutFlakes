#pragma once

// ============================================================================
// The file the actor on screen was built from, as the document reaches it
// (EDIT_MODE_SC2_PROFILE_PLAN.md S2, P10).
//
// The editor edits a `wem::Document` and draws it as a native actor: today an
// `.mdx`, which `toMdx` numbers in its own way. Every host path that crosses
// from the document to what is drawn -- a node to the renderer's hierarchy, a
// mesh to its geosets, a clip to its sequence, a vertex to a drawn vertex --
// asks this one object, so a second drawn format is a second arm here rather
// than a branch at each of them. Each document has one (`DocumentState::drawn`)
// and a Workshop preview that draws its own nodes and meshes has another.
//
// The maps are the last build's, and say so: a caller whose numbering has
// moved since reads nothing, which is the truth until the rebuild lands.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/profile.h>

#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace whiteout::models::wem {
struct Document;
struct DrawnElements; // converters.h
struct WrittenSkin;   // converters.h
} // namespace whiteout::models::wem

namespace whiteout::flakes {
struct NodeOverride; // whiteout/flakes/pose_request.h
}

namespace whiteout::flakes::renderer::model {
struct Actor;
}

namespace whiteout::flakes::edit {

class EditSession;
struct NodePose; // anim_sample.h

/// The format the actor was built as.
enum class DrawnArm : u8 { Mdx };

/// What an edit writes onto the actor without a rebuild (the plan's V7). Where
/// the arm takes none, the write is skipped and the rebuild shows the edit.
enum class LiveKind : u8 { Cameras, LayerUv, Tint, Geometry, Skin, Deforms };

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
    void SetParts(std::vector<std::vector<u32>> parts) {
        parts_ = std::move(parts);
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
    std::vector<NodeOverride> PoseOverrides(const ::whiteout::models::wem::Document& document, u32 model,
                                            const NodePose& pose, std::span<const i32> targets) const;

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
    void Map(const ::whiteout::models::wem::Document& document, u32 model,
             ::whiteout::models::wem::ProfileId profile);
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
    DrawnArm arm_ = DrawnArm::Mdx;
    std::vector<std::vector<u32>> parts_;
    std::vector<u32> nodes_;
    u32 nodeNumbering_ = 0;
    std::vector<std::vector<u32>> vertices_;
    std::vector<::whiteout::models::wem::DrawnElements> elements_;
    u32 elementsSerial_ = 0;
    u32 elementsMeshNumbering_ = ~0u;
    std::vector<u32> elementsTopology_;
};

} // namespace whiteout::flakes::edit

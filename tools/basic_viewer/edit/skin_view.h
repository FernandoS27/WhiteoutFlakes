#pragma once

// ============================================================================
// What the Skin workspace SHOWS (EDIT_MODE_SKIN_DESIGN.md §4.2, §4.3, §5.3):
// what is wrong with the weights, where a WEM vertex is on screen, and the
// numbers the panel's weight table prints.
//
// All three read the same two sources — the document, and what the FILE holds
// for it (`MdxConverter::writtenSkin`, §12.3) — so the panel's "0.07 → 0.06"
// and the Problems view's magenta cannot disagree about the export.
//
// Device-free.
// ============================================================================

#include "edit/edit_session.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/skinning/points.h>

#include <optional>
#include <span>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

// ---- What the file holds ----------------------------------------------------

/// Every mesh's written skin, read once and kept until the document moves.
struct WrittenSkins {
    std::vector<wem::WrittenSkin> meshes;
    /// Per mesh, a fingerprint of everything `writtenSkin` reads that can move
    /// without the mesh numbering moving: the skin binding and the classic
    /// pins. What lets a re-read keep the meshes that did not change.
    std::vector<u64> prints;
    bool classic = false; ///< Matrix groups, not `SKIN` (§12.2).
    /// The session generation it was read at: a cache key, not a promise.
    u32 generation = ~0u;
};

/// `MdxConverter::writtenSkin` for every mesh of `document.models[model]`.
/// @p skinAs is §12.6's "show me the classic file"; absent means @p profile's.
WrittenSkins ReadWrittenSkins(const wem::Document& document, u32 model, wem::ProfileId profile,
                              std::optional<wem::ProfileId> skinAs = std::nullopt);

/**
 * @brief The same, re-exporting only the meshes whose skin actually moved.
 *
 * An export of every mesh costs **33 ms on the HD footman**, and a live weight
 * gesture bumps the generation every frame (§13.1) -- so re-exporting all 36
 * meshes per frame would put a slider drag at 16 fps. The fingerprint that
 * decides is ~600x cheaper than the export it avoids, and an unchanged mesh is
 * not even copied.
 */
void RefreshWrittenSkins(WrittenSkins& skins, const wem::Document& document, u32 model,
                         wem::ProfileId profile, std::optional<wem::ProfileId> skinAs);

/// What @p vertex of @p mesh binds in the file, or an empty span for a vertex
/// no geoset holds. The written skin is per geoset, so this is the way in.
std::span<const wem::WrittenInfluence> WrittenOf(const wem::WrittenSkin& written, u32 vertex);

// ---- Where a vertex is on screen --------------------------------------------

/// The map from a mesh's WEM vertices to the overlay's element ids (§4.3).
///
/// Element identity is (actor, geoset id, MDX vertex index) in `toMdx`'s
/// per-section first-use order, and one WEM vertex can appear in several
/// geosets — a mesh with two sections slices into two, and a vertex on the
/// border is in both.
struct SkinElementMap {
    /// Per mesh, CSR over its vertices.
    struct MeshEntries {
        std::vector<u32> offsets; ///< `vertexCount + 1`.
        std::vector<i32> geoset;  ///< The geoset id.
        std::vector<u32> element; ///< Its vertex index inside that geoset.
    };
    std::vector<MeshEntries> meshes;

    bool Empty() const {
        return meshes.empty();
    }
};

/// Built from the on-screen map: @p geosetsOfMesh is the actor's numbering
/// (`DocumentState::geosetsOfMesh`) and @p geosetVertices is `MdxGeosetVertices`
/// (§12.4), indexed by the same geoset ids.
SkinElementMap BuildSkinElementMap(const std::vector<std::vector<u32>>& geosetsOfMesh,
                                   const std::vector<std::vector<u32>>& geosetVertices,
                                   std::span<const u32> vertexCounts);

/// One geoset's share of a set of vertices.
struct GeosetElements {
    i32 geoset = -1;
    std::vector<u32> elements; ///< Ascending.
};

/// Where @p vertices of @p mesh are, grouped by geoset id: what
/// `RenderService::SetMeshElementFlags` is called with, one call per entry.
std::vector<GeosetElements> ElementsOf(const SkinElementMap& map, u32 mesh,
                                       std::span<const u32> vertices);

// ---- What is wrong with them ------------------------------------------------

/// The kinds the Problems view flags (§4.2). The classic ones are SK3's.
enum SkinProblem : u8 {
    kSkinProblemNone = 0,
    /// No influence at all: the vertex is not skinned by anything the file writes.
    kSkinProblemUnskinned = 1u << 0,
    /// Its weights do not sum to 1 within 1e-3.
    kSkinProblemUnnormalised = 1u << 1,
    /// More influences than the profile writes (§1.4).
    kSkinProblemOverLimit = 1u << 2,
    /// One of them names a node that is not a `Bone`.
    kSkinProblemNonBone = 1u << 3,
    /// What the file holds differs from the document by more than 2/255 on some
    /// bone, for a reason other than the classic snap (§1.5).
    kSkinProblemWrittenDiffers = 1u << 4,
    /// It belongs to a point whose members disagree (§3.2).
    kSkinProblemPointDisagrees = 1u << 5,
};

inline constexpr u32 kSkinProblemKinds = 6;
/// The bit of kind @p k, `0 <= k < kSkinProblemKinds`.
inline constexpr u8 SkinProblemBit(u32 k) {
    return static_cast<u8>(1u << k);
}

/// Every mesh's flagged vertices, and how many points each kind covers.
struct SkinProblems {
    /// Per mesh, per vertex, the kinds it has.
    std::vector<std::vector<u8>> meshes;
    /// Per kind, how many POINTS carry it — what the panel's buttons count and
    /// select (§5.4). A point counts once however many of its members are hit.
    u32 points[kSkinProblemKinds] = {};
    u32 flaggedVertices = 0;

    bool Any() const {
        return flaggedVertices != 0;
    }
    /// The vertices of @p mesh carrying any of @p kinds. Ascending.
    std::vector<u32> VerticesOf(u32 mesh, u8 kinds) const;
};

/// Every kind of §4.2 the document and its written skin show, over every mesh.
/// @p points is the session's point tables, for the disagreement kind.
SkinProblems FindSkinProblems(const wem::Model& model, wem::ProfileId profile,
                              const WrittenSkins& written,
                              std::span<const wem::skinning::PointTable> points);

// ---- The weight table --------------------------------------------------------

/// One row of the panel's weight table (§5.3).
struct SkinWeightRow {
    u32 node = ::whiteout::models::wem::kInvalidNode;
    /// The value every selected point shares, or the mean when they differ.
    f32 value = 0.0f;
    f32 low = 0.0f;  ///< The lightest a selected point gives it.
    f32 high = 0.0f; ///< The heaviest.
    bool mixed = false;
    /// What the file holds, averaged over the same points. `differs` is set
    /// where it is more than 0.5/255 from @ref value — the row's "a → b".
    f32 written = 0.0f;
    bool differs = false;
    /// How many selected points name it at all.
    u32 points = 0;
};

/// The rows the selection makes, heaviest first (§5.3). A bone a point gives no
/// weight still makes the row when another selected point does, with `low` 0
/// and `mixed` set: that is what "mixed" means here.
///
/// The table covers POINTS, not vertices: the selection holds every member of
/// each point, and counting members would weight a three-way seam corner three
/// times against a plain one. A point speaks through its FIRST member, which is
/// the vertex `BuildRenderMesh` collapses repair twins onto and so the one the
/// picture already uses (§3.2).
std::vector<SkinWeightRow> SkinWeightRows(const wem::Model& model, const SkinSelection& selection,
                                          const WrittenSkins& written,
                                          std::span<const wem::skinning::PointTable> points);

/// How many POINTS the selection holds, over every mesh — the panel's count.
usize SelectedPointCount(const SkinSelection& selection,
                         std::span<const wem::skinning::PointTable> points);

// ---- What the frame derives --------------------------------------------------

/**
 * @brief Everything the workspace works out from the document, computed once.
 *
 * The overlay draws from it and the panel prints from it, so the magenta in the
 * view and the count beside the Problems button are the same number. It is a
 * cache of what the document already says: rebuilt when the buffer's generation
 * or its mesh numbering moves, or when the actor was rebuilt under it.
 */
struct SkinFrameState {
    WrittenSkins written;
    SkinProblems problems;
    SkinElementMap elements;
    /// Per node, how many POINTS it moves — the bone list's right-hand column
    /// (§5.2). A point counts once, whichever of its members name the bone.
    std::vector<u32> pointsPerBone;

    /// True when anything was rebuilt. @p mapRevision is whatever the host
    /// bumps when the on-screen map is refilled.
    bool Refresh(const EditSession& session, const std::vector<std::vector<u32>>& geosetsOfMesh,
                 const std::vector<std::vector<u32>>& geosetVertices, u32 mapRevision,
                 std::optional<wem::ProfileId> skinAs);
    /// Drop it: what leaving the workspace does.
    void Clear();

private:
    u32 generation_ = ~0u;
    u32 numbering_ = ~0u;
    u32 map_ = ~0u;
    u32 skinAs_ = ~0u;
    bool built_ = false;
};

} // namespace whiteout::flakes::edit

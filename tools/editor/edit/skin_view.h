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

class DrawnFile; // drawn_file.h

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
/// @p topology is each mesh's topology counter (`SkinPrint`'s term); a mesh
/// past its end reads 0.
void RefreshWrittenSkins(WrittenSkins& skins, const wem::Document& document, u32 model,
                         wem::ProfileId profile, std::optional<wem::ProfileId> skinAs,
                         std::span<const u32> topology);
/// The same through @p drawn, whose file the skins are a reading of.
void RefreshWrittenSkins(WrittenSkins& skins, const DrawnFile& drawn, const wem::Document& document, u32 model,
                         wem::ProfileId profile, std::optional<wem::ProfileId> skinAs,
                         std::span<const u32> topology);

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

/// The kinds the Problems view flags (§4.2).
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
    /// The classic file only (§12.6): the 256-group limit moved its group, so
    /// the file binds it to bones its own weights did not choose.
    kSkinProblemClassicMerged = 1u << 6,
};

/// §4.2's second classic kind -- the classic file putting a point farther from
/// where the document puts it than the tolerance -- is NOT here. It is the
/// Classic section's Measure button instead (§12.6), because it costs a double
/// CPU skin of the whole model and depends on the POSE, which nothing else in
/// this struct does: making it a per-generation count would either recompute it
/// every frame of a Flex or report a number from an old pose.
inline constexpr u32 kSkinProblemKinds = 7;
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
/// @p points is the session's point tables, for the disagreement kind, and
/// @p classic the classic reading, for the merged kind -- null where the
/// document carries no classic profile, which leaves that kind unflagged.
SkinProblems FindSkinProblems(const wem::Model& model, wem::ProfileId profile,
                              const WrittenSkins& written,
                              std::span<const wem::skinning::PointTable> points,
                              const WrittenSkins* classic = nullptr);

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
/// What the panel's Classic section prints (§12.6), summed over the model.
struct ClassicSummary {
    /// Per geoset, how many groups it uses out of 256. Fullest first, and only
    /// the geosets that use any.
    std::vector<u32> groups;
    u32 snapped = 0; ///< Points whose group is not their weights.
    u32 merged = 0;  ///< Points the 256 limit moved.
    u32 pinned = 0;  ///< Points carrying a pin.
    /// Geosets the pins alone cannot be written for: more than 256 groups.
    u32 overflowing = 0;

    bool Any() const {
        return !groups.empty();
    }
};

/// Read it off a classic `WrittenSkins`. The mapping back to WEM vertices is
/// @p elements', as everything else in this file reads the written skin.
ClassicSummary SummariseClassic(const wem::Model& model, const WrittenSkins& classic);

/// The points a classic-file measurement flags, per mesh (§12.6).
struct ClassicPoints {
    /// Per mesh, the WEM vertices. Parallel to `Model::meshes`.
    std::vector<std::vector<u32>> meshes;
    bool Any() const;
};

/// The points the 256 limit moved, and the points carrying a pin.
ClassicPoints MergedPoints(const wem::Model& model, const WrittenSkins& classic);
ClassicPoints PinnedPoints(const wem::Model& model);

/**
 * @brief §12.6's tolerance set: the points the classic file puts somewhere
 *        else.
 *
 * The weight difference alone does not find what matters — a 0.8/0.2 vertex
 * snapped to rigid is invisible where its two bones never move apart — so this
 * measures POSITION. Each mesh is skinned twice at @p skin, once with the
 * document's weights and once with the classic group, and a point whose two
 * answers land farther apart than @p tolerance is in.
 *
 * Empty at rest, where every skin matrix is the identity and the two answers
 * are the same point. The panel says so rather than showing an empty list.
 */
ClassicPoints TolerancePoints(const wem::Model& model, const WrittenSkins& classic,
                              std::span<const Matrix44f> skin,
                              std::span<const wem::skinning::PointTable> points, f32 tolerance);

/// §12.6's default tolerance: 0.5 % of the model's bounding diagonal, so it
/// means the same thing on a footman and on a battleship.
f32 DefaultClassicTolerance(const wem::Model& model);

/// The same measurement as a single worst number: how far the classic file puts
/// a point from where the weights put it, at @p skin. What the stress test's
/// classic column reports per bone (§11.3), so a dual-profile model is tested
/// for both files in one run. Zero at rest, and zero with no classic reading.
f32 WorstClassicDisplacement(const wem::Model& model, const WrittenSkins& classic,
                             std::span<const Matrix44f> skin);

struct SkinFrameState {
    WrittenSkins written;
    /// The CLASSIC reading, for the Classic section and its measurements
    /// (§12.6). The same thing as `written` while the workspace is showing the
    /// classic file; a second incremental read otherwise, because a Reforged
    /// session has to be able to check its classic file without first
    /// switching the view over to it.
    WrittenSkins classicOnly;

    const WrittenSkins& Classic() const {
        return written.classic ? written : classicOnly;
    }
    SkinProblems problems;
    SkinElementMap elements;
    /// Per node, how many POINTS it moves — the bone list's right-hand column
    /// (§5.2). A point counts once, whichever of its members name the bone.
    std::vector<u32> pointsPerBone;

    /// True when anything was rebuilt. @p mapRevision is whatever the host
    /// bumps when the on-screen map is refilled.
    /// @p wantClassic asks for the second reading: true in a Warcraft III
    /// session whose document carries `Wc3Classic`, which is where §12.6's
    /// tools are offered (C28).
    /// @p drawn is the actor's: its parts, its vertices and its file.
    bool Refresh(const EditSession& session, const DrawnFile& drawn, u32 mapRevision,
                 std::optional<wem::ProfileId> skinAs, bool wantClassic = false);
    /// Drop it: what leaving the workspace does.
    void Clear();

private:
    u32 generation_ = ~0u;
    u32 numbering_ = ~0u;
    u32 map_ = ~0u;
    u32 skinAs_ = ~0u;
    /// Whether the second, classic reading was wanted: turning the Classic
    /// section on has to build it, and the generation has not moved.
    bool classic_ = false;
    bool built_ = false;
};

} // namespace whiteout::flakes::edit

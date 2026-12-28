#pragma once

// ============================================================================
// The Mesh workspace's pick (EDIT_MODE_MESH_DESIGN.md §3.3): a ray cast on the
// CPU against the DOCUMENT's rest positions, not a GPU pick of the picture.
//
// At rest a pivot rig is drawn at exactly its stored positions through
// `DocumentToRender`, so the cast matches the picture; and it answers in the
// buffer's own numbering, which the picture can be one rebuild behind. The ray
// is taken into document space once, through the inverse of that affine map,
// rather than every vertex out of it. A mesh's box rejects it before any of
// its faces are tried — the box of its positions, never `Mesh::bounds`, which
// is what the file said (an MDX geoset's extent, stale or zero as often as
// not). Faces are tried both sides, since a Warcraft III material is often
// two-sided, and an n-gon as its fan.
//
// Device-free.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>

#include <span>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

class EditSession;

struct MeshHit {
    u32 mesh = wem::kInvalidIndex;
    u32 face = 0;            ///< The document face slot; for a polygon, the face the drawn triangle came from.
    Vector3f bary{0, 0, 0};  ///< In the drawn triangle that was hit.
    f32 distance = 0.0f;     ///< Along the ray, in the ray direction's units.

    bool Hit() const {
        return mesh != wem::kInvalidIndex;
    }
};

/// The nearest face @p origin + t · @p direction (render space, t > 0) hits,
/// among the meshes whose @p pickable entry is non-zero.
/// @p documentToRender is `DocumentToRender` of the actor on screen.
///
/// @p posed, per mesh, is where the Mesh workspace's pose puts its vertices
/// (mesh_pose.h): the picks then meet the posed picture. A mesh with no entry,
/// or one of the wrong length, is taken at rest.
///
/// @p sections, per mesh, which of its sections a face can be hit in: a
/// section the picture leaves out must not take the hit from one behind it. A
/// mesh with no entry, or a section past its entry's end, is hit in all.
MeshHit PickMesh(const wem::Model& model, const Matrix44f& documentToRender, const Vector3f& origin,
                 const Vector3f& direction, std::span<const u8> pickable,
                 std::span<const std::vector<Vector3f>> posed = {},
                 std::span<const std::vector<u8>> sections = {});
/// The same among @p session's own meshes. One with many faces, at rest and hit
/// in every section, is asked through a tree the session keeps; the first ray
/// to come near it has the tree made on a worker, and until it is there every
/// face is tried.
MeshHit PickMesh(EditSession& session, const Matrix44f& documentToRender, const Vector3f& origin,
                 const Vector3f& direction, std::span<const u8> pickable,
                 std::span<const std::vector<Vector3f>> posed = {},
                 std::span<const std::vector<u8>> sections = {});

/// The marquee, crossing as 3ds Max's is: every pickable mesh with any part
/// that @p documentToRender then @p viewProjection (row vectors) put inside
/// [@p ndcMin, @p ndcMax], in front of the near plane. Ascending.
std::vector<u32> PickMeshesInRect(const wem::Model& model, const Matrix44f& documentToRender,
                                  const Matrix44f& viewProjection, Vector2f ndcMin, Vector2f ndcMax,
                                  std::span<const u8> pickable);
/// The same for any outline in NDC: a lasso's. @p posed as `PickMesh` takes it.
std::vector<u32> PickMeshesInPolygon(const wem::Model& model, const Matrix44f& documentToRender,
                                     const Matrix44f& viewProjection, std::span<const Vector2f> polygon,
                                     std::span<const u8> pickable,
                                     std::span<const std::vector<Vector3f>> posed = {});

/// The box of @p mesh's rest positions in document space: what the pick
/// rejects with and Z frames. Min past max for a mesh with no vertices.
wem::Extent MeshRestBox(const wem::Model& model, u32 mesh);

/// Whether the model draws @p mesh at rest (§3.4): not Hidden, a static alpha
/// above the draw threshold, and some layer of its material in @p profile
/// with a static alpha above it — Warcraft III's classifier (wc3_classify.cpp)
/// on static values, which is what the rest pose now shows. A StarCraft II
/// material hides its mesh with GeometryVisible clear.
bool MeshDrawnAtRest(const wem::Model& model, u32 mesh, wem::ProfileId profile);

/// The classifier's threshold: an alpha at or under ~1/255 is not drawn.
inline constexpr f32 kMeshAlphaDrawn = 0.004f;

/// Why the view does not show a mesh (§3.4), and so why it is not picked. A
/// document holds no level of detail but LOD 0 and every-level meshes
/// (EDIT_MODE_MODELLING_DESIGN.md §8.1), so none is ever another level's.
/// `OutOfProfile`: the drawn profile's mask leaves it out, so its file has no
/// geoset for it and Show ▸ Hidden Meshes cannot bring it back.
enum class MeshAbsence : u8 { None, ViewHidden, ModelHidden, OutOfProfile };

/// Asked in this order: outside the mask of the profile @p profile is drawn as
/// (`DrawnProfile`); its geosets in the view's hidden set (@p viewHidden); the
/// model hiding it at rest while Show ▸ Hidden Meshes (@p ghosts) is off. An
/// index past the end is ModelHidden: nothing draws it.
MeshAbsence WhyMeshAbsent(const wem::Model& model, u32 mesh, wem::ProfileId profile,
                          bool viewHidden, bool ghosts);

} // namespace whiteout::flakes::edit

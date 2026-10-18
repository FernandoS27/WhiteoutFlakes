#pragma once

// ============================================================================
// A StarCraft II mesh emitter's sources (EDIT_MODE_SC2_EFFECTS_PLAN.md X3,
// D§3.5): the triangles the runtime emits from, the red that biases where on
// them, and the edits that pick and paint them. A `shapeSections` entry is
// `Sc2ShapeSection(mesh, section)`.
// ============================================================================

#include "edit/effect_spawn_preview.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/model.h>

#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

class EditSession;

/// One source triangle: where it is in its mesh, and its three corners and
/// their vertices.
struct SourceFace {
    u32 mesh = 0;
    u32 section = 0;
    u32 face = 0;
    u32 vertex[3] = {0, 0, 0};
    u32 corner[3] = {0, 0, 0};
};
/// The triangles of @p entries in @p model, an n-gon fanned from its first
/// corner.
std::vector<SourceFace> SourceFaces(const wem::Model& model, std::span<const u32> entries);
/// Whether every source mesh holds a colour stream: the runtime reads the red
/// only then, and 255 everywhere otherwise (`BuildM3EmitMesh`).
bool SourcesColoured(const wem::Model& model, std::span<const u32> entries);
/// @p mesh's vertices where @p skin (per node, `NodePose::skin`) puts them:
/// each by its influences; the rest where it has none.
std::vector<Vector3f> PosedPositions(const wem::Mesh& mesh, std::span<const Matrix44f> skin);
/// A corner's red; 255 for a mesh with no colour stream.
u8 CornerRed(const wem::Mesh& mesh, u32 corner);
/// @p faces as the density table takes them: their corners where @p posed
/// puts each mesh's vertices (per mesh, its rest where empty), their red as
/// the runtime reads it.
std::vector<SpawnTriangle> SpawnTrianglesOf(const wem::Model& model, std::span<const SourceFace> faces,
                                            std::span<const std::vector<Vector3f>> posed = {});

// ---- Painting the weight (D§3.5) ----------------------------------------------

enum class WeightPaint : u8 { Add, Subtract, Set, Smooth };
/// A white colour stream on @p mesh where it has none; false where it had one.
bool WhitenColour(wem::Mesh& mesh);
/// The red of every corner at @p vertices moved by @p strength[i] (0 to 1):
/// Add toward 255, Subtract toward 0, Set toward @p value, Smooth toward the
/// mean of the vertex's neighbours. Green, blue and alpha are kept.
void PaintRed(wem::Mesh& mesh, std::span<const u32> vertices, std::span<const f32> strength, WeightPaint mode,
              f32 value);
/// Each vertex's red, the mean of its corners'.
std::vector<f32> VertexRed(const wem::Mesh& mesh);

/// One stroke of Paint: every source of @p node captured at its start, so a
/// first dab's white streams join the stroke's entry (D§3.5).
class WeightStroke {
public:
    WeightStroke(EditSession& session, u32 node);
    ~WeightStroke();
    WeightStroke(WeightStroke&&) noexcept;
    WeightStroke& operator=(WeightStroke&&) = delete;

    /// One dab on @p mesh: every source made white where it has no colour,
    /// then the red at @p vertices moved.
    void Dab(u32 mesh, std::span<const u32> vertices, std::span<const f32> strength, WeightPaint mode, f32 value);
    /// The meshes it captured.
    const std::vector<u32>& Meshes() const {
        return meshes_;
    }
    const EditSession& Session() const {
        return session_;
    }
    /// One entry for every mesh it changed; none when it changed nothing.
    void Commit();
    void Cancel();

private:
    EditSession& session_;
    std::vector<u32> meshes_;
    std::vector<std::shared_ptr<const wem::Mesh>> before_;
    bool whitened_ = false;
};

/// Paint on a copy (D§3.5): @p node's source @p entry duplicated into a mesh
/// of its own, hidden from drawing, and made the source in its place; one
/// entry. The new entry, or none when it could not be made.
std::optional<u32> PaintOnCopy(EditSession& session, u32 node, u32 entry);

} // namespace whiteout::flakes::edit

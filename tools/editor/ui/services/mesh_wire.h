#pragma once

// A whole mesh drawn as wire over the view, for a tool that takes meshes rather
// than elements: Boolean's operands, the mesh Conform would lay on.

#include "whiteout/flakes/types.h"
#include "whiteout/vector_types.h"

#include <whiteout/models/wem/fwd.h>

#include <imgui.h>

namespace whiteout::flakes {

namespace tools {
struct CameraProjection;
}

/// The edges one frame draws, whatever the meshes hold.
inline constexpr usize kMostWireEdges = 4000;
/// A mesh the next click takes.
inline constexpr ImU32 kWireHover = IM_COL32(190, 225, 255, 230);

/// @p mesh's edges where @p toRender puts its rest positions, until @p drawn
/// comes to `kMostWireEdges`.
void DrawMeshWire(ImDrawList* dl, const tools::CameraProjection& camera, const ::whiteout::models::wem::Mesh& mesh,
                  const Matrix44f& toRender, ImU32 colour, usize& drawn);

} // namespace whiteout::flakes

#pragma once

// ============================================================================
// The UV projector (EDIT_MODE_UV_AUDIT.md §4.1): Planar, Box, Cylinder and
// Sphere as a shape held open over the selected faces -- 3ds Max's UVW Map
// gizmo -- rather than a projection run at once. Opening captures and welds the
// faces' meshes and lands the projection as Project does; every change of the
// frame puts their set back and projects again; Apply journals it as one UV
// edit, Cancel puts back the file's meshes.
//
// Device-free: the 3D view's shape, gizmo and caddy are the host's
// (`ui/uv_projector_tool`), and what holds it between frames is the session's
// host gesture, which Settle applies and Undo cancels.
// ============================================================================

#include "edit/uv_edits.h"

#include <whiteout/models/wem/geometry/uv/flatten.h>

#include <vector>

namespace whiteout::flakes::edit {

/// How big the map a projection makes is (Q3).
enum class UvProjectSize : u8 {
    /// At the model's median density, as a projection has always landed:
    /// the gizmo's size then only sets the map's aspect.
    ModelDensity,
    /// One tile to so many world units (Max's Length and Tile): the gizmo's
    /// size is the map, and a move in its plane slides the texture.
    World,
};

/// A 90-degree turn and a shift in UV space: what landing did to one island,
/// replayed on it at every re-projection so the preview stays where it landed.
struct UvLanding {
    u8 quarterTurns = 0;
    Vector2f shift{0.0f, 0.0f};
};

struct UvProjector {
    wem::geom::uv::ProjectShape shape = wem::geom::uv::ProjectShape::Planar;
    /// The frame, unit and right-handed; the gizmo's scale is kept apart.
    wem::geom::uv::ProjectFrame frame;
    /// The faces' half extents along U, V and N at the frame it opened at:
    /// the drawn shape, before @ref scale.
    Vector3f half{1.0f, 1.0f, 1.0f};
    /// The gizmo's scale along U, V and N.
    Vector3f scale{1.0f, 1.0f, 1.0f};
    bool flipU = false;
    bool flipV = false;
    UvProjectSize size = UvProjectSize::ModelDensity;
    /// World units per tile, for `World`.
    f32 world = 256.0f;
    bool cap = false;

    // ---- What it projects, captured at open ----
    u32 set = 0;
    UvEdit edit;
    std::vector<u32> meshes;
    std::vector<std::vector<u32>> faces;
    /// Each mesh's set and marks as the weld left them, before any projection.
    std::vector<std::vector<Vector2f>> baseUvs;
    std::vector<std::vector<u8>> baseMarks;
    /// Per mesh the density a projection lands at, and whether the set had one.
    std::vector<f32> density;
    std::vector<u8> reference;
    /// Per mesh, the landing each projected face's island took at open, as an
    /// index into @ref landings.
    std::vector<std::vector<u32>> landingOf;
    std::vector<UvLanding> landings;
    std::vector<UvHeldStack> stacks;
    /// The meshes the open welded, which the actor is rebuilt from at once.
    std::vector<u32> welded;
    bool open = false;
};

/// What a projector was applied with: enough to project the same selection
/// again with other amounts (§4.3's Adjust last).
struct UvProjectorRecipe {
    wem::geom::uv::ProjectShape shape = wem::geom::uv::ProjectShape::Planar;
    wem::geom::uv::ProjectFrame frame;
    Vector3f scale{1.0f, 1.0f, 1.0f};
    bool flipU = false;
    bool flipV = false;
    UvProjectSize size = UvProjectSize::ModelDensity;
    f32 world = 256.0f;
    bool cap = false;
};
UvProjectorRecipe RecipeOf(const UvProjector& projector);

/// Opens @p out over the selected faces -- at the Vertex and Edge levels the
/// faces the selection converts to (S4) -- framed by @p axis, or on
/// @p recipe's frame and amounts when given. Refused with no face selected,
/// the level and selection left as they were.
UvRefusal OpenProjector(const ElementScope& scope, wem::geom::uv::ProjectShape shape, UvProjectAxis axis,
                        const UvProjectView& view, UvProjector& out, const UvProjectorRecipe* recipe = nullptr);
/// @p recipe over the selection, opened and applied in one step.
UvRefusal ProjectRecipeCmd(const ElementScope& scope, const UvProjectorRecipe& recipe);
/// The faces' set put back and projected again through @p projector as it
/// stands, and landed as its size says.
void TrackProjector(const ElementScope& scope, UvProjector& projector);
/// Journals it as one UV edit, the stacks it held whole laid back together.
/// The session alone: a host's gesture is settled from inside commands whose
/// scope must not be made again under them.
bool ApplyProjector(EditSession& session, UvProjector& projector);
/// Puts every captured mesh back, unjournalled, and the actor with them.
void CancelProjector(EditSession& session, UvProjector& projector);
/// A new frame by @p axis over the projector's own faces (the caddy's Align),
/// or with @p face on the plane of that face of @p mesh (Normal Align).
void AlignProjector(const ElementScope& scope, UvProjector& projector, UvProjectAxis axis,
                    const UvProjectView& view);
void AlignProjectorToFace(const ElementScope& scope, UvProjector& projector, u32 mesh, u32 face);
/// A quarter turn of the frame about the way it looks.
void TurnProjector(UvProjector& projector);

} // namespace whiteout::flakes::edit

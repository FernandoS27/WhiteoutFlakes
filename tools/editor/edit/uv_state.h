#pragma once

// ============================================================================
// The UV workspace's per-document state (EDIT_MODE_UV_DESIGN.md §10): the
// level a selection is in, and what the window shows and how its tools behave
// (`EditSession::UvView`).
// ============================================================================

#include "whiteout/flakes/types.h"

#include <string>

namespace whiteout::flakes::edit {

/// The kind of element a UV selection holds.
enum class UvLevel : u8 { Vertex, Edge, Face, Island };

/// What the UV window draws behind the layout (EDIT_MODE_UV_DESIGN.md §10.1).
enum class UvBackdrop : u8 {
    Texture, ///< The texture the active set's layers sample, tiled by its wrap.
    Checker, ///< The checker view's own grid, for reading stretch and density.
    None,
};

/// The UV workspace's two tools (§5.1): the editor's Select, and the Cut brush
/// (`K`, EDIT_MODE_UV_REDESIGN.md §7), which takes the left button with its own
/// modifiers, as Skin's Paint does.
enum class UvTool : u8 { Select, CutBrush };

/// What Move, Rotate and Scale work about (EDIT_MODE_UV_AUDIT.md W3).
enum class UvPivot : u8 {
    Selection, ///< The centre of what moves.
    Islands,   ///< Each island about its own centre, by the one amount.
    Cursor,    ///< The 2D cursor, which Shift+right-click places in the window.
};

/// What Pack moves (EDIT_MODE_UV_REDESIGN.md §10).
enum class UvPackScope : u8 {
    /// At the Face or Island level the islands the selection covers; else the
    /// touched ones. An edge selection is what a cut leaves behind, and must not
    /// make Pack move the untouched island across the seam.
    Auto,
    Selection,  ///< The selected islands only.
    Everything, ///< Every island not pinned: the full repack.
};

/// What the UV workspace shows and how it behaves, per document.
struct UvViewOptions {
    /// The set being worked on. 0 is the file's own; anything above it rides
    /// the geoset's second slot while the workspace is open (§9.1).
    u32 set = 0;
    /// The kind a selection is in. With `autoLevel`, a plain click sets it --
    /// an edge within reach, else a face (EDIT_MODE_UV_REDESIGN.md §14.4) --
    /// and every command reads it as it always has.
    UvLevel level = UvLevel::Face;
    /// Auto, the level the workspace opens in: cleared by a level key, set
    /// again by the active one's number or `5`.
    bool autoLevel = true;
    /// The Mesh level, over the two above: a click picks whole meshes, as the
    /// Mesh workspace's does, and the UV selection waits unread until a UV
    /// level comes back. Never with the Cut brush, which marks edges.
    bool meshLevel = false;
    UvBackdrop backdrop = UvBackdrop::Texture;
    /// The Texture backdrop's image when the user picked one of the document's
    /// textures, by its path: a mesh whose material is not set up yet has
    /// none of its own. Empty, the material's.
    std::string backdropImage;
    /// Faces stretched more than this against their island's own scale are
    /// flagged (§10.3). 1 is isometric.
    f32 stretchThreshold = 1.5f;
    /// Re-solve the free islands a mark, a pin or a sew touched, as the gesture
    /// happens (§6.5, D§14 Q2). On by default, and a toggle because a mesh
    /// heavy enough to stall is a mesh someone wants to work on anyway.
    bool live = true;
    /// How long Live may take over one gesture before it stands down for the
    /// rest of it, leaving the islands to `U` (the plan's P8, G-U1's number).
    u32 liveBudgetMs = 100;
    bool snap = false;
    bool stretch = false;
    /// The window tints the texels two islands cover (EDIT_MODE_UV_REDESIGN.md
    /// §6.3), from the checks' own raster.
    bool overlaps = false;
    /// The shape Project last ran, which its button and ring offer first: a
    /// `geom::uv::ProjectShape`, or `kProjectView`.
    u32 lastProject = 0;
    /// The axis every Project button reads (EDIT_MODE_UV_AUDIT.md P4): an
    /// `edit::UvProjectAxis`, so the panel, the ribbon and the wheel agree.
    u8 projectAxis = 0;
    /// The projector's size (§4.1, Q3): 0 the model's density, 1 World, one
    /// tile to @ref projectWorld units; and the cylinder's Cap.
    u8 projectSize = 0;
    f32 projectWorld = 256.0f;
    bool projectCap = false;
    /// How Unwrap, Re-solve, Live and the presets flatten (§4.3 U6): 0
    /// Conformal (LSCM), 1 Minimum stretch (LSCM refined by SLIM), the
    /// default the corpus gate chose (§6.4).
    u8 unwrapMethod = 1;
    /// A cut made on one side of a figure is made on the other.
    bool mirror = true;
    UvTool tool = UvTool::Select;
    /// What the window's gizmo and a typed transform work about (W3), and the
    /// 2D cursor, in UV.
    UvPivot pivot = UvPivot::Selection;
    Vector2f cursor{0.5f, 0.5f};
    /// The amounts the caddy and the panel edit (§10.4).
    u32 relaxPasses = 10;
    u32 padding = 4;
    bool rotate = true;
    /// Pack's map: 0 is the backdrop texture's size, else this.
    u32 packResolution = 0;
    UvPackScope packScope = UvPackScope::Auto;
    /// Leave pinned islands where they are (Blender's word): Lock's promise.
    bool leavePinned = true;
    /// By angle's threshold, in degrees (Blender's Smart UV Project's 66, Max's
    /// and Maya's hard edges start near it).
    f32 seamAngle = 60.0f;
    /// From shape's Detail, xatlas's `maxCost` (§5.4).
    f32 detail = 2.0f;
    u32 occlusionPadding = 4;
};

/// The Cut brush on, or back to Select when it already is: every way in is
/// the way out too, as a level's key is.
inline void ToggleCutBrush(UvViewOptions& options) {
    if (options.tool == UvTool::CutBrush) {
        options.tool = UvTool::Select;
        return;
    }
    options.tool = UvTool::CutBrush;
    options.meshLevel = false;
}

} // namespace whiteout::flakes::edit

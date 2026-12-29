#pragma once

// ============================================================================
// The viewport bar's table (VIEWPORT_MENU_REDESIGN.md §10): which rows each
// workspace's View, Shading and Show menus hold, what each workspace's view
// remembers, and the one function that turns the two into what the renderer is
// told. Device-free, so the bar, the wheels and a test read the same table.
//
// A workspace's display option is a row here. A row a workspace has no use for
// is absent from its list, not greyed.
// ============================================================================

#include "documents/workspace.h"
#include "whiteout/flakes/enums.h"

#include <span>
#include <vector>

namespace whiteout::flakes::ini {
struct IniMap; // ini_file.h
}

namespace whiteout::flakes::edit {

class EditSession;
struct NodeViewOptions; // node_view.h

/// Every row the bar can hold. A workspace's own list (@ref RowsOf) is what
/// orders them; this is only their names.
enum class ViewRow : u8 {
    // ---- View: through what.
    Perspective,
    Orthographic, ///< The free camera again, with no vanishing point.
    Cameras,      ///< The model's own, listed in place.
    AutoCamera,   ///< Animations': navigating the model camera keys it.
    ViewCube,
    Sensitivity, ///< Camera Sensitivity ▸: one for every workspace, saved in `[Input]`.
    Background,  ///< The colour behind the scene, the Settings page's own.
    // ---- Shading: drawn how. The four surfaces, then a workspace's own.
    Shaded,
    Unshaded,
    Clay,
    SeeThrough,
    UvChecker,   ///< UV's surface: the checker on the set being edited.
    WeightViews, ///< Skin's: the five weight pictures and Off.
    Backdrop,    ///< Effects': what the stage is drawn on.
    Edges,
    Vertices, ///< The mesh's points as dots, as Edges are its lines.
    Backfaces, ///< A level's cage on the far side too, through the surface.
    NormalMaps, ///< Normals: clay with the normal maps back in.
    WeightOpacity,
    WeightContours,
    Exposure, ///< The Settings page's own; greyed where nothing is tone mapped.
    Lighting, ///< Lighting ▸: what the game in view has to light it by.
    WrittenAs,
    DebugViews, ///< Debug View ▸.
    Lod,
    // ---- Show: what else is drawn.
    Grid,
    References, ///< References ▸: the reference planes, their ticks and Set Up.
    Particles,
    Ribbons,
    Events,
    Collisions,
    Lights,
    Physics,
    Geosets, ///< Geosets ▸, the other submenu.
    NodeKinds, ///< The eight kinds of node body.
    Names,
    BindPose, ///< An explicit rig's shipped bind, beside its rest.
    Bones, ///< Skin's own: the one kind it draws.
    Depth,
    SolidBones, ///< Bones as shaded solids instead of lines.
    HiddenMeshes,
    Points,
    Stretch,
    StretchOver, ///< UV's: how stretched a face is before that and Check name it.
    HardEdges,
    Groups,
    Lines,
    LineLength, ///< Normals': how long those lines, and the tangents', are drawn.
    Tangents,
    Joints,
    Cloth,
    Drivers,
    Lenses,
    GizmoShapes,
    FlightLines, ///< A StarCraft II trail's: every k-th segment's flight.
    Sweep,       ///< ... and the space it takes over a span.
    // Animations' posing aids (EDIT_MODE_ANIMATION_NEXT_PLAN.md P5), which
    // its wheel's Animate ▸ repeats.
    MotionTrail,
    Ghosts,     ///< Ghost poses: off, or 1 to 4 each way.
    GhostEvery, ///< At the keys, or every 1, 2 or 5 of the timeline's steps.
    GhostStyle, ///< Bones, the mesh's outline, or both.
    ChannelPips,
    KeyedRing,
    // The Workshop's, each only while its tool is up.
    ExtentsBoxes, ///< Extents': which of the stated boxes, and their spheres.
    SoftMarks,    ///< Soft Body's: what its view marks on the body.
    ExplodedView, ///< Fracture's: how far apart the pieces are drawn.
    PieceLook,    ///< ... and in a colour each, or in the model's own look.
    PortraitMask, ///< Portrait Maker's: how dark the view is outside the frame.
    Thirds,
    PortraitLighting,
    // ---- On the wheel alone (§8.3): how loudly the rig reads round the selection.
    Detail,
    Hierarchy,
    DimUnrelated,
    FocusSelection,
    Count,
};

enum class ViewMenu : u8 { View, Shading, Show, Wheel };

/// The renderer's flags a Show row ticks, as bits of @ref ViewportState::shown.
enum ShowFlag : u32 {
    kShowGrid = 1u << 0,
    kShowParticles = 1u << 1,
    kShowRibbons = 1u << 2,
    kShowEvents = 1u << 3,
    kShowCollisions = 1u << 4,
    kShowLights = 1u << 5,
    /// The renderer's four physics overlays, as one (§8.2).
    kShowPhysics = 1u << 6,
    /// The reference planes (edit/reference_planes.h).
    kShowReferences = 1u << 7,
    kShowFlagCount = 8,
};

struct ViewRowInfo {
    ViewMenu menu;
    /// The catalog key of the row, or of the line a pick sits on.
    const char* key;
    /// How many rows a user reaches through it: 1 for a toggle, n for a pick of
    /// n, 0 for a list the model fills (its cameras, its debug views).
    u8 choices;
    /// The workspace's wheel repeats it (§9.3).
    bool wheel;
    /// The @ref ShowFlag it ticks; 0 for a row whose state the session holds.
    u32 flag;
    /// One tick for every workspace, instead of one each (the plan's P10).
    bool shared;
    /// Rows of one group sit together; a menu rules a line where it changes.
    u8 group;
};
const ViewRowInfo& InfoOf(ViewRow row);

struct ViewportProfile {
    /// Every row, each menu's in the order it is drawn.
    std::span<const ViewRow> rows;
    /// Flags the workspace does not offer and holds ON (§6.3). One it neither
    /// offers nor holds is off, whatever another workspace has ticked.
    u32 held = 0;
    /// What its flags are ticked as before the user touches them.
    u32 shown = 0;
};
const ViewportProfile& ProfileOf(Workspace workspace);
inline std::span<const ViewRow> RowsOf(Workspace workspace) {
    return ProfileOf(workspace).rows;
}
bool Offers(Workspace workspace, ViewRow row);
/// Whether the eye (§6.5) takes what @p row shows away while it is off: every
/// Show row but the model's own effects, its geosets, the ghosts of its hidden
/// meshes and how a Workshop tool draws it, which are the model rather than
/// something drawn over it.
bool EyeHides(ViewRow row);
/// The flags @p workspace's Show menu offers.
u32 FlagsOffered(Workspace workspace);

/// The Debug View submenu's rows, in menu order: a view, the label it wears
/// for each family of material, and which of the three groups it is in.
struct DebugViewRow {
    DebugView view;
    const char* pbrKey;
    const char* legacyKey;
    u8 group; ///< 0 channels, 1 lighting, 2 checks.
};
std::span<const DebugViewRow> DebugViewRows();

/// The rows a user can reach in @p workspace's three menus, not counting the
/// lists a model fills: the design's own measure (§0).
u32 RowCount(Workspace workspace, DebugViewFamily family);

/// What one workspace's view remembers, for every tab (§10.2).
struct ViewportState {
    /// The surface, or the debug view picked in its place.
    DebugView view = DebugView::Off;
    bool edges = false;
    bool vertices = false;
    /// The same two rows while they speak of a level's cage (@ref CageOf):
    /// apart from the two above, because a cage opens with both.
    bool cageEdges = true;
    bool cageVertices = true;
    bool backfaces = false;
    /// @ref ShowFlag bits, the shared ones aside (@ref ViewportStates::shared).
    u32 shown = 0;
    /// -1 is Auto.
    i32 lod = -1;
};

struct ViewportStates {
    /// Every workspace as its profile opens.
    ViewportStates();

    ViewportState of[kWorkspaceCount];
    /// The ticks of the rows marked `shared`.
    u32 shared = 0;
    /// The eye (§6.5): every Show row off, no tick changed. Never saved.
    bool overlaysOff = false;
    /// The free camera is orthographic. One for every workspace, as the
    /// camera it is drawn through is.
    bool orthographic = false;
    /// Auto Animate Camera. Never saved: a view that writes keys when it is
    /// moved is turned on in the session that means it.
    bool autoCamera = false;
    /// The Soft Body's *Choose points* is up, which gives the Workshop a cage.
    /// The app's to say (`ViewerApp::ApplyViewport`); never saved.
    bool choosingPoints = false;

    ViewportState& Of(Workspace workspace) {
        return of[static_cast<u32>(workspace)];
    }
    const ViewportState& Of(Workspace workspace) const {
        return of[static_cast<u32>(workspace)];
    }
    /// A flag's tick, wherever it is kept.
    bool Shown(Workspace workspace, ShowFlag flag) const;
    void SetShown(Workspace workspace, ShowFlag flag, bool on);
};

/// Which of Edges and Vertices are a level's cage now: its lines wherever a
/// workspace draws one over the mesh being edited, its dots where the level is
/// points. The other is the whole model's, as in Preview.
struct CageRows {
    bool edges = false;
    bool vertices = false;
};
CageRows CageOf(Workspace workspace, const ViewportStates& states, const EditSession* session);
/// The tick a row shows and writes, which of the two it is.
inline bool& EdgesTick(ViewportState& state, CageRows rows) {
    return rows.edges ? state.cageEdges : state.edges;
}
inline bool& VerticesTick(ViewportState& state, CageRows rows) {
    return rows.vertices ? state.cageVertices : state.vertices;
}

/// What the renderer is told for one frame of the main view.
struct ViewportFrame {
    DebugView view = DebugView::Off;
    bool edges = false;
    bool vertices = false;
    /// Not the renderer's either: a level's cage and its dots, as published
    /// (`core::GeosetElementDisplay`). False where there is no cage.
    bool cage = false;
    bool dots = false;
    /// Not the renderer's: what a level's cage is published with
    /// (`core::GeosetElementDisplay::xray`). Select Through only picks there.
    bool backfaces = false;
    /// The free camera's lens, where the workspace offers the choice.
    bool orthographic = false;
    bool grid = false;
    bool references = false;
    bool particles = false;
    bool ribbons = false;
    bool events = false;
    bool collisions = false;
    bool lights = false;
    bool physics = false;
    i32 lod = -1;

    bool operator==(const ViewportFrame&) const = default;
};

/// The whole policy: @p workspace's state, then what its profile holds, then
/// its own surface (UV's checker, Normals' clay, the Effects stage), which
/// @p session answers. A null session is a document that is not being edited.
ViewportFrame ResolveViewport(Workspace workspace, const ViewportStates& states, const EditSession* session);

/// `[Viewport]` and `[Viewport.<workspace>]`. A file that has neither is read
/// through the `[Display]` keys the view was saved under before (§10.5), which
/// are never written again.
void LoadViewport(const ini::IniMap& file, ViewportStates& states);
void SaveViewport(ini::IniMap& file, const ViewportStates& states);

/// What the chip beside the plates counts (§4): whatever the workspace can
/// hide. Nodes where node bodies draw; meshes in an edited document, by
/// @p geosetsOfMesh (per document mesh, the geosets it was built as), and
/// geosets in a parsed one; physics records in Physics.
struct HiddenNote {
    u32 hidden = 0;
    u32 frozen = 0;
};
HiddenNote HiddenCount(Workspace workspace, const EditSession* session, std::span<const i32> hiddenGeosets,
                       std::span<const std::vector<u32>> geosetsOfMesh);

/// The rig as Skin draws it: the session's node view with Skin's own Bones and
/// Depth, and no other kind (§8.7). Emphasis, hidden and frozen stay the
/// shared view's.
NodeViewOptions SkinRigView(const EditSession& session);
/// And as the Workshop's tools that act on nodes draw it: bones alone, as
/// lines, by the Workshop's own Bones row and the shared Depth.
NodeViewOptions WorkshopRigView(const EditSession& session);

} // namespace whiteout::flakes::edit

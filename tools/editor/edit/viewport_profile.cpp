#include "edit/viewport_profile.h"

#include "edit/edit_session.h"
#include "edit/effect_view.h"
#include "edit/element_selection.h"
#include "edit/node_view.h"
#include "edit/normals_state.h"
#include "edit/physics_edits.h"
#include "edit/skin_state.h"
#include "edit/uv_state.h"
#include "ini_file.h"

#include <algorithm>
#include <array>
#include <string>

namespace whiteout::flakes::edit {

namespace {

using R = ViewRow;
using M = ViewMenu;

// One line per ViewRow, in the enum's order.
constexpr ViewRowInfo kInfo[] = {
    // menu, key, choices, wheel, flag, shared, group
    {M::View, "viewport.view.perspective", 1, false, 0, false, 0},
    {M::View, "viewport.view.orthographic", 1, false, 0, false, 0},
    {M::View, "viewport.view.camera", 0, false, 0, false, 1},
    {M::View, "viewport.view.auto_camera", 1, false, 0, false, 3},
    {M::View, "menu.view.viewcube", 1, false, 0, false, 2},
    // Its four sliders and Reset.
    {M::View, "viewport.view.sensitivity", 5, false, 0, false, 2},
    {M::View, "settings.general.background", 1, false, 0, false, 4},

    // The surface, one of a few: the four, or the workspace's own.
    {M::Shading, "viewport.shading.shaded", 1, false, 0, false, 0},
    {M::Shading, "viewport.shading.unshaded", 1, false, 0, false, 0},
    {M::Shading, "viewport.shading.clay", 1, false, 0, false, 0},
    {M::Shading, "viewport.shading.see_through", 1, false, 0, false, 0},
    {M::Shading, "uv.window.backdrop.checker", 1, true, 0, false, 0},
    {M::Shading, "viewport.weights.view", 6, true, 0, false, 0},
    {M::Shading, "effects.backdrop", 5, false, 0, false, 0},
    // What is laid over it.
    {M::Shading, "viewport.shading.edges", 1, false, 0, false, 1},
    {M::Shading, "viewport.shading.vertices", 1, false, 0, false, 1},
    {M::Shading, "viewport.shading.backfaces", 1, false, 0, false, 1},
    {M::Shading, "viewport.shading.normal_maps", 1, false, 0, false, 1},
    {M::Shading, "viewport.weights.opacity", 1, false, 0, false, 1},
    {M::Shading, "viewport.weights.contours", 1, true, 0, false, 1},
    // What lights it: the slider and its Reset, and the game's own rows.
    {M::Shading, "settings.general.exposure", 2, false, 0, false, 3},
    {M::Shading, "toolbar.lighting", 0, false, 0, false, 3},
    {M::Shading, "viewport.weights.writtenas", 2, false, 0, false, 2},
    {M::Shading, "menu.debug.debugview", 0, false, 0, false, 2},
    {M::Shading, "menu.debug.lod", 5, false, 0, false, 2},

    // Grid is the one row every workspace offers with one meaning, so it is
    // one tick for all of them.
    {M::Show, "menu.view.grid", 1, false, kShowGrid, true, 0},
    // Its tick and Set Up; the planes are the user's list. One setup for every
    // workspace, so one tick too.
    {M::Show, "viewport.show.references", 2, false, kShowReferences, true, 0},
    {M::Show, "menu.view.particles", 1, false, kShowParticles, false, 1},
    {M::Show, "menu.view.ribbons", 1, false, kShowRibbons, false, 1},
    {M::Show, "menu.view.events", 1, false, kShowEvents, false, 1},
    {M::Show, "menu.debug.collisions", 1, false, kShowCollisions, false, 2},
    {M::Show, "menu.debug.lights", 1, false, kShowLights, false, 2},
    {M::Show, "menu.debug.physics", 1, false, kShowPhysics, false, 2},
    // Show All and Hide All; the geosets are the model's.
    {M::Show, "viewport.geosets", 2, false, 0, false, 3},
    {M::Show, "viewport.nodes", 8, true, 0, false, 4},
    {M::Show, "edit.show.labels", 1, true, 0, false, 4},
    {M::Show, "edit.show.bind_pose", 1, false, 0, false, 4},
    {M::Show, "edit.show.bones", 1, true, 0, false, 5},
    {M::Show, "edit.show.depth", 3, true, 0, false, 5},
    {M::Show, "edit.show.solid_bones", 1, true, 0, false, 5},
    // With Geosets: both are about which of the model's parts are drawn.
    {M::Show, "viewport.show.hidden_meshes", 1, true, 0, false, 3},
    {M::Show, "viewport.weights.points", 3, true, 0, false, 6},
    {M::Show, "uv.window.stretch", 1, true, 0, false, 6},
    {M::Show, "uv.window.stretch_over", 1, false, 0, false, 6},
    {M::Show, "edit.normals.view.hard", 1, true, 0, false, 6},
    {M::Show, "edit.normals.view.groups", 1, true, 0, false, 6},
    {M::Show, "edit.normals.view.lines", 1, true, 0, false, 6},
    {M::Show, "edit.normals.view.line_length", 1, false, 0, false, 6},
    {M::Show, "ribbon.group.normals_tangents", 3, true, 0, false, 7},
    {M::Show, "physics.show_joints", 1, true, 0, false, 6},
    {M::Show, "physics.show_cloth", 1, true, 0, false, 6},
    {M::Show, "physics.show_drivers", 1, true, 0, false, 6},
    {M::Show, "effects.lenses", 14, false, 0, false, 6},
    {M::Show, "effects.shapes", 2, false, 0, false, 7},
    {M::Show, "effects.flight_lines", 1, false, 0, false, 6},
    {M::Show, "effects.sweep", 1, false, 0, false, 6},
    {M::Show, "edit.wheel.animate.trail", 1, true, 0, false, 8},
    // Off and 1 to 4 (`kMaxGhostPoses`).
    {M::Show, "viewport.show.ghosts", 5, true, 0, false, 8},
    {M::Show, "viewport.show.ghost_every", 4, true, 0, false, 8},
    {M::Show, "viewport.show.ghost_style", 3, true, 0, false, 8},
    {M::Show, "edit.wheel.animate.pips", 1, true, 0, false, 8},
    {M::Show, "edit.wheel.animate.ring", 1, true, 0, false, 8},
    {M::Show, "workshop.tool.extents", 5, false, 0, false, 9},
    {M::Show, "workshop.tool.soft_body", 5, false, 0, false, 9},
    {M::Show, "fracture.exploded", 1, false, 0, false, 9},
    {M::Show, "fracture.show", 2, false, 0, false, 9},
    {M::Show, "portrait.mask", 1, false, 0, false, 9},
    {M::Show, "portrait.thirds", 1, false, 0, false, 9},
    {M::Show, "portrait.lighting", 1, false, 0, false, 9},

    {M::Wheel, "edit.show.detail", 2, true, 0, false, 0},
    {M::Wheel, "edit.show.hierarchy", 0, true, 0, false, 0},
    {M::Wheel, "edit.show.dim_unrelated", 1, true, 0, false, 0},
    {M::Wheel, "edit.show.focus", 1, true, 0, false, 0},
};
static_assert(std::size(kInfo) == static_cast<usize>(ViewRow::Count), "a ViewRow without its line in kInfo");

// ---- Each workspace's rows (§8.1) --------------------------------------------

#define WDX_VIEW_ROWS R::Perspective, R::Orthographic, R::Cameras, R::ViewCube, R::Sensitivity, R::Background
// The four surfaces are every workspace's that draws the model, whatever its
// own surface is: which of them helps is the user's to say.
#define WDX_FOUR_ROWS R::Shaded, R::Unshaded, R::Clay, R::SeeThrough
#define WDX_WIRE_ROWS R::Edges, R::Vertices
#define WDX_SURFACE_ROWS WDX_FOUR_ROWS, WDX_WIRE_ROWS
// Every workspace's, the Effects stage's too: each is one setting for them all.
#define WDX_LIGHT_ROWS R::Exposure, R::Lighting
#define WDX_EMPHASIS_ROWS R::Detail, R::Hierarchy, R::DimUnrelated, R::FocusSelection

constexpr ViewRow kPreview[] = {WDX_VIEW_ROWS, WDX_SURFACE_ROWS, WDX_LIGHT_ROWS, R::DebugViews, R::Lod,
                                R::Grid,       R::References,    R::Particles,   R::Ribbons,    R::Events,
                                R::Collisions, R::Lights,        R::Physics,     R::Geosets};
// Geosets is every workspace's that draws the model: a part in the way is in
// the way of whatever is being edited.
constexpr ViewRow kNodes[] = {WDX_VIEW_ROWS, WDX_SURFACE_ROWS, WDX_LIGHT_ROWS, R::Grid,  R::References,
                              R::Geosets,    R::NodeKinds,     R::Names,       R::BindPose, R::Depth,
                              R::SolidBones, WDX_EMPHASIS_ROWS};
// The level is the one its export will write (`EditService::SetLodPreview`).
// Backfaces wherever a level's cage is drawn: the user's to see or not,
// whether Select Through picks there or not (2026-10-15).
constexpr ViewRow kMesh[] = {WDX_VIEW_ROWS, WDX_SURFACE_ROWS, R::Backfaces, WDX_LIGHT_ROWS, R::Lod, R::Grid,
                             R::References, R::Geosets,       R::HiddenMeshes};
// Edges and Vertices are the cage's here, up until they are unticked: the model
// then shows its texture alone while the UV window edits the map.
constexpr ViewRow kUv[] = {WDX_VIEW_ROWS,  R::UvChecker, WDX_FOUR_ROWS, WDX_WIRE_ROWS, R::Backfaces,
                           WDX_LIGHT_ROWS, R::Grid,      R::References, R::Geosets,    R::Stretch,
                           R::StretchOver};
// Clay first: it is what the workspace opens on.
constexpr ViewRow kNormals[] = {WDX_VIEW_ROWS, R::Clay,     R::Shaded,    R::Unshaded,  R::SeeThrough,
                                R::NormalMaps, WDX_WIRE_ROWS, R::Backfaces, WDX_LIGHT_ROWS, R::Grid,
                                R::References, R::Geosets,  R::HardEdges, R::Groups,     R::Lines,
                                R::LineLength, R::Tangents};
// The weight view is laid over whichever surface is up.
constexpr ViewRow kSkin[] = {WDX_VIEW_ROWS, R::WeightViews, R::WeightOpacity, R::WeightContours, WDX_FOUR_ROWS,
                             WDX_WIRE_ROWS, WDX_LIGHT_ROWS, R::WrittenAs,     R::Grid,           R::References,
                             R::Geosets,    R::HiddenMeshes,
                             R::Bones,
                             // No Detail: bones are all this workspace draws, so
                             // there is nothing for it to reduce.
                             R::Depth, R::Points, R::Hierarchy, R::DimUnrelated, R::FocusSelection};
// Backfaces for the cloth tool's cage.
constexpr ViewRow kPhysics[] = {WDX_VIEW_ROWS, WDX_SURFACE_ROWS, R::Backfaces, WDX_LIGHT_ROWS, R::Grid,
                                R::References, R::Geosets,       R::Joints,    R::Cloth,       R::Drivers};
constexpr ViewRow kMaterials[] = {WDX_VIEW_ROWS, WDX_SURFACE_ROWS, WDX_LIGHT_ROWS, R::DebugViews, R::Grid,
                                  R::References, R::Particles,     R::Ribbons,     R::Geosets};
// The stage has no model cameras and draws no model: its second plate is what
// it is drawn on. Its camera is its own, and perspective.
constexpr ViewRow kEffects[] = {R::Perspective, R::ViewCube, R::Sensitivity, R::Background,  R::Backdrop,
                                WDX_LIGHT_ROWS, R::Grid,     R::Lenses,      R::FlightLines, R::Sweep,
                                R::GizmoShapes};
// A model camera keyed by moving the view through it, under the cameras. The
// posing aids after the rig's own rows.
constexpr ViewRow kAnimations[] = {R::Perspective, R::Orthographic, R::Cameras,     R::AutoCamera, R::ViewCube,
                                   R::Sensitivity, R::Background,
                                   WDX_SURFACE_ROWS, WDX_LIGHT_ROWS, R::Grid,         R::References,  R::Particles,
                                   R::Ribbons,     R::Events,
                                   R::Geosets,     R::NodeKinds,    R::Names,       R::Depth,      R::SolidBones,
                                   R::MotionTrail, R::Ghosts,       R::GhostEvery,  R::GhostStyle, R::ChannelPips,
                                   R::KeyedRing,
                                   WDX_EMPHASIS_ROWS};
// After what every tool has, the rows of the one that is up.
constexpr ViewRow kWorkshop[] = {WDX_VIEW_ROWS,   WDX_SURFACE_ROWS, WDX_LIGHT_ROWS, R::Grid,      R::References,
                                 R::Particles,    R::Ribbons,       R::Events,    R::Geosets,     R::Bones,
                                 R::Depth,
                                 R::ExtentsBoxes, R::SoftMarks,     R::ExplodedView, R::PieceLook, R::PortraitMask,
                                 R::Thirds,       R::PortraitLighting};

#undef WDX_VIEW_ROWS
#undef WDX_FOUR_ROWS
#undef WDX_WIRE_ROWS
#undef WDX_SURFACE_ROWS
#undef WDX_LIGHT_ROWS
#undef WDX_EMPHASIS_ROWS

constexpr u32 kEffectFlags = kShowParticles | kShowRibbons;
constexpr u32 kPlayingFlags = kEffectFlags | kShowEvents;

// held, shown. A flag in neither that the workspace does not offer is off
// there: nothing emits from a model at its bind, and markers and the
// renderer's physics overlays are Preview's (§6.3).
constexpr ViewportProfile kProfiles[kWorkspaceCount] = {
    /* Preview    */ {kPreview, 0, kPlayingFlags},
    /* Nodes      */ {kNodes, 0, 0},
    // The model plays as the game plays it.
    /* Materials  */ {kMaterials, kShowEvents, kEffectFlags},
    /* Animations */ {kAnimations, 0, kPlayingFlags},
    /* Mesh       */ {kMesh, 0, 0},
    /* Skin       */ {kSkin, 0, 0},
    /* Profiles   */ {kMaterials, kShowEvents, kEffectFlags},
    /* Uv         */ {kUv, 0, 0},
    /* Workshop   */ {kWorkshop, 0, kPlayingFlags},
    /* Physics    */ {kPhysics, 0, 0},
    // The stage is made of them.
    /* Effects    */ {kEffects, kEffectFlags, 0},
    /* Normals    */ {kNormals, 0, 0},
};

constexpr DebugViewRow kDebugViews[] = {
    {DebugView::Normal, "debugvis.world_normal", "debugvis.normal_mapped", 0},
    {DebugView::VertexNormal, "debugvis.vertex_normal", "debugvis.vertex_normal", 0},
    {DebugView::Roughness, "debugvis.roughness", "debugvis.roughness", 0},
    {DebugView::Metalness, "debugvis.metalness", "debugvis.metalness", 0},
    {DebugView::MaterialAo, "debugvis.material_ao", "debugvis.material_ao", 0},
    {DebugView::Specular, "debugvis.specular", "debugvis.specular", 0},
    {DebugView::Gloss, "debugvis.gloss", "debugvis.gloss", 0},
    {DebugView::Emissive, "debugvis.emissive", "debugvis.emissive", 0},
    {DebugView::TeamMask, "debugvis.team_mask", "debugvis.team_mask", 0},
    {DebugView::VertexColor, "debugvis.vertex_color", "debugvis.vertex_color", 0},
    {DebugView::Opacity, "debugvis.opacity", "debugvis.opacity", 0},
    {DebugView::LightingWhite, "debugvis.shading_white", "debugvis.shading_white", 1},
    {DebugView::SpecularOnly, "debugvis.specular_only", "debugvis.specular_only", 1},
    {DebugView::NoOrm, "debugvis.no_orm", "debugvis.no_orm", 1},
    {DebugView::AoOnly, "debugvis.ao_only", "debugvis.ao_only", 1},
    {DebugView::TextureMip, "debugvis.lod_heatmap", "debugvis.lod_heatmap", 2},
    {DebugView::LightCount, "debugvis.light_count", "debugvis.light_count", 2},
    // The map read through each UV stream (EDIT_MODE_UV_DESIGN.md §10.3).
    {DebugView::UvChecker, "viewport.shading.uv_checker", "viewport.shading.uv_checker", 2},
    {DebugView::UvChecker2, "viewport.shading.uv_checker2", "viewport.shading.uv_checker2", 2},
};

struct FlagKey {
    ShowFlag flag;
    const char* key;
    /// The `[Display]` key it was saved under before (§10.5).
    const char* was;
};
constexpr FlagKey kFlagKeys[] = {
    {kShowGrid, "Grid", "ShowGrid"},
    {kShowParticles, "Particles", "ShowParticles"},
    {kShowRibbons, "Ribbons", "ShowRibbons"},
    {kShowEvents, "Events", "ShowEvents"},
    {kShowCollisions, "Collisions", "ShowCollisions"},
    {kShowLights, "Lights", "ShowLights"},
    {kShowPhysics, "Physics", nullptr},
    {kShowReferences, "References", nullptr},
};
static_assert(std::size(kFlagKeys) == kShowFlagCount);

constexpr u32 SharedFlags() {
    u32 flags = 0;
    for (const ViewRowInfo& info : kInfo)
        if (info.shared)
            flags |= info.flag;
    return flags;
}
constexpr u32 kSharedFlags = SharedFlags();

constexpr i32 kHighestLod = 3;

/// The level is a setting only where a parsed file can be up, which is
/// Preview: an edited document's is its own preview level, never saved
/// (EDIT_MODE_MODELLING_PLAN.md C17).
constexpr bool SavesLod(Workspace workspace) {
    return workspace == Workspace::Preview;
}

/// Whether @p workspace ever draws a level's cage (@ref CageOf).
constexpr bool HasCage(Workspace workspace) {
    return workspace == Workspace::Mesh || workspace == Workspace::Uv || workspace == Workspace::Normals ||
           workspace == Workspace::Physics || workspace == Workspace::Workshop;
}

std::string SectionKey(Workspace workspace, const char* key) {
    return std::string("Viewport.") + WorkspaceKey(workspace) + "." + key;
}

bool ReadBool(const ini::IniMap& file, const std::string& key, bool& out) {
    const std::string* text = file.Get(key);
    return text && ini::ParseBool(*text, out);
}

bool ReadInt(const ini::IniMap& file, const std::string& key, i32& out) {
    const std::string* text = file.Get(key);
    return text && ini::ParseInt(*text, out);
}

DebugView ViewFromInt(i32 value) {
    const bool known = value >= 0 && value <= static_cast<i32>(DebugView::UvChecker2);
    return known ? static_cast<DebugView>(value) : DebugView::Off;
}

/// Whether @p workspace's Shading can show @p view and leave it again: one of
/// the four surfaces by its row, or a Debug View pick where it has the submenu.
/// The shaded model is every workspace's, row or no row: it is what a
/// workspace's own surface (the weights, the stage) is drawn over.
bool ViewOffered(Workspace workspace, DebugView view) {
    switch (view) {
    case DebugView::Off:
        return true;
    case DebugView::Albedo:
        return Offers(workspace, ViewRow::Unshaded);
    case DebugView::LightingGrey:
        // Normals' Clay is its session's option, never its state's view.
        return Offers(workspace, ViewRow::Clay) && workspace != Workspace::Normals;
    case DebugView::SeeThrough:
        return Offers(workspace, ViewRow::SeeThrough);
    default:
        break;
    }
    if (!Offers(workspace, ViewRow::DebugViews))
        return false;
    for (const DebugViewRow& row : kDebugViews)
        if (row.view == view)
            return true;
    return false;
}

/// A state as the bar can show it (§5.2, §10.5). The four wireframe views are
/// a surface with Edges now, one of them with Vertices, and a view a workspace
/// has no row for is one its user could not get back out of.
void Normalise(Workspace workspace, ViewportState& state) {
    switch (state.view) {
    case DebugView::Wireframe:
        state.view = DebugView::SeeThrough;
        state.edges = true;
        break;
    case DebugView::WireframeVertices:
        state.view = DebugView::Albedo;
        state.edges = true;
        state.vertices = true;
        break;
    case DebugView::WireframeTeamColor:
        state.view = DebugView::Off;
        state.edges = true;
        break;
    case DebugView::WireframeWhite:
        state.view = DebugView::LightingGrey;
        state.edges = true;
        break;
    default:
        break;
    }
    if (!ViewOffered(workspace, state.view))
        state.view = DebugView::Off;
    if (!Offers(workspace, ViewRow::Edges))
        state.edges = false;
    if (!Offers(workspace, ViewRow::Vertices))
        state.vertices = false;
    if (!Offers(workspace, ViewRow::Backfaces))
        state.backfaces = false;
}

/// A file from before the bar: one view and one set of flags for everything,
/// under `[Display]`.
void LoadLegacy(const ini::IniMap& file, ViewportStates& states) {
    ViewportState& preview = states.Of(Workspace::Preview);
    if (i32 v = 0; ReadInt(file, "Display.HdDebugMode", v)) {
        preview.view = ViewFromInt(v);
        // The UV workspace set the checkers and took them back on leaving; a
        // file saved while it was up did not mean Preview to open on one.
        if (preview.view == DebugView::UvChecker || preview.view == DebugView::UvChecker2)
            preview.view = DebugView::Off;
    }
    if (i32 v = 0; ReadInt(file, "Display.LodOverride", v) && v >= -1 && v <= kHighestLod)
        preview.lod = v;
    for (const FlagKey& flag : kFlagKeys) {
        bool on = false;
        if (!flag.was || !ReadBool(file, std::string("Display.") + flag.was, on))
            continue;
        // Every workspace that offers the row starts from the one tick there was.
        for (u32 w = 0; w < kWorkspaceCount; ++w)
            if (FlagsOffered(static_cast<Workspace>(w)) & flag.flag)
                states.SetShown(static_cast<Workspace>(w), flag.flag, on);
    }
    // Four overlays were four toggles; any of them is the one row now. They
    // only ever read back "1" as on (settings::BoolSetting::strictOne).
    bool physics = false;
    bool any = false;
    for (const char* key : {"ShowPhysicsDynamic", "ShowPhysicsKinematic", "ShowPhysicsStatic", "ShowPhysicsCloth"})
        if (const std::string* text = file.Get(std::string("Display.") + key)) {
            any = true;
            physics |= *text == "1";
        }
    if (any)
        states.SetShown(Workspace::Preview, kShowPhysics, physics);
}

} // namespace

const ViewRowInfo& InfoOf(ViewRow row) {
    return kInfo[static_cast<usize>(row)];
}

const ViewportProfile& ProfileOf(Workspace workspace) {
    const u32 index = static_cast<u32>(workspace);
    return kProfiles[index < kWorkspaceCount ? index : 0];
}

bool Offers(Workspace workspace, ViewRow row) {
    for (const ViewRow offered : RowsOf(workspace))
        if (offered == row)
            return true;
    return false;
}

bool EyeHides(ViewRow row) {
    if (InfoOf(row).menu != ViewMenu::Show)
        return false;
    return row != ViewRow::Particles && row != ViewRow::Ribbons && row != ViewRow::Events &&
           row != ViewRow::Geosets && row != ViewRow::HiddenMeshes && row != ViewRow::ExplodedView &&
           row != ViewRow::PieceLook && row != ViewRow::PortraitLighting;
}

u32 FlagsOffered(Workspace workspace) {
    u32 flags = 0;
    for (const ViewRow row : RowsOf(workspace))
        flags |= InfoOf(row).flag;
    return flags;
}

std::span<const DebugViewRow> DebugViewRows() {
    return kDebugViews;
}

u32 RowCount(Workspace workspace, DebugViewFamily family) {
    u32 count = 0;
    for (const ViewRow row : RowsOf(workspace)) {
        const ViewRowInfo& info = InfoOf(row);
        if (info.menu == ViewMenu::Wheel)
            continue;
        count += info.choices;
        if (row == ViewRow::DebugViews)
            for (const DebugViewRow& view : kDebugViews)
                count += DebugViewInFamily(view.view, family) ? 1 : 0;
    }
    return count;
}

ViewportStates::ViewportStates() {
    for (u32 w = 0; w < kWorkspaceCount; ++w)
        of[w].shown = kProfiles[w].shown & ~kSharedFlags;
    // A plane is drawn only once one is set up, so the tick starts on.
    shared = kShowGrid | kShowReferences;
}

bool ViewportStates::Shown(Workspace workspace, ShowFlag flag) const {
    return ((flag & kSharedFlags ? shared : Of(workspace).shown) & flag) != 0;
}

void ViewportStates::SetShown(Workspace workspace, ShowFlag flag, bool on) {
    u32& ticks = flag & kSharedFlags ? shared : Of(workspace).shown;
    ticks = on ? ticks | flag : ticks & ~flag;
}

CageRows CageOf(Workspace workspace, const ViewportStates& states, const EditSession* session) {
    if (!session)
        return {};
    switch (workspace) {
    case Workspace::Mesh:
        return {session->Level() != MeshLevel::Mesh, session->Level() == MeshLevel::Vertex};
    case Workspace::Normals:
        return {true, session->Level() == MeshLevel::Vertex};
    case Workspace::Uv: {
        // The Cut brush works on edges and the Mesh level on meshes, whatever
        // level waits under them.
        const UvViewOptions& uv = session->UvView();
        return {true, !uv.meshLevel && uv.tool != UvTool::CutBrush && uv.level == UvLevel::Vertex};
    }
    case Workspace::Physics:
        return {session->PhysicsView().chooseFaces, false};
    case Workspace::Workshop:
        return {states.choosingPoints, false};
    default:
        return {};
    }
}

ViewportFrame ResolveViewport(Workspace workspace, const ViewportStates& states, const EditSession* session) {
    const ViewportProfile& profile = ProfileOf(workspace);
    const ViewportState& state = states.Of(workspace);
    const u32 offered = FlagsOffered(workspace);
    const auto on = [&](ShowFlag flag) {
        return offered & flag ? states.Shown(workspace, flag) : (profile.held & flag) != 0;
    };
    // The eye: what is drawn over the model goes, and no tick changes.
    const bool overlays = !states.overlaysOff;

    ViewportFrame frame;
    frame.view = state.view;
    // While a row is the cage's, unticking it takes the whole model's away too:
    // a mesh the level does not offer has those.
    const CageRows rows = CageOf(workspace, states, session);
    frame.edges = state.edges && Offers(workspace, ViewRow::Edges) && (!rows.edges || state.cageEdges);
    frame.vertices = state.vertices && Offers(workspace, ViewRow::Vertices) && (!rows.vertices || state.cageVertices);
    frame.cage = rows.edges && state.cageEdges;
    frame.dots = rows.vertices && state.cageVertices;
    frame.backfaces = state.backfaces && Offers(workspace, ViewRow::Backfaces);
    frame.orthographic = states.orthographic && Offers(workspace, ViewRow::Orthographic);
    frame.grid = overlays && on(kShowGrid);
    frame.references = overlays && on(kShowReferences);
    frame.particles = on(kShowParticles);
    frame.ribbons = on(kShowRibbons);
    frame.events = on(kShowEvents);
    frame.collisions = overlays && on(kShowCollisions);
    frame.lights = overlays && on(kShowLights);
    frame.physics = overlays && on(kShowPhysics);
    // A parsed file's ladder. An edited document holds level 0 alone
    // (EDIT_MODE_MODELLING_DESIGN.md §8): its row pins the actor to a level of
    // the ladder its export makes, which is the document's and no setting.
    if (Offers(workspace, ViewRow::Lod) && !session)
        frame.lod = state.lod;

    // The workspace's own surface, which its session holds.
    if (!session)
        return frame;
    switch (workspace) {
    case Workspace::Uv:
        // Set 0 rides the first stream; any other set rides the second while
        // the workspace is up (EDIT_MODE_UV_DESIGN.md §9.1).
        if (session->UvView().backdrop == UvBackdrop::Checker)
            frame.view = session->UvView().set >= 1 ? DebugView::UvChecker2 : DebugView::UvChecker;
        break;
    case Workspace::Normals:
        if (const_cast<EditSession*>(session)->State<NormalsViewOptions>().clay)
            frame.view = DebugView::LightingGrey;
        break;
    case Workspace::Effects:
        // Every debug view turns effects off, and the stage is effects
        // (EDIT_MODE_EFFECTS_DESIGN.md §2.5). Its grid is its own.
        frame.view = DebugView::Off;
        frame.grid = overlays && session->EffectView().grid;
        break;
    default:
        break;
    }
    return frame;
}

void LoadViewport(const ini::IniMap& file, ViewportStates& states) {
    bool saved = false;
    for (const auto& [key, value] : file.values)
        saved = saved || key.rfind("Viewport.", 0) == 0;
    if (!saved) {
        LoadLegacy(file, states);
        for (u32 w = 0; w < kWorkspaceCount; ++w)
            Normalise(static_cast<Workspace>(w), states.of[w]);
        return;
    }
    for (const FlagKey& flag : kFlagKeys)
        if (bool on = false; (flag.flag & kSharedFlags) && ReadBool(file, std::string("Viewport.") + flag.key, on))
            states.SetShown(Workspace::Preview, flag.flag, on);
    ReadBool(file, "Viewport.Orthographic", states.orthographic);
    for (u32 w = 0; w < kWorkspaceCount; ++w) {
        const Workspace workspace = static_cast<Workspace>(w);
        ViewportState& state = states.Of(workspace);
        if (i32 v = 0; ReadInt(file, SectionKey(workspace, "View"), v))
            state.view = ViewFromInt(v);
        ReadBool(file, SectionKey(workspace, "Edges"), state.edges);
        ReadBool(file, SectionKey(workspace, "Vertices"), state.vertices);
        if (HasCage(workspace)) {
            ReadBool(file, SectionKey(workspace, "CageEdges"), state.cageEdges);
            ReadBool(file, SectionKey(workspace, "CageVertices"), state.cageVertices);
        }
        ReadBool(file, SectionKey(workspace, "Backfaces"), state.backfaces);
        if (i32 v = 0; SavesLod(workspace) && ReadInt(file, SectionKey(workspace, "Lod"), v) && v >= -1 &&
                       v <= kHighestLod)
            state.lod = v;
        for (const FlagKey& flag : kFlagKeys)
            if (bool on = false; !(flag.flag & kSharedFlags) && ReadBool(file, SectionKey(workspace, flag.key), on))
                states.SetShown(workspace, flag.flag, on);
        Normalise(workspace, state);
    }
}

void SaveViewport(ini::IniMap& file, const ViewportStates& states) {
    for (const FlagKey& flag : kFlagKeys)
        if (flag.flag & kSharedFlags)
            file.Set(std::string("Viewport.") + flag.key, states.Shown(Workspace::Preview, flag.flag) ? "1" : "0");
    file.Set("Viewport.Orthographic", states.orthographic ? "1" : "0");
    for (u32 w = 0; w < kWorkspaceCount; ++w) {
        const Workspace workspace = static_cast<Workspace>(w);
        const ViewportState& state = states.Of(workspace);
        file.Set(SectionKey(workspace, "View"), ini::ToString(static_cast<i32>(state.view)));
        if (Offers(workspace, ViewRow::Edges))
            file.Set(SectionKey(workspace, "Edges"), state.edges ? "1" : "0");
        if (Offers(workspace, ViewRow::Vertices))
            file.Set(SectionKey(workspace, "Vertices"), state.vertices ? "1" : "0");
        if (HasCage(workspace)) {
            file.Set(SectionKey(workspace, "CageEdges"), state.cageEdges ? "1" : "0");
            file.Set(SectionKey(workspace, "CageVertices"), state.cageVertices ? "1" : "0");
        }
        if (Offers(workspace, ViewRow::Backfaces))
            file.Set(SectionKey(workspace, "Backfaces"), state.backfaces ? "1" : "0");
        if (SavesLod(workspace))
            file.Set(SectionKey(workspace, "Lod"), ini::ToString(state.lod));
        const u32 offered = FlagsOffered(workspace) & ~kSharedFlags;
        for (const FlagKey& flag : kFlagKeys)
            if (offered & flag.flag)
                file.Set(SectionKey(workspace, flag.key), states.Shown(workspace, flag.flag) ? "1" : "0");
    }
}

HiddenNote HiddenCount(Workspace workspace, const EditSession* session, std::span<const i32> hiddenGeosets,
                       std::span<const std::vector<u32>> geosetsOfMesh) {
    HiddenNote note;
    // The rig, where its bodies are drawn.
    const bool rig = workspace == Workspace::Nodes || workspace == Workspace::Animations || workspace == Workspace::Skin;
    if (session && rig) {
        note.hidden += static_cast<u32>(session->View().hidden.Count());
        note.frozen += static_cast<u32>(session->View().frozen.Count());
    }
    if (session && workspace == Workspace::Physics)
        note.hidden += static_cast<u32>(session->PhysicsView().hidden.size());
    // The model's parts: what a user hides is a mesh, which may have been
    // built as several geosets; a parsed file has geosets and nothing else.
    if (geosetsOfMesh.empty()) {
        note.hidden += static_cast<u32>(hiddenGeosets.size());
        return note;
    }
    const auto gone = [&](u32 geoset) {
        return std::binary_search(hiddenGeosets.begin(), hiddenGeosets.end(), static_cast<i32>(geoset));
    };
    for (const std::vector<u32>& geosets : geosetsOfMesh)
        if (!geosets.empty() && std::all_of(geosets.begin(), geosets.end(), gone))
            ++note.hidden;
    return note;
}

namespace {

/// The session's view with no kind but bones, drawn as lines: a solid rig
/// would cover what the workspace is looking at.
NodeViewOptions BonesAlone(const EditSession& session, bool bones) {
    NodeViewOptions view = session.View();
    view.showBones = bones;
    view.showHelpers = false;
    view.showAttachments = false;
    view.showLights = false;
    view.showCameras = false;
    view.showEmitters = false;
    view.showEvents = false;
    view.showCollision = false;
    view.solidBones = false;
    return view;
}

} // namespace

NodeViewOptions SkinRigView(const EditSession& session) {
    const SkinViewOptions& skin = session.SkinView();
    NodeViewOptions view = BonesAlone(session, skin.bones);
    view.depth = static_cast<SkeletonDepth>(skin.depth);
    return view;
}

NodeViewOptions WorkshopRigView(const EditSession& session) {
    return BonesAlone(session, session.View().workshopBones);
}

} // namespace whiteout::flakes::edit

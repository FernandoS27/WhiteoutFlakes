// The UV workspace's shot scenarios: a friend of its module.

#include "harness/shots/shot_host.h"
#include "harness/shots/shot_table.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/uv_edits.h"
#include "edit/viewport_profile.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "renderer/render_service.h"
#include "ui/workspace_layout.h"
#include "ui/workspaces/uv/uv_overlay.h"
#include "ui/workspaces/uv/uv_panel.h"
#include "ui/workspaces/uv/uv_window.h"
#include "ui/workspaces/uv/uv_workspace.h"

#include <algorithm>
#include <cstdio>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

namespace shots {

/// What UvWorkspace, its window and its panel name a friend.
struct UvShots {
    static bool Open(const ShotHost& host, std::string_view panel);
    static bool AfterSettle(const ShotHost& host, std::string_view panel);
};

} // namespace shots

// The UV workspace (EDIT_MODE_UV_PLAN.md U10). `edit-uv` is the window and
// the panel as the workspace opens; `-window` selects the biggest island,
// which the window frames on; `-layout` is that with the panel scrolled to
// every card unfolded; `-seams` holds the Cut brush, its hover wherever `--ui-shot-pointer`
// puts the pointer. `-pack`, `-occlusion` and `-redo` edit once the model is
// on the GPU (`AfterSettle`). `-backdrop` lays the texture after
// the material's under the layout, its list of images open.
bool shots::UvShots::Open(const ShotHost& host, std::string_view panel) {
    ViewerApp& app = host.app;
    UvWorkspace& uv = static_cast<UvWorkspace&>(host.Module(Workspace::Uv));
    if (!app.Edit().Enter())
        return false;
    app.Edit().SetWorkspace(Workspace::Uv);
    edit::EditSession* session = app.Edit().Session();
    if (!session)
        return false;
    // A saved setting, as the skin shots say.
    app.Views().Of(Workspace::Uv) = {};
    edit::UvViewOptions& options = session->UvView();
    if (panel == "edit-uv-seams") {
        options.tool = edit::UvTool::CutBrush;
        return true;
    }
    if (panel == "edit-uv-hover") {
        uv.window_.Frame();
        return true;
    }
    // The window in the tray, and the status line clear above it.
    if (panel == "edit-uv-window-minimized") {
        ui::ArrangeLeftPanelForShot(0.0f, false, true);
        return true;
    }
    if (panel == "edit-uv-mesh-pick") {
        // Every mesh in the window, at the Mesh level with nothing held open:
        // an open drop-down would take the click `--ui-shot-drag` with
        // `--ui-shot-drop` makes, and the list then names the mesh it hit.
        uv.overlay_.SetMeshLevel(true);
        session->MeshPicks().Clear();
        return true;
    }
    if (panel == "edit-uv-mesh" || panel == "edit-uv-mesh-level") {
        // The mesh with the most faces picked alone in the window's list; for
        // `-level`, at the Mesh level with its row, which 1280 pixels fold into
        // the drop-down, held open.
        if (panel == "edit-uv-mesh-level") {
            uv.overlay_.SetMeshLevel(true);
            ui::HoldGroupOpen(i18n::tr("ribbon.group.selection"));
        }
        const edit::ElementScope scope = uv.overlay_.Scope(*session);
        u32 best = ~0u;
        usize most = 0;
        for (const u32 m : edit::UvMeshes(scope))
            if (const edit::UvPickTarget* target = edit::CachedUvTarget(scope, m);
                target && target->islands.islandOfFace.size() > most) {
                most = target->islands.islandOfFace.size();
                best = m;
            }
        if (best == ~0u)
            return false;
        session->MeshPicks().Set(best);
        std::fprintf(stderr, "[uishot] edit-uv-mesh: mesh %u alone, %zu faces\n", best, most);
        uv.window_.Frame();
        return true;
    }
    if (panel == "edit-uv-backdrop") {
        const wem::Document& document = session->Document();
        const std::vector<u32> meshes = edit::UvMeshes(uv.overlay_.Scope(*session));
        const u32 own = meshes.empty() ? ~0u
                                       : edit::UvImageOf(document, session->ModelIndex(), session->Profile(),
                                                         meshes.front(), options.set);
        const u32 count = static_cast<u32>(document.textures.size());
        for (u32 i = 1; i < count; ++i)
            if (const u32 t = (own + i) % count;
                !document.textures[t].path.empty() && document.textures[t].replaceableId == 0) {
                options.backdropImage = document.textures[t].path;
                break;
            }
        std::fprintf(stderr, "[uishot] edit-uv-backdrop: material's %u, shown %s\n", own,
                     options.backdropImage.c_str());
        uv.window_.shotPicker_ = true; // its list of images open, as a click would
        uv.window_.Frame();
        return true;
    }
    options.level = edit::UvLevel::Island;
    options.autoLevel = false;
    if (panel == "edit-uv" || panel == "edit-uv-redo")
        return true;
    const edit::ElementScope scope = uv.overlay_.Scope(*session);
    u32 bestMesh = ~0u;
    u32 bestIsland = ~0u;
    usize most = 0;
    for (const u32 m : edit::UvMeshes(scope)) {
        const edit::UvPickTarget* target = edit::CachedUvTarget(scope, m);
        if (!target)
            continue;
        std::vector<usize> faces(target->islands.islandOfFace.size() + 1, 0);
        for (const u32 island : target->islands.islandOfFace)
            if (island < faces.size() && ++faces[island] > most) {
                most = faces[island];
                bestMesh = m;
                bestIsland = island;
            }
    }
    if (bestMesh == ~0u)
        return false;
    const edit::UvPickTarget* target = edit::CachedUvTarget(scope, bestMesh);
    std::vector<u32> island;
    for (u32 f = 0; f < target->islands.islandOfFace.size(); ++f)
        if (target->islands.islandOf(f) == bestIsland)
            island.push_back(f);
    session->UvPicksToChange().Of(bestMesh).faces.AddAll(island);
    const bool cursor = panel == "edit-uv-gizmo-cursor";
    const bool gizmo = panel == "edit-uv-gizmo-all" || panel == "edit-uv-gizmo-move" ||
                       panel == "edit-uv-gizmo-rotate" || panel == "edit-uv-gizmo-scale" || cursor;
    const bool adjust = panel == "edit-uv-adjust-project" || panel == "edit-uv-adjust-density";
    // `-left`: the window dragged over the view's left, a strip of the view
    // showing past it, where the 3D view's status line once wrapped a letter a
    // line; the projector's caddy has to stay clear of it and over it.
    const bool left = panel == "edit-uv-window-left" || panel == "edit-uv-projector-left";
    if (left)
        uv.window_.shotPlace_ = Vector2f{48.0f, 0.42f};
    if (panel == "edit-uv-window" || panel == "edit-uv-layout" || panel == "edit-uv-window-tools" || gizmo || adjust ||
        left)
        uv.window_.Frame();
    if (panel == "edit-uv-layout")
        uv.panel_.scrollEnd_ = true;
    if (panel == "edit-uv-window-tools" || panel == "edit-uv-window-left")
        options.tool = edit::UvTool::CutBrush;
    if (cursor) {
        // The 2D cursor as the pivot, at the island's lower left, off its box.
        Vector2f low{1e30f, 1e30f};
        for (const u32 f : island)
            if (f + 1 < target->faceOffsets.size())
                for (u32 i = target->faceOffsets[f]; i < target->faceOffsets[f + 1]; ++i)
                    low = {std::min(low.x, target->wedgeUv[target->faceWedges[i]].x),
                           std::min(low.y, target->wedgeUv[target->faceWedges[i]].y)};
        options.pivot = edit::UvPivot::Cursor;
        options.cursor = low;
    }
    if (gizmo)
        uv.window_.SetGizmo(panel == "edit-uv-gizmo-rotate" || cursor ? UvWindow::Gizmo::Rotate
                           : panel == "edit-uv-gizmo-scale"          ? UvWindow::Gizmo::Scale
                           : panel == "edit-uv-gizmo-move"           ? UvWindow::Gizmo::Move
                                                                     : UvWindow::Gizmo::All);
    return panel == "edit-uv" || panel == "edit-uv-window" || panel == "edit-uv-layout" || panel == "edit-uv-pack" ||
           panel == "edit-uv-occlusion" || panel == "edit-uv-window-tools" || panel == "edit-uv-overlaps" ||
           panel == "edit-uv-projector" || panel == "edit-uv-projector-cylinder" || gizmo || adjust || left;
}

// `-redo` is set 0 made again from nothing, as an artist would: Clear set,
// Seams from shape, Unwrap over them, Pack, the checker behind it; the log
// line counts its islands, the faces turned over and any left off the tile.
// `-pack` packs every island, so the strip under the tile is empty; `-occlusion`
// is set 1 after the Occlusion button, with the checker on.
bool shots::UvShots::AfterSettle(const ShotHost& host, std::string_view panel) {
    ViewerApp& app = host.app;
    UvWorkspace& uv = static_cast<UvWorkspace&>(host.Module(Workspace::Uv));
    edit::EditSession* session = app.Edit().Session();
    if (!session)
        return false;
    app.Service().SetActiveScene(app.Documents().ActiveScene());
    edit::UvViewOptions& options = session->UvView();
    // A refusal is said, or the shot is a picture of the model unedited.
    const auto refused = [&] {
        std::fprintf(stderr, "[uishot] %.*s: the edit was refused: %s\n", static_cast<int>(panel.size()),
                     panel.data(), uv.overlay_.Notice().c_str());
        return false;
    };
    if (panel == "edit-uv-pack") {
        if (!uv.overlay_.Run([](const edit::ElementScope& s) { return edit::UvSelect(s, edit::ElementCommand::All); }))
            return refused();
        wem::geom::uv::PackOptions pack = edit::PackOptionsOf(options);
        pack.resolution = 1024;
        if (!uv.overlay_.Run(
                [pack](const edit::ElementScope& s) { return edit::PackCmd(s, pack, edit::UvPackScope::Everything); }))
            return refused();
        return app.Edit().Apply();
    }
    if (panel == "edit-uv-redo") {
        const f32 detail = options.detail;
        if (!uv.overlay_.Run([](const edit::ElementScope& s) { return edit::ClearSetCmd(s); }) ||
            !uv.overlay_.Run([detail](const edit::ElementScope& s) { return edit::SeamsFromShapeCmd(s, detail); }))
            return refused();
        // Unwrap says how many islands a mark left closed, and still did the rest.
        uv.overlay_.Run([](const edit::ElementScope& s) { return edit::Unwrap(s); });
        const std::string unwrapNotice = uv.overlay_.Notice();
        wem::geom::uv::PackOptions pack = edit::PackOptionsOf(options);
        pack.resolution = 1024;
        if (!uv.overlay_.Run([pack](const edit::ElementScope& s) { return edit::PackCmd(s, pack); }))
            return refused();
        const edit::ElementScope scope = uv.overlay_.Scope(*session);
        u32 islands = 0;
        u32 flipped = 0;
        u32 outside = 0;
        const u32 set = options.set;
        for (const u32 m : edit::UvMeshes(scope)) {
            const wem::Mesh& mesh = session->Document().models[session->ModelIndex()].meshes[m];
            if (!mesh.hasConnectivity())
                continue;
            const wem::geom::uv::UvIslands found = wem::geom::uv::BuildUvIslands(mesh, set);
            const std::span<const Vector2f> uvs =
                mesh.attributes.get<const Vector2f>(wem::geom::names::uv(set), wem::geom::Domain::Halfedge);
            islands += found.count;
            for (u32 island = 0; island < found.count; ++island) {
                u32 positive = 0;
                u32 negative = 0;
                for (const u32 f : found.facesOf(island)) {
                    f32 area = 0.0f;
                    std::vector<Vector2f> ring;
                    for (const wem::geom::HalfedgeId h : mesh.topology().fh(wem::geom::FaceId(f))) {
                        const Vector2f p = h.index() < uvs.size() ? uvs[h.index()] : Vector2f{0, 0};
                        outside += (p.x < -1e-3f || p.y < -1e-3f || p.x > 1.001f || p.y > 1.001f) ? 1 : 0;
                        ring.push_back(p);
                    }
                    for (usize i = 0; i < ring.size(); ++i)
                        area += ring[i].x * ring[(i + 1) % ring.size()].y - ring[(i + 1) % ring.size()].x * ring[i].y;
                    (area >= 0.0f ? positive : negative) += 1;
                }
                flipped += std::min(positive, negative);
            }
        }
        std::fprintf(stderr, "[uishot] edit-uv-redo: %u islands, %u faces turned over, %u corners off the tile%s%s\n",
                     islands, flipped, outside, unwrapNotice.empty() ? "" : "; unwrap: ", unwrapNotice.c_str());
        uv.overlay_.Run([](const edit::ElementScope& s) { return edit::UvSelect(s, edit::ElementCommand::None); });
        options.backdrop = edit::UvBackdrop::Checker;
        uv.window_.Frame();
        return app.Edit().Apply();
    }
    if (panel == "edit-uv-hover") {
        // What the window repaints: nothing here is the pointer off the model.
        const UvOverlay::SharedHover hover = uv.overlay_.ViewHover(*session);
        std::fprintf(stderr, "[uishot] edit-uv-hover: mesh %u face %u under the pointer\n", hover.mesh, hover.face);
        return false;
    }
    if (panel == "edit-uv-overlaps") {
        // The biggest island slid a quarter of the tile, over its neighbours.
        const edit::ElementScope scope = uv.overlay_.Scope(*session);
        edit::UvTransformGesture gesture;
        if (edit::BeginTransform(scope, gesture).Refused())
            return refused();
        edit::TrackTransform(scope, gesture, Vector2f{0.25f, 0.25f}, 0.0f, Vector2f{1.0f, 1.0f});
        edit::EndTransform(scope, gesture);
        options.overlaps = true;
        options.level = edit::UvLevel::Face;
        session->UvPicksToChange().ClearAt(edit::UvLevel::Face);
        uv.window_.Frame();
        usize texels = 0;
        for (const edit::UvProblems::OverlapMap& map : edit::CachedProblems(uv.overlay_.Scope(*session)).overlapMaps)
            texels += map.texels.size();
        std::fprintf(stderr, "[uishot] edit-uv-overlaps: %zu texels covered twice\n", texels);
        return app.Edit().Apply();
    }
    if (panel == "edit-uv-projector" || panel == "edit-uv-projector-cylinder" || panel == "edit-uv-projector-left") {
        // The biggest island under the projector (EDIT_MODE_UV_AUDIT.md §4.1),
        // left open with its shape, gizmo and caddy up: a plane fitted to it,
        // or a cylinder round it.
        options.projectAxis = 0;
        const bool round = panel == "edit-uv-projector-cylinder";
        uv.overlay_.OpenProjector(round ? 1u : 0u);
        if (!uv.overlay_.ProjectorOpen())
            return refused();
        uv.window_.Frame();
        // Where it landed: the selection's UV bounds, a degenerate map's tell.
        Vector2f low{1e30f, 1e30f};
        Vector2f high{-1e30f, -1e30f};
        const wem::Model& model = session->Document().models[session->ModelIndex()];
        for (u32 m = 0; m < session->UvPicks().meshes.size() && m < model.meshes.size(); ++m) {
            const wem::Mesh& mesh = model.meshes[m];
            const std::span<const Vector2f> uvs =
                mesh.attributes.get<const Vector2f>(wem::geom::names::uv(options.set), wem::geom::Domain::Halfedge);
            if (!mesh.hasConnectivity())
                continue;
            for (const u32 f : session->UvPicks().meshes[m].faces.Items())
                for (const wem::geom::HalfedgeId h : mesh.topology().fh(wem::geom::FaceId(f)))
                    if (h.index() < uvs.size()) {
                        low = {std::min(low.x, uvs[h.index()].x), std::min(low.y, uvs[h.index()].y)};
                        high = {std::max(high.x, uvs[h.index()].x), std::max(high.y, uvs[h.index()].y)};
                    }
        }
        std::fprintf(stderr, "[uishot] %.*s: the projector is open, the faces over [%.4f, %.4f] - [%.4f, %.4f]\n",
                     static_cast<int>(panel.size()), panel.data(), low.x, low.y, high.x, high.y);
        return true;
    }
    if (panel == "edit-uv-occlusion") {
        uv.panel_.Occlusion();
        if (options.set != 1)
            return refused();
        options.backdrop = edit::UvBackdrop::Checker;
        return app.Edit().Apply();
    }
    if (panel == "edit-uv-adjust-project") {
        // A plane over the biggest island, applied: Adjust last's landing row.
        options.projectAxis = 0;
        uv.overlay_.OpenProjector(0u);
        if (!uv.overlay_.ProjectorOpen())
            return refused();
        uv.overlay_.ApplyProjector();
        return true;
    }
    if (panel == "edit-uv-adjust-density") {
        // The biggest island at twice its density: Adjust last's texels field.
        const u32 r = options.packResolution;
        uv.overlay_.RunSetDensity(2.0f * edit::SelectionDensity(uv.overlay_.Scope(*session), r), r);
        return true;
    }
    return false;
}

namespace shots {

namespace {

// The shots this file takes, as scripts/ui-shots.ps1 runs them (shot_table.h).
constexpr ShotInstance kRows[] = {
    {.name = "edit-uv"},
    {.name = "edit-uv-window"},
    {.name = "edit-uv-layout"},
    {.name = "edit-uv-seams", .args = "--ui-shot-pointer 400 450"},
    {.name = "edit-uv-pack"},
    {.name = "edit-uv-occlusion"},
    {.name = "edit-uv-redo"},

    // R5's window: the strip and status line, the 3D view's hover shown in the
    // window, and Show overlaps' tint.
    {.name = "edit-uv-window-tools"},
    {.name = "edit-uv-hover", .args = "--ui-shot-pointer 500 650"},
    {.name = "edit-uv-overlaps"},
    {.name = "edit-uv-projector"},
    {.name = "edit-uv-projector-cylinder"},
    {.name = "edit-uv-window-left"},
    {.name = "edit-uv-projector-left"},
    {.name = "edit-uv-gizmo-all"},
    {.name = "edit-uv-gizmo-move"},
    {.name = "edit-uv-gizmo-rotate"},
    {.name = "edit-uv-gizmo-scale"},
    {.name = "edit-uv-gizmo-cursor"},
    {.name = "edit-uv-adjust-project"},
    {.name = "edit-uv-adjust-density"},
    {.name = "edit-uv-mesh"},
    {.name = "edit-uv-window-minimized"},

    // The UV workspace: another image laid under the layout, its list open;
    // the UV Mesh level with its row held open; and at that level a click on
    // the skirt's island, measured on edit-uv-mesh-pick at 1280, which the
    // window's list then names.
    {.name = "edit-uv-backdrop"},
    {.name = "edit-uv-mesh-level"},
    {.name = "edit-uv-mesh-pick", .args = "--ui-shot-drag 362 570 362 570 --ui-shot-drop"},
};

} // namespace

const ShotScenario kUvShots{"uv", kRows, &UvShots::Open, &UvShots::AfterSettle};

} // namespace shots

} // namespace whiteout::flakes

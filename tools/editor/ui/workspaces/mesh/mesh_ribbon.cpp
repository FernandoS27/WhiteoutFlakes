// The Mesh workspace's ribbon (EDIT_MODE_MESH_DESIGN.md §2.3,
// EDIT_MODE_MODELLING_DESIGN.md §5.1): the Level group, then the Mesh level's
// Selection, Transform, Mesh, Create, Boolean, Topology and LODs, or an element
// level's groups (mesh_level_ribbon.cpp).

#include "ui/workspaces/mesh/mesh_workspace.h"

#include "app/viewer_app.h"
#include "edit/drawn_file.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/element_selection.h"
#include "edit/mesh_edits.h"
#include "edit/transform_options.h"
#include "export/lod_simplify.h"
#include "imgui_ribbon.h"
#include "io/wem/wem_profiles.h"
#include "localization.h"
#include "ui/ribbon_kit.h"
#include "ui/select_glyphs.h"
#include "ui/services/element_overlay.h"
#include "ui/services/mesh_overlay.h"
#include "ui/services/transform_rows.h"
#include "ui/ui_context.h"
#include "ui/ui_frame.h"

#include <imgui.h>

#include <array>
#include <cstdio>
#include <initializer_list>
#include <span>
#include <string>
#include <vector>
#include "ui/workspaces/mesh/mesh_panel.h"
#include "ui/workspaces/mesh/mesh_ribbon_shared.h"

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

using hotkeys::Hotkey;
using mesh_ribbon::BuildPrimitiveMenu;
using mesh_ribbon::LevelGroup;
using mesh_ribbon::LevelNext;
using mesh_ribbon::LevelRow;
using mesh_ribbon::Previewing;
using ribbon_kit::LevelCommand;
using ribbon_kit::Live;
using ribbon_kit::Pressed;
using ribbon_kit::Tip;
using ribbon_kit::TipText;
using transform_rows::BuildMeshSpaceRows;

} // namespace

void MeshWorkspace::Ribbon(UiFrame&) {
    // The Level group follows Edit, and then the level's own groups
    // (EDIT_MODE_MODELLING_DESIGN.md §5.1).
    BuildMeshLevelGroup();
    const edit::EditSession* levelSession = ctx_.app.Edit().Session();
    const edit::MeshLevel level = levelSession ? levelSession->Level() : edit::MeshLevel::Mesh;
    if (level == edit::MeshLevel::Mesh) {
        BuildMeshSelectionGroup();
        // Between Selection and Mesh, where the element levels put it:
        // the gizmo moves whole meshes up here (UX §7.5).
        BuildMeshTransformGroup();
        BuildMeshGroup();
        BuildMeshLevelExtras();
    } else {
        BuildElementLevelGroups(level);
    }
}

// The Mesh workspace's selection (EDIT_MODE_MESH_DESIGN.md §2.3): the Nodes
// group's rows over meshes, with By Material in place of Subtree and no List —
// the list is the panel's — and no Delete, which was not asked for (§13).
void MeshWorkspace::BuildMeshSelectionGroup() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    ui::RibbonGroup(i18n::tr("ribbon.group.selection"), ui::Icon::Pointer, [&] {
        const wem::Model* model =
            session ? &session->Document().models[session->ModelIndex()] : nullptr;
        const u32 count = model ? static_cast<u32>(model->meshes.size()) : 0u;
        const bool live = model != nullptr;
        using Press = ui::RibbonPress;
        using V = ui::SelectVerb;
        ui::BeginRibbonRows(3, 0.0f);
        // Over what a click could pick, as the keys' are.
        if (ui::SelectGlyph(true, V::All, live) == Press::Main && live)
            meshOverlay_.SelectAll();
        if (ui::SelectGlyph(false, V::None, live) == Press::Main && live)
            meshOverlay_.SelectNone();
        if (ui::SelectGlyph(false, V::Invert, live) == Press::Main && live)
            meshOverlay_.SelectInvert();
        // 3ds Max's Select By Material: every mesh wearing the primary's.
        const u32 primary = session ? session->MeshPicks().Primary() : wem::kInvalidIndex;
        const bool byMaterial = model && primary < count && !model->meshes[primary].sections.empty();
        if (ui::SelectGlyph(true, V::ByMaterial, byMaterial) == Press::Main && byMaterial) {
            const u32 slot = model->meshes[primary].sections.front().materialSlot;
            std::vector<u32> wearing;
            for (u32 i = 0; i < count; ++i)
                if (!model->meshes[i].sections.empty() &&
                    model->meshes[i].sections.front().materialSlot == slot)
                    wearing.push_back(i);
            session->MeshPicks().SetAll(wearing);
            session->MeshPicks().Add(primary);
        }
        edit::ElementTools fallback;
        ui::DragGlyphs(true, session ? session->ElementToolState().lasso : fallback.lasso, nullptr, live);
        ui::EndRibbonRows();
    });
}

// Merge takes no key: it can open a question, and a key that opens a question
// is one pressed by accident (§2.4). Refused, it says why as its tooltip; the
// check runs once per selection change or commit, not per frame.
void MeshWorkspace::BuildMeshGroup() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    ui::RibbonGroup(i18n::tr("ribbon.group.mesh"), ui::Icon::Merge, [&] {
        const edit::MergeCheck& check = panel_.CheckMerge();
        const bool can = session && check.refusal == edit::MergeRefusal::None;
        if (ui::RibbonButton("##merge", ui::Icon::Merge, i18n::tr("edit.mesh.merge"), can, false))
            panel_.RequestMerge();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            if (can) {
                ImGui::SetTooltip("%s", i18n::tr("edit.mesh.merge.tip"));
            } else {
                char why[256];
                std::snprintf(why, sizeof(why), i18n::tr(edit::MergeRefusalKey(check.refusal)),
                              check.count);
                ImGui::SetTooltip("%s", why);
            }
        }
        // Duplicate and Delete, on the selection (§7.5). Delete asks first,
        // which is why it takes Del and Duplicate takes no key: a question
        // opened by accident is worse than a button nobody found.
        const bool picked = session != nullptr && !session->MeshPicks().Empty();
        if (ui::RibbonButton("##meshduplicate", ui::Icon::Duplicate, i18n::tr("edit.mesh.duplicate"),
                             picked, false))
            elementOverlay_.Duplicate();
        Tip("edit.mesh.duplicate.tip", Hotkey::Duplicate);
        if (ui::RibbonButton("##meshdelete", ui::Icon::Delete, i18n::tr("edit.mesh.delete"), picked,
                             false))
            panel_.RequestDelete();
        Tip("edit.mesh.delete.tip", Hotkey::Delete);
    });
}

// ---------------------------------------------------------------------------
// The Mesh workspace's levels (EDIT_MODE_MODELLING_DESIGN.md §4.1, §5.1)
//
// Every group of every level is built from the start and each command is
// disabled until the phase that builds it, Skin's rule: the tooltip names the
// command, says what it will do, and that it is not here yet.
// ---------------------------------------------------------------------------

namespace mesh_ribbon {

/// A row of @p commands, each disabled until its phase, the first starting the
/// row.
void LevelRow(std::span<const LevelCommand> commands) {
    for (usize i = 0; i < commands.size(); ++i) {
        const LevelCommand& c = commands[i];
        if (i != 0)
            ImGui::SameLine(0.0f, ui::RibbonIconGap());
        ui::RibbonIconButton(c.id, c.icon, nullptr, false, false, c.menu);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            if (c.tipKey)
                ImGui::SetTooltip("%s\n%s\n%s", i18n::tr(c.nameKey), i18n::tr(c.tipKey),
                                  i18n::tr("edit.mesh.refused.not_built_yet"));
            else
                ImGui::SetTooltip("%s\n%s", i18n::tr(c.nameKey), i18n::tr("edit.mesh.refused.not_built_yet"));
        }
    }
}

/// Whether @p tool's preview is the one open, which lights its button.
bool Previewing(const edit::EditSession* session, edit::LiveTool tool) {
    const edit::LiveGesture* open = session ? session->Live() : nullptr;
    return open != nullptr && open->tool == tool;
}

/// One command not built yet, continuing the row it is in instead of starting one.
void LevelNext(const LevelCommand& command) {
    ImGui::SameLine(0.0f, ui::RibbonIconGap());
    LevelRow({&command, 1});
}

/// Create's menu, which both the Mesh level's group and the Polygon level's
/// Parts group open (§3.16). @p first starts its row, as everything else in a
/// row does: asking for a `SameLine` first put the Create group's glyphs on the
/// row above, out of line with every other group.
void BuildPrimitiveMenu(bool first, const LevelCommand& command, bool live, ElementOverlay* overlay,
                        const char* id) {
    const ui::RibbonPress press = Live(first, command, live);
    const ui::PopupAnchor anchor = ui::RibbonIconAnchor();
    // The glyph makes a box, the first of its shapes, as Detach's glyph takes
    // the first of its ways; the caret opens the rest.
    if (press == ui::RibbonPress::Main && overlay)
        overlay->Primitive(edit::PrimitiveKind::Box);
    if (press == ui::RibbonPress::Menu)
        ImGui::OpenPopup(id);
    ui::SetNextPopupUnder(anchor);
    if (!ImGui::BeginPopup(id))
        return;
    struct Shape {
        const char* key;
        edit::PrimitiveKind kind;
    };
    static constexpr std::array<Shape, 5> kShapes = {{
        {"edit.mesh.tool.primitive.box", edit::PrimitiveKind::Box},
        {"edit.mesh.tool.primitive.plane", edit::PrimitiveKind::Plane},
        {"edit.mesh.tool.primitive.cylinder", edit::PrimitiveKind::Cylinder},
        {"edit.mesh.tool.primitive.cone", edit::PrimitiveKind::Cone},
        {"edit.mesh.tool.primitive.sphere", edit::PrimitiveKind::Sphere},
    }};
    for (const Shape& shape : kShapes)
        if (ImGui::MenuItem(i18n::tr(shape.key)) && overlay)
            overlay->Primitive(shape.kind);
    ImGui::EndPopup();
}

/// A group of rows.
void LevelGroup(const char* titleKey, ui::Icon icon,
                std::initializer_list<std::span<const LevelCommand>> rows) {
    ui::RibbonGroup(i18n::tr(titleKey), icon, [&] {
        ui::BeginRibbonRows(static_cast<i32>(rows.size()), 0.0f);
        for (const std::span<const LevelCommand> row : rows)
            LevelRow(row);
        ui::EndRibbonRows();
    });
}

} // namespace mesh_ribbon

void MeshWorkspace::BuildMeshLevelGroup() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    ui::RibbonGroup(i18n::tr("ribbon.group.level"), ui::Icon::MeshLevel, [&] {
        struct Level {
            edit::MeshLevel level;
            const char* id;
            ui::Icon icon;
            const char* nameKey;
            const char* tipKey;
            Hotkey hotkey;
        };
        static constexpr std::array<Level, 5> kLevels = {{
            {edit::MeshLevel::Mesh, "##level.mesh", ui::Icon::MeshLevel, "edit.mesh.level.mesh", "edit.mesh.level.mesh.tip",
             Hotkey::LevelNone},
            {edit::MeshLevel::Vertex, "##level.vertex", ui::Icon::Vertex, "edit.mesh.level.vertex",
             "edit.mesh.level.vertex.tip", Hotkey::Level1},
            {edit::MeshLevel::Edge, "##level.edge", ui::Icon::Edge, "edit.mesh.level.edge", "edit.mesh.level.edge.tip",
             Hotkey::Level2},
            {edit::MeshLevel::Border, "##level.border", ui::Icon::Border, "edit.mesh.level.border",
             "edit.mesh.level.border.tip", Hotkey::Level3},
            {edit::MeshLevel::Polygon, "##level.polygon", ui::Icon::Polygon, "edit.mesh.level.polygon",
             "edit.mesh.level.polygon.tip", Hotkey::Level4},
        }};
        ui::BeginRibbonRows(1, 0.0f);
        for (usize i = 0; i < kLevels.size(); ++i) {
            const Level& l = kLevels[i];
            if (i != 0)
                ImGui::SameLine(0.0f, ui::RibbonIconGap());
            const bool active = session && session->Level() == l.level;
            // Preview level draws meshes that are not the document's (§8.3).
            const bool enabled =
                session != nullptr && (l.level == edit::MeshLevel::Mesh || !ctx_.app.Edit().LodPreviewing());
            if (ui::RibbonIconButton(l.id, l.icon, nullptr, enabled, active) == ui::RibbonPress::Main && enabled)
                session->SetLevel(session->Level() == l.level && l.level != edit::MeshLevel::Mesh
                                      ? edit::MeshLevel::Mesh
                                      : l.level);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ui::Tooltip(TipText((std::string(i18n::tr(l.nameKey)) + "\n" + i18n::tr(l.tipKey)).c_str(),
                                                l.hotkey).c_str());
        }
        ui::EndRibbonRows();
    });
}

void MeshWorkspace::BuildMeshLevelExtras() {
    static constexpr LevelCommand kCreate[] = {
        {"##mesh.primitive", ui::Icon::Primitive, "edit.mesh.tool.primitive", nullptr, true, Hotkey::Primitive},
        {"##mesh.symmetrize", ui::Icon::Symmetrize, "edit.mesh.tool.symmetrize", "edit.mesh.tool.symmetrize.tip", false,
         Hotkey::Symmetrize},
    };
    ui::RibbonGroup(i18n::tr("ribbon.group.create"), ui::Icon::Primitive, [&] {
        ui::BeginRibbonRows(1, 0.0f);
        const bool live = ctx_.app.Edit().Session() != nullptr;
        BuildPrimitiveMenu(true, kCreate[0], live, &elementOverlay_, "##mesh.primitivemenu");
        // Over every offered mesh, as the panel's Mesh level offers it.
        if (Live(false, kCreate[1], live) == ui::RibbonPress::Main)
            elementOverlay_.Symmetrize();
        ui::EndRibbonRows();
    });
    // Boolean (EDIT_MODE_BOOLEAN_DESIGN.md §5.1): one tool, its operation set
    // by the button; the lit one is up, and pressing it again applies.
    static constexpr LevelCommand kBoolean[] = {
        {"##mesh.boolean.union", ui::Icon::BooleanUnion, "edit.mesh.tool.boolean.union",
         "edit.mesh.tool.boolean.union.tip"},
        {"##mesh.boolean.intersect", ui::Icon::BooleanIntersect, "edit.mesh.tool.boolean.intersect",
         "edit.mesh.tool.boolean.intersect.tip"},
        {"##mesh.boolean.subtract", ui::Icon::BooleanSubtract, "edit.mesh.tool.boolean.subtract",
         "edit.mesh.tool.boolean.subtract.tip"},
    };
    ui::RibbonGroup(i18n::tr("ribbon.group.boolean"), ui::Icon::BooleanSubtract, [&] {
        const edit::EditSession* current = ctx_.app.Edit().Session();
        const bool live = current != nullptr && !ctx_.app.Edit().LodPreviewing();
        const bool open = elementOverlay_.BooleanOpen();
        const u32 op = current ? current->ElementToolState().booleanOp : 2;
        ui::BeginRibbonRows(1, 0.0f);
        for (u32 i = 0; i < 3; ++i)
            if (Live(i == 0, kBoolean[i], live, open && op == i) == ui::RibbonPress::Main)
                elementOverlay_.Boolean(i);
        ui::EndRibbonRows();
    });
    // The Topology group (§5.5, MV3): over the selected meshes, or every
    // offered one when none is; its parameters are the panel's Topology
    // section.
    edit::EditSession* session = ctx_.app.Edit().Session();
    static constexpr LevelCommand kTopology[] = {
        {"##mesh.to_quads", ui::Icon::ToQuads, "edit.mesh.tool.to_quads", "edit.mesh.tool.to_quads.tip", false,
         Hotkey::ToQuads},
        {"##mesh.to_polygons", ui::Icon::ToPolygons, "edit.mesh.tool.to_polygons", "edit.mesh.tool.to_polygons.tip",
         false, Hotkey::ToPolygons},
        {"##mesh.retriangulate", ui::Icon::Retriangulate, "edit.mesh.tool.retriangulate",
         "edit.mesh.tool.retriangulate.tip", false, Hotkey::Retriangulate},
        {"##mesh.retopologize", ui::Icon::Retopology, "edit.mesh.tool.retopologize",
         "edit.mesh.tool.retopologize.tip", false, Hotkey::Retopologize},
    };
    ui::RibbonGroup(i18n::tr("ribbon.group.topology"), ui::Icon::ToQuads, [&] {
        const bool live = session != nullptr && !ctx_.app.Edit().LodPreviewing();
        const edit::LiveGesture* open = session ? session->Live() : nullptr;
        ui::BeginRibbonRows(1, 0.0f);
        if (Live(true, kTopology[0], live, open && open->tool == edit::LiveTool::ToQuads) == ui::RibbonPress::Main)
            elementOverlay_.ToQuads();
        if (Live(false, kTopology[1], live) == ui::RibbonPress::Main)
            elementOverlay_.ToPolygons();
        if (Live(false, kTopology[2], live) == ui::RibbonPress::Main)
            elementOverlay_.Retriangulate();
        // A run on a task: its target and toggles are the panel's.
        if (Live(false, kTopology[3], live && !elementOverlay_.Retopologizing(),
                 elementOverlay_.Retopologizing()) == ui::RibbonPress::Main)
            elementOverlay_.Retopologize();
        ui::EndRibbonRows();
    });

    // The export setting (§8.2): built in MX2, so it is live. An `.m3` export
    // writes no ladder, so the group is not there (EDIT_MODE_SC2_PROFILE_PLAN.md
    // S3.5).
    if (session && !edit::WritesLevelLadder(session->DrawnProfile()))
        return;
    ui::RibbonGroup(i18n::tr("ribbon.group.lods"), ui::Icon::Lods, [&] {
        const wem::Model* model = session ? &session->Document().models[session->ModelIndex()] : nullptr;
        const bool classic =
            !session || io::MdxVersionForWemProfile(session->DrawnProfile()) <= 800;
        const bool live = model && !classic && LodSimplifierAvailable();
        const bool on = model && model->lodExport.generate;
        ui::BeginRibbonRows(1, 0.0f);
        if (ui::RibbonIconButton("##mesh.lods", ui::Icon::Lods, nullptr, live, on) == ui::RibbonPress::Main && live) {
            wem::LodExport next = model->lodExport;
            next.generate = !next.generate;
            session->Commit(edit::SetLodExport(session->Document(), session->ModelIndex(), next));
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s\n%s", i18n::tr("edit.mesh.lods.generate"),
                              i18n::tr(!LodSimplifierAvailable() ? "edit.mesh.lods.nomeshopt"
                                       : classic                  ? "edit.mesh.lods.classic"
                                                                  : "edit.mesh.lods.generate.tip"));
        ui::EndRibbonRows();
    });
}

// The gizmo at the Mesh level (UX §7.5): the same three tools, the same Space
// and the same grid snap as a level's, over whole meshes. What a level's group
// has and this one does not is everything that names an ELEMENT -- Snap to
// vertex, Weld on snap, Edge slide, Make Planar -- because there is no element
// here to snap to or slide along. The Control Gizmo and Mirror sit here: both
// move whole meshes, as the gizmo does.
void MeshWorkspace::BuildMeshTransformGroup() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    static constexpr LevelCommand kMove[] = {
        {"##mxf.move", ui::Icon::Move, "edit.move", nullptr, false, Hotkey::Move},
        {"##mxf.rotate", ui::Icon::Rotate, "edit.rotate", nullptr, false, Hotkey::Rotate},
        {"##mxf.scale", ui::Icon::Scale, "edit.scale", nullptr, false, Hotkey::Scale},
    };
    static constexpr LevelCommand kNormals = {"##mxf.normals", ui::Icon::RecomputeNormals,
                                              "edit.mesh.transform.recompute_normals",
                                              "edit.mesh.transform.recompute_normals.tip"};
    static constexpr LevelCommand kShape[] = {
        {"##mxf.lattice", ui::Icon::Lattice, "edit.mesh.tool.lattice", "edit.mesh.tool.lattice.tip", false,
         Hotkey::ControlGizmo},
        {"##mxf.mirror", ui::Icon::Mirror, "edit.mesh.tool.mirror", "edit.mesh.tool.mirror.tip", false,
         Hotkey::Mirror},
        {"##mxf.symmetry", ui::Icon::Symmetry, "edit.mesh.tool.symmetry", "edit.mesh.tool.symmetry.tip", false,
         Hotkey::Symmetry},
    };
    ui::RibbonGroup(i18n::tr("ribbon.group.transform"), ui::Icon::Move, [&] {
        const bool live = session != nullptr;
        edit::TransformOptions fallbackGizmo;
        edit::TransformOptions& gizmo = session ? session->Gizmo() : fallbackGizmo;
        edit::ElementTools fallbackTools;
        edit::ElementTools& tools = session ? session->ElementToolState() : fallbackTools;
        using Press = ui::RibbonPress;
        ui::BeginRibbonRows(2, 0.0f);
        constexpr edit::TransformTool kTools[] = {edit::TransformTool::Move, edit::TransformTool::Rotate,
                                                  edit::TransformTool::Scale};
        for (usize i = 0; i < 3; ++i)
            if (Live(i == 0, kMove[i], live, gizmo.tool == kTools[i]) == Press::Main)
                gizmo.tool = kTools[i];
        if (Live(true, kNormals, live, tools.recomputeNormals) == Press::Main)
            tools.recomputeNormals = !tools.recomputeNormals;
        if (Live(false, kShape[0], live, Previewing(session, edit::LiveTool::Lattice)) == Press::Main)
            elementOverlay_.ControlGizmo();
        if (Live(false, kShape[1], live, elementOverlay_.MirrorArmed()) == Press::Main)
            elementOverlay_.Mirror();
        if (Live(false, kShape[2], live, elementOverlay_.SymmetryArmed() || elementOverlay_.SymmetryOn()) ==
            Press::Main)
            elementOverlay_.Symmetry();
        ui::EndRibbonRows();
        BuildMeshSpaceRows(gizmo, live);
    });
}

} // namespace whiteout::flakes

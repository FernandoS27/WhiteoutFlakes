// The Mesh panel's tools while none is running (EDIT_MODE_MODELLING_DESIGN.md
// §5.5): the level's, in sections by what they are for, each with its glyph
// beside its name; then the shape tools, whose settings stand with them, and
// the inspector.

#include "ui/workspaces/mesh/mesh_panel.h"

#include "edit/edit_session.h"
#include "edit/element_edits.h"
#include "edit/element_selection.h"
#include "edit/mesh_steps.h"
#include "icon.h"
#include "localization.h"
#include "ui/form_kit.h"
#include "ui/hotkeys.h"
#include "ui/services/element_overlay.h"
#include "ui/text_layout.h"
#include "ui/widgets.h"

#include <imgui.h>

#include <algorithm>
#include <string>

namespace whiteout::flakes {

namespace {

using edit::MeshLevel;
using form_kit::T;

/// Two buttons to a row, the panel's width between them.
class ButtonGrid {
public:
    ButtonGrid() : width_((ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f) {}

    /// @p nameKey's button, its tooltip @p tipKey's sentence and @p hotkey's keys.
    bool Button(ui::Icon icon, const char* nameKey, const char* tipKey = nullptr,
                hotkeys::Hotkey hotkey = hotkeys::Hotkey::Count) {
        if (second_)
            ImGui::SameLine();
        second_ = !second_;
        bool cut = false;
        const bool pressed = ui::IconButton(nameKey, icon, T(nameKey), width_, false, &cut);
        if (!ImGui::IsItemHovered())
            return pressed;
        std::string text = cut ? T(nameKey) : "";
        if (tipKey)
            text += (text.empty() ? "" : "\n") + hotkeys::Expand(T(tipKey));
        if (hotkey != hotkeys::Hotkey::Count)
            text = text.empty() ? hotkeys::KeysLine(hotkey) : hotkeys::WithKeys(text.c_str(), hotkey);
        if (!text.empty())
            ui::Tooltip(text.c_str());
        return pressed;
    }

private:
    f32 width_ = 0.0f;
    bool second_ = false;
};

/// A subsection of the Tool section; its rows stand at the header's own edge.
bool Subsection(const char* titleKey, bool open) {
    return ImGui::TreeNodeEx(titleKey,
                             ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_SpanAvailWidth |
                                 (open ? ImGuiTreeNodeFlags_DefaultOpen : ImGuiTreeNodeFlags_None),
                             "%s", T(titleKey));
}

/// The buttons that are no `ToolId`, a variant of a tool or a press of its own:
/// each stands after the tool it is kin to.
struct ExtraTool {
    edit::ToolId after;
    MeshLevel level;
    ui::Icon icon;
    const char* nameKey;
    const char* tipKey;
    void (*run)(ElementOverlay& elements);
};
constexpr ExtraTool kExtras[] = {
    {edit::ToolId::LoopCut, MeshLevel::Edge, ui::Icon::SwiftLoop, "edit.mesh.swift", "edit.mesh.swift.tip",
     [](ElementOverlay& elements) { elements.ArmSwiftLoop(); }},
    {edit::ToolId::Remove, MeshLevel::Edge, ui::Icon::DissolveLoop, "edit.mesh.dissolve_loop", nullptr,
     [](ElementOverlay& elements) { elements.ShapeChain(edit::ChainTool::Dissolve); }},
    {edit::ToolId::Collapse, MeshLevel::Vertex, ui::Icon::CollapseFirst, "edit.mesh.first", "edit.mesh.pair.invalid",
     [](ElementOverlay& elements) { elements.CollapsePair(false); }},
    {edit::ToolId::Collapse, MeshLevel::Vertex, ui::Icon::CollapseLast, "edit.mesh.last", "edit.mesh.pair.invalid",
     [](ElementOverlay& elements) { elements.CollapsePair(true); }},
};

} // namespace

void MeshPanel::BuildToolSections(edit::EditSession& session) {
    const MeshLevel level = session.Level();
    for (const edit::ToolSection& section : edit::ToolSections(level)) {
        if (!Subsection(edit::ToolGroupKey(section.group), true))
            continue;
        ButtonGrid grid;
        for (const edit::ToolId tool : section.tools) {
            if (grid.Button(edit::ToolIcon(tool), edit::ToolNameKey(tool), edit::ToolTipKey(tool, level),
                            MeshToolHotkey(tool, level)))
                elements_.StartToolById(tool);
            for (const ExtraTool& extra : kExtras)
                if (extra.after == tool && extra.level == level &&
                    grid.Button(extra.icon, extra.nameKey, extra.tipKey))
                    extra.run(elements_);
        }
    }
    BuildShapeTools(session);
    BuildShapeChain(session);
    BuildInspector(session);
}

void MeshPanel::BuildShapeTools(edit::EditSession& session) {
    if (!Subsection("edit.mesh.shape.title", false))
        return;
    const MeshLevel level = session.Level();
    edit::ElementTools& tools = session.ElementToolState();
    auto& shape = session.State<edit::ShapeSettings>();
    ImGui::PushID("Shape");
    ImGui::Checkbox(T("edit.mesh.shape.soft"), &shape.soft);
    if (shape.soft) {
        ImGui::DragFloat(T("edit.panel.radius"), &shape.radius, 0.1f, 0.001f, 100000.f, "%.3f",
                         ImGuiSliderFlags_AlwaysClamp);
        const char* curves[] = {T("skin.brush.falloff.smooth"), T("skin.brush.falloff.linear"),
                                T("edit.mesh.shape.sharp")};
        ImGui::Combo(T("edit.panel.falloff"), &shape.falloff, curves, 3);
    }
    if (ImGui::Checkbox(T("edit.mesh.shape.individual"), &shape.individual) && shape.individual)
        shape.customPivot = false;
    if (ImGui::Checkbox(T("edit.mesh.shape.pivot"), &shape.customPivot) && shape.customPivot)
        shape.individual = false;
    if (shape.customPivot)
        ImGui::DragFloat3("##Pivot", &shape.pivot.x, 0.1f);
    if (ui::IconButton("pick", ui::Icon::Pointer, T("edit.mesh.shape.pick"), 0.0f, shape.pickPivot))
        elements_.PickPivot();
    if (shape.pickPivot)
        ui::WrappedText(T("edit.mesh.shape.pick_tip"));
    const char* modes[] = {T("edit.mesh.level.vertex"), T("edit.mesh.level.edge"), T("edit.mesh.shape.midpoint"),
                           T("edit.mesh.shape.center"), T("edit.mesh.shape.surface")};
    ImGui::Checkbox(T("edit.snap"), &tools.snapVertex);
    if (ImGui::Combo(T("edit.mesh.shape.feature"), &shape.snap, modes, 5))
        tools.snapVertex = true;
    ImGui::Separator();
    ImGui::SliderFloat(T("edit.mesh.tool.planar.strength"), &shape.strength, 0.01f, 1.f);
    ImGui::SliderInt(T("edit.mesh.shape.iterations"), &shape.iterations, 1, 50);
    ImGui::Checkbox(T("edit.mesh.shape.pin"), &shape.pinBorders);
    ButtonGrid smoothing;
    if (smoothing.Button(ui::Icon::Smooth, "uv.tool.relax"))
        elements_.ApplyShape(edit::ShapeAction::Relax);
    if ((level == MeshLevel::Vertex || level == MeshLevel::Edge) &&
        smoothing.Button(ui::Icon::Flow, "edit.mesh.shape.flow"))
        elements_.ApplyShape(edit::ShapeAction::Flow);
    const auto& meshes = session.Document().models[session.ModelIndex()].meshes;
    if (!meshes.empty()) {
        ImGui::InputInt(T("edit.mesh.shape.target"), &shape.target);
        shape.target = std::clamp(shape.target, 0, static_cast<i32>(meshes.size()) - 1);
        if (ui::IconButton("pick_target", ui::Icon::Pointer, T("edit.mesh.shape.pick_target"), 0.0f,
                           shape.pickSurface)) {
            shape.pickPivot = false;
            shape.pickSurface = !shape.pickSurface;
        }
        if (shape.pickSurface)
            ui::WrappedText(T("edit.mesh.shape.pick_tip"));
        else
            ui::WrappedText(meshes[shape.target].name.c_str());
        ImGui::DragFloat(T("edit.panel.offset"), &shape.offset, 0.01f);
        if (ButtonGrid().Button(ui::Icon::Conform, "edit.mesh.shape.conform"))
            elements_.ApplyShape(edit::ShapeAction::Conform);
    }
    if (level == MeshLevel::Polygon) {
        ImGui::DragFloat(T("fracture.thickness"), &shape.thickness, 0.01f, 0.001f, 100000.f, "%.3f",
                         ImGuiSliderFlags_AlwaysClamp);
        if (ButtonGrid().Button(ui::Icon::Solidify, "edit.mesh.shape.solidify"))
            elements_.ApplyShape(edit::ShapeAction::Solidify);
        ui::WrappedText(T("edit.mesh.shape.sheet_error"));
    }
    ImGui::PopID();
}

void MeshPanel::BuildShapeChain(edit::EditSession& session) {
    if (!Subsection("edit.mesh.chain", false))
        return;
    const MeshLevel level = session.Level();
    edit::ElementTools& tools = session.ElementToolState();
    ImGui::PushID("Chain");
    ImGui::SliderFloat(T("edit.mesh.tool.planar.strength"), &tools.shapeStrength, 0.01f, 1.f);
    ButtonGrid along;
    if ((level == MeshLevel::Edge || level == MeshLevel::Vertex) &&
        along.Button(ui::Icon::Straighten, "edit.mesh.straighten"))
        elements_.ShapeChain(edit::ChainTool::Straighten);
    if (along.Button(ui::Icon::SpaceEvenly, "edit.mesh.space_evenly"))
        elements_.ShapeChain(edit::ChainTool::Space);
    ImGui::DragFloat(T("edit.panel.radius"), &tools.circleRadius, 0.05f, 0.f, 100000.f, "%.3f",
                     ImGuiSliderFlags_AlwaysClamp);
    ImGui::SliderFloat(T("edit.panel.rotation"), &tools.circleRotation, -180.f, 180.f);
    ImGui::Checkbox(T("edit.mesh.flatten"), &tools.circleFlatten);
    if (ButtonGrid().Button(ui::Icon::Circularize, "edit.mesh.circularize"))
        elements_.ShapeChain(edit::ChainTool::Circle);
    ui::WrappedText(T("edit.mesh.closed_chain"));
    ImGui::PopID();
}

// What is wrong with the mesh, selected at the level it is wrong at.
void MeshPanel::BuildInspector(edit::EditSession& session) {
    if (!Subsection("edit.mesh.build.inspect", false))
        return;
    struct Result {
        i32 count = -1;
    };
    struct Issue {
        const char* key;
        ui::Icon icon;
        MeshLevel level;
        std::vector<u32> edit::MeshIssues::* found;
    };
    static constexpr Issue kIssues[] = {
        {"edit.mesh.level.border", ui::Icon::Border, MeshLevel::Edge, &edit::MeshIssues::borders},
        {"edit.mesh.build.loose", ui::Icon::Vertex, MeshLevel::Vertex, &edit::MeshIssues::loose},
        {"edit.mesh.build.flat", ui::Icon::Polygon, MeshLevel::Polygon, &edit::MeshIssues::degenerate},
        {"edit.mesh.build.duplicate", ui::Icon::Copy, MeshLevel::Polygon, &edit::MeshIssues::duplicates},
        {"edit.mesh.build.nonmanifold", ui::Icon::Edge, MeshLevel::Edge, &edit::MeshIssues::nonManifold},
    };
    auto& result = session.State<Result>();
    ImGui::PushID("Inspect");
    ImGui::TextUnformatted(T("edit.list.select"));
    for (const Issue& issue : kIssues)
        if (ui::IconButton(issue.key, issue.icon, T(issue.key), ImGui::GetContentRegionAvail().x))
            result.count = elements_.SelectIssues(issue.level, issue.found);
    if (result.count >= 0)
        ImGui::TextUnformatted(
            i18n::Formatted("app.label_value", T("viewport.weights.count"), std::to_string(result.count)).c_str());
    ImGui::PopID();
}

} // namespace whiteout::flakes

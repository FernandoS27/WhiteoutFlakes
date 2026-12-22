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
    {edit::ToolId::Remove, MeshLevel::Edge, ui::Icon::DissolveLoop, "edit.mesh.dissolve_loop",
     "edit.mesh.dissolve_loop.tip",
     [](ElementOverlay& elements) { elements.DissolveLoop(); }},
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
    BuildInspector(session);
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

// The Mesh panel's Tool section (EDIT_MODE_MODELLING_DESIGN.md §5.5): the tool
// that is running; with none running, the level's tools in sections by what they
// are for, each with its glyph beside its name, then the inspector.

#include "ui/workspaces/mesh/mesh_panel.h"

#include "edit/edit_session.h"
#include "edit/element_edits.h"
#include "edit/element_selection.h"
#include "edit/mesh_edits.h"
#include "edit/mesh_steps.h"
#include "icon.h"
#include "localization.h"
#include "number_fields.h"
#include "ui/form_kit.h"
#include "ui/hotkeys.h"
#include "ui/services/element_overlay.h"
#include "ui/text_layout.h"
#include "ui/tool_caddy.h"
#include "ui/widgets.h"
#include "ui/workspaces/mesh/mesh_panel_shared.h"

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

using edit::MeshLevel;
using form_kit::T;
using mesh_ui::Tip;

/// Two buttons to a row, the panel's width between them.
class ButtonGrid {
public:
    ButtonGrid() : width_((ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f) {}

    /// @p nameKey's button, its tooltip @p tipKey's sentence and @p hotkey's
    /// keys; greyed, @p refused is why, and what it says.
    bool Button(ui::Icon icon, const char* nameKey, const char* tipKey = nullptr,
                hotkeys::Hotkey hotkey = hotkeys::Hotkey::Count, const char* refused = nullptr) {
        if (second_)
            ImGui::SameLine();
        second_ = !second_;
        bool cut = false;
        ImGui::BeginDisabled(refused != nullptr);
        const bool pressed = ui::IconButton(nameKey, icon, T(nameKey), width_, false, &cut);
        ImGui::EndDisabled();
        if (!ImGui::IsItemHovered(refused ? ImGuiHoveredFlags_AllowWhenDisabled : ImGuiHoveredFlags_None))
            return pressed;
        std::string text = cut ? T(nameKey) : "";
        if (refused) {
            ui::Tooltip((text.empty() ? refused : text + "\n" + refused).c_str());
            return false;
        }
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
    hotkeys::Hotkey hotkey = hotkeys::Hotkey::Count;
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
    {edit::ToolId::Triangulate, MeshLevel::Mesh, ui::Icon::Retopology, "edit.mesh.tool.retopologize",
     "edit.mesh.tool.retopologize.tip",
     [](ElementOverlay& elements) { elements.Retopologize(); }, hotkeys::Hotkey::Retopologize},
};

} // namespace

// The Tool section (§5.5, UX §3), at every level: the tool that is running, its
// fields and its Apply and Cancel, and a refused command's sentence until the
// next one (§5.6); with none running, the level's tools. The rows themselves are
// `BuildToolFields`, which the caddy also calls: one description, two hosts, and
// a field cannot appear in one and not the other.
void MeshPanel::BuildToolSection(edit::EditSession& session) {
    if (!ui::Section("edit.mesh.section.tool", ui::Icon::Edit))
        return;
    const edit::LiveGesture* live = session.Live();
    const bool previewing = live && live->tool != edit::LiveTool::Move;
    // Preview level draws meshes that are not the document's (§8.3).
    ImGui::BeginDisabled(LodPreviewing());
    edit::ElementTools& tools = session.ElementToolState();
    if (const std::string refusal = elements_.Refusal(); !refusal.empty())
        ui::WrappedText(refusal.c_str());
    const edit::MeshLevel level = session.Level();
    const edit::ToolId running = live ? edit::ToolOf(live->tool, live->level) : edit::ToolId::None;
    // Which step the tool in hand is on, said here as well as at the
    // pointer: the hand is on the mouse, but the eye is often on the panel.
    const edit::MeshDraft& draft = elements_.Draft();
    const edit::ToolId armedTool = running == edit::ToolId::None ? draft.tool : edit::ToolId::None;
    if (elements_.SwiftArmed())
        ui::WrappedText(T("edit.mesh.swift.tip"));
    else if (const char* step = elements_.PathStepKey())
        ui::WrappedText(T(step));
    else if (draft.tool != edit::ToolId::None && !edit::Done(draft)) {
        char step[192];
        i18n::Format(step, sizeof(step), "edit.mesh.step.of",
                     static_cast<int>(edit::StepNumber(draft)),
                     static_cast<int>(edit::StepCount(draft)),
                     hotkeys::Expand(T(edit::StepKey(draft))).c_str());
        ui::WrappedText(step);
    }
    // Boolean's rows are its own window's.
    const bool boolean = elements_.BooleanOpen();
    if (boolean) {
        ImGui::TextUnformatted(T(edit::ToolNameKey(edit::ToolId::Boolean)));
    } else if (running != edit::ToolId::None) {
        // A gesture is open: its own fields, the amount among them, and
        // nothing else in the way. It is the one being adjusted.
        AmountRange amount;
        amount.value = elements_.Amount();
        const auto [low, high] = edit::LiveAmountRange(session);
        amount.low = low;
        amount.high = high;
        const ToolFieldEdit changed = BuildToolFields(edit::FieldsOf(running, level, tools), tools, amount);
        elements_.FieldEdited(changed);
        if (running == edit::ToolId::LoopSegment || running == edit::ToolId::LoopCut ||
            running == edit::ToolId::Connect) {
            bool adjust = false;
            if (tools.connectSegments > 1) {
                adjust |= ui::SliderFloat(T("edit.mesh.pinch"), &tools.loopPinch, -0.5f, 1.f);
                adjust |= ui::SliderFloat(T("edit.mesh.bias"), &tools.loopBias, -0.9f, 0.9f);
            }
            adjust |= ui::SliderFloat(T("edit.mesh.curve"), &tools.loopCurve, 0.f, 1.f);
            if (ImGui::Button(T("viewport.sensitivity.reset"))) {
                tools.loopPinch = tools.loopBias = tools.loopCurve = 0;
                elements_.SetAmount(0);
                adjust = true;
            }
            if (adjust)
                elements_.ReplanLive();
        }
        if (running == edit::ToolId::Chamfer && level == edit::MeshLevel::Edge) {
            bool adjust = ImGui::Checkbox(T("edit.mesh.strip_width"), &tools.chamferWidth);
            if (tools.chamferSegments > 1)
                adjust |= ui::SliderFloat(T("edit.mesh.bevel_profile"), &tools.chamferProfile, 0.25f, 0.95f);
            if (adjust)
                elements_.ReplanLive();
            ImGui::Checkbox(T("edit.mesh.tool.hard"), &tools.chamferHard);
            ui::WrappedText(T("edit.mesh.clamped"));
        }
        if (live && !live->plans.empty() && live->plans.front().fellBack)
            ui::WrappedText(T(live->tool == edit::LiveTool::ExtrudeBorder ? "edit.mesh.tool.extrude.strip_fell_back"
                                                                          : "edit.mesh.tool.extrude.fell_back"));
    } else if (armedTool != edit::ToolId::None) {
        // A tool in hand, waiting on a step of its own: its fields, so the
        // slice's mode or the primitive's size can be set before the click
        // that uses them. Not its amount -- that belongs to a gesture, and
        // there is none yet; a 0.000 Height beside "Click a face" reads
        // like a number you were meant to have set. Nor Conform's "Pick another
        // mesh", which the step before it is, or what works on an open circle.
        std::vector<edit::ToolField> fields = edit::FieldsOf(armedTool, level, tools);
        std::erase_if(fields, [](const edit::ToolField& f) {
            return f.kind == edit::FieldKind::Amount || f.param == edit::ToolParam::ConformPick ||
                   f.param == edit::ToolParam::CirclePick || f.param == edit::ToolParam::CircleReset;
        });
        elements_.FieldEdited(BuildToolFields(fields, tools, AmountRange{}));
    } else {
        // Nothing running: the level's tools as BUTTONS. This section used
        // to be a wall of parameters for tools you could not start from it
        // -- a Type combo for an Extrude with no way to extrude, an axis
        // for a Slice with nothing to slice. A tool's parameters belong to
        // the tool while it runs (UX §3); what belongs here is the way in.
        BuildToolSections(session);
    }
    // A tool waiting on a pick has nothing to apply yet, and Esc is what puts it
    // down; the button says so rather than leaving the only way out unmentioned.
    const bool waiting = armedTool != edit::ToolId::None;
    if (previewing || boolean || (waiting && elements_.ToolArmed() && edit::Done(draft))) {
        if (ImGui::Button(T("edit.mesh.tool.apply"))) {
            if (boolean)
                elements_.ApplyBoolean();
            else if (previewing)
                elements_.ApplyGesture();
            else
                elements_.ApplyArmedTool();
        }
        Tip(nullptr, hotkeys::Hotkey::Apply);
        ImGui::SameLine();
    }
    if (previewing || boolean || waiting) {
        if (ImGui::Button(T("edit.mesh.tool.cancel"))) {
            if (boolean)
                elements_.CancelBoolean();
            else if (previewing)
                elements_.CancelGesture();
            else
                elements_.Escape();
        }
        Tip(nullptr, hotkeys::Hotkey::Cancel);
    }
    ImGui::EndDisabled();
}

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
                    grid.Button(extra.icon, extra.nameKey, extra.tipKey, extra.hotkey))
                    extra.run(elements_);
        }
        if (level != MeshLevel::Mesh || section.group != edit::ToolGroup::Parts)
            continue;
        // What whole meshes have of their own, as the ribbon's Mesh group does.
        const char* none =
            session.MeshPicks().Empty() ? T(edit::RefusalKey(wem::geom::ModelRefusal::EmptySelection)) : nullptr;
        if (grid.Button(ui::Icon::Duplicate, "edit.mesh.duplicate", "edit.mesh.duplicate.tip",
                        hotkeys::Hotkey::Duplicate, none))
            elements_.Duplicate();
        const edit::MergeCheck& check = CheckMerge();
        char why[256];
        std::snprintf(why, sizeof(why), T(edit::MergeRefusalKey(check.refusal)), check.count);
        if (grid.Button(ui::Icon::Merge, "edit.mesh.merge", "edit.mesh.merge.tip", hotkeys::Hotkey::Count,
                        check.refusal == edit::MergeRefusal::None ? nullptr : why))
            RequestMerge();
        if (grid.Button(ui::Icon::Delete, "edit.mesh.delete", "edit.mesh.delete.tip", hotkeys::Hotkey::Delete, none))
            RequestDelete();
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

#include "ui/workspaces/normals/normals_ribbon.h"

#include "app/viewer_app.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/element_selection.h"
#include "edit/normal_edits.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "ui/form_kit.h"
#include "ui/hotkeys.h"
#include "ui/select_glyphs.h"
#include "ui/shown.h"
#include "ui/ui_context.h"
#include "ui/workspaces/normals/normals_overlay.h"

#include <imgui.h>

#include <array>
#include <functional>
#include <string>
#include <vector>

namespace whiteout::flakes {

namespace {

using edit::MeshLevel;
using edit::NormalsTool;
using hotkeys::Hotkey;

using form_kit::T;

/// @p tipKey's words with @p hotkey's keys under them.
std::string Tip(const char* tipKey, Hotkey hotkey = Hotkey::Count) {
    const std::string words = hotkeys::Expand(T(tipKey));
    return hotkey == Hotkey::Count ? words : hotkeys::WithKeys(words.c_str(), hotkey);
}

/// One small button: its word, its glyph, its tooltip, and what it runs.
struct Command {
    const char* id;
    ui::Icon icon;
    const char* key;
    const char* tip;
    std::function<void()> run;
    bool active = false; ///< Lit, for a toggle that is on.
    Hotkey hotkey = Hotkey::Count;
};

/// @p commands in columns of up to three, each column as wide as its widest.
void Columns(const std::vector<Command>& commands, bool enabled) {
    for (usize start = 0; start < commands.size(); start += 3) {
        const usize end = std::min(commands.size(), start + 3);
        std::vector<const char*> labels;
        for (usize i = start; i < end; ++i)
            labels.push_back(T(commands[i].key));
        const f32 width = ui::RibbonSmallButtonWidth(labels.data(), static_cast<i32>(labels.size()));
        ui::BeginRibbonRows(3, 0.0f);
        for (usize i = start; i < end; ++i) {
            if (ui::RibbonSmallButton(commands[i].id, commands[i].icon, labels[i - start], enabled, commands[i].active,
                                      width) &&
                enabled)
                commands[i].run();
            if (!ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                continue;
            if (commands[i].tip)
                ui::Tooltip(Tip(commands[i].tip, commands[i].hotkey).c_str());
            else if (commands[i].hotkey != Hotkey::Count)
                ui::Tooltip(hotkeys::KeysLine(commands[i].hotkey).c_str());
        }
        ui::EndRibbonRows();
        if (end < commands.size())
            ImGui::SameLine();
    }
}

} // namespace

NormalsRibbon::NormalsRibbon(UiContext& ctx, NormalsOverlay& overlay) : ctx_(ctx), overlay_(overlay) {}

void NormalsRibbon::Build() {
    BuildSelect();
    BuildSmooth();
    BuildNormals();
    BuildTangents();
    BuildCheck();
}

void NormalsRibbon::BuildSelect() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    ui::RibbonGroup(T("ribbon.group.selection"), ui::Icon::Pointer, [&] {
        // Mesh, Auto and the three levels; then the three tools.
        struct Level {
            const char* id;
            ui::Icon icon;
            const char* tip;
            i32 level; ///< A `MeshLevel`, or -1 for Auto.
            Hotkey hotkey;
        };
        static constexpr std::array<Level, 5> kLevels = {{
            {"##nlevel.mesh", ui::Icon::MeshLevel, "edit.mesh.level.mesh.tip", static_cast<i32>(MeshLevel::Mesh),
             Hotkey::LevelMesh},
            {"##nlevel.auto", ui::Icon::Auto, "edit.normals.level.auto.tip", -1, Hotkey::NormalsLevelAuto},
            {"##nlevel.vertex", ui::Icon::Vertex, "edit.mesh.level.vertex.tip", static_cast<i32>(MeshLevel::Vertex),
             Hotkey::Level1},
            {"##nlevel.edge", ui::Icon::Edge, "edit.mesh.level.edge.tip", static_cast<i32>(MeshLevel::Edge),
             Hotkey::Level2},
            {"##nlevel.polygon", ui::Icon::Polygon, "edit.mesh.level.polygon.tip",
             static_cast<i32>(MeshLevel::Polygon), Hotkey::Level3},
        }};
        const bool automatic = session && overlay_.Options(*session).autoLevel &&
                               session->Level() != MeshLevel::Mesh && session->Level() != MeshLevel::Vertex;
        ui::BeginRibbonRows(3, 0.0f);
        for (usize i = 0; i < kLevels.size(); ++i) {
            if (i != 0)
                ImGui::SameLine(0.0f, ui::RibbonIconGap());
            const bool active = session && (kLevels[i].level == -1
                                                ? automatic
                                                : !automatic && static_cast<i32>(session->Level()) == kLevels[i].level);
            if (ui::RibbonIconButton(kLevels[i].id, kLevels[i].icon, Tip(kLevels[i].tip, kLevels[i].hotkey).c_str(),
                                     session != nullptr, active) == ui::RibbonPress::Main &&
                session) {
                if (kLevels[i].level == -1)
                    overlay_.SetAuto();
                else
                    overlay_.SetLevel(static_cast<MeshLevel>(kLevels[i].level));
            }
        }
        struct Tool {
            const char* id;
            ui::Icon icon;
            const char* tip;
            NormalsTool tool;
            Hotkey hotkey;
        };
        static constexpr std::array<Tool, 3> kTools = {{
            {"##ntool.select", ui::Icon::Pointer, "edit.normals.tool.select", NormalsTool::Select,
             Hotkey::NormalsSelectTool},
            {"##ntool.aim", ui::Icon::Aim, "edit.normals.aim.tip", NormalsTool::Aim, Hotkey::NormalsAim},
            {"##ntool.rotate", ui::Icon::Rotate, "edit.normals.rotate.tip", NormalsTool::Rotate,
             Hotkey::NormalsRotate},
        }};
        for (usize i = 0; i < kTools.size(); ++i) {
            if (i != 0)
                ImGui::SameLine(0.0f, ui::RibbonIconGap());
            const bool active = session && overlay_.Options(*session).tool == kTools[i].tool;
            if (ui::RibbonIconButton(kTools[i].id, kTools[i].icon, Tip(kTools[i].tip, kTools[i].hotkey).c_str(),
                                     session != nullptr, active) == ui::RibbonPress::Main &&
                session)
                overlay_.SetTool(kTools[i].tool);
        }
        ui::EndRibbonRows();
        // Then the rows every Selection group has (select_glyphs.h), a column
        // apart: the set commands, what connects with the smooth groups' own
        // two, and how a drag picks.
        ImGui::SameLine(0.0f, ui::RibbonIconGap() * 4.0f);
        using V = ui::SelectVerb;
        using Press = ui::RibbonPress;
        const bool live = session != nullptr;
        ui::BeginRibbonRows(3, 0.0f);
        struct Verb {
            V verb;
            edit::ElementCommand command;
        };
        static constexpr Verb kSet[] = {
            {V::All, edit::ElementCommand::All},       {V::None, edit::ElementCommand::None},
            {V::Invert, edit::ElementCommand::Invert}, {V::Grow, edit::ElementCommand::Grow},
            {V::Shrink, edit::ElementCommand::Shrink},
        };
        for (usize i = 0; i < std::size(kSet); ++i)
            if (ui::SelectGlyph(i == 0, kSet[i].verb, live) == Press::Main && live)
                overlay_.Select(kSet[i].command);
        if (ui::SelectGlyph(true, V::Linked, live) == Press::Main && live)
            overlay_.Select(edit::ElementCommand::Linked);
        if (ui::SelectGlyph(false, V::Loop, live) == Press::Main && live)
            overlay_.Select(edit::ElementCommand::Loop);
        if (ui::SelectGlyph(false, V::Ring, live) == Press::Main && live)
            overlay_.Select(edit::ElementCommand::Ring);
        // A smooth group shades soft and a hard edge is where it breaks.
        ImGui::SameLine(0.0f, ui::RibbonIconGap());
        if (ui::RibbonIconButton("##nsel.group", ui::Icon::SelectSmooth,
                                 (std::string(T("edit.normals.select.group")) + "\n" + Tip("edit.normals.select.group.tip"))
                                     .c_str(),
                                 live) == Press::Main &&
            live)
            overlay_.SelectGroups();
        ImGui::SameLine(0.0f, ui::RibbonIconGap());
        if (ui::RibbonIconButton("##nsel.hard", ui::Icon::SelectSharp,
                                 (std::string(T("edit.normals.select.hard")) + "\n" + Tip("edit.normals.select.hard.tip"))
                                     .c_str(),
                                 live) == Press::Main &&
            live)
            overlay_.SelectHardEdges();
        edit::ElementTools fallback;
        edit::ElementTools& tools = session ? session->ElementToolState() : fallback;
        ui::DragGlyphs(true, tools.lasso, &tools.through, live);
        ui::EndRibbonRows();
    });
}

void NormalsRibbon::BuildSmooth() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    ui::RibbonGroup(T("ribbon.group.normals_smooth"), ui::Icon::Smooth, [&] {
        if (ui::RibbonButton("##nsmooth.auto", ui::Icon::Smooth, T("edit.normals.auto_smooth"), session != nullptr) &&
            session)
            overlay_.AutoSmooth();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ui::Tooltip(Tip("edit.normals.auto_smooth.tip", Hotkey::NormalsAutoSmooth).c_str());
        ImGui::SameLine();
        Columns(
            {
                {"##nsmooth.hard", ui::Icon::Hard, "edit.mesh.tool.hard", "edit.normals.hard.tip",
                 [this] { overlay_.Hard(true); }, false, Hotkey::Hard},
                {"##nsmooth.soft", ui::Icon::Soft, "edit.mesh.tool.soft", "edit.normals.soft.tip",
                 [this] { overlay_.Hard(false); }, false, Hotkey::Soft},
                {"##nsmooth.group", ui::Icon::Islands, "edit.normals.group", "edit.normals.group.tip",
                 [this] { overlay_.Group(); }, false, Hotkey::NormalsGroup},
            },
            session != nullptr);
    });
}

void NormalsRibbon::BuildNormals() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    ui::RibbonGroup(T("ribbon.group.normals_edit"), ui::Icon::Move, [&] {
        Columns(
            {
                {"##nedit.favor", ui::Icon::PickFace, "edit.normals.favor", "edit.normals.favor.tip",
                 [this] { overlay_.Favor(); }, false, Hotkey::NormalsFavor},
                {"##nedit.keep", ui::Icon::LockPoints, "edit.normals.keep", "edit.normals.keep.tip",
                 [this] { overlay_.Keep(); }},
                {"##nedit.reset", ui::Icon::Undo, "edit.normals.reset", "edit.normals.reset.tip",
                 [this] { overlay_.Reset(); }, false, Hotkey::NormalsReset},
                {"##nedit.copy", ui::Icon::Copy, "edit.normals.copy", "edit.normals.copy.tip",
                 [this] { overlay_.Copy(); }, false, Hotkey::NormalsCopy},
                {"##nedit.paste", ui::Icon::Paste, "edit.normals.paste", "edit.normals.paste.tip",
                 [this] { overlay_.Paste(); }, false, Hotkey::NormalsPaste},
                {"##nedit.flip", ui::Icon::Flip, "edit.mesh.tool.flip", "edit.mesh.tool.flip.tip",
                 [this] { overlay_.Flip(); }, false, Hotkey::Flip},
            },
            session != nullptr);
    });
}

void NormalsRibbon::BuildTangents() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    ui::RibbonGroup(T("ribbon.group.normals_tangents"), ui::Icon::Curve, [&] {
        // One button: Build while a mesh has none, Rebuild once every one has.
        const auto status = session && overlay_.Active() ? edit::LatestStatus(overlay_.Scope(*session))
                                                         : decltype(edit::LatestStatus(overlay_.Scope(*session))){};
        const bool build = status && status->tangentsUnbuilt != 0;
        if (ui::RibbonButton("##ntan.rebuild", ui::Icon::Restart,
                             T(build ? "edit.normals.tangents.build" : "edit.normals.tangents.rebuild"),
                             session != nullptr) &&
            session)
            overlay_.Tangents();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ui::Tooltip(Tip(build ? "edit.normals.tangents.build.tip" : "edit.normals.tangents.rebuild.tip").c_str());
        // Whether they are drawn is the viewport bar's (Show ▸ Tangents), as
        // every display option is.
    });
}

void NormalsRibbon::BuildCheck() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    ui::RibbonGroup(T("ribbon.group.normals_check"), ui::Icon::ViewProblems, [&] {
        // The count of what is wrong, notes aside, and the first of it: a mesh
        // with no tangents has nothing to select, and is named only.
        u32 problems = 0;
        edit::NormalsRow first = edit::NormalsRow::Count;
        bool selects = false;
        const bool active = session && overlay_.Active();
        edit::Shown<edit::NormalsProblemsKey, std::vector<edit::NormalsProblem>> shown;
        if (active)
            shown = edit::LatestNormalsProblems(overlay_.Scope(*session));
        if (shown)
            for (const edit::NormalsProblem& row : *shown.value) {
                if (row.note || row.count == 0)
                    continue;
                problems += row.count;
                const bool elements = row.level != MeshLevel::Mesh;
                if (first == edit::NormalsRow::Count || (elements && !selects))
                    first = row.row;
                selects = selects || elements;
            }
        const std::string label = active && !shown  ? std::string(ui::Awaited(shown.late))
                                  : problems == 0 ? std::string(T("edit.normals.check.none"))
                                                  : std::to_string(problems);
        // The count alone: Clay, Groups, Lines and Hard edges are the
        // viewport bar's rows (VIEWPORT_MENU_REDESIGN.md §9.2), and the
        // wheel's View ring repeats them at the pointer.
        bool pressed = false;
        {
            const ui::StaleDim dim(shown && shown.late);
            pressed = ui::RibbonButton("##ncheck.count", ui::Icon::ViewProblems, label.c_str(), session != nullptr,
                                       problems != 0);
        }
        if (pressed && selects)
            overlay_.SelectProblem(first);
        if (problems != 0 && ImGui::IsItemHovered())
            ui::Tooltip(T(selects ? "edit.normals.check.count.tip" : edit::NormalsRowKey(first)));
    });
}

} // namespace whiteout::flakes

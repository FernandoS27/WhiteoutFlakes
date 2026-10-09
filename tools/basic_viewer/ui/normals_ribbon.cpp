#include "ui/normals_ribbon.h"

#include "app/viewer_app.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/element_selection.h"
#include "edit/normal_edits.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "ui/hotkeys.h"
#include "ui/normals_overlay.h"
#include "ui/ui_context.h"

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

const char* T(const char* key) {
    return i18n::tr(key);
}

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
    ui::RibbonGroup(T("ribbon.group.normals_select"), ui::Icon::Pointer, [&] {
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
            {"##ntool.aim", ui::Icon::Move, "edit.normals.aim.tip", NormalsTool::Aim, Hotkey::NormalsAim},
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
        ImGui::SameLine();
        const auto select = [this](edit::ElementCommand command) { return [this, command] { overlay_.Select(command); }; };
        Columns(
            {
                {"##nsel.loop", ui::Icon::Curve, "edit.mesh.select.loop", nullptr, select(edit::ElementCommand::Loop),
                 false, Hotkey::SelectLoop},
                {"##nsel.group", ui::Icon::Islands, "edit.normals.select.group", "edit.normals.select.group.tip",
                 [this] { overlay_.SelectGroups(); }},
                {"##nsel.hard", ui::Icon::Hard, "edit.normals.select.hard", "edit.normals.select.hard.tip",
                 [this] { overlay_.SelectHardEdges(); }},
                {"##nsel.linked", ui::Icon::Link, "edit.mesh.select.linked", nullptr,
                 select(edit::ElementCommand::Linked), false, Hotkey::SelectLinked},
                {"##nsel.grow", ui::Icon::Grow, "edit.mesh.select.grow", nullptr, select(edit::ElementCommand::Grow),
                 false, Hotkey::SelectGrow},
                {"##nsel.shrink", ui::Icon::Shrink, "edit.mesh.select.shrink", nullptr,
                 select(edit::ElementCommand::Shrink), false, Hotkey::SelectShrink},
            },
            session != nullptr);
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
                 [this] { overlay_.Copy(); }},
                {"##nedit.paste", ui::Icon::Paste, "edit.normals.paste", "edit.normals.paste.tip",
                 [this] { overlay_.Paste(); }},
                {"##nedit.flip", ui::Icon::Flip, "edit.mesh.tool.flip", "edit.mesh.tool.flip.tip",
                 [this] { overlay_.Flip(); }, false, Hotkey::Flip},
            },
            session != nullptr);
    });
}

void NormalsRibbon::BuildTangents() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    ui::RibbonGroup(T("ribbon.group.normals_tangents"), ui::Icon::Curve, [&] {
        if (ui::RibbonButton("##ntan.rebuild", ui::Icon::Restart, T("edit.normals.tangents.rebuild"),
                             session != nullptr) &&
            session)
            overlay_.RebuildTangents();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ui::Tooltip(Tip("edit.normals.tangents.rebuild.tip").c_str());
        ImGui::SameLine();
        const edit::TangentShow shown = session ? overlay_.Options(*session).tangents : edit::TangentShow::Off;
        const auto show = [this, session](edit::TangentShow what) {
            return [this, session, what] {
                edit::NormalsViewOptions& options = overlay_.Options(*session);
                options.tangents = options.tangents == what ? edit::TangentShow::Off : what;
            };
        };
        Columns(
            {
                {"##ntan.lines", ui::Icon::Curve, "edit.normals.tangents.show.lines", nullptr,
                 show(edit::TangentShow::Lines), shown == edit::TangentShow::Lines},
                {"##ntan.mirrored", ui::Icon::Mirror, "edit.normals.tangents.show.mirrored", nullptr,
                 show(edit::TangentShow::Mirrored), shown == edit::TangentShow::Mirrored},
            },
            session != nullptr);
    });
}

void NormalsRibbon::BuildCheck() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    ui::RibbonGroup(T("ribbon.group.normals_check"), ui::Icon::ViewProblems, [&] {
        // The count of what is wrong, notes aside.
        u32 problems = 0;
        if (session && overlay_.Active())
            for (const edit::NormalsProblem& row : edit::NormalsProblems(overlay_.Scope(*session)))
                problems += row.note ? 0u : row.count;
        const std::string label = problems == 0 ? std::string(T("edit.normals.check.none"))
                                                : std::to_string(problems);
        ui::RibbonButton("##ncheck.count", ui::Icon::ViewProblems, label.c_str(), session != nullptr, problems != 0);
        ImGui::SameLine();
        if (!session)
            return;
        edit::NormalsViewOptions& options = overlay_.Options(*session);
        const auto toggle = [](bool& value) { return [&value] { value = !value; }; };
        Columns(
            {
                {"##nview.clay", ui::Icon::Material, "edit.normals.view.clay", "edit.normals.view.clay.tip",
                 toggle(options.clay), options.clay},
                {"##nview.groups", ui::Icon::Islands, "edit.normals.view.groups", "edit.normals.view.groups.tip",
                 toggle(options.groups), options.groups},
                {"##nview.lines", ui::Icon::Curve, "edit.normals.view.lines", "edit.normals.view.lines.tip",
                 toggle(options.lines), options.lines},
                {"##nview.hard", ui::Icon::Hard, "edit.normals.view.hard", "edit.normals.view.hard.tip",
                 toggle(options.hardEdges), options.hardEdges},
            },
            true);
    });
}

} // namespace whiteout::flakes

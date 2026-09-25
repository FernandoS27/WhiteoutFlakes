#include "ui/uv_ribbon.h"

#include "app/viewer_app.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/uv_edits.h"
#include "export/uv_charts.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "ui/ui_context.h"
#include "ui/uv_overlay.h"
#include "ui/uv_panel.h"
#include "ui/uv_window.h"

#include <imgui.h>

#include <array>
#include <functional>

namespace whiteout::flakes {

namespace {

namespace uv = ::whiteout::models::wem::geom::uv;

const char* T(const char* key) {
    return i18n::tr(key);
}

/// One small button: its word, its glyph, its tooltip (which names the key),
/// and what it runs.
struct Command {
    const char* id;
    ui::Icon icon;
    const char* key;
    const char* tip;
    std::function<void()> run;
    /// Lit, for a toggle that is on.
    bool active = false;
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
            if (commands[i].tip && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s", T(commands[i].tip));
        }
        ui::EndRibbonRows();
        if (end < commands.size())
            ImGui::SameLine();
    }
}

} // namespace

UvRibbon::UvRibbon(UiContext& ctx, UvOverlay& overlay, UvPanel& panel, UvWindow& window)
    : ctx_(ctx), overlay_(overlay), panel_(panel), window_(window) {}

void UvRibbon::Build() {
    // Most used first, so what a narrow window collapses is what is used least.
    BuildLevel();
    BuildTool();
    BuildSelection();
    BuildSeams();
    BuildUnwrap();
    BuildLayout();
    BuildSets();
}

void UvRibbon::BuildLevel() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    ui::RibbonGroup(T("ribbon.group.level"), ui::Icon::PickIsland, [&] {
        struct Level {
            edit::UvLevel level;
            const char* id;
            ui::Icon icon;
            const char* tip;
        };
        static constexpr std::array<Level, 4> kLevels = {{
            {edit::UvLevel::Vertex, "##uvlevel.vertex", ui::Icon::PickPoint, "uv.level.vertex.tip"},
            {edit::UvLevel::Edge, "##uvlevel.edge", ui::Icon::Curve, "uv.level.edge.tip"},
            {edit::UvLevel::Face, "##uvlevel.face", ui::Icon::PickFace, "uv.level.face.tip"},
            {edit::UvLevel::Island, "##uvlevel.island", ui::Icon::PickIsland, "uv.level.island.tip"},
        }};
        ui::BeginRibbonRows(1, 0.0f);
        for (usize i = 0; i < kLevels.size(); ++i) {
            if (i != 0)
                ImGui::SameLine(0.0f, ui::RibbonIconGap());
            const bool active = session && session->UvView().level == kLevels[i].level;
            if (ui::RibbonIconButton(kLevels[i].id, kLevels[i].icon, T(kLevels[i].tip), session != nullptr, active) ==
                    ui::RibbonPress::Main &&
                session)
                session->UvView().level = kLevels[i].level;
        }
        ui::EndRibbonRows();
    });
}

void UvRibbon::BuildTool() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    ui::RibbonGroup(T("ribbon.group.uv_tool"), ui::Icon::Pointer, [&] {
        const char* labels[] = {T("uv.tool.select"), T("uv.tool.seam")};
        const f32 width = ui::RibbonSmallButtonWidth(labels, 2);
        ui::BeginRibbonRows(2, 0.0f);
        const bool select = session && session->UvView().tool == edit::UvTool::Select;
        if (ui::RibbonSmallButton("##uvtool.select", ui::Icon::Pointer, labels[0], session != nullptr, select, width) &&
            session)
            session->UvView().tool = edit::UvTool::Select;
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", T("uv.tool.select.tip"));
        const bool seam = session && session->UvView().tool == edit::UvTool::Seam;
        if (ui::RibbonSmallButton("##uvtool.seam", ui::Icon::Unlink, labels[1], session != nullptr, seam, width) &&
            session)
            session->UvView().tool = edit::UvTool::Seam;
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", T("uv.tool.seam.tip"));
        ui::EndRibbonRows();
    });
}

void UvRibbon::BuildSelection() {
    ui::RibbonGroup(T("ribbon.group.selection"), ui::Icon::SelectAll, [&] {
        edit::EditSession* session = ctx_.app.Edit().Session();
        const auto select = [this](edit::ElementCommand command) {
            return [this, command] {
                overlay_.Run([command](const edit::ElementScope& s) { return edit::UvSelect(s, command); });
            };
        };
        const bool edges = session && session->UvView().level == edit::UvLevel::Edge;
        std::vector<Command> commands = {
            {"##uvsel.all", ui::Icon::SelectAll, "edit.select_all", "uv.select.all.tip", select(edit::ElementCommand::All)},
            {"##uvsel.none", ui::Icon::SelectNone, "edit.select_none", "uv.select.none.tip", select(edit::ElementCommand::None)},
            {"##uvsel.invert", ui::Icon::SelectInvert, "edit.select_invert", "uv.select.invert.tip",
             select(edit::ElementCommand::Invert)},
            {"##uvsel.grow", ui::Icon::Grow, "edit.mesh.select.grow", "uv.select.grow.tip", select(edit::ElementCommand::Grow)},
            {"##uvsel.shrink", ui::Icon::Shrink, "edit.mesh.select.shrink", "uv.select.shrink.tip",
             select(edit::ElementCommand::Shrink)},
            {"##uvsel.linked", ui::Icon::Islands, "edit.mesh.select.linked", "uv.select.linked.tip",
             select(edit::ElementCommand::Linked)},
        };
        // Loop and Ring are the Edge level's.
        if (edges) {
            commands.push_back({"##uvsel.loop", ui::Icon::Curve, "edit.mesh.select.loop", nullptr,
                                select(edit::ElementCommand::Loop)});
            commands.push_back({"##uvsel.ring", ui::Icon::Curve, "edit.mesh.select.ring", nullptr,
                                select(edit::ElementCommand::Ring)});
        }
        Columns(commands, session != nullptr);
    });
}

void UvRibbon::BuildSeams() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    ui::RibbonGroup(T("ribbon.group.uv_seams"), ui::Icon::Unlink, [&] {
        const std::vector<Command> commands = {
            {"##uv.cut", ui::Icon::Unlink, "uv.tool.cut", "uv.tool.cut.tip",
             [this] { overlay_.Run([](const edit::ElementScope& s) { return edit::MarkSelection(s, true); }); }},
            {"##uv.sew", ui::Icon::Link, "uv.tool.sew", "uv.tool.sew.tip",
             [this] { overlay_.Run([](const edit::ElementScope& s) { return edit::Sew(s); }); }},
            {"##uv.mirror", ui::Icon::Symmetry, "uv.panel.seams.mirror_marks", "uv.panel.seams.mirror_marks.tip",
             [this] { overlay_.Run([](const edit::ElementScope& s) { return edit::MirrorMarksCmd(s); }); }},
        };
        Columns(commands, session != nullptr);
    });
}

void UvRibbon::BuildUnwrap() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    ui::RibbonGroup(T("ribbon.group.uv_unwrap"), ui::Icon::Islands, [&] {
        if (ui::RibbonButton("##uv.unwrap", ui::Icon::Islands, T("uv.tool.unwrap"), session != nullptr) && session)
            overlay_.Run([](const edit::ElementScope& s) { return edit::Unwrap(s); });
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", T("uv.tool.unwrap.tip"));
        ImGui::SameLine();
        const u32 passes = session ? session->UvView().relaxPasses : 10;
        const std::vector<Command> commands = {
            {"##uv.live", ui::Icon::Auto, "uv.window.live", "uv.window.live.tip",
             [session] {
                 if (session)
                     session->UvView().live = !session->UvView().live;
             },
             session && session->UvView().live},
            {"##uv.relax", ui::Icon::Smooth, "uv.tool.relax", "uv.tool.relax.tip",
             [this, passes] {
                 overlay_.Run([passes](const edit::ElementScope& s) { return edit::RelaxCmd(s, passes); });
             }},
            {"##uv.project", ui::Icon::Cube, "uv.tool.project", "uv.tool.project.tip",
             [this] {
                 overlay_.Run([](const edit::ElementScope& s) {
                     return edit::ProjectCmd(s, uv::ProjectShape::Planar,
                                             edit::ProjectFrameOf(s, uv::ProjectShape::Planar, edit::UvProjectAxis::Fit));
                 });
             }},
            {"##uv.straighten", ui::Icon::Move, "uv.tool.straighten", "uv.tool.straighten.tip",
             [this] { overlay_.Run([](const edit::ElementScope& s) { return edit::StraightenCmd(s); }); }},
            {"##uv.rectangle", ui::Icon::Extents, "uv.tool.rectangle", "uv.tool.rectangle.tip",
             [this] { overlay_.Run([](const edit::ElementScope& s) { return edit::RectangleCmd(s); }); }},
            {"##uv.pin", ui::Icon::PickPoint, "uv.tool.pin", "uv.tool.pin.tip",
             [this] { overlay_.Run([](const edit::ElementScope& s) { return edit::Pin(s); }); }},
        };
        Columns(commands, session != nullptr);
    });
}

void UvRibbon::BuildLayout() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    ui::RibbonGroup(T("ribbon.group.uv_layout"), ui::Icon::Sets, [&] {
        const edit::UvViewOptions options = session ? session->UvView() : edit::UvViewOptions{};
        const std::vector<Command> commands = {
            {"##uv.free", ui::Icon::Frozen, "uv.tool.free", "uv.tool.free.tip",
             [this] { overlay_.Run([](const edit::ElementScope& s) { return edit::FreeLock(s); }); }},
            {"##uv.stack", ui::Icon::Copy, "uv.tool.stack", "uv.tool.stack.tip",
             [this] { overlay_.Run([](const edit::ElementScope& s) { return edit::StackCmd(s); }); }},
            {"##uv.density", ui::Icon::Scale, "uv.tool.density", "uv.tool.density.tip",
             [this, options] {
                 const u32 r = options.packResolution;
                 overlay_.Run([r](const edit::ElementScope& s) { return edit::MatchDensityCmd(s, r); });
             }},
            {"##uv.pack", ui::Icon::Sets, "uv.tool.pack", "uv.tool.pack.tip",
             [this, options] {
                 uv::PackOptions pack;
                 pack.resolution = options.packResolution != 0 ? options.packResolution : 1024;
                 pack.padding = options.padding;
                 pack.rotate = options.rotate;
                 overlay_.Run([pack](const edit::ElementScope& s) { return edit::PackCmd(s, pack); });
             }},
            {"##uv.flip_u", ui::Icon::Symmetry, "uv.tool.flip_u", "uv.tool.flip_u.tip",
             [this] { overlay_.Run([](const edit::ElementScope& s) { return edit::Flip(s, edit::UvAxis::U); }); }},
            {"##uv.flip_v", ui::Icon::Symmetry, "uv.tool.flip_v", "uv.tool.flip_v.tip",
             [this] { overlay_.Run([](const edit::ElementScope& s) { return edit::Flip(s, edit::UvAxis::V); }); }},
            {"##uv.rotate", ui::Icon::Rotate, "uv.tool.rotate.cw", "uv.tool.rotate.tip",
             [this] { overlay_.Run([](const edit::ElementScope& s) { return edit::Rotate90(s, true); }); }},
        };
        Columns(commands, session != nullptr);
    });
}

void UvRibbon::BuildSets() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    ui::RibbonGroup(T("ribbon.group.uv_sets"), ui::Icon::Texture, [&] {
        const std::vector<Command> commands = {
            {"##uv.set.add", ui::Icon::AddKey, "uv.panel.set.add", "uv.panel.set.add.tip", [this] { panel_.AddSet(); }},
            {"##uv.set.delete", ui::Icon::Delete, "uv.panel.set.delete", "uv.panel.set.delete.tip",
             [this] { panel_.DeleteSet(); }},
            {"##uv.transfer", ui::Icon::Transfer, "uv.panel.transfer.run", "uv.panel.transfer.tip",
             [this] { panel_.Transfer(); }},
            {"##uv.occlusion", ui::Icon::Heat, "uv.panel.occlusion.run", "uv.panel.occlusion.tip",
             [this] { panel_.Occlusion(); }},
        };
        Columns(commands, session != nullptr);
    });
}

} // namespace whiteout::flakes

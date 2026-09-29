#include "ui/uv_ribbon.h"

#include "app/viewer_app.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/uv_edits.h"
#include "edit/uv_sets.h"
#include "edit/uv_wheel_commands.h"
#include "export/uv_charts.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "ui/hotkeys.h"
#include "ui/ui_context.h"
#include "ui/uv_overlay.h"
#include "ui/uv_panel.h"
#include "ui/uv_window.h"

#include <imgui.h>

#include <array>
#include <cstdio>
#include <functional>
#include <string>

namespace whiteout::flakes {

namespace {

namespace uv = ::whiteout::models::wem::geom::uv;
using hotkeys::Hotkey;

const char* T(const char* key) {
    return i18n::tr(key);
}

/// One small button: its word, its glyph, its tooltip, and what it runs.
struct Command {
    const char* id;
    ui::Icon icon;
    const char* key;
    const char* tip;
    std::function<void()> run;
    /// Lit, for a toggle that is on.
    bool active = false;
    /// The command whose keys the tooltip names.
    Hotkey hotkey = Hotkey::Count;
};

/// @p tipKey's words with @p hotkey's keys under them.
std::string Tip(const char* tipKey, Hotkey hotkey) {
    return hotkeys::WithKeys(hotkeys::Expand(T(tipKey)).c_str(), hotkey);
}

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

/// A popup of @p items opened by the small button that ran @p open: the
/// ribbon's ▾ for a command with variants.
void Variants(const char* popup, bool open, const std::vector<std::pair<const char*, std::function<void()>>>& items) {
    if (open)
        ImGui::OpenPopup(popup);
    if (!ImGui::BeginPopup(popup))
        return;
    for (const auto& [key, run] : items)
        if (ImGui::MenuItem(T(key)))
            run();
    ImGui::EndPopup();
}

} // namespace

UvRibbon::UvRibbon(UiContext& ctx, UvOverlay& overlay, UvPanel& panel, UvWindow& window)
    : ctx_(ctx), overlay_(overlay), panel_(panel), window_(window) {}

void UvRibbon::Build() {
    // Ordered by use (EDIT_MODE_UV_REDESIGN.md §6.1, §14.1): the ribbon folds
    // from the right, so what a narrow window loses first is what is used least.
    BuildSelect();
    BuildCut();
    BuildUnwrap();
    BuildPack();
    BuildCheck();
    BuildStraighten();
    BuildArrange();
}

void UvRibbon::Run(const std::function<edit::UvRefusal(const edit::ElementScope&)>& command, const char* key,
                   bool needsSelection) {
    overlay_.Run(command, T(key), needsSelection);
}

void UvRibbon::BuildSelect() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    ui::RibbonGroup(T("ribbon.group.selection"), ui::Icon::Pointer, [&] {
        // Mesh, Auto and the four levels, Auto lit with the kind it has taken.
        struct Level {
            const char* id;
            ui::Icon icon;
            const char* tip;
            i32 level; ///< -1 is Auto, -2 Mesh.
            Hotkey hotkey;
        };
        static constexpr std::array<Level, 6> kLevels = {{
            {"##uvlevel.mesh", ui::Icon::MeshLevel, "uv.level.mesh.tip", -2, Hotkey::LevelMesh},
            {"##uvlevel.auto", ui::Icon::Auto, "uv.level.auto.tip", -1, Hotkey::LevelNone},
            {"##uvlevel.vertex", ui::Icon::PickPoint, "uv.level.vertex.tip", 0, Hotkey::Level1},
            {"##uvlevel.edge", ui::Icon::Curve, "uv.level.edge.tip", 1, Hotkey::Level2},
            {"##uvlevel.face", ui::Icon::PickFace, "uv.level.face.tip", 2, Hotkey::Level3},
            {"##uvlevel.island", ui::Icon::PickIsland, "uv.level.island.tip", 3, Hotkey::Level4},
        }};
        ui::BeginRibbonRows(3, 0.0f);
        for (usize i = 0; i < kLevels.size(); ++i) {
            if (i != 0)
                ImGui::SameLine(0.0f, ui::RibbonIconGap());
            const bool meshLevel = session && session->UvView().meshLevel;
            const bool automatic = session && !meshLevel && session->UvView().autoLevel;
            const bool active =
                session && (kLevels[i].level == -2   ? meshLevel
                            : kLevels[i].level == -1 ? automatic
                                                     : !meshLevel && !automatic &&
                                                           static_cast<i32>(session->UvView().level) == kLevels[i].level);
            std::string tip = Tip(kLevels[i].tip, kLevels[i].hotkey);
            if (kLevels[i].level == -1 && automatic)
                tip = std::string(T(session->UvView().level == edit::UvLevel::Edge ? "uv.status.auto.edges"
                                                                                   : "uv.status.auto.faces")) +
                      "\n" + tip;
            if (ui::RibbonIconButton(kLevels[i].id, kLevels[i].icon, tip.c_str(), session != nullptr, active) ==
                    ui::RibbonPress::Main &&
                session) {
                // Mesh again goes back to the UV level it was over.
                overlay_.SetMeshLevel(kLevels[i].level == -2 && !meshLevel);
                if (kLevels[i].level == -1) {
                    session->UvView().autoLevel = true;
                } else if (kLevels[i].level >= 0) {
                    session->UvView().autoLevel = false;
                    session->UvView().level = static_cast<edit::UvLevel>(kLevels[i].level);
                }
            }
        }
        // The tools on the second row: Select and the Cut brush.
        const bool select = session && session->UvView().tool == edit::UvTool::Select;
        if (ui::RibbonIconButton("##uvtool.select", ui::Icon::Pointer,
                                 Tip("uv.tool.select.tip", Hotkey::UvSelectTool).c_str(), session != nullptr,
                                 select) == ui::RibbonPress::Main &&
            session)
            session->UvView().tool = edit::UvTool::Select;
        ImGui::SameLine(0.0f, ui::RibbonIconGap());
        if (ui::RibbonIconButton("##uvtool.cut", ui::Icon::Unlink, Tip("uv.tool.cut_brush.tip", Hotkey::UvCutTool).c_str(),
                                 session != nullptr, !select && session) == ui::RibbonPress::Main &&
            session) {
            session->UvView().tool = edit::UvTool::CutBrush;
            session->UvView().meshLevel = false;
        }
        ui::EndRibbonRows();
        ImGui::SameLine();
        const auto select_ = [this](edit::ElementCommand command) { return [this, command] { overlay_.Select(command); }; };
        Columns(
            {
                {"##uvsel.linked", ui::Icon::Islands, "edit.mesh.select.linked", "uv.select.linked.tip",
                 select_(edit::ElementCommand::Linked), false, Hotkey::SelectLinked},
                {"##uvsel.loop", ui::Icon::Curve, "edit.mesh.select.loop", nullptr, select_(edit::ElementCommand::Loop),
                 false, Hotkey::SelectLoop},
                {"##uvsel.ring", ui::Icon::Curve, "edit.mesh.select.ring", nullptr, select_(edit::ElementCommand::Ring),
                 false, Hotkey::SelectRing},
                {"##uvsel.grow", ui::Icon::Grow, "edit.mesh.select.grow", "uv.select.grow.tip",
                 select_(edit::ElementCommand::Grow), false, Hotkey::SelectGrow},
                {"##uvsel.shrink", ui::Icon::Shrink, "edit.mesh.select.shrink", "uv.select.shrink.tip",
                 select_(edit::ElementCommand::Shrink), false, Hotkey::SelectShrink},
                {"##uvsel.all", ui::Icon::SelectAll, "edit.select_all", "uv.select.all.tip",
                 select_(edit::ElementCommand::All), false, Hotkey::SelectAll},
            },
            session != nullptr);
    });
}

void UvRibbon::BuildCut() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    ui::RibbonGroup(T("ribbon.group.uv_cut"), ui::Icon::Unlink, [&] {
        if (ui::RibbonButton("##uv.mark", ui::Icon::Unlink, T("uv.tool.mark_seam"), session != nullptr) && session)
            Run([](const edit::ElementScope& s) { return edit::MarkSelection(s, true); }, "uv.tool.mark_seam", true);
        if (ImGui::IsItemHovered())
            ui::Tooltip(Tip("uv.tool.mark_seam.tip", Hotkey::UvMarkSeam).c_str());
        ImGui::SameLine();
        const edit::UvViewOptions options = session ? session->UvView() : edit::UvViewOptions{};
        bool autoSeams = false;
        Columns(
            {
                {"##uv.clear", ui::Icon::Link, "uv.tool.clear_seam", "uv.tool.clear_seam.tip",
                 [this] {
                     Run([](const edit::ElementScope& s) { return edit::MarkSelection(s, false); }, "uv.tool.clear_seam",
                         true);
                 },
                 false, Hotkey::UvClearSeam},
                {"##uv.around", ui::Icon::PickFace, "uv.tool.around", "uv.tool.around.tip",
                 [this] { Run([](const edit::ElementScope& s) { return edit::MarkAroundCmd(s); }, "uv.tool.around", true); },
                 false, Hotkey::UvMarkAround},
                {"##uv.autoseams", ui::Icon::Symmetry, "uv.tool.auto_seams", "uv.tool.auto_seams.tip",
                 [&autoSeams] { autoSeams = true; }},
                {"##uv.mirror", ui::Icon::Symmetry, "uv.tool.mirror", "uv.tool.mirror.tip",
                 [session] {
                     if (session)
                         session->UvView().mirror = !session->UvView().mirror;
                 },
                 options.mirror},
                {"##uv.brush", ui::Icon::Unlink, "uv.tool.cut_brush", "uv.tool.cut_brush.tip",
                 [session] {
                     if (!session)
                         return;
                     session->UvView().tool = edit::UvTool::CutBrush;
                     session->UvView().meshLevel = false;
                 },
                 options.tool == edit::UvTool::CutBrush, Hotkey::UvCutTool},
            },
            session != nullptr);
        const f32 detail = options.detail;
        const f32 angle = options.seamAngle;
        Variants("##uv.autoseams.menu", autoSeams,
                 {
                     {"uv.panel.seams.skeleton",
                      [this] {
                          Run([](const edit::ElementScope& s) { return edit::SeamsFromSkeletonCmd(s); },
                              "uv.panel.seams.skeleton", false);
                      }},
                     {"uv.panel.seams.shape",
                      [this, detail] {
                          Run([detail](const edit::ElementScope& s) { return edit::SeamsFromShapeCmd(s, detail); },
                              "uv.panel.seams.shape", false);
                      }},
                     {"uv.tool.by_angle",
                      [this, angle] {
                          Run([angle](const edit::ElementScope& s) { return edit::SeamsByAngleCmd(s, angle); },
                              "uv.tool.by_angle", false);
                      }},
                 });
    });
}

void UvRibbon::BuildUnwrap() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    ui::RibbonGroup(T("ribbon.group.uv_unwrap"), ui::Icon::Islands, [&] {
        if (ui::RibbonButton("##uv.unwrap", ui::Icon::Islands, T("uv.tool.unwrap"), session != nullptr) && session)
            Run([](const edit::ElementScope& s) { return edit::Unwrap(s); }, "uv.tool.unwrap", false);
        if (ImGui::IsItemHovered())
            ui::Tooltip(Tip("uv.tool.unwrap.tip", Hotkey::UvUnwrap).c_str());
        ImGui::SameLine();
        bool project = false;
        bool quick = false;
        Columns(
            {
                {"##uv.project", ui::Icon::Cube, "uv.tool.project", "uv.tool.project.tip", [&project] { project = true; }},
                {"##uv.quick", ui::Icon::Auto, "uv.tool.quick_unwrap", "uv.tool.quick_unwrap.tip",
                 [&quick] { quick = true; }},
                {"##uv.live", ui::Icon::Auto, "uv.window.live", "uv.window.live.tip",
                 [session] {
                     if (session)
                         session->UvView().live = !session->UvView().live;
                 },
                 session && session->UvView().live},
            },
            session != nullptr);
        const auto projectOf = [this, session](u32 arg, const char* key) {
            return std::pair<const char*, std::function<void()>>{key, [this, session, arg, key] {
                                                                      if (!session)
                                                                          return;
                                                                      session->UvView().lastProject = arg;
                                                                      const bool fromView = arg == edit::kProjectView;
                                                                      const auto shape = fromView ? uv::ProjectShape::Planar
                                                                                                  : static_cast<uv::ProjectShape>(arg);
                                                                      const edit::UvProjectAxis axis =
                                                                          fromView ? edit::UvProjectAxis::View
                                                                                   : edit::UvProjectAxis::Fit;
                                                                      const edit::UvProjectView camera =
                                                                          overlay_.ProjectView(*session);
                                                                      Run(
                                                                          [shape, axis, camera](const edit::ElementScope& s) {
                                                                              return edit::ProjectCmd(
                                                                                  s, shape, edit::ProjectFrameOf(s, shape, axis, camera));
                                                                          },
                                                                          key, true);
                                                                  }};
        };
        Variants("##uv.project.menu", project,
                 {projectOf(3, "uv.panel.project.box"), projectOf(0, "uv.panel.project.planar"),
                  projectOf(1, "uv.panel.project.cylinder"), projectOf(2, "uv.panel.project.sphere"),
                  projectOf(edit::kProjectView, "uv.panel.project.view")});
        Variants("##uv.quick.menu", quick,
                 {{"uv.preset.character", [this] { panel_.AskPreset(edit::UvPreset::Character); }},
                  {"uv.preset.prop", [this] { panel_.AskPreset(edit::UvPreset::Prop); }},
                  {"uv.preset.hard_surface", [this] { panel_.AskPreset(edit::UvPreset::HardSurface); }},
                  {"uv.tool.start_over", [this] { panel_.AskStartOver(); }}});
    });
}

void UvRibbon::BuildPack() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    ui::RibbonGroup(T("ribbon.group.uv_pack"), ui::Icon::Sets, [&] {
        const edit::UvViewOptions options = session ? session->UvView() : edit::UvViewOptions{};
        if (ui::RibbonButton("##uv.pack", ui::Icon::Sets, T("uv.tool.pack"), session != nullptr) && session) {
            const uv::PackOptions pack = edit::PackOptionsOf(options);
            Run([pack](const edit::ElementScope& s) { return edit::PackCmd(s, pack); }, "uv.tool.pack", false);
        }
        if (ImGui::IsItemHovered())
            ui::Tooltip(Tip("uv.tool.pack.tip", Hotkey::UvPack).c_str());
        ImGui::SameLine();
        Columns(
            {
                {"##uv.density", ui::Icon::Scale, "uv.tool.density", "uv.tool.density.tip",
                 [this, options] {
                     const u32 r = options.packResolution;
                     Run([r](const edit::ElementScope& s) { return edit::MatchDensityCmd(s, r); }, "uv.tool.density",
                         true);
                 },
                 false, Hotkey::UvMatchDensity},
                {"##uv.setdensity", ui::Icon::Scale, "uv.tool.set_density", "uv.tool.set_density.tip",
                 [this, session, options] {
                     if (!session)
                         return;
                     // The selection's own density, which the panel's field
                     // then changes: Maya's Get.
                     const u32 r = options.packResolution;
                     const f32 texels = edit::SelectionDensity(overlay_.Scope(*session), r);
                     Run([texels, r](const edit::ElementScope& s) { return edit::SetDensityCmd(s, texels, r); },
                         "uv.tool.set_density", true);
                 },
                 false, Hotkey::UvSetDensity},
                {"##uv.lock", ui::Icon::Frozen, "uv.tool.lock", "uv.tool.lock.tip",
                 [this] { Run([](const edit::ElementScope& s) { return edit::LockCmd(s); }, "uv.tool.lock", true); },
                 false, Hotkey::UvLock},
            },
            session != nullptr);
    });
}

void UvRibbon::BuildCheck() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    ui::RibbonGroup(T("ribbon.group.uv_check"), ui::Icon::Heat, [&] {
        const u32 problems = session ? edit::CachedProblems(overlay_.Scope(*session)).Problems() : 0u;
        // The count is the large button: what to do next, at a glance.
        char label[64];
        if (problems == 0)
            std::snprintf(label, sizeof(label), "%s", T("uv.panel.no_problems"));
        else
            std::snprintf(label, sizeof(label), T("uv.ribbon.problems"), static_cast<int>(problems));
        if (ui::RibbonButton("##uv.check", ui::Icon::Heat, label, session != nullptr, problems != 0) && session &&
            problems != 0) {
            // The first row with a count, selected.
            const edit::UvProblems& rows = edit::CachedProblems(overlay_.Scope(*session));
            for (u32 row = 0; row < edit::kUvCheckRows; ++row)
                if (!rows.Row(static_cast<edit::UvCheckRow>(row)).empty()) {
                    panel_.SelectProblem(static_cast<edit::UvCheckRow>(row));
                    break;
                }
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", T("uv.ribbon.problems.tip"));
        ImGui::SameLine();
        const edit::UvViewOptions options = session ? session->UvView() : edit::UvViewOptions{};
        bool sets = false;
        Columns(
            {
                {"##uv.checker", ui::Icon::Frames, "uv.window.backdrop.checker", nullptr,
                 [session] {
                     if (!session)
                         return;
                     edit::UvBackdrop& backdrop = session->UvView().backdrop;
                     backdrop = backdrop == edit::UvBackdrop::Checker ? edit::UvBackdrop::Texture : edit::UvBackdrop::Checker;
                 },
                 options.backdrop == edit::UvBackdrop::Checker},
                {"##uv.stretch", ui::Icon::Heat, "uv.window.stretch", "uv.window.stretch.tip",
                 [session] {
                     if (session)
                         session->UvView().stretch = !session->UvView().stretch;
                 },
                 options.stretch},
                {"##uv.sets", ui::Icon::Texture, "ribbon.group.uv_sets", nullptr, [&sets] { sets = true; }},
            },
            session != nullptr);
        if (sets)
            ImGui::OpenPopup("##uv.sets.menu");
        if (session && ImGui::BeginPopup("##uv.sets.menu")) {
            const auto& model = session->Document().models[session->ModelIndex()];
            const u32 count = std::max(1u, edit::UvSetCount(model));
            for (u32 s = 0; s < count; ++s) {
                const std::string name = std::to_string(s);
                if (ImGui::MenuItem(name.c_str(), nullptr, session->UvView().set == s) && session->UvView().set != s) {
                    session->UvView().set = s;
                    session->UvPicksToChange().KeepFacesOnly();
                    session->RequestRebuild();
                }
            }
            ImGui::Separator();
            if (ImGui::MenuItem(T("uv.panel.set.add")))
                panel_.AddSet();
            if (ImGui::MenuItem(T("uv.panel.set.delete")))
                panel_.DeleteSet();
            if (ImGui::MenuItem(T("uv.panel.occlusion.run"), nullptr, false, ShapeChartsAvailable()))
                panel_.Occlusion();
            ImGui::EndPopup();
        }
    });
}

void UvRibbon::BuildStraighten() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    ui::RibbonGroup(T("ribbon.group.uv_straighten"), ui::Icon::Smooth, [&] {
        const u32 passes = session ? session->UvView().relaxPasses : 10;
        Columns(
            {
                {"##uv.relax", ui::Icon::Smooth, "uv.tool.relax", "uv.tool.relax.tip",
                 [this, passes] {
                     Run([passes](const edit::ElementScope& s) { return edit::RelaxCmd(s, passes); }, "uv.tool.relax",
                         true);
                 },
                 false, Hotkey::UvRelax},
                {"##uv.straighten", ui::Icon::Move, "uv.tool.straighten", "uv.tool.straighten.tip",
                 [this] {
                     Run([](const edit::ElementScope& s) { return edit::StraightenCmd(s); }, "uv.tool.straighten", true);
                 },
                 false, Hotkey::UvStraighten},
                {"##uv.rectangle", ui::Icon::Extents, "uv.tool.rectangle", "uv.tool.rectangle.tip",
                 [this] {
                     Run([](const edit::ElementScope& s) { return edit::RectangleCmd(s); }, "uv.tool.rectangle", true);
                 },
                 false, Hotkey::UvRectangle},
                {"##uv.pin", ui::Icon::PickPoint, "uv.tool.pin", "uv.tool.pin.tip",
                 [this] { Run([](const edit::ElementScope& s) { return edit::Pin(s); }, "uv.tool.pin", true); },
                 false, Hotkey::UvPin},
            },
            session != nullptr);
    });
}

void UvRibbon::BuildArrange() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    ui::RibbonGroup(T("ribbon.group.uv_arrange"), ui::Icon::Move, [&] {
        bool flip = false;
        bool turn = false;
        bool align = false;
        Columns(
            {
                {"##uv.orient", ui::Icon::Rotate, "uv.tool.orient", "uv.tool.orient.tip",
                 [this] { Run([](const edit::ElementScope& s) { return edit::OrientCmd(s); }, "uv.tool.orient", true); },
                 false, Hotkey::UvOrient},
                {"##uv.stackmirrored", ui::Icon::Copy, "uv.tool.stack_mirrored", "uv.tool.stack_mirrored.tip",
                 [this] {
                     Run([](const edit::ElementScope& s) { return edit::StackMirroredCmd(s); }, "uv.tool.stack_mirrored",
                         true);
                 },
                 false, Hotkey::UvStackMirrored},
                {"##uv.flip", ui::Icon::Symmetry, "uv.tool.flip", nullptr, [&flip] { flip = true; }},
                {"##uv.turn", ui::Icon::Rotate, "uv.tool.rotate", "uv.tool.rotate.tip", [&turn] { turn = true; }},
                {"##uv.align", ui::Icon::Extents, "uv.tool.align", nullptr, [&align] { align = true; }},
            },
            session != nullptr);
        const auto command = [this](const char* key, auto body) {
            return std::pair<const char*, std::function<void()>>{key, [this, key, body] { Run(body, key, true); }};
        };
        Variants("##uv.flip.menu", flip,
                 {command("uv.tool.flip_u", [](const edit::ElementScope& s) { return edit::Flip(s, edit::UvAxis::U); }),
                  command("uv.tool.flip_v", [](const edit::ElementScope& s) { return edit::Flip(s, edit::UvAxis::V); })});
        Variants("##uv.turn.menu", turn,
                 {command("uv.tool.rotate.cw", [](const edit::ElementScope& s) { return edit::Rotate90(s, true); }),
                  command("uv.tool.rotate.ccw", [](const edit::ElementScope& s) { return edit::Rotate90(s, false); })});
        static constexpr std::pair<const char*, edit::UvAlign> kAlign[] = {
            {"uv.tool.align.left", edit::UvAlign::Left},       {"uv.tool.align.right", edit::UvAlign::Right},
            {"uv.tool.align.top", edit::UvAlign::Top},         {"uv.tool.align.bottom", edit::UvAlign::Bottom},
            {"uv.tool.align.centre_u", edit::UvAlign::CentreU}, {"uv.tool.align.centre_v", edit::UvAlign::CentreV},
        };
        std::vector<std::pair<const char*, std::function<void()>>> aligns;
        for (const auto& [key, to] : kAlign) {
            const edit::UvAlign where = to;
            aligns.push_back(command(key, [where](const edit::ElementScope& s) { return edit::Align(s, where); }));
        }
        Variants("##uv.align.menu", align, aligns);
    });
}

} // namespace whiteout::flakes

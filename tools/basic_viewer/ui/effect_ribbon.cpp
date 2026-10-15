#include "ui/effect_ribbon.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/create_commit.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/effect_edits.h"
#include "edit/effect_view.h"
#include "localization.h"
#include "ui/effect_panel.h"
#include "ui/effect_stage.h"
#include "ui/hotkeys.h"
#include "ui/ui_context.h"
#include "ui/ui_metrics.h"
#include "ui/widgets.h"

#include "imgui_ribbon.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
using hotkeys::Hotkey;

const char* T(const char* key) {
    return i18n::tr(key);
}

void Tip(const char* key, Hotkey hotkey = Hotkey::Count) {
    if (!ImGui::IsItemHovered())
        return;
    const std::string text = hotkeys::Expand(T(key));
    ui::Tooltip(hotkey == Hotkey::Count ? text.c_str() : hotkeys::WithKeys(text.c_str(), hotkey).c_str());
}

constexpr edit::CreateTool kNewTools[] = {
    edit::CreateTool::Particle2,   edit::CreateTool::Ribbon,          edit::CreateTool::Corn,
    edit::CreateTool::Particle,    edit::CreateTool::Sc2Particle,     edit::CreateTool::Sc2Ribbon,
    edit::CreateTool::Sc2SplineRibbon, edit::CreateTool::ForceField, edit::CreateTool::VertexWarp};

} // namespace

EffectRibbon::EffectRibbon(UiContext& ctx, EffectStage& stage, EffectPanel& panel)
    : ctx_(ctx), stage_(stage), panel_(panel) {}

void EffectRibbon::Build() {
    BuildEffect();
    BuildGizmo();
    BuildStage();
    BuildPlayback();
}

void EffectRibbon::BuildGizmo() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    const u32 effect = stage_.Effect();
    const wem::NodeKind kind = session && session->Nodes() && effect < session->Nodes()->size()
                                   ? session->Nodes()->nodes[effect].kind
                                   : wem::NodeKind::Helper;
    // Each kind's tools in their slots, keys 1 to 3; Aim, slot 4, is every kind's.
    struct Tool {
        u32 slot;
        const char* id;
        ui::Icon icon;
        const char* label;
        const char* tip;
    };
    static constexpr Tool kPre2Tools[] = {
        {0, "##effects.tool.area", ui::Icon::Extents, "effects.tool.area", "effects.tool.area.tip"},
        {1, "##effects.tool.spread", ui::Icon::Cone, "effects.tool.spread", "effects.tool.spread.tip"},
        {2, "##effects.tool.flight", ui::Icon::Curve, "effects.tool.flight", "effects.tool.flight.tip"},
    };
    // A ribbon's three: its span, its trail's length, its fall (§5.4).
    static constexpr Tool kRibbonTools[] = {
        {0, "##effects.tool.span", ui::Icon::Extents, "effects.tool.span", "effects.tool.span.tip"},
        {1, "##effects.tool.length", ui::Icon::Curve, "effects.tool.length", "effects.tool.length.tip"},
        {2, "##effects.tool.fall", ui::Icon::Move, "effects.tool.fall", "effects.tool.fall.tip"},
    };
    // A PREM's spread and flight keep PRE2's keys (§5.6); a PopcornFX effect has its Scale.
    static constexpr Tool kPremTools[] = {
        {1, "##effects.tool.spread", ui::Icon::Cone, "effects.tool.spread", "effects.tool.spread.prem.tip"},
        {2, "##effects.tool.flight", ui::Icon::Curve, "effects.tool.flight", "effects.tool.flight.prem.tip"},
    };
    // StarCraft II's (EDIT_MODE_SC2_PROFILE_PLAN.md S5.4): a system's shape,
    // spread and flight, and a ribbon's span, which bends a spline's end too.
    static constexpr Tool kSc2ParticleTools[] = {
        {0, "##effects.tool.shape", ui::Icon::Extents, "effects.tool.shape", "effects.tool.shape.tip"},
        {1, "##effects.tool.spread", ui::Icon::Cone, "effects.tool.spread", "effects.tool.spread.sc2.tip"},
        {2, "##effects.tool.flight", ui::Icon::Curve, "effects.tool.flight", "effects.tool.flight.sc2.tip"},
    };
    static constexpr Tool kSc2RibbonTools[] = {
        {0, "##effects.tool.span", ui::Icon::Extents, "effects.tool.span", "effects.tool.span.sc2.tip"},
    };
    static constexpr Tool kCornTools[] = {
        {0, "##effects.tool.scale", ui::Icon::Scale, "effects.tool.scale", "effects.tool.scale.tip"},
    };
    static constexpr Tool kAim = {3, "##effects.tool.aim", ui::Icon::Rotate, "effects.tool.aim", "effects.tool.aim.tip"};
    static constexpr Hotkey kKeys[] = {Hotkey::EffectsTool1, Hotkey::EffectsTool2, Hotkey::EffectsTool3,
                                       Hotkey::EffectsTool4};
    std::span<const Tool> tools;
    if (kind == wem::NodeKind::Wc3ParticleEmitter2)
        tools = kPre2Tools;
    else if (kind == wem::NodeKind::Wc3RibbonEmitter)
        tools = kRibbonTools;
    else if (kind == wem::NodeKind::Wc3ParticleEmitter1)
        tools = kPremTools;
    else if (kind == wem::NodeKind::Wc3CornEmitter)
        tools = kCornTools;
    else if (kind == wem::NodeKind::Sc2ParticleEmitter)
        tools = kSc2ParticleTools;
    else if (kind == wem::NodeKind::Sc2RibbonEmitter)
        tools = kSc2RibbonTools;
    const bool offered = !tools.empty();
    // A slot the kind lacks (Area, carried from a PRE2 to a PREM) is its first tool.
    if (session && offered && session->EffectView().tool != kAim.slot &&
        std::none_of(tools.begin(), tools.end(), [&](const Tool& t) { return t.slot == session->EffectView().tool; }))
        session->EffectView().tool = tools.front().slot;
    ui::RibbonGroup(T("effects.group.gizmo"), ui::Icon::Move, [&] {
        bool first = true;
        const auto button = [&](const Tool& tool) {
            if (!first)
                ImGui::SameLine();
            first = false;
            const bool active = session && session->EffectView().tool == tool.slot;
            if (ui::RibbonButton(tool.id, tool.icon, T(tool.label), offered, active) && session)
                session->EffectView().tool = tool.slot;
            Tip(tool.tip, kKeys[tool.slot]);
        };
        for (const Tool& tool : tools.empty() ? std::span<const Tool>(kPre2Tools) : tools)
            button(tool);
        button(kAim);
    });
}

void EffectRibbon::BuildEffect() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    wem::NodeTree* tree = session ? session->Nodes() : nullptr;
    const u32 effect = stage_.Effect();
    const bool selected = tree && effect < tree->size();
    ui::RibbonGroup(T("effects.group.effect"), ui::Icon::Effects, [&] {
        if (ui::RibbonButton("##effects.new", ui::Icon::Effects, T("effects.new"), tree != nullptr))
            ImGui::OpenPopup("##effects.newmenu");
        Tip("effects.new.tip");
        if (ImGui::BeginPopup("##effects.newmenu")) {
            for (const edit::CreateTool tool : kNewTools) {
                if (!tree || !edit::ToolOffered(session->DrawnProfile(), tool))
                    continue;
                if (!ImGui::MenuItem(T(edit::CreateToolNameKey(tool))))
                    continue;
                // Beside the selected effect, on its parent; else on the root.
                const u32 parent = selected ? tree->nodes[effect].parent : wem::kInvalidNode;
                const u32 made = edit::CommitCreated(*session, edit::EffectDraft(*tree, tool, parent),
                                                     T(edit::CreateToolNameKey(tool)));
                if (made != wem::kInvalidNode)
                    session->Selection().Set(made);
            }
            ImGui::EndPopup();
        }
        ImGui::SameLine();
        static constexpr const char* kLabels[] = {"effects.duplicate", "effects.delete", "effects.rename"};
        const char* labels[] = {T(kLabels[0]), T(kLabels[1]), T(kLabels[2])};
        const f32 width = ui::RibbonSmallButtonWidth(labels, 3);
        ui::BeginRibbonRows(3, 0.0f);
        if (ui::RibbonSmallButton("##effects.duplicate", ui::Icon::Copy, labels[0], selected, false, width) && selected) {
            session->Selection().Set(effect);
            session->CopySelected(std::nullopt);
        }
        Tip("effects.duplicate.tip");
        if (ui::RibbonSmallButton("##effects.delete", ui::Icon::Delete, labels[1], selected, false, width) && selected) {
            session->Selection().Set(effect);
            session->RemoveSelected();
        }
        Tip("effects.delete.tip", Hotkey::Delete);
        if (ui::RibbonSmallButton("##effects.rename", ui::Icon::Edit, labels[2], selected, false, width) && selected)
            panel_.BeginRename();
        Tip("effects.rename.tip", Hotkey::Rename);
        ui::EndRibbonRows();
    });
}

void EffectRibbon::BuildStage() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    ui::RibbonGroup(T("effects.group.stage"), ui::Icon::Cube, [&] {
        edit::EffectViewOptions fallback;
        edit::EffectViewOptions& view = session ? session->EffectView() : fallback;
        ImGui::BeginDisabled(!session);
        static constexpr std::array<const char*, 7> kMotionKeys = {
            "effects.motion.still", "effects.motion.model",   "effects.motion.orbit", "effects.motion.swing",
            "effects.motion.line",  "effects.motion.figure8", "effects.motion.hand"};
        static constexpr std::array<const char*, 3> kShowKeys = {"effects.show.selected", "effects.show.siblings",
                                                                 "effects.show.all"};
        static constexpr std::array<const char*, 2> kEmitKeys = {"effects.emit.animated", "effects.emit.always"};
        const char* rowKeys[] = {T("effects.motion"), T("effects.show"), T("effects.emit")};
        f32 label = 0.0f;
        for (const char* text : rowKeys)
            label = std::max(label, ImGui::CalcTextSize(text).x);
        ui::BeginRibbonRows(3, label + ImGui::GetStyle().ItemSpacing.x);
        ui::RibbonRow(rowKeys[0]);
        // What plays when the user has not picked is the kind's default: the
        // combo shows it, and picking one makes it the user's.
        const u32 effect = stage_.Effect();
        const bool ribbon = session && session->Nodes() && effect < session->Nodes()->size() &&
                            session->Nodes()->nodes[effect].kind == wem::NodeKind::Wc3RibbonEmitter;
        // All effects plays As in the model (§3.6): the combo says so, and waits.
        const bool all = view.show == edit::EffectShow::All;
        i32 motion = static_cast<i32>(all ? edit::EffectMotion::Model : view.motionSet ? view.motion : stage_.Motion());
        ImGui::SetNextItemWidth(ui::kEditSpaceComboWidth);
        ImGui::BeginDisabled(all);
        if (ui::KeyCombo("##effects.motion", motion, kMotionKeys)) {
            view.motion = static_cast<edit::EffectMotion>(motion);
            view.motionSet = true;
        }
        ImGui::EndDisabled();
        Tip("effects.motion.tip");
        // A path's popover: Radius, Period, Arc and Turn to travel (§3.4).
        if (edit::IsPath(static_cast<edit::EffectMotion>(motion))) {
            ImGui::SameLine();
            if (ImGui::SmallButton("...##effects.path"))
                ImGui::OpenPopup("##effects.path");
            Tip("effects.path.tip");
            if (ImGui::BeginPopup("##effects.path")) {
                ImGui::SeparatorText(T("effects.path"));
                f32 radius = view.radius > 0.0f ? view.radius : stage_.PathRadius();
                ImGui::SetNextItemWidth(120.0f);
                if (ImGui::DragFloat(T("effects.path.radius"), &radius, 1.0f, 0.0f, 100000.0f, "%.0f"))
                    view.radius = std::max(radius, 0.0f);
                f32 period = view.period > 0.0f ? view.period : stage_.PathPeriod();
                ImGui::SetNextItemWidth(120.0f);
                if (ImGui::DragFloat(T("effects.path.period"), &period, 0.01f, 0.1f, 60.0f, "%.2f s"))
                    view.period = std::max(period, 0.1f);
                if (static_cast<edit::EffectMotion>(motion) == edit::EffectMotion::Swing)
                    ImGui::Checkbox(T("effects.path.full_turn"), &view.fullTurn);
                bool turn = view.turn < 2 ? view.turn != 0 : ribbon;
                if (ImGui::Checkbox(T("effects.path.turn"), &turn))
                    view.turn = turn ? 1 : 0;
                Tip("effects.path.turn.tip");
                if (ImGui::SmallButton(T("effects.path.defaults"))) {
                    view.radius = view.period = 0.0f;
                    view.fullTurn = false;
                    view.turn = 2;
                }
                // What the trail covers of the path: a ribbon's life over the period.
                if (ribbon && stage_.PathPeriod() > 0.0f) {
                    const f32 life = edit::EffectLifespan(session->Nodes()->nodes[effect], 0.25f);
                    char readout[96];
                    std::snprintf(readout, sizeof(readout), T("effects.path.readout"),
                                  static_cast<double>(100.0f * std::min(life / stage_.PathPeriod(), 1.0f)));
                    ImGui::TextDisabled("%s", readout);
                }
                ImGui::EndPopup();
            }
        }
        ui::RibbonRow(rowKeys[1]);
        i32 show = static_cast<i32>(view.show);
        ImGui::SetNextItemWidth(ui::kEditSpaceComboWidth);
        if (ui::KeyCombo("##effects.show", show, kShowKeys))
            view.show = static_cast<edit::EffectShow>(show);
        Tip("effects.show.tip");
        ui::RibbonRow(rowKeys[2]);
        i32 emit = static_cast<i32>(view.emit);
        ImGui::SetNextItemWidth(ui::kEditSpaceComboWidth);
        if (ui::KeyCombo("##effects.emit", emit, kEmitKeys))
            view.emit = static_cast<edit::EffectEmit>(emit);
        Tip(stage_.ForcedAlways() ? "effects.emit.forced" : "effects.emit.tip");
        ui::EndRibbonRows();
        ImGui::EndDisabled();
    });
}

void EffectRibbon::BuildPlayback() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    const bool live = stage_.Actor() != 0;
    ui::RibbonGroup(T("effects.group.playback"), ui::Icon::Play, [&] {
        const bool playing = stage_.Playing();
        if (ui::RibbonButton("##effects.play", playing ? ui::Icon::Pause : ui::Icon::Play,
                             T(playing ? "effects.pause" : "effects.play"), live))
            stage_.PlayPause();
        Tip("effects.play.tip", Hotkey::PlayPause);
        ImGui::SameLine();
        static constexpr const char* kKeys[] = {"effects.restart", "effects.step_back", "effects.step"};
        const char* labels[] = {T(kKeys[0]), T(kKeys[1]), T(kKeys[2])};
        const f32 width = ui::RibbonSmallButtonWidth(labels, 3);
        ui::BeginRibbonRows(3, 0.0f);
        if (ui::RibbonSmallButton("##effects.restart", ui::Icon::Restart, labels[0], live, false, width))
            stage_.Restart();
        Tip("effects.restart.tip", Hotkey::GoToStart);
        if (ui::RibbonSmallButton("##effects.stepback", ui::Icon::StepBack, labels[1], live, false, width))
            stage_.StepBack();
        Tip("effects.step_back.tip", Hotkey::StepBack);
        if (ui::RibbonSmallButton("##effects.step", ui::Icon::StepForward, labels[2], live && !playing, false, width))
            stage_.Step();
        Tip("effects.step.tip", Hotkey::StepForward);
        ui::EndRibbonRows();
        ImGui::SameLine();

        edit::EffectViewOptions fallback;
        edit::EffectViewOptions& view = session ? session->EffectView() : fallback;
        const char* rowKeys[] = {T("effects.speed"), T("effects.tick"), T("effects.animation")};
        f32 label = 0.0f;
        for (const char* text : rowKeys)
            label = std::max(label, ImGui::CalcTextSize(text).x);
        ui::BeginRibbonRows(3, label + ImGui::GetStyle().ItemSpacing.x);
        ui::RibbonRow(rowKeys[0]);
        static constexpr const char* kSpeeds[] = {"1/4x", "1/2x", "1x", "2x"};
        ImGui::SetNextItemWidth(ui::kEditSnapStepWidth);
        if (ImGui::BeginCombo("##effects.speed", kSpeeds[std::min<u32>(view.speed, 3u)])) {
            for (u32 i = 0; i < 4; ++i)
                if (ImGui::Selectable(kSpeeds[i], view.speed == i))
                    view.speed = i;
            ImGui::EndCombo();
        }
        Tip("effects.speed.tip", Hotkey::EffectsFaster);
        ImGui::SameLine();
        if (ImGui::Checkbox(T("effects.warm"), &view.warm))
            stage_.Restart();
        Tip("effects.warm.tip");
        ui::RibbonRow(rowKeys[1]);
        char tick[16];
        std::snprintf(tick, sizeof(tick), "%u Hz", edit::kEffectTickRates[std::min<u32>(view.tick, 2u)]);
        ImGui::SetNextItemWidth(ui::kEditSnapStepWidth);
        if (ImGui::BeginCombo("##effects.tick", tick)) {
            for (u32 i = 0; i < 3; ++i) {
                std::snprintf(tick, sizeof(tick), "%u Hz", edit::kEffectTickRates[i]);
                if (ImGui::Selectable(tick, view.tick == i))
                    view.tick = i;
            }
            ImGui::EndCombo();
        }
        Tip("effects.tick.tip");
        ui::RibbonRow(rowKeys[2]);
        // The model's animations, each marked when the effect emits in it.
        std::string current = "-";
        std::vector<std::pair<i32, std::string>> sequences;
        if (session) {
            const wem::Document& document = session->Document();
            const std::vector<u8>& emits = stage_.Emits();
            for (u32 c = 0; c < document.clips.size(); ++c) {
                const i32 sequence = edit::SequenceOfClip(document, session->ModelIndex(), c);
                if (sequence < 0)
                    continue;
                std::string name = document.clips[c].name.empty() ? std::to_string(sequence) : document.clips[c].name;
                if (c < emits.size() && emits[c])
                    name += "  *";
                if (sequence == stage_.Sequence())
                    current = name;
                sequences.emplace_back(sequence, std::move(name));
            }
        }
        ImGui::SetNextItemWidth(ui::kEditSpaceComboWidth * 1.5f);
        if (ImGui::BeginCombo("##effects.animation", current.c_str())) {
            for (const auto& [sequence, name] : sequences) {
                ImGui::PushID(sequence);
                if (ImGui::Selectable(name.c_str(), sequence == stage_.Sequence()))
                    stage_.SetSequence(sequence);
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        Tip("effects.animation.tip");
        ui::EndRibbonRows();
    });
}

} // namespace whiteout::flakes

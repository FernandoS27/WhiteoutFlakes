#include "imgui_ribbon.h"
#include "ui/text_layout.h"
#include "ui/workspaces/physics/physics_test_panel.h"

#include "app/viewer_app.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/edit_units.h"
#include "edit/physics_edits.h"
#include "edit/physics_select.h"
#include "edit/physics_test.h"
#include "imgui_palette.h"
#include "localization.h"
#include "number_fields.h"
#include "ui/hotkeys.h"
#include "ui/ui_context.h"
#include "ui/widgets.h"
#include "ui/workspaces/physics/physics_inspector.h"
#include "ui/workspaces/physics/physics_ribbon.h"
#include "ui/workspaces/physics/physics_widgets.h"

#include <imgui.h>
#include <whiteout/models/wem/anim/stages.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <string>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

using physics_ui::T;
using physics_ui::Id;
using physics_ui::Note;
using physics_ui::NodeName;
using physics_ui::LitButton;

using Kind = edit::PhysicsPick::Kind;
using Ragdolls = edit::PhysicsTestOptions::Ragdolls;
using Start = edit::PhysicsTestOptions::Start;

constexpr const char* kRagdollKeys[] = {"physics.test.ragdolls.let_go", "physics.test.ragdolls.as_animated",
                                        "physics.test.ragdolls.whole_model"};

void Tip(const char* key) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ui::Tooltip(hotkeys::Expand(T(key)).c_str());
}

/// The model's first Death animation, as the Test plays it (`TestMix`).
bool HasDeath(const wem::Document& document, u32 model) {
    for (const wem::Clip& clip : document.clips) {
        std::string name = clip.name;
        for (char& c : name)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (clip.model == model && name.rfind("death", 0) == 0)
            return true;
    }
    return false;
}

/// *The whole model* is StarCraft II's and Heroes' alone (§7.2).
bool OffersWholeModel(const edit::EditSession& session) {
    return wem::GameOf(session.Profile()) == wem::Game::StarCraft;
}

/// The joint a Report row names, by the bone it holds.
std::string JointName(const wem::Model& model, u32 joint) {
    const wem::PhysicsJoint* found = model.physics.joint(joint);
    const wem::PhysicsBody* held = found ? model.physics.body(found->bodyB) : nullptr;
    return NodeName(model.nodes, held ? held->node : wem::kInvalidNode);
}

} // namespace

namespace physics_ui {

bool PlaysCombo(UiContext& ctx, edit::EditSession& session, const char* id, f32 width) {
    const wem::Document& document = session.Document();
    const u32 m = session.ModelIndex();
    edit::PhysicsTestOptions& test = session.PhysicsView().test;
    const char* shown = test.start == Start::Rest        ? T("physics.test.at_rest")
                        : test.start == Start::DeathClip ? T("physics.test.from_death")
                        : test.clip < document.clips.size() ? document.clips[test.clip].name.c_str()
                                                            : T("physics.test.at_rest");
    bool changed = false;
    ImGui::SetNextItemWidth(width);
    if (ImGui::BeginCombo(id, shown)) {
        const auto choose = [&](Start start, u32 clip) {
            if (test.start == start && (start != Start::Clip || test.clip == clip))
                return;
            test.start = start;
            if (start == Start::Clip) {
                test.clip = clip;
                test.startTime = 0.0f;
            }
            changed = true;
        };
        if (ImGui::Selectable(Id("physics.test.at_rest").c_str(), test.start == Start::Rest))
            choose(Start::Rest, wem::kInvalidIndex);
        if (HasDeath(document, m) &&
            ImGui::Selectable(Id("physics.test.from_death").c_str(), test.start == Start::DeathClip))
            choose(Start::DeathClip, wem::kInvalidIndex);
        ImGui::Separator();
        for (u32 c = 0; c < document.clips.size(); ++c) {
            if (document.clips[c].model != m)
                continue;
            ImGui::PushID(static_cast<int>(c));
            if (ImGui::Selectable(document.clips[c].name.c_str(), test.start == Start::Clip && test.clip == c))
                choose(Start::Clip, c);
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    if (changed)
        ctx.app.Edit().ResetPhysicsPreview();
    return changed;
}

bool RagdollsCombo(UiContext& ctx, edit::EditSession& session, const char* id, f32 width) {
    edit::PhysicsTestOptions& test = session.PhysicsView().test;
    const bool whole = OffersWholeModel(session);
    // Saved under Warcraft III, The whole model reads as Let go (P14).
    const Ragdolls shown = !whole && test.ragdolls == Ragdolls::WholeModel ? Ragdolls::LetGo : test.ragdolls;
    bool changed = false;
    ImGui::SetNextItemWidth(width);
    if (ImGui::BeginCombo(id, T(kRagdollKeys[static_cast<u32>(shown)]))) {
        for (u32 r = 0; r < static_cast<u32>(Ragdolls::Count); ++r) {
            const auto choice = static_cast<Ragdolls>(r);
            if (choice == Ragdolls::WholeModel && !whole)
                continue;
            if (ImGui::Selectable(Id(kRagdollKeys[r]).c_str(), shown == choice) && shown != choice) {
                test.ragdolls = choice;
                changed = true;
            }
            if (ImGui::IsItemHovered())
                ui::Tooltip(T((std::string(kRagdollKeys[r]) + ".tip").c_str()));
        }
        ImGui::EndCombo();
    }
    if (changed)
        ctx.app.Edit().ResetPhysicsPreview();
    return changed;
}

} // namespace physics_ui

PhysicsTestPanel::PhysicsTestPanel(UiContext& ctx, PhysicsRibbon& ribbon, PhysicsInspector& inspector)
    : ctx_(ctx), ribbon_(ribbon), inspector_(inspector) {}

void PhysicsTestPanel::Build(edit::EditSession& session) {
    ImGui::Spacing();
    ImGui::PushItemWidth(-physics_ui::kLabelWidth);
    BuildPlays(session);
    BuildRagdolls(session);
    BuildStart(session);
    BuildWorld(session);
    BuildReport(session);
    ImGui::PopItemWidth();
    // The pick's own fields, folded: an edit starts the run again.
    ImGui::Spacing();
    if (ui::Section("physics.tab.edit", ui::Icon::Edit, false))
        inspector_.BuildInspector(session);
    inspector_.BuildGameLine(session);
}

void PhysicsTestPanel::BuildPlays(edit::EditSession& session) {
    edit::PhysicsTestOptions& test = session.PhysicsView().test;
    ImGui::SeparatorText(T("physics.test.plays"));
    physics_ui::PlaysCombo(ctx_, session, Id("physics.test.plays").c_str(), ImGui::CalcItemWidth());
    Tip("physics.test.plays.tip");
    if (test.start == Start::Clip && test.clip < session.Document().clips.size()) {
        const f32 length = session.Document().clips[test.clip].duration;
        if (ui::SliderFloat(Id("physics.test.from").c_str(), &test.startTime, 0.0f, std::max(length, 0.0f),
                            "%.2f s"))
            ctx_.app.Edit().ResetPhysicsPreview();
        Tip("physics.test.from.tip");
    }
    ImGui::Checkbox(Id("physics.test.loop").c_str(), &test.loop);
    Tip("physics.test.loop.tip");
}

void PhysicsTestPanel::BuildRagdolls(edit::EditSession& session) {
    edit::PhysicsTestOptions& test = session.PhysicsView().test;
    ImGui::SeparatorText(T("physics.test.ragdolls"));
    const bool whole = OffersWholeModel(session);
    const u32 count = whole ? 3u : 2u;
    const f32 width = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * static_cast<f32>(count - 1)) /
                      static_cast<f32>(count);
    const Ragdolls shown = !whole && test.ragdolls == Ragdolls::WholeModel ? Ragdolls::LetGo : test.ragdolls;
    for (u32 r = 0; r < count; ++r) {
        if (r > 0)
            ImGui::SameLine();
        ImGui::PushID(static_cast<int>(r));
        if (LitButton(Id((std::string(kRagdollKeys[r]) + ".short").c_str()).c_str(), shown == static_cast<Ragdolls>(r),
                      ImVec2(width, 0.0f)) &&
            shown != static_cast<Ragdolls>(r)) {
            test.ragdolls = static_cast<Ragdolls>(r);
            ctx_.app.Edit().ResetPhysicsPreview();
        }
        Tip((std::string(kRagdollKeys[r]) + ".tip").c_str());
        ImGui::PopID();
    }
    Note((std::string(kRagdollKeys[static_cast<u32>(shown)]) + ".tip").c_str());
}

void PhysicsTestPanel::BuildStart(edit::EditSession& session) {
    edit::PhysicsTestOptions& test = session.PhysicsView().test;
    const wem::Document& document = session.Document();
    EditService& editor = ctx_.app.Edit();
    ImGui::SeparatorText(T("physics.test.start_section"));
    // Drop and Strike in the document's units; the Test holds Warcraft III's.
    const f32 unit = edit::EditSize(document, 1.0f);
    f32 drop = test.drop * unit;
    if (ui::DragFloat(Id("physics.test.drop").c_str(), &drop, unit, 0.0f, 1000.0f * unit, "%.2f")) {
        test.drop = std::max(drop, 0.0f) / unit;
        editor.ResetPhysicsPreview();
    }
    Tip("physics.test.drop.tip");
    if (ui::SliderFloat(Id("physics.test.tilt_x").c_str(), &test.tiltX, -90.0f, 90.0f, "%.0f\xC2\xB0"))
        editor.ResetPhysicsPreview();
    if (ui::SliderFloat(Id("physics.test.tilt_y").c_str(), &test.tiltY, -90.0f, 90.0f, "%.0f\xC2\xB0"))
        editor.ResetPhysicsPreview();
    if (ImGui::Checkbox(Id("physics.test.random_tilt").c_str(), &test.randomTilt))
        editor.ResetPhysicsPreview();
    f32 strike = test.kick * unit;
    if (ui::DragFloat(Id("physics.test.strike").c_str(), &strike, unit, 0.0f, 5000.0f * unit, "%.1f /s"))
        test.kick = std::max(strike, 0.0f) / unit;
    Tip("physics.test.strike.tip");
    ImGui::Checkbox(Id("physics.test.floor").c_str(), &test.floor);
    // StarCraft II's own cloth meets no floor (S K6).
    if (wem::GameOf(session.Profile()) == wem::Game::StarCraft)
        Note("physics.test.floor.sc2");
    static constexpr const char* kSpeeds[] = {"physics.test.speed_full", "physics.test.speed_half",
                                              "physics.test.speed_quarter"};
    static constexpr f32 kSpeedValues[] = {1.0f, 0.5f, 0.25f};
    u32 speed = 0;
    for (u32 s = 0; s < 3; ++s)
        if (test.speed == kSpeedValues[s])
            speed = s;
    if (ImGui::BeginCombo(Id("physics.test.speed").c_str(), T(kSpeeds[speed]))) {
        for (u32 s = 0; s < 3; ++s)
            if (ImGui::Selectable(Id(kSpeeds[s]).c_str(), s == speed))
                test.speed = kSpeedValues[s];
        ImGui::EndCombo();
    }
    // The gravity is the game's.
    char line[128];
    std::snprintf(line, sizeof line, T("physics.test.gravity"),
                  static_cast<double>(wem::DefaultGravity(wem::GameOf(session.Profile()))));
    ImGui::TextDisabled("%s", line);
}

void PhysicsTestPanel::BuildWorld(edit::EditSession& session) {
    edit::PhysicsTestOptions& test = session.PhysicsView().test;
    ImGui::SeparatorText(T("physics.test.world"));
    ImGui::Checkbox(Id("physics.test.wind").c_str(), &test.wind);
    Tip("physics.test.world.tip");
    ImGui::SameLine();
    ImGui::Checkbox(Id("physics.test.blast_at_start").c_str(), &test.blastAtStart);
    ImGui::SameLine();
    if (ImGui::SmallButton(Id("physics.test.blast_now").c_str()))
        ctx_.app.Edit().BlastPhysics();
    if (ImGui::TreeNode(Id("physics.test.world_settings").c_str())) {
        ribbon_.BuildWorldFields(session);
        ImGui::TreePop();
    }
}

void PhysicsTestPanel::BuildReport(edit::EditSession& session) {
    EditService& editor = ctx_.app.Edit();
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    edit::PhysicsSelection& picks = session.PhysicsPicks();
    ImGui::SeparatorText(T("physics.test.report"));
    const EditService::PhysicsReport report = editor.PhysicsTestReport();
    ImGui::BeginDisabled(report.running);
    if (ImGui::Button(Id(report.running ? "physics.test.report.running" : "physics.test.measure").c_str()))
        editor.MeasurePhysicsTest(reportSeconds_);
    ImGui::EndDisabled();
    Tip("physics.test.measure.tip");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.4f);
    ui::SliderFloat("##reportseconds", &reportSeconds_, 1.0f, 30.0f, "%.0f s");
    const edit::TestMeasure* measure = report.measure;
    if (measure == nullptr) {
        Note("physics.test.report.none");
        return;
    }
    // An answer the document has moved on from is shown, and greyed.
    if (!report.current)
        Note("physics.test.report.old");
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * (report.current ? 1.0f : 0.5f));
    if (!measure->moved) {
        Note(measure->solver ? "physics.test.report.still" : "physics.test.report.no_solver");
        ImGui::PopStyleVar();
        return;
    }
    char line[256];
    if (measure->settledAt)
        std::snprintf(line, sizeof line, T("physics.test.report.settled"), static_cast<double>(*measure->settledAt));
    else
        std::snprintf(line, sizeof line, T("physics.test.report.unsettled"), static_cast<double>(measure->seconds));
    ImGui::TextUnformatted(line);
    // Each row picks what it names, and offers its fix where there is one, on
    // a line of their own under its words: a joint's name can be long.
    const auto select = [&](const char* id) {
        ImGui::Indent();
        return ImGui::SmallButton((std::string(T("physics.test.report.select")) + "##" + id).c_str());
    };
    if (measure->worstGapJoint != 0) {
        i18n::Format(line, sizeof line, "physics.test.report.gap",
                     static_cast<double>(measure->worstGap * 100.0f),
                     JointName(model, measure->worstGapJoint).c_str());
        ui::WrappedText(line);
        if (select("gap"))
            picks.Set({Kind::Joint, measure->worstGapJoint});
        ImGui::SameLine();
        if (ImGui::SmallButton(Id("physics.wheel.balance").c_str())) {
            picks.Clear();
            ribbon_.Balance();
        }
        Tip("physics.wheel.balance.tip");
        ImGui::Unindent();
    }
    if (measure->worstExcessJoint != 0 && measure->worstExcess > 0.5f * 3.14159265f / 180.0f) {
        i18n::Format(line, sizeof line, "physics.test.report.excess",
                     static_cast<double>(measure->worstExcess * 180.0f / 3.14159265f),
                     JointName(model, measure->worstExcessJoint).c_str());
        ui::WrappedText(line);
        if (select("excess"))
            picks.Set({Kind::Joint, measure->worstExcessJoint});
        ImGui::Unindent();
    }
    if (!measure->overlaps.empty()) {
        std::snprintf(line, sizeof line, T("physics.test.report.overlaps"), static_cast<int>(measure->overlaps.size()));
        ui::WrappedText(line);
        const auto pickOverlaps = [&] {
            picks.Clear();
            for (const auto& [a, b] : measure->overlaps) {
                if (!picks.Contains({Kind::Body, a}))
                    picks.Add({Kind::Body, a});
                if (!picks.Contains({Kind::Body, b}))
                    picks.Add({Kind::Body, b});
            }
        };
        if (select("overlaps"))
            pickOverlaps();
        ImGui::SameLine();
        if (ImGui::SmallButton(Id("physics.wheel.clear_overlaps").c_str())) {
            pickOverlaps();
            ribbon_.ClearOverlaps();
        }
        Tip("physics.wheel.clear_overlaps.tip");
        ImGui::Unindent();
    }
    if (!measure->belowFloor.empty()) {
        std::snprintf(line, sizeof line, T("physics.test.report.below"), static_cast<int>(measure->belowFloor.size()));
        ui::WrappedText(line);
        if (select("below")) {
            picks.Clear();
            for (const u32 body : measure->belowFloor)
                picks.Add({Kind::Body, body});
        }
        ImGui::Unindent();
    }
    if (!model.physics.cloths.empty() && measure->clothStretch > 1.0f) {
        std::snprintf(line, sizeof line, T("physics.test.report.stretch"),
                      static_cast<double>(measure->clothStretch * 100.0f));
        ImGui::TextUnformatted(line);
    }
    if (!measure->finite)
        Note("physics.test.report.not_finite");
    ImGui::PopStyleVar();
}

} // namespace whiteout::flakes

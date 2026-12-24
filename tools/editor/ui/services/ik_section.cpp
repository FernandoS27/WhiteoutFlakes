#include "ui/services/ik_section.h"

#include "app/viewer_app.h"
#include "edit/anim_clip_read.h"
#include "edit/anim_key_ops.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/edit_units.h"
#include "edit/ik_goals.h"
#include "edit/node_edits.h"
#include "edit/pose_stage_edits.h"
#include "edit/rig_edits.h"
#include "edit/timeline_state.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "number_fields.h"
#include "ui/form_kit.h"
#include "ui/text_layout.h"
#include "ui/ui_context.h"
#include "ui/ui_metrics.h"
#include "ui/widgets.h"

#include <whiteout/models/wem/anim/ik_kinds.h>
#include <whiteout/models/wem/anim/stages.h>
#include <whiteout/models/wem/nodes/presence.h>
#include <whiteout/models/wem/rigging/record.h>

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

using form_kit::T;

/// The model's animations: what a fit or a bake may run over.
std::vector<u32> AnimationsOf(const wem::Document& document, u32 model) {
    std::vector<u32> out;
    for (u32 c = 0; c < document.clips.size(); ++c)
        if (edit::IsModelClip(document, model, c) && !edit::IsGlobalLoop(document.clips[c]))
            out.push_back(c);
    return out;
}

bool Contains(std::string_view text, std::string_view part) {
    if (part.empty())
        return true;
    return std::search(text.begin(), text.end(), part.begin(), part.end(), [](char a, char b) {
               return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
           }) != text.end();
}

void TipOf(const char* key) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ui::Tooltip(T(key));
}

const char* IkKindKey(wem::StageKind kind) {
    switch (kind) {
    case wem::StageKind::LimbIk:
        return "ik.kind.limb";
    case wem::StageKind::SplineIk:
        return "ik.kind.spline";
    case wem::StageKind::RopeIk:
        return "ik.kind.rope";
    case wem::StageKind::AimIk:
        return "ik.kind.aim";
    default:
        return "ik.kind.chain";
    }
}

const char* IkKindTipKey(wem::StageKind kind) {
    switch (kind) {
    case wem::StageKind::LimbIk:
        return "ik.kind.limb.tip";
    case wem::StageKind::SplineIk:
        return "ik.kind.spline.tip";
    case wem::StageKind::RopeIk:
        return "ik.kind.rope.tip";
    case wem::StageKind::AimIk:
        return "ik.kind.aim.tip";
    default:
        return "ik.kind.chain.tip";
    }
}

/// ◆ where a key sits at the playhead, ◇ where none does.
void KeyMark(bool here) {
    const f32 h = ImGui::GetFrameHeight();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const f32 r = ImGui::GetTextLineHeight() * 0.32f;
    const ImVec2 c(at.x + h * 0.5f, at.y + h * 0.5f);
    const ImVec2 p[] = {ImVec2(c.x, c.y - r), ImVec2(c.x + r, c.y), ImVec2(c.x, c.y + r), ImVec2(c.x - r, c.y)};
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (here)
        draw->AddQuadFilled(p[0], p[1], p[2], p[3], ImGui::GetColorU32(ImGuiCol_Text));
    else
        draw->AddQuad(p[0], p[1], p[2], p[3], ImGui::GetColorU32(ImGuiCol_TextDisabled), 1.0f);
    ImGui::Dummy(ImVec2(h, h));
}

/// The IK kinds *Add IK* offers, in the order it lists them.
constexpr wem::StageKind kAddKinds[] = {wem::StageKind::LimbIk, wem::StageKind::ChainIk, wem::StageKind::SplineIk,
                                        wem::StageKind::RopeIk, wem::StageKind::AimIk};

/// Whether each joint's stiffness is set for a @p kind chain of @p joints:
/// past a limb's two bones, and along a Chain, which keeps its pose. A chain
/// laid along a curve or hung as a rope bends as it does.
bool StiffnessShown(wem::StageKind kind, usize joints) {
    const wem::IkTraits* traits = wem::IkTraitsOf(kind);
    return (kind == wem::StageKind::LimbIk && joints > 3) ||
           (traits && traits->reaches && traits->holdsJoints && traits->keepsPose);
}

/// Each joint's stiffness as a @p kind chain reads it: @p set where it has one
/// per joint, else a limb's Hock keeping its angle and every other joint
/// bending.
std::vector<f32> JointStiffness(const wem::NodeTree& tree, wem::StageKind kind, const std::vector<u32>& chain,
                                const std::vector<f32>& set) {
    if (set.size() == chain.size())
        return set;
    std::vector<f32> out(chain.size(), 0.0f);
    for (usize k = 0; k < chain.size(); ++k)
        if (kind == wem::StageKind::LimbIk && chain[k] < tree.size() &&
            tree.nodes[chain[k]].rig.role == wem::RigRole::Hock)
            out[k] = 1.0f;
    return out;
}

/// The stiffness of each joint between @p chain's top and its End, one per
/// joint of it in @p stiffness. True where a slider is let go; @p editing
/// turns true while one is held.
bool StiffnessRows(const wem::NodeTree& tree, const std::vector<u32>& chain, std::vector<f32>& stiffness,
                   bool& editing) {
    bool write = false;
    ImGui::PushID("stiffness");
    ImGui::TextDisabled("%s", T("stages.joint_stiffness"));
    for (usize j = 1; j + 1 < chain.size() && j < stiffness.size(); ++j) {
        if (chain[j] >= tree.size())
            continue;
        ImGui::PushID(static_cast<int>(j));
        ImGui::SetNextItemWidth(ui::kSettingsFieldWidth);
        ui::SliderFloat(tree.nodes[chain[j]].name.c_str(), &stiffness[j], 0.0f, 1.0f, "%.2f",
                        ImGuiSliderFlags_AlwaysClamp);
        editing |= ImGui::IsItemActive();
        write |= ImGui::IsItemDeactivatedAfterEdit();
        TipOf("stages.joint_stiffness.tip");
        ImGui::PopID();
    }
    ImGui::PopID();
    return write;
}

/// An Aim's limit, then each joint above its End's share of the turn, top
/// first: @p limit, and @p stiffness, one per joint above the End, each the
/// share held back. True where a slider is let go; @p editing turns true
/// while one is held.
bool AimRows(const wem::NodeTree& tree, const std::vector<u32>& chain, f32& limit, std::vector<f32>& stiffness,
             bool& editing) {
    bool write = false;
    ImGui::PushID("aim");
    stiffness.resize(chain.empty() ? 0 : chain.size() - 1, 0.0f);
    ImGui::SetNextItemWidth(ui::kSettingsFieldWidth);
    ui::SliderFloat(T("ik.aim.limit"), &limit, 0.0f, 180.0f, "%.0f\xC2\xB0", ImGuiSliderFlags_AlwaysClamp);
    editing |= ImGui::IsItemActive();
    write |= ImGui::IsItemDeactivatedAfterEdit();
    TipOf("ik.aim.limit.tip");
    if (!stiffness.empty())
        ImGui::TextDisabled("%s", T("ik.aim.share"));
    for (usize j = 0; j < stiffness.size(); ++j) {
        if (chain[j] >= tree.size())
            continue;
        ImGui::PushID(static_cast<int>(j));
        f32 percent = (1.0f - stiffness[j]) * 100.0f;
        ImGui::SetNextItemWidth(ui::kSettingsFieldWidth);
        if (ui::SliderFloat(tree.nodes[chain[j]].name.c_str(), &percent, 0.0f, 100.0f, "%.0f %%",
                            ImGuiSliderFlags_AlwaysClamp))
            stiffness[j] = 1.0f - percent / 100.0f;
        editing |= ImGui::IsItemActive();
        write |= ImGui::IsItemDeactivatedAfterEdit();
        TipOf("ik.aim.share.tip");
        ImGui::PopID();
    }
    ImGui::PopID();
    return write;
}

/// @p chain's joints by name, top first, the middle of a long one left out.
std::string ChainNames(const wem::NodeTree& tree, const std::vector<u32>& chain) {
    constexpr usize kEachEnd = 4;
    std::string out;
    for (usize k = 0; k < chain.size(); ++k) {
        if (chain.size() > kEachEnd * 2 + 1 && k == kEachEnd) {
            out += " \xE2\x80\xBA \xE2\x80\xA6";
            k = chain.size() - kEachEnd - 1;
            continue;
        }
        if (k > 0)
            out += " \xE2\x80\xBA ";
        out += chain[k] < tree.size() ? tree.nodes[chain[k]].name : "?";
    }
    return out;
}

} // namespace

IkSection::IkSection(UiContext& ctx, Host host) : ctx_(ctx), host_(host) {}

IkSection::~IkSection() = default;

bool IkSection::Build(edit::EditSession& session, u32 node) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const std::vector<u32> stages = edit::IkStagesOf(document, model, node);
    if (stages.empty() && !edit::BestIkSetup(document, model, node))
        return false;
    if (!ui::Section("ik.title", ui::Icon::BodyChain))
        return false;
    ImGui::PushID("ik");
    // IK is set up in Nodes alone (EDIT_MODE_IK_SOLVERS_DESIGN.md §18);
    // Animations keys what each animation plays, which Nodes has no playhead
    // for.
    const bool keyed = host_ == Host::Animations;
    const auto inNodes = [&] {
        if (ImGui::Button(T("ik.setup_in_nodes")))
            ctx_.GoTo(UiContext::GoToRequest::Kind::Node, node);
        TipOf("ik.setup_in_nodes.tip");
    };
    if (stages.empty()) {
        if (keyed) {
            inNodes();
        } else {
            if (ImGui::Button(T("ik.setup.open")))
                OpenAdd(session, node);
            TipOf("ik.setup.open.tip");
        }
        ImGui::PopID();
        return false;
    }
    const edit::TimelineState& timeline = session.Timeline();
    const bool animation = keyed && edit::IsModelClip(document, model, timeline.clip) &&
                           !edit::IsGlobalLoop(document.clips[timeline.clip]);
    const bool playing = keyed && ctx_.app.Edit().TimelinePlaying();
    // The section of §3.2. Everything is read before anything is written: an
    // action is run once the section is drawn, since it may renumber nodes.
    const u32 stage = stages.front();
    const wem::Model& owner = document.models[model];
    const wem::NodeTree& tree = owner.nodes;
    const wem::PoseStage record = owner.poseStages[stage];
    const wem::IkTraits* traits = wem::IkTraitsOf(record.kind);
    const u32 goal = wem::IkGoalOf(tree, record);
    const u32 pole = wem::IkPoleOf(tree, record);
    const std::vector<u32> inner = wem::IkInnerOf(tree, record);
    const std::vector<u32> held = wem::IkHeldJoints(tree, record);
    // An Aim looks at its goal: no other kind stands in for it.
    const bool aims = traits && !traits->reaches;
    const f32 tolerance = edit::FitOptions{}.tolerance * edit::RigHeight(tree);
    std::function<void()> act;
    // A chain change's or kind change's refit: how far the limb's middle moved.
    const auto refitted = [&](const std::vector<edit::IkReport>& reports) {
        f32 worst = 0.0f;
        for (const edit::IkReport& report : reports)
            worst = std::max(worst, std::max(report.endMiss, report.lowerMiss));
        char line[256];
        i18n::Format(line, sizeof(line), "ik.refit", static_cast<int>(reports.size()),
                     static_cast<double>(worst));
        note_ = line;
        noteGeneration_ = session.Generation();
        noteStage_ = stage;
        noteClip_ = noteMs_ = ~0u;
    };
    // The stage's own settings written as they are let go.
    const auto write = [&](auto&& change) {
        act = [&, change] {
            wem::PoseStage changed = document.models[model].poseStages[stage];
            change(changed);
            session.Commit(edit::SetStage(document, model, stage, changed));
        };
    };

    // The End, and the kind with its length against the right edge: a combo
    // where it is set up, its name where it is keyed.
    const std::string end = record.driven.empty() ? std::string() : tree.nodes[record.driven.back()].name;
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(end.c_str());
    char kind[160];
    i18n::Format(kind, sizeof(kind), "ik.kind_bones", T(IkKindKey(record.kind)),
                 static_cast<int>(record.driven.size()) - 1);
    if (aims || keyed) {
        const char* name = aims ? T(IkKindKey(record.kind)) : kind;
        ImGui::SameLine(std::max(ImGui::GetCursorPosX(),
                                 ImGui::GetWindowContentRegionMax().x - ImGui::CalcTextSize(name).x));
        ImGui::TextDisabled("%s", name);
        TipOf(IkKindTipKey(record.kind));
    } else {
        const f32 comboWidth =
            ImGui::CalcTextSize(kind).x + ImGui::GetFrameHeight() + ImGui::GetStyle().FramePadding.x * 2.0f;
        ImGui::SameLine(std::max(ImGui::GetCursorPosX(), ImGui::GetWindowContentRegionMax().x - comboWidth));
        ImGui::SetNextItemWidth(comboWidth);
        if (ImGui::BeginCombo("##kind", kind)) {
            for (u32 k = 0; k < static_cast<u32>(wem::StageKind::Count); ++k) {
                const wem::StageKind each = static_cast<wem::StageKind>(k);
                const wem::IkTraits* row = wem::IkTraitsOf(each);
                if (!row || !row->reaches || !edit::StageKindOffered(session.Profile(), each))
                    continue;
                const bool fits = record.driven.size() >= row->minJoints && record.driven.size() <= row->maxJoints;
                ImGui::BeginDisabled(!fits);
                if (ImGui::Selectable(T(IkKindKey(each)), each == record.kind) && each != record.kind)
                    act = [&, each] {
                        std::vector<edit::IkReport> reports;
                        if (edit::SetIkKind(session, stage, each, T("ik.pole_name"), T("stages.goal"), T("ik.kind"),
                                            &reports))
                            refitted(reports);
                    };
                ImGui::EndDisabled();
                TipOf(IkKindTipKey(each));
            }
            ImGui::EndCombo();
        }
        TipOf("ik.kind.tip");
    }

    // FK ├──●┤ IK, ◆: the weight at the playhead, keyed there on release and
    // matched, so the limb does not move (§3.3).
    const f32 weight =
        animation ? edit::IkWeightAt(document, model, stage, timeline.clip, timeline.ms) : record.restWeight;
    const f32 spacing = ImGui::GetStyle().ItemSpacing.x;
    if (keyed) {
        if (!weightHeld_)
            weightDraft_ = weight;
        const wem::AnimChannel* channel = wem::StageWeightChannel(owner, record);
        bool keyHere = false;
        if (animation && channel) {
            const std::vector<u32> times = edit::KeyTimes(document, timeline.clip, channel->id);
            keyHere = std::find(times.begin(), times.end(), timeline.ms) != times.end();
        }
        const f32 mark = ImGui::GetFrameHeight();
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", T("ik.fk"));
        ImGui::SameLine();
        ImGui::SetNextItemWidth(
            std::max(ui::kSettingsFieldWidth * 0.5f,
                     ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(T("ik.ik")).x - mark - spacing * 2.0f));
        ImGui::BeginDisabled(!animation || playing);
        f32 percent = weightDraft_ * 100.0f;
        if (ui::SliderFloat("##weight", &percent, 0.0f, 100.0f, "%.0f %%", ImGuiSliderFlags_AlwaysClamp))
            weightDraft_ = percent / 100.0f;
        weightHeld_ = ImGui::IsItemActive();
        if (ImGui::IsItemDeactivatedAfterEdit() && std::fabs(weightDraft_ - weight) > 1e-4f) {
            const f32 value = weightDraft_;
            act = [&, value] {
                edit::IkReport report;
                if (!session.Commit(edit::SetIkWeight(document, model, stage, timeline.clip, timeline.ms, value, false,
                                                      true, &report)))
                    return;
                const f32 miss = std::max(report.endMiss, report.lowerMiss);
                note_.clear();
                if (miss > tolerance) {
                    char line[256];
                    std::snprintf(line, sizeof(line), T("ik.missed"), static_cast<double>(miss));
                    note_ = line;
                }
                noteGeneration_ = session.Generation();
                noteStage_ = stage;
                noteClip_ = timeline.clip;
                noteMs_ = timeline.ms;
            };
        }
        ImGui::EndDisabled();
        TipOf(animation ? "ik.weight.tip" : "ik.weight.no_animation");
        ImGui::SameLine();
        ImGui::TextDisabled("%s", T("ik.ik"));
        ImGui::SameLine();
        KeyMark(keyHere);
        TipOf(keyHere ? "ik.key_here.tip" : "ik.no_key_here.tip");
    } else {
        // Nodes sets IK up; each animation turns it on in Animations.
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ui::WrappedText(T("ik.nodes_note"));
        ImGui::PopStyleColor();
    }
    const bool noteShown = !note_.empty() && noteGeneration_ == session.Generation() && noteStage_ == stage &&
                           (noteClip_ == ~0u || (noteClip_ == timeline.clip && noteMs_ == timeline.ms));
    if (noteShown) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ui::WrappedText(note_.c_str());
        ImGui::PopStyleColor();
    }

    if (keyed) {
        // The instant switch, and Fit and Bake over the animations picked.
        const bool on = weight > 0.5f;
        ImGui::BeginDisabled(!animation || playing);
        if (ImGui::Button(T(on ? "ik.switch_fk" : "ik.switch_ik")))
            act = [&, on] { session.Commit(edit::SwitchIk(document, model, stage, timeline.clip, timeline.ms, !on)); };
        ImGui::EndDisabled();
        TipOf("ik.switch.tip");
        ImGui::SameLine();
        if (ImGui::Button(T("ik.fit"))) {
            stage_ = stage;
            bake_ = false;
            open_ = true;
        }
        TipOf("ik.fit.tip");
        ImGui::SameLine();
        if (ImGui::Button(T("ik.bake"))) {
            stage_ = stage;
            bake_ = true;
            open_ = true;
        }
        TipOf("ik.bake.tip");
    }

    // The goal and the pole, each a link that selects it; where it is set up,
    // a kind that reads a pole and has none offers one.
    const auto link = [&](const char* key, u32 control) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", T(key));
        ImGui::SameLine();
        ImGui::PushID(key);
        if (ImGui::TextLink(tree.nodes[control].name.c_str()))
            act = [&, control] { session.Selection().Set(control); };
        ImGui::PopID();
        TipOf("ik.link.tip");
    };
    // Beside the goal when it fits; a long name takes a line of its own.
    const auto beside = [&](f32 width) {
        if (goal == wem::kInvalidNode)
            return;
        ImGui::SameLine(0.0f, spacing * 3.0f);
        if (ImGui::GetContentRegionAvail().x < width)
            ImGui::NewLine();
    };
    if (goal != wem::kInvalidNode)
        link(aims ? "ik.aim.target" : "ik.goal", goal);
    if (pole != wem::kInvalidNode) {
        beside(ImGui::CalcTextSize(T("ik.pole")).x + spacing + ImGui::CalcTextSize(tree.nodes[pole].name.c_str()).x);
        link("ik.pole", pole);
    } else if (!keyed && traits && traits->pole) {
        beside(ImGui::CalcTextSize(T("ik.add_pole")).x + ImGui::GetStyle().FramePadding.x * 2.0f);
        if (ImGui::Button(T("ik.add_pole")))
            act = [&] { edit::AddIkPoleFitted(session, stage, T("ik.pole_name"), T("ik.add_pole")); };
        TipOf("ik.add_pole.tip");
    }
    // What turns the End (EDIT_MODE_IK_SOLVERS_DESIGN.md §15): its goal, keyed
    // as it comes to so the End plays as it did, or a Spline's curve.
    if (!keyed && traits && traits->endTurn) {
        const auto turn = [&](bool withGoal, bool alongCurve, const char* key) {
            act = [&, withGoal, alongCurve, key] {
                std::vector<edit::IkReport> reports;
                if (edit::SetIkEndTurn(session, stage, withGoal, alongCurve, T(key), &reports) && !reports.empty())
                    refitted(reports);
            };
        };
        bool orient = record.orient;
        if (ImGui::Checkbox(T("stages.orient"), &orient))
            turn(orient, record.alongCurve, "stages.orient");
        TipOf("stages.orient.tip");
        if (record.kind == wem::StageKind::SplineIk) {
            bool along = record.alongCurve;
            ImGui::BeginDisabled(!record.orient);
            if (ImGui::Checkbox(T("ik.along_curve"), &along))
                turn(record.orient, along, "ik.along_curve");
            ImGui::EndDisabled();
            TipOf("ik.along_curve.tip");
        }
    }
    // The controls along a chain (EDIT_MODE_IK_SOLVERS_DESIGN.md §4.5, §14.5):
    // how many, the goal counted, then each from the top of the chain down,
    // a Chain's with the joint it holds. Animations lists them to select.
    if (traits && traits->maxInner > 0 && record.driven.size() > 2) {
        const u32 has = static_cast<u32>(inner.size()) + 1;
        const u32 most = std::min<u32>(traits->maxInner + 1u, static_cast<u32>(record.driven.size()) - 1u);
        const auto hold = [&](std::vector<u32> holds) {
            std::vector<edit::IkReport> reports;
            if (edit::SetIkControls(session, stage, holds, T("stages.goal"), T("ik.controls"), &reports))
                refitted(reports);
        };
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(T("ik.controls"));
        // No count to choose where the kind has one (a Rope).
        if (!keyed && traits->minInner < traits->maxInner) {
            ImGui::SameLine();
            ImGui::SetNextItemWidth(ImGui::GetFrameHeight() * 3.0f);
            if (ImGui::BeginCombo("##controls", std::to_string(has).c_str())) {
                for (u32 c = traits->minInner + 1u; c <= most; ++c)
                    if (ImGui::Selectable(std::to_string(c).c_str(), c == has) && c != has)
                        act = [&, hold, c] { hold(wem::SpreadHolds(tree, record.driven, c - 1)); };
                ImGui::EndCombo();
            }
            TipOf(traits->holdsJoints ? "ik.controls.tip" : "ik.controls.curve.tip");
        }
        for (u32 k = 0; k < inner.size() && (k < held.size() || !traits->holdsJoints); ++k) {
            ImGui::PushID(static_cast<int>(k));
            ImGui::AlignTextToFramePadding();
            if (ImGui::TextLink(tree.nodes[inner[k]].name.c_str()))
                act = [&, control = inner[k]] { session.Selection().Set(control); };
            TipOf("ik.link.tip");
            // A curve's point holds no joint to choose.
            if (keyed || !traits->holdsJoints) {
                ImGui::PopID();
                continue;
            }
            ImGui::SameLine();
            if (ImGui::GetContentRegionAvail().x < ui::kSettingsFieldWidth * 0.5f)
                ImGui::NewLine();
            // The joints between the controls on either side of it.
            const u32 from = k > 0 ? held[k - 1] + 1 : 1;
            const u32 to = k + 1 < held.size() ? held[k + 1] : static_cast<u32>(record.driven.size()) - 1;
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::BeginDisabled(to < from + 2);
            if (ImGui::BeginCombo("##joint", tree.nodes[record.driven[held[k]]].name.c_str())) {
                for (u32 j = from; j < to; ++j) {
                    ImGui::PushID(static_cast<int>(j));
                    if (ImGui::Selectable(tree.nodes[record.driven[j]].name.c_str(), j == held[k]) && j != held[k])
                        act = [&, hold, k, j] {
                            std::vector<u32> holds = held;
                            holds[k] = j;
                            hold(std::move(holds));
                        };
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
            ImGui::EndDisabled();
            TipOf("ik.controls.joint.tip");
            ImGui::PopID();
        }
    }
    if (keyed) {
        inNodes();
        ImGui::PopID();
        if (!act)
            return false;
        act();
        return true;
    }

    // Each bending joint's stiffness (§6.2), past a limb's two bones or along
    // a Chain that keeps its pose.
    if (StiffnessShown(record.kind, record.driven.size())) {
        if (!stiffHeld_)
            stiffDraft_ = JointStiffness(tree, record.kind, record.driven, record.jointStiffness);
        bool heldNow = false;
        if (StiffnessRows(tree, record.driven, stiffDraft_, heldNow))
            write([values = stiffDraft_](wem::PoseStage& changed) { changed.jointStiffness = values; });
        stiffHeld_ = heldNow;
    }
    // How the chain gives and its physics, written when a way is picked or a
    // slider is let go.
    {
        wem::IkPhysics give = record.give;
        if (giveHeld_) {
            give.stretchMost = giveDraft_[0];
            give.stiffness = giveDraft_[1];
            give.damping = giveDraft_[2];
            give.gravity = giveDraft_[3];
        }
        bool heldNow = false;
        if (GiveRows(give, heldNow))
            write([give](wem::PoseStage& changed) { changed.give = give; });
        giveDraft_[0] = give.stretchMost;
        giveDraft_[1] = give.stiffness;
        giveDraft_[2] = give.damping;
        giveDraft_[3] = give.gravity;
        giveHeld_ = heldNow;
    }
    // An Aim's limit, and each joint's share of the turn, top first.
    if (aims) {
        if (!aimHeld_) {
            aimLimitDraft_ = record.aimLimit;
            aimDraft_ = record.jointStiffness;
        }
        bool heldNow = false;
        if (AimRows(tree, record.driven, aimLimitDraft_, aimDraft_, heldNow))
            write([limit = aimLimitDraft_, values = aimDraft_](wem::PoseStage& changed) {
                changed.aimLimit = limit;
                changed.jointStiffness = values;
            });
        aimHeld_ = heldNow;
    }

    // How far up the chain runs (§6.1), nearest the End first.
    const std::vector<u32> tops = edit::IkChainTops(document, model, stage);
    const u32 top = record.driven.empty() ? wem::kInvalidNode : record.driven.front();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(T("ik.chain_from"));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::BeginDisabled(tops.size() < 2);
    if (ImGui::BeginCombo("##chain", top < tree.size() ? tree.nodes[top].name.c_str() : "")) {
        for (const u32 each : tops) {
            ImGui::PushID(static_cast<int>(each));
            if (ImGui::Selectable(tree.nodes[each].name.c_str(), each == top) && each != top)
                act = [&, each] {
                    std::vector<edit::IkReport> reports;
                    if (edit::SetIkChain(session, stage, each, T("stages.goal"), T("ik.chain_from"), &reports))
                        refitted(reports);
                };
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
    TipOf("ik.chain_from.tip");

    // A goal or pole made before the rig had a role for it is a plain helper,
    // and goes into every exported file (EDIT_MODE_ANIMATION_NEXT_PLAN.md K2).
    std::vector<std::pair<u32, wem::RigRole>> plain;
    for (usize t = 0; t < record.targets.size(); ++t)
        if (record.targets[t] < tree.size() && !wem::IsAuthoringNode(tree.nodes[record.targets[t]]))
            // A control that holds a joint is a goal, as the End's is.
            plain.emplace_back(record.targets[t],
                               t == 1 && traits && traits->pole ? wem::RigRole::Pole : wem::RigRole::Goal);
    if (!plain.empty()) {
        form_kit::Note("stages.goal_written");
        if (ImGui::Button(T("stages.goal_written.fix")))
            act = [&, plain] {
                session.BeginGroup(T("stages.goal_written.fix"));
                for (const auto& [control, role] : plain)
                    session.Commit(edit::SetRig(document.models[model], std::span<const u32>(&control, 1),
                                                edit::RigField::Role, static_cast<u32>(role)));
                session.EndGroup();
            };
        TipOf("stages.goal_written.fix.tip");
    }
    // A stage a file already holds is on wherever nothing keys its weight.
    if (record.restWeight > 0.0f) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ui::WrappedText(T("ik.old_stage"));
        ImGui::PopStyleColor();
        if (ImGui::Button(T("ik.use_switch")))
            act = [&] { edit::UseIkSwitch(session, stage, T("ik.use_switch")); };
        TipOf("ik.use_switch.tip");
    }
    if (ImGui::Button(T("ik.remove")))
        act = [&] { edit::RemoveIk(session, stage, T("ik.remove")); };
    TipOf("ik.remove.tip");
    ImGui::PopID();
    if (!act)
        return false;
    act();
    return true;
}

bool GiveRows(wem::IkPhysics& give, bool& editing) {
    static constexpr const char* kWays[] = {"ik.give.rigid", "ik.give.stretch", "ik.give.spring"};
    static constexpr const char* kWayTips[] = {"ik.give.rigid.tip", "ik.give.stretch.tip", "ik.give.spring.tip"};
    bool write = false;
    ImGui::PushID("give");
    const u32 way = std::min<u32>(static_cast<u32>(give.mode), 2u);
    ImGui::SetNextItemWidth(ui::kSettingsFieldWidth);
    if (ImGui::BeginCombo(T("ik.give"), T(kWays[way]))) {
        for (u32 k = 0; k < 3; ++k) {
            if (ImGui::Selectable(T(kWays[k]), k == way) && k != way) {
                give.mode = static_cast<wem::IkGive>(k);
                write = true;
            }
            TipOf(kWayTips[k]);
        }
        ImGui::EndCombo();
    }
    TipOf(kWayTips[way]);
    const auto slider = [&](const char* key, const char* tip, f32& value, f32 most, const char* format) {
        ImGui::SetNextItemWidth(ui::kSettingsFieldWidth);
        const bool moved = ui::SliderFloat(T(key), &value, 0.0f, most, format, ImGuiSliderFlags_AlwaysClamp);
        editing |= ImGui::IsItemActive();
        write |= ImGui::IsItemDeactivatedAfterEdit();
        TipOf(tip);
        return moved;
    };
    if (give.mode != wem::IkGive::Rigid) {
        f32 percent = (give.stretchMost - 1.0f) * 100.0f;
        if (slider("ik.give.stretch_most", "ik.give.stretch_most.tip", percent, 200.0f, "+%.0f %%"))
            give.stretchMost = 1.0f + percent / 100.0f;
    }
    if (give.mode == wem::IkGive::Spring) {
        slider("stages.stiffness", "ik.give.stiffness.tip", give.stiffness, 1.0f, "%.2f");
        slider("stages.damping", "ik.give.damping.tip", give.damping, 1.0f, "%.2f");
        slider("ik.give.weight", "ik.give.weight.tip", give.gravity, 4.0f, "%.2f");
        form_kit::Note("ik.give.spring.note");
    }
    ImGui::PopID();
    return write;
}

struct IkSection::AddWindow {
    /// The joint it was opened on, and the document's serial then: an edit
    /// under it may renumber what it names.
    u32 node = wem::kInvalidNode;
    u64 serial = 0;
    wem::StageKind best = wem::StageKind::LimbIk;
    edit::IkSetup setup;
    bool open = false;
    /// *Turn on in every animation* and how its fit keys, kept from one
    /// opening to the next.
    bool everywhere = false;
    int keys = 0;
};

void IkSection::OpenAdd(edit::EditSession& session, u32 node) {
    std::optional<edit::IkSetup> best = edit::BestIkSetup(session.Document(), session.ModelIndex(), node);
    if (!best)
        return;
    if (!add_)
        add_ = std::make_unique<AddWindow>();
    add_->node = node;
    add_->serial = session.Serial();
    add_->best = best->kind;
    add_->setup = std::move(*best);
    add_->open = true;
}

void IkSection::BuildAddWindow(edit::EditSession& session) {
    if (!add_)
        return;
    AddWindow& add = *add_;
    if (std::exchange(add.open, false))
        ImGui::OpenPopup("##ikadd");
    if (!ImGui::BeginPopupModal("##ikadd", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        return;
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    edit::IkSetup& setup = add.setup;
    if (add.serial != session.Serial() || model >= document.models.size() || setup.chain.empty() ||
        setup.chain.back() >= document.models[model].nodes.size()) {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    const wem::NodeTree& tree = document.models[model].nodes;
    const wem::IkTraits& traits = *wem::IkTraitsOf(setup.kind);
    const u32 end = setup.chain.back();
    const f32 width = ui::kSettingsFieldWidth * 2.0f;
    const auto note = [&](const char* text) {
        ui::WrappedTextDisabled(text, ImGui::GetCursorPosX() + width);
    };
    // What is picked is applied once the window is drawn.
    std::optional<wem::StageKind> kind;
    std::optional<u32> top;
    std::optional<u32> count;
    std::optional<std::pair<u32, u32>> holds;
    bool editing = false;

    ImGui::TextUnformatted(T("ik.setup.title"));
    ImGui::TextDisabled("%s", tree.nodes[end].name.c_str());

    // The kinds, the best match picked as the window opens.
    ImGui::SeparatorText(T("ik.setup.kind"));
    for (const wem::StageKind each : kAddKinds) {
        if (!edit::StageKindOffered(session.Profile(), each))
            continue;
        const bool can = each == setup.kind || edit::IkSetupFor(document, model, add.node, each).has_value();
        ImGui::BeginDisabled(!can);
        if (ImGui::RadioButton(T(IkKindKey(each)), each == setup.kind) && each != setup.kind)
            kind = each;
        ImGui::EndDisabled();
        TipOf(can ? IkKindTipKey(each) : "ik.setup.kind_none.tip");
        if (each == add.best) {
            ImGui::SameLine();
            ImGui::TextDisabled("%s", T("ik.setup.best"));
        }
    }
    note(T(IkKindTipKey(setup.kind)));

    // Its settings: from where its chain runs, through which joints, its
    // controls and what its kind reads.
    ImGui::SeparatorText(T("ik.setup.settings"));
    const std::vector<u32> tops = edit::IkTopsFor(document, model, end, setup.kind);
    ImGui::SetNextItemWidth(ui::kSettingsFieldWidth);
    ImGui::BeginDisabled(tops.size() < 2);
    if (ImGui::BeginCombo(T("ik.chain_from"), tree.nodes[setup.chain.front()].name.c_str())) {
        for (const u32 each : tops) {
            ImGui::PushID(static_cast<int>(each));
            if (ImGui::Selectable(tree.nodes[each].name.c_str(), each == setup.chain.front()) &&
                each != setup.chain.front())
                top = each;
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
    TipOf("ik.setup.chain_from.tip");
    note(ChainNames(tree, setup.chain).c_str());

    // Its controls: how many, the goal counted, and the joint each holds.
    if (traits.maxInner > 0 && setup.chain.size() > 2) {
        const u32 has = static_cast<u32>(setup.holds.size()) + 1;
        const u32 most = std::min<u32>(traits.maxInner + 1u, static_cast<u32>(setup.chain.size()) - 1u);
        ImGui::SetNextItemWidth(ImGui::GetFrameHeight() * 3.0f);
        ImGui::BeginDisabled(traits.minInner + 1u >= most);
        if (ImGui::BeginCombo(T("ik.controls"), std::to_string(has).c_str())) {
            for (u32 c = traits.minInner + 1u; c <= most; ++c)
                if (ImGui::Selectable(std::to_string(c).c_str(), c == has) && c != has)
                    count = c;
            ImGui::EndCombo();
        }
        ImGui::EndDisabled();
        TipOf(traits.holdsJoints ? "ik.setup.controls.tip" : "ik.setup.controls.curve.tip");
        for (u32 k = 0; traits.holdsJoints && k < setup.holds.size(); ++k) {
            ImGui::PushID(static_cast<int>(k));
            // The joints between the controls on either side of it.
            const u32 from = k > 0 ? setup.holds[k - 1] + 1 : 1;
            const u32 to =
                k + 1 < setup.holds.size() ? setup.holds[k + 1] : static_cast<u32>(setup.chain.size()) - 1;
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("%s %u", T("ik.setup.control"), k + 1);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(ui::kSettingsFieldWidth);
            ImGui::BeginDisabled(to < from + 2);
            if (ImGui::BeginCombo("##joint", tree.nodes[setup.chain[setup.holds[k]]].name.c_str())) {
                for (u32 j = from; j < to; ++j) {
                    ImGui::PushID(static_cast<int>(j));
                    if (ImGui::Selectable(tree.nodes[setup.chain[j]].name.c_str(), j == setup.holds[k]) &&
                        j != setup.holds[k])
                        holds = std::make_pair(k, j);
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
            ImGui::EndDisabled();
            TipOf("ik.setup.control.tip");
            ImGui::PopID();
        }
    }
    if (traits.pole) {
        ImGui::Checkbox(T("ik.pole"), &setup.pole);
        TipOf("ik.setup.pole.tip");
    }
    if (traits.endTurn) {
        ImGui::Checkbox(T("stages.orient"), &setup.orient);
        TipOf("stages.orient.tip");
        if (setup.kind == wem::StageKind::SplineIk) {
            ImGui::BeginDisabled(!setup.orient);
            ImGui::Checkbox(T("ik.along_curve"), &setup.alongCurve);
            ImGui::EndDisabled();
            TipOf("ik.along_curve.tip");
        }
    }
    // Set only once a slider moves, so a stage set up untouched is the kind's
    // own.
    if (StiffnessShown(setup.kind, setup.chain.size())) {
        std::vector<f32> stiffness = JointStiffness(tree, setup.kind, setup.chain, setup.jointStiffness);
        const std::vector<f32> was = stiffness;
        StiffnessRows(tree, setup.chain, stiffness, editing);
        if (stiffness != was)
            setup.jointStiffness = std::move(stiffness);
    }
    GiveRows(setup.give, editing);
    if (!traits.reaches)
        AimRows(tree, setup.chain, setup.aimLimit, setup.jointStiffness, editing);

    // IK fitted and on in every animation, or off in each until Animations
    // turns it on.
    const std::vector<u32> animations = AnimationsOf(document, model);
    const bool everywhere = add.everywhere && !animations.empty();
    ImGui::Separator();
    ImGui::BeginDisabled(animations.empty());
    ImGui::Checkbox(T("ik.setup.on_everywhere"), &add.everywhere);
    ImGui::EndDisabled();
    TipOf("ik.setup.on_everywhere.tip");
    if (everywhere) {
        ImGui::Indent();
        ImGui::RadioButton(T("ik.keys.fewest"), &add.keys, 0);
        TipOf("ik.keys.fewest.tip");
        ImGui::SameLine();
        ImGui::RadioButton(T("ik.keys.animation"), &add.keys, 1);
        TipOf("ik.keys.animation.tip");
        ImGui::Unindent();
    }

    ImGui::Separator();
    note(T(everywhere ? "ik.setup.note_on" : "ik.setup.note"));
    if (ImGui::Button(T("ik.setup.add"), ImVec2(ui::kDialogButtonWidth, 0.0f))) {
        const char* goalName = T(traits.reaches ? "stages.goal" : "ik.aim.target_name");
        if (everywhere) {
            edit::FitOptions options;
            options.keys = add.keys == 1 ? edit::FitKeys::AsAnimation : edit::FitKeys::Fewest;
            std::vector<edit::IkReport> reports;
            if (const std::optional<u32> made = edit::AddIkFitted(session, setup, animations, goalName,
                                                                  T("ik.pole_name"), T("ik.setup.title"), options,
                                                                  &reports)) {
                // What the fit left, under the new stage in Nodes.
                f32 worst = 0.0f;
                for (const edit::IkReport& report : reports)
                    worst = std::max(worst, std::max(report.endMiss, report.lowerMiss));
                char line[256];
                i18n::Format(line, sizeof(line), "ik.setup.fitted",
                             static_cast<int>(reports.size()), static_cast<double>(worst));
                note_ = line;
                noteGeneration_ = session.Generation();
                noteStage_ = *made;
                noteClip_ = noteMs_ = ~0u;
            }
        } else {
            session.Commit(edit::AddIk(document, model, setup, goalName, T("ik.pole_name")));
        }
        ImGui::CloseCurrentPopup();
    }
    TipOf("ik.setup.add.tip");
    ImGui::SameLine();
    if (ImGui::Button(T("app.cancel"), ImVec2(ui::kDialogCancelWidth, 0.0f)))
        ImGui::CloseCurrentPopup();

    if (kind) {
        if (std::optional<edit::IkSetup> fresh = edit::IkSetupFor(document, model, add.node, *kind))
            setup = std::move(*fresh);
    } else if (top) {
        setup = edit::IkSetupFrom(document, model, std::move(setup), *top);
    } else if (count) {
        if (traits.holdsJoints)
            setup.holds = wem::SpreadHolds(tree, setup.chain, *count - 1u);
        else
            setup.holds.assign(*count - 1u, 0u);
    } else if (holds) {
        setup.holds[holds->first] = holds->second;
    }
    ImGui::EndPopup();
}

void IkSection::BuildWindow(edit::EditSession& session) {
    BuildAddWindow(session);
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const std::vector<u32> animations = AnimationsOf(document, model);
    if (std::exchange(open_, false)) {
        picked_.assign(document.clips.size(), 0);
        for (const u32 c : animations)
            picked_[c] = 1;
        report_.clear();
        remove_ = false;
        ImGui::OpenPopup("##ikfit");
    }
    if (!ImGui::BeginPopupModal("##ikfit", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        return;
    const std::vector<wem::PoseStage>& stages = document.models[model].poseStages;
    if (stage_ >= stages.size() || !wem::IkTraitsOf(stages[stage_].kind)) {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    picked_.resize(document.clips.size(), 0);
    ImGui::TextUnformatted(T(bake_ ? "ik.bake.title" : "ik.fit.title"));
    ImGui::TextDisabled("%s", stages[stage_].name.c_str());
    ImGui::SetNextItemWidth(ui::kSettingsFieldWidth);
    ImGui::InputTextWithHint("##ikfilter", T("ik.filter"), &filter_);
    std::vector<u32> shown;
    for (const u32 c : animations)
        if (Contains(document.clips[c].name, filter_))
            shown.push_back(c);
    if (ImGui::Button(T("ik.all_shown")))
        for (const u32 c : shown)
            picked_[c] = 1;
    ImGui::SameLine();
    if (ImGui::Button(T("ik.none_shown")))
        for (const u32 c : shown)
            picked_[c] = 0;
    // Each animation, with what the last dry run left in it.
    ImGui::BeginChild("##ikclips", ImVec2(ui::kSettingsFieldWidth * 2.0f, ImGui::GetTextLineHeightWithSpacing() * 8.0f),
                      ImGuiChildFlags_Borders);
    for (const u32 c : shown) {
        bool picked = picked_[c] != 0;
        ImGui::PushID(static_cast<int>(c));
        if (ImGui::Checkbox(document.clips[c].name.c_str(), &picked))
            picked_[c] = picked ? 1 : 0;
        for (const edit::IkReport& report : report_)
            if (report.clip == c) {
                ImGui::SameLine();
                const std::string text = i18n::Formatted(
                    "ik.miss", static_cast<double>(std::max(report.endMiss, report.lowerMiss)),
                    static_cast<int>(report.keys));
                ImGui::TextDisabled("%s", text.c_str());
            }
        ImGui::PopID();
    }
    ImGui::EndChild();
    ImGui::RadioButton(T("ik.keys.fewest"), &keys_, 0);
    TipOf("ik.keys.fewest.tip");
    ImGui::SameLine();
    ImGui::RadioButton(T("ik.keys.animation"), &keys_, 1);
    TipOf("ik.keys.animation.tip");
    std::vector<u32> picked;
    for (const u32 c : animations)
        if (picked_[c])
            picked.push_back(c);
    const bool every = picked.size() == animations.size();
    if (bake_) {
        ImGui::BeginDisabled(!every);
        ImGui::Checkbox(T("ik.bake.remove"), &remove_);
        ImGui::EndDisabled();
        TipOf("ik.bake.remove.tip");
    }
    edit::FitOptions options;
    options.keys = keys_ == 1 ? edit::FitKeys::AsAnimation : edit::FitKeys::Fewest;
    const u32 one[] = {stage_};
    ImGui::BeginDisabled(picked.empty());
    if (ImGui::Button(T("ik.dry_run"))) {
        // On a copy: what Apply would leave, with nothing written.
        wem::Document scratch = document;
        report_.clear();
        if (bake_)
            edit::BakeIkToBones(scratch, model, one, picked, options, &report_);
        else
            edit::FitIkGoals(scratch, model, one, picked, options, &report_);
    }
    TipOf("ik.dry_run.tip");
    ImGui::Separator();
    if (ImGui::Button(T(bake_ ? "ik.bake" : "ik.fit"), ImVec2(ui::kDialogButtonWidth, 0.0f))) {
        session.BeginGroup(T(bake_ ? "ik.bake" : "ik.fit"));
        report_.clear();
        if (bake_) {
            const std::vector<u32> controls = stages[stage_].targets;
            session.Commit(edit::BakeIkToBones(document, model, one, picked, options, &report_));
            if (remove_ && every) {
                session.Commit(edit::RemoveStage(document, model, stage_));
                std::vector<u32> nodes;
                for (const u32 n : controls)
                    if (n < document.models[model].nodes.size() &&
                        wem::IsAuthoringRole(document.models[model].nodes.nodes[n].rig.role))
                        nodes.push_back(n);
                if (!nodes.empty())
                    session.Commit(edit::RemoveNodes(document, model, nodes));
            }
        } else {
            session.Commit(edit::FitIkGoals(document, model, one, picked, options, &report_));
        }
        session.EndGroup();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button(T("app.cancel"), ImVec2(ui::kDialogCancelWidth, 0.0f)))
        ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

} // namespace whiteout::flakes

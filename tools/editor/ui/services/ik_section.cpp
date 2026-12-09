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
#include "edit/timeline_state.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "ui/form_kit.h"
#include "ui/ui_context.h"
#include "ui/ui_metrics.h"

#include <whiteout/models/wem/anim/ik_kinds.h>
#include <whiteout/models/wem/anim/stages.h>
#include <whiteout/models/wem/rigging/record.h>

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <functional>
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

} // namespace

IkSection::IkSection(UiContext& ctx, Host host) : ctx_(ctx), host_(host) {}

IkSection::~IkSection() = default;

bool IkSection::Build(edit::EditSession& session, u32 node) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const std::vector<u32> stages = edit::IkStagesOf(document, model, node);
    const bool canIk = stages.empty() && edit::CanAddIk(document, model, node);
    const bool canAim = stages.empty() && edit::CanAddAim(document, model, node);
    if (stages.empty() && !canIk && !canAim)
        return false;
    ImGui::SeparatorText(T("ik.title"));
    ImGui::PushID("ik");
    // Nodes has no playhead: what is keyed per animation is Animations'.
    const bool keyed = host_ == Host::Animations;
    const edit::TimelineState& timeline = session.Timeline();
    const bool animation = keyed && edit::IsModelClip(document, model, timeline.clip) &&
                           !edit::IsGlobalLoop(document.clips[timeline.clip]);
    const bool playing = keyed && ctx_.app.Edit().TimelinePlaying();
    if (stages.empty()) {
        // A joint with no stage: its controls made, IK turned on in the
        // animation being edited and fitted there, so nothing moves
        // (EDIT_MODE_LIMB_IK_DESIGN.md §3.1). Every other animation stays FK.
        // Added in Nodes, it is off in every animation.
        bool added = false;
        const auto fit = [&] {
            const std::vector<u32> made = edit::IkStagesOf(document, model, node);
            if (!made.empty() && animation)
                session.Commit(edit::FitIkGoals(document, model, std::span<const u32>(&made.back(), 1),
                                                std::span<const u32>(&timeline.clip, 1), {}));
        };
        if (canIk) {
            if (ImGui::Button(T("ik.add"))) {
                session.BeginGroup(T("ik.add"));
                if (session.Commit(edit::AddIkForLimb(document, model, node, T("stages.goal"), T("ik.pole_name"))))
                    fit();
                session.EndGroup();
                added = true;
            }
            TipOf(keyed ? "ik.add.tip" : "ik.add.nodes_tip");
        }
        if (canAim) {
            if (canIk)
                ImGui::SameLine();
            if (ImGui::Button(T("ik.aim.add"))) {
                session.BeginGroup(T("ik.aim.add"));
                if (session.Commit(edit::AddAim(document, model, node, T("ik.aim.target_name"))))
                    fit();
                session.EndGroup();
                added = true;
            }
            TipOf(keyed ? "ik.aim.add.tip" : "ik.aim.add.nodes_tip");
        }
        ImGui::PopID();
        return added;
    }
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
        std::snprintf(line, sizeof(line), T("ik.refit"), static_cast<int>(reports.size()), static_cast<double>(worst));
        note_ = line;
        noteGeneration_ = session.Generation();
        noteStage_ = stage;
        noteClip_ = noteMs_ = ~0u;
    };

    // The End, and the kind with its length against the right edge.
    const std::string end = record.driven.empty() ? std::string() : tree.nodes[record.driven.back()].name;
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(end.c_str());
    char kind[160];
    std::snprintf(kind, sizeof(kind), T("ik.kind_bones"), T(IkKindKey(record.kind)),
                  static_cast<int>(record.driven.size()) - 1);
    if (aims) {
        const char* name = T(IkKindKey(record.kind));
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
        if (ImGui::SliderFloat("##weight", &percent, 0.0f, 100.0f, "%.0f %%", ImGuiSliderFlags_AlwaysClamp))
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
        ImGui::TextWrapped("%s", T("ik.nodes_note"));
        ImGui::PopStyleColor();
    }
    const bool noteShown = !note_.empty() && noteGeneration_ == session.Generation() && noteStage_ == stage &&
                           (noteClip_ == ~0u || (noteClip_ == timeline.clip && noteMs_ == timeline.ms));
    if (noteShown) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", note_.c_str());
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

    // The goal and the pole, each a link that selects it; a kind that reads a
    // pole and has none offers one.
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
    } else if (traits && traits->pole) {
        beside(ImGui::CalcTextSize(T("ik.add_pole")).x + ImGui::GetStyle().FramePadding.x * 2.0f);
        if (ImGui::Button(T("ik.add_pole")))
            act = [&] { edit::AddIkPoleFitted(session, stage, T("ik.pole_name"), T("ik.add_pole")); };
        TipOf("ik.add_pole.tip");
    }
    // What turns the End (EDIT_MODE_IK_SOLVERS_DESIGN.md §15): its goal, keyed
    // as it comes to so the End plays as it did, or a Spline's curve.
    if (traits && traits->endTurn) {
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
    // a Chain's with the joint it holds.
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
        if (traits->minInner < traits->maxInner) {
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
            if (!traits->holdsJoints) {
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
    // An Aim's limit, and each joint's share of the turn, top first: the
    // stage's own settings, written when a slider is let go.
    if (aims) {
        if (!aimHeld_) {
            aimDraft_.assign(std::max<usize>(record.driven.size(), 1), 1.0f);
            aimDraft_[0] = record.aimLimit;
            for (usize j = 0; j + 1 < record.driven.size(); ++j)
                aimDraft_[j + 1] = 1.0f - (j < record.jointStiffness.size() ? record.jointStiffness[j] : 0.0f);
        }
        aimDraft_.resize(std::max<usize>(record.driven.size(), 1), 1.0f);
        bool heldNow = false;
        const auto settle = [&] {
            heldNow |= ImGui::IsItemActive();
            if (ImGui::IsItemDeactivatedAfterEdit())
                act = [&] {
                    wem::PoseStage changed = document.models[model].poseStages[stage];
                    changed.aimLimit = aimDraft_[0];
                    changed.jointStiffness.assign(changed.driven.size() - 1, 0.0f);
                    for (usize j = 0; j < changed.jointStiffness.size() && j + 1 < aimDraft_.size(); ++j)
                        changed.jointStiffness[j] = 1.0f - aimDraft_[j + 1];
                    session.Commit(edit::SetStage(document, model, stage, changed));
                };
        };
        ImGui::SetNextItemWidth(ui::kSettingsFieldWidth);
        ImGui::SliderFloat(T("ik.aim.limit"), &aimDraft_[0], 0.0f, 180.0f, "%.0f\xC2\xB0", ImGuiSliderFlags_AlwaysClamp);
        settle();
        TipOf("ik.aim.limit.tip");
        if (record.driven.size() > 1)
            ImGui::TextDisabled("%s", T("ik.aim.share"));
        for (usize j = 0; j + 1 < record.driven.size(); ++j) {
            ImGui::PushID(static_cast<int>(j));
            f32 percent = aimDraft_[j + 1] * 100.0f;
            ImGui::SetNextItemWidth(ui::kSettingsFieldWidth);
            if (ImGui::SliderFloat(tree.nodes[record.driven[j]].name.c_str(), &percent, 0.0f, 100.0f, "%.0f %%",
                                   ImGuiSliderFlags_AlwaysClamp))
                aimDraft_[j + 1] = percent / 100.0f;
            settle();
            TipOf("ik.aim.share.tip");
            ImGui::PopID();
        }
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

    // A stage a file already holds is on wherever nothing keys its weight.
    if (record.restWeight > 0.0f) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", T("ik.old_stage"));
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

void IkSection::BuildWindow(edit::EditSession& session) {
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
                ImGui::TextDisabled(T("ik.miss"), static_cast<double>(std::max(report.endMiss, report.lowerMiss)),
                                    static_cast<int>(report.keys));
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

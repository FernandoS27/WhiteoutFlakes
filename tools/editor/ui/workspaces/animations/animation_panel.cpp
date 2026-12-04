#include "ui/workspaces/animations/animation_panel.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/anim_events.h"
#include "edit/anim_mix.h"
#include "edit/anim_pose.h"
#include "edit/anim_sample.h"
#include "edit/auto_ik.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/node_edits.h"
#include "edit/pose_library.h"
#include "edit/pose_stage_edits.h"
#include "edit/timeline_state.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "ui/form_kit.h"
#include "ui/services/curve_editor.h"
#include "ui/services/key_properties.h"
#include "ui/services/node_panel.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"
#include "ui/widgets.h"
#include "ui/workspace_layout.h"

#include <whiteout/models/wem/anim/ik_kinds.h>
#include <whiteout/models/wem/anim/stages.h>
#include <whiteout/models/wem/rigging/limbs.h>
#include <whiteout/models/wem/skinning/mirror.h>

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <functional>
#include <optional>
#include <cstdlib>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

using form_kit::T;

bool IsTransform(const wem::TrackTarget& target) {
    return target.kind == wem::TrackTarget::Kind::Node &&
           (target.channel == wem::Channel::Translation || target.channel == wem::Channel::Rotation ||
            target.channel == wem::Channel::Scale);
}

/// The first clip of @p model that keys @p channel: its clock (ANIM §1.4).
u32 ClockOf(const wem::Document& document, u32 model, u32 channel) {
    for (u32 c = 0; c < document.clips.size(); ++c) {
        if (document.clips[c].model != model)
            continue;
        const wem::SubTrack* track = edit::FindSubTrack(document.clips[c], channel);
        if (track && !track->times.empty())
            return c;
    }
    return wem::kInvalidIndex;
}

/// The animations that key @p channel, with their key counts: "Stand (4),
/// Walk (2)".
std::string KeyedIn(const wem::Document& document, u32 model, u32 channel) {
    std::string out;
    for (u32 c = 0; c < document.clips.size(); ++c) {
        const wem::Clip& clip = document.clips[c];
        const wem::SubTrack* track = clip.model == model ? edit::FindSubTrack(clip, channel) : nullptr;
        if (!track || track->times.empty())
            continue;
        const usize keys = edit::IsGlobalLoop(clip) ? track->times.size() : edit::KeyTimes(document, c, channel).size();
        if (!out.empty())
            out += ", ";
        out += clip.name + " (" + std::to_string(keys) + ")";
    }
    return out;
}

/// ◆ n: a key's diamond, drawn, and the count beside it.
void KeyCount(usize keys) {
    const f32 h = ImGui::GetTextLineHeight();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const f32 r = h * 0.28f;
    const ImVec2 c(at.x + r, at.y + ImGui::GetFrameHeight() * 0.5f);
    ImGui::GetWindowDrawList()->AddQuadFilled(ImVec2(c.x, c.y - r), ImVec2(c.x + r, c.y), ImVec2(c.x, c.y + r),
                                              ImVec2(c.x - r, c.y), ImGui::GetColorU32(ImGuiCol_Text));
    ImGui::Dummy(ImVec2(r * 2.0f + ImGui::GetStyle().ItemInnerSpacing.x, ImGui::GetFrameHeight()));
    ImGui::SameLine(0.0f, 0.0f);
    ImGui::AlignTextToFramePadding();
    ImGui::Text("%zu", keys);
}

} // namespace

AnimationPanel::AnimationPanel(UiContext& ctx, KeyProperties& keyProperties, CurveEditor& curveEditor)
    : ctx_(ctx), keyProperties_(keyProperties), curveEditor_(curveEditor) {}

void AnimationPanel::Build() {
    const DocumentState& state = ctx_.app.Documents().ActiveState();
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (state.mode != ViewerMode::Edit || state.workspace != Workspace::Animations || !state.edit || !session) {
        gesture_ = false;
        return;
    }
    // A gesture begun on another document's buffer is not this one's to end.
    if (gesture_ && session != gestureSession_)
        gesture_ = false;
    // A change can arrive with no field left active to close its gesture.
    if (gesture_ && !ImGui::IsAnyItemActive())
        EndValue(*session);

    // The inspector's frame, placed as it places itself (ui/workspace_layout.h).
    if (ui::BeginSidePanel(ctx_.app, Workspace::Animations, T("animations.panel.title"))) {
        const edit::NodeSelection& selection = session->Selection();
        if (selection.Empty() || selection.Count() > 1) {
            // No node, or several: the Curve Editor still opens, on every
            // track or on those nodes' (CURVE §2.1).
            if (selection.Empty()) {
                ImGui::TextWrapped("%s", T("animpanel.no_selection"));
            } else {
                char line[160];
                std::snprintf(line, sizeof(line), T("animpanel.many"), static_cast<int>(selection.Count()));
                ImGui::TextWrapped("%s", line);
            }
            if (ImGui::Button(T("animpanel.curve_editor")))
                curveEditor_.OpenTool({}, true);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", T("animpanel.curve_editor.tip"));
        } else {
            BuildNode(*session, selection.Primary());
        }
        BuildMix(*session);
        BuildPoses(*session);
        track_ui::BuildNoneConfirm(*session, noneConfirm_);
        BuildIkWindow(*session);
        BuildHoldWindow(*session);
    }
    ImGui::End();
}

namespace {

/// The model's animations: what a fit, a bake or a hold may run over.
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

void AnimationPanel::BuildPoses(edit::EditSession& session) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const edit::TimelineState& timeline = session.Timeline();
    const std::vector<u32>& selected = session.Selection().Nodes();
    const bool animation =
        edit::IsModelClip(document, model, timeline.clip) && !edit::IsGlobalLoop(document.clips[timeline.clip]);
    ImGui::SeparatorText(T("poses.title"));
    ImGui::PushID("poses");

    // Save: the selection's pose at the playhead, or the whole rig's.
    ImGui::BeginDisabled(!animation);
    if (ImGui::Button(T("poses.save"))) {
        char name[96];
        std::snprintf(name, sizeof(name), T("poses.default_name"),
                      static_cast<int>(document.models[model].poses.size() + 1));
        poseName_ = name;
        poseWhole_ = selected.empty();
        ImGui::OpenPopup("##savepose");
    }
    ImGui::EndDisabled();
    TipOf(animation ? "poses.save.tip" : "poses.no_animation");
    if (ImGui::BeginPopup("##savepose")) {
        if (ImGui::IsWindowAppearing())
            ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(ui::kSettingsFieldWidth);
        const bool entered = ImGui::InputText(T("edit.panel.name"), &poseName_, ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::BeginDisabled(selected.empty());
        if (ImGui::RadioButton(T("poses.selection"), !poseWhole_))
            poseWhole_ = false;
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::RadioButton(T("poses.whole"), poseWhole_ || selected.empty()))
            poseWhole_ = true;
        ImGui::BeginDisabled(poseName_.empty());
        if (ImGui::Button(T("app.save")) || (entered && !poseName_.empty())) {
            std::vector<u32> nodes = selected;
            if (poseWhole_ || nodes.empty()) {
                nodes.resize(document.models[model].nodes.size());
                for (u32 n = 0; n < nodes.size(); ++n)
                    nodes[n] = n;
            }
            const edit::NodePose pose = edit::PoseNodes(
                document, model, edit::SourceTime(document, model, timeline.clip, timeline.ms,
                                                  ctx_.app.Edit().PlayheadTime()));
            session.Commit(edit::SavePose(document, model, poseName_, nodes, pose));
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button(T("app.cancel")))
            ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    std::vector<wem::SavedPose>& poses = document.models[model].poses;
    if (poses.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", T("poses.none"));
        ImGui::PopStyleColor();
        ImGui::PopID();
        return;
    }
    ImGui::SetNextItemWidth(ui::kSettingsFieldWidth);
    ImGui::SliderFloat(T("poses.amount"), &poseAmount_, 0.0f, 1.5f, "%.2f");
    TipOf("poses.amount.tip");
    ImGui::Checkbox(T("poses.mirror"), &poseMirror_);
    TipOf("poses.mirror.tip");
    const std::optional<edit::MirrorAxis> mirror =
        poseMirror_ ? std::optional<edit::MirrorAxis>(edit::MirrorAxis::Y) : std::nullopt;

    // A click keys the row at the playhead, on the selection or on every node
    // it holds; a hover shows it, as Copy Key's source is shown.
    std::optional<u32> remove;
    for (u32 p = 0; p < poses.size(); ++p) {
        ImGui::PushID(static_cast<int>(p));
        if (poseRenaming_ == p) {
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (!ImGui::IsAnyItemActive())
                ImGui::SetKeyboardFocusHere();
            if (ImGui::InputText("##rename", &poseRename_,
                                 ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll)) {
                session.Commit(edit::RenamePose(document, model, p, poseRename_));
                poseRenaming_ = ~0u;
            } else if (ImGui::IsItemDeactivated()) {
                poseRenaming_ = ~0u;
            }
        } else {
            if (ImGui::Selectable(poses[p].name.c_str()) && animation)
                session.Commit(edit::ApplyPose(document, model, timeline.clip, timeline.ms, poses[p], selected,
                                               poseAmount_, mirror));
            if (ImGui::IsItemHovered()) {
                ui::Tooltip(T(animation ? "poses.row.tip" : "poses.no_animation"));
                if (animation) {
                    if (!poseGhost_)
                        poseGhost_ = std::make_shared<edit::NodePose>();
                    *poseGhost_ = edit::PoseAppliedAt(document, model, timeline.clip, timeline.ms, poses[p], selected,
                                                      poseAmount_, mirror);
                    poseGhostNodes_ = edit::PoseTargets(document.models[model], poses[p], selected, mirror);
                    ctx_.createKeySource = poseGhost_.get();
                    ctx_.createKeyNodes = &poseGhostNodes_;
                }
            }
            if (ImGui::BeginPopupContextItem("##pose")) {
                if (ImGui::MenuItem(T("mat.rename"))) {
                    poseRenaming_ = p;
                    poseRename_ = poses[p].name;
                }
                if (ImGui::MenuItem(T("edit.delete")))
                    remove = p;
                ImGui::EndPopup();
            }
        }
        ImGui::PopID();
    }
    if (remove)
        session.Commit(edit::DeletePose(document, model, *remove));
    ImGui::PopID();
}

void AnimationPanel::BuildIk(edit::EditSession& session, u32 node) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const std::vector<u32> stages = edit::IkStagesOf(document, model, node);
    const bool canIk = stages.empty() && edit::CanAddIk(document, model, node);
    const bool canAim = stages.empty() && edit::CanAddAim(document, model, node);
    if (stages.empty() && !canIk && !canAim)
        return;
    ImGui::SeparatorText(T("ik.title"));
    ImGui::PushID("ik");
    const edit::TimelineState& timeline = session.Timeline();
    const bool animation =
        edit::IsModelClip(document, model, timeline.clip) && !edit::IsGlobalLoop(document.clips[timeline.clip]);
    const bool playing = ctx_.app.Edit().TimelinePlaying();
    if (stages.empty()) {
        // A joint with no stage: its controls made, IK turned on in the
        // animation being edited and fitted there, so nothing moves
        // (EDIT_MODE_LIMB_IK_DESIGN.md §3.1). Every other animation stays FK.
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
            }
            TipOf("ik.add.tip");
        }
        if (canAim) {
            if (canIk)
                ImGui::SameLine();
            if (ImGui::Button(T("ik.aim.add"))) {
                session.BeginGroup(T("ik.aim.add"));
                if (session.Commit(edit::AddAim(document, model, node, T("ik.aim.target_name"))))
                    fit();
                session.EndGroup();
            }
            TipOf("ik.aim.add.tip");
        }
        ImGui::PopID();
        return;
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
        ikNote_ = line;
        ikNoteGeneration_ = session.Generation();
        ikNoteStage_ = stage;
        ikNoteClip_ = ikNoteMs_ = ~0u;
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
    if (!ikWeightHeld_)
        ikWeightDraft_ = weight;
    const wem::AnimChannel* channel = wem::StageWeightChannel(owner, record);
    bool keyHere = false;
    if (animation && channel) {
        const std::vector<u32> times = edit::KeyTimes(document, timeline.clip, channel->id);
        keyHere = std::find(times.begin(), times.end(), timeline.ms) != times.end();
    }
    const f32 spacing = ImGui::GetStyle().ItemSpacing.x;
    const f32 mark = ImGui::GetFrameHeight();
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", T("ik.fk"));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(
        std::max(ui::kSettingsFieldWidth * 0.5f,
                 ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(T("ik.ik")).x - mark - spacing * 2.0f));
    ImGui::BeginDisabled(!animation || playing);
    f32 percent = ikWeightDraft_ * 100.0f;
    if (ImGui::SliderFloat("##weight", &percent, 0.0f, 100.0f, "%.0f %%", ImGuiSliderFlags_AlwaysClamp))
        ikWeightDraft_ = percent / 100.0f;
    ikWeightHeld_ = ImGui::IsItemActive();
    if (ImGui::IsItemDeactivatedAfterEdit() && std::fabs(ikWeightDraft_ - weight) > 1e-4f) {
        const f32 value = ikWeightDraft_;
        act = [&, value] {
            edit::IkReport report;
            if (!session.Commit(edit::SetIkWeight(document, model, stage, timeline.clip, timeline.ms, value, false,
                                                  true, &report)))
                return;
            const f32 miss = std::max(report.endMiss, report.lowerMiss);
            ikNote_.clear();
            if (miss > tolerance) {
                char line[256];
                std::snprintf(line, sizeof(line), T("ik.missed"), static_cast<double>(miss));
                ikNote_ = line;
            }
            ikNoteGeneration_ = session.Generation();
            ikNoteStage_ = stage;
            ikNoteClip_ = timeline.clip;
            ikNoteMs_ = timeline.ms;
        };
    }
    ImGui::EndDisabled();
    TipOf(animation ? "ik.weight.tip" : "ik.weight.no_animation");
    ImGui::SameLine();
    ImGui::TextDisabled("%s", T("ik.ik"));
    ImGui::SameLine();
    KeyMark(keyHere);
    TipOf(keyHere ? "ik.key_here.tip" : "ik.no_key_here.tip");
    const bool noteShown = !ikNote_.empty() && ikNoteGeneration_ == session.Generation() && ikNoteStage_ == stage &&
                           (ikNoteClip_ == ~0u || (ikNoteClip_ == timeline.clip && ikNoteMs_ == timeline.ms));
    if (noteShown) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", ikNote_.c_str());
        ImGui::PopStyleColor();
    }

    // The instant switch, and Fit and Bake over the animations picked.
    const bool on = weight > 0.5f;
    ImGui::BeginDisabled(!animation || playing);
    if (ImGui::Button(T(on ? "ik.switch_fk" : "ik.switch_ik")))
        act = [&, on] { session.Commit(edit::SwitchIk(document, model, stage, timeline.clip, timeline.ms, !on)); };
    ImGui::EndDisabled();
    TipOf("ik.switch.tip");
    ImGui::SameLine();
    if (ImGui::Button(T("ik.fit"))) {
        ikStage_ = stage;
        ikBake_ = false;
        ikOpen_ = true;
    }
    TipOf("ik.fit.tip");
    ImGui::SameLine();
    if (ImGui::Button(T("ik.bake"))) {
        ikStage_ = stage;
        ikBake_ = true;
        ikOpen_ = true;
    }
    TipOf("ik.bake.tip");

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
    if (traits && traits->endTurn) {
        bool orient = record.orient;
        if (ImGui::Checkbox(T("stages.orient"), &orient))
            act = [&, orient] {
                wem::PoseStage changed = document.models[model].poseStages[stage];
                changed.orient = orient;
                session.Commit(edit::SetStage(document, model, stage, changed));
            };
        TipOf("stages.orient.tip");
    }
    // A Spline's controls (EDIT_MODE_IK_SOLVERS_DESIGN.md §4.5): how many, the
    // goal counted, then each with the joint it holds, top of the chain first.
    if (traits && traits->maxInner > 0 && record.driven.size() > 2) {
        const u32 has = static_cast<u32>(held.size()) + 1;
        const u32 most = std::min<u32>(traits->maxInner + 1u, static_cast<u32>(record.driven.size()) - 1u);
        const auto hold = [&](std::vector<u32> holds) {
            std::vector<edit::IkReport> reports;
            if (edit::SetIkControls(session, stage, holds, T("stages.goal"), T("ik.controls"), &reports))
                refitted(reports);
        };
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(T("ik.controls"));
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetFrameHeight() * 3.0f);
        if (ImGui::BeginCombo("##controls", std::to_string(has).c_str())) {
            for (u32 c = traits->minInner + 1u; c <= most; ++c)
                if (ImGui::Selectable(std::to_string(c).c_str(), c == has) && c != has)
                    act = [&, hold, c] { hold(wem::SpreadHolds(tree, record.driven, c - 1)); };
            ImGui::EndCombo();
        }
        TipOf("ik.controls.tip");
        for (u32 k = 0; k < inner.size() && k < held.size(); ++k) {
            ImGui::PushID(static_cast<int>(k));
            ImGui::AlignTextToFramePadding();
            if (ImGui::TextLink(tree.nodes[inner[k]].name.c_str()))
                act = [&, control = inner[k]] { session.Selection().Set(control); };
            TipOf("ik.link.tip");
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
    if (act)
        act();
}

void AnimationPanel::BuildIkWindow(edit::EditSession& session) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const std::vector<u32> animations = AnimationsOf(document, model);
    if (std::exchange(ikOpen_, false)) {
        ikPicked_.assign(document.clips.size(), 0);
        for (const u32 c : animations)
            ikPicked_[c] = 1;
        ikReport_.clear();
        ikRemove_ = false;
        ImGui::OpenPopup("##ikfit");
    }
    if (!ImGui::BeginPopupModal("##ikfit", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        return;
    const std::vector<wem::PoseStage>& stages = document.models[model].poseStages;
    if (ikStage_ >= stages.size() || !wem::IkTraitsOf(stages[ikStage_].kind)) {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    ikPicked_.resize(document.clips.size(), 0);
    ImGui::TextUnformatted(T(ikBake_ ? "ik.bake.title" : "ik.fit.title"));
    ImGui::TextDisabled("%s", stages[ikStage_].name.c_str());
    ImGui::SetNextItemWidth(ui::kSettingsFieldWidth);
    ImGui::InputTextWithHint("##ikfilter", T("ik.filter"), &ikFilter_);
    std::vector<u32> shown;
    for (const u32 c : animations)
        if (Contains(document.clips[c].name, ikFilter_))
            shown.push_back(c);
    if (ImGui::Button(T("ik.all_shown")))
        for (const u32 c : shown)
            ikPicked_[c] = 1;
    ImGui::SameLine();
    if (ImGui::Button(T("ik.none_shown")))
        for (const u32 c : shown)
            ikPicked_[c] = 0;
    // Each animation, with what the last dry run left in it.
    ImGui::BeginChild("##ikclips", ImVec2(ui::kSettingsFieldWidth * 2.0f, ImGui::GetTextLineHeightWithSpacing() * 8.0f),
                      ImGuiChildFlags_Borders);
    for (const u32 c : shown) {
        bool picked = ikPicked_[c] != 0;
        ImGui::PushID(static_cast<int>(c));
        if (ImGui::Checkbox(document.clips[c].name.c_str(), &picked))
            ikPicked_[c] = picked ? 1 : 0;
        for (const edit::IkReport& report : ikReport_)
            if (report.clip == c) {
                ImGui::SameLine();
                ImGui::TextDisabled(T("ik.miss"), static_cast<double>(std::max(report.endMiss, report.lowerMiss)),
                                    static_cast<int>(report.keys));
            }
        ImGui::PopID();
    }
    ImGui::EndChild();
    ImGui::RadioButton(T("ik.keys.fewest"), &ikKeys_, 0);
    TipOf("ik.keys.fewest.tip");
    ImGui::SameLine();
    ImGui::RadioButton(T("ik.keys.animation"), &ikKeys_, 1);
    TipOf("ik.keys.animation.tip");
    std::vector<u32> picked;
    for (const u32 c : animations)
        if (ikPicked_[c])
            picked.push_back(c);
    const bool every = picked.size() == animations.size();
    if (ikBake_) {
        ImGui::BeginDisabled(!every);
        ImGui::Checkbox(T("ik.bake.remove"), &ikRemove_);
        ImGui::EndDisabled();
        TipOf("ik.bake.remove.tip");
    }
    edit::FitOptions options;
    options.keys = ikKeys_ == 1 ? edit::FitKeys::AsAnimation : edit::FitKeys::Fewest;
    const u32 one[] = {ikStage_};
    ImGui::BeginDisabled(picked.empty());
    if (ImGui::Button(T("ik.dry_run"))) {
        // On a copy: what Apply would leave, with nothing written.
        wem::Document scratch = document;
        ikReport_.clear();
        if (ikBake_)
            edit::BakeIkToBones(scratch, model, one, picked, options, &ikReport_);
        else
            edit::FitIkGoals(scratch, model, one, picked, options, &ikReport_);
    }
    TipOf("ik.dry_run.tip");
    ImGui::Separator();
    if (ImGui::Button(T(ikBake_ ? "ik.bake" : "ik.fit"), ImVec2(ui::kDialogButtonWidth, 0.0f))) {
        session.BeginGroup(T(ikBake_ ? "ik.bake" : "ik.fit"));
        ikReport_.clear();
        if (ikBake_) {
            const std::vector<u32> controls = stages[ikStage_].targets;
            session.Commit(edit::BakeIkToBones(document, model, one, picked, options, &ikReport_));
            if (ikRemove_ && every) {
                session.Commit(edit::RemoveStage(document, model, ikStage_));
                std::vector<u32> nodes;
                for (const u32 n : controls)
                    if (n < document.models[model].nodes.size() &&
                        wem::IsAuthoringRole(document.models[model].nodes.nodes[n].rig.role))
                        nodes.push_back(n);
                if (!nodes.empty())
                    session.Commit(edit::RemoveNodes(document, model, nodes));
            }
        } else {
            session.Commit(edit::FitIkGoals(document, model, one, picked, options, &ikReport_));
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

void AnimationPanel::BuildHoldWindow(edit::EditSession& session) {
    if (std::exchange(ctx_.holdRequested, false)) {
        holdReport_.reset();
        ImGui::OpenPopup("##ikhold");
    }
    if (!ImGui::BeginPopupModal("##ikhold", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        return;
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const edit::TimelineState& timeline = session.Timeline();
    const wem::NodeTree& tree = document.models[model].nodes;
    // The Ends among the selection, and the range: the timeline's, else the
    // selected keys' span.
    std::vector<u32> ends;
    std::string names;
    for (const u32 n : session.Selection().Nodes())
        if (const std::optional<wem::Limb> limb = wem::LimbOf(tree, n); limb && limb->end == n) {
            ends.push_back(n);
            names += (names.empty() ? "" : ", ") + tree.nodes[n].name;
        }
    u32 from = 0;
    u32 to = 0;
    if (edit::HasRange(timeline)) {
        from = timeline.rangeFrom;
        to = timeline.rangeTo;
    } else if (!timeline.keys.empty()) {
        from = timeline.keys.front().ms;
        to = from;
        for (const edit::KeyRef& key : timeline.keys) {
            from = std::min(from, key.ms);
            to = std::max(to, key.ms);
        }
    }
    const bool ready = !ends.empty() && from < to && edit::IsModelClip(document, model, timeline.clip);
    ImGui::TextUnformatted(T("ik.hold.title"));
    ImGui::TextDisabled("%s", ends.empty() ? T("ik.hold.no_ends") : names.c_str());
    if (from < to)
        ImGui::TextDisabled(T("ik.hold.range"), static_cast<int>(from), static_cast<int>(to),
                            static_cast<int>(timeline.ms >= from && timeline.ms <= to ? timeline.ms : from));
    else
        ImGui::TextDisabled("%s", T("ik.hold.no_range"));
    ImGui::SetNextItemWidth(ui::kSettingsFieldWidth);
    ImGui::InputInt(T("ik.hold.ease"), &holdEaseMs_, 10, 50);
    holdEaseMs_ = std::clamp(holdEaseMs_, 0, static_cast<i32>(to > from ? (to - from) / 2 : 0));
    TipOf("ik.hold.ease.tip");
    edit::HoldOptions options;
    options.anchorMs = timeline.ms;
    options.easeMs = static_cast<u32>(holdEaseMs_);
    ImGui::BeginDisabled(!ready);
    if (ImGui::Button(T("ik.dry_run"))) {
        wem::Document scratch = document;
        edit::HoldReport report;
        edit::HoldEnds(scratch, model, timeline.clip, ends, from, to, options, &report);
        holdReport_ = report;
    }
    if (holdReport_) {
        ImGui::TextDisabled(T("ik.hold.result"), static_cast<double>(holdReport_->worstMove),
                            static_cast<double>(holdReport_->worstTurnDeg), static_cast<int>(holdReport_->keys));
        for (const auto& [a, b] : holdReport_->outOfReach)
            ui::Warn(ui::kWarnAmber, [&] {
                char line[160];
                std::snprintf(line, sizeof(line), T("ik.hold.out_of_reach"), static_cast<int>(a), static_cast<int>(b));
                return std::string(line);
            }().c_str());
    }
    ImGui::Separator();
    if (ImGui::Button(T("ik.hold.apply"), ImVec2(ui::kDialogButtonWidth, 0.0f))) {
        session.Commit(edit::HoldEnds(document, model, timeline.clip, ends, from, to, options));
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button(T("app.cancel"), ImVec2(ui::kDialogCancelWidth, 0.0f)))
        ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

void AnimationPanel::BuildMix(edit::EditSession& session) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    edit::TimelineState& timeline = session.Timeline();
    if (!edit::IsModelClip(document, model, timeline.clip))
        return;
    ImGui::SeparatorText(T("mix.title"));
    ImGui::PushID("mix");
    // Warcraft III plays one sequence at a time (WEM_ANIMATION_RUNTIME_DESIGN.md
    // §7.4): nothing mixed reaches it unless it is baked into one clip.
    if (wem::GameOf(document.defaultProfile) == wem::Game::Warcraft)
        ui::Warn(ui::kWarnAmber, T("mix.note"));

    // Each layer's priority, which decides what a mix shows (split body wants
    // the lower body's set above the other play's remainder).
    const auto priorities = [&](u32 clip) {
        std::string line;
        for (const wem::SubTrackContainer& container : document.clips[clip].containers)
            line += (line.empty() ? "" : ", ") + std::to_string(container.priority);
        const wem::Clip& source = document.clips[clip];
        for (const wem::ClipTrackSet& use : source.trackSets)
            if (use.set < document.models[model].trackSets.size())
                line += ", " + document.models[model].trackSets[use.set].name + " " + std::to_string(use.priority);
        return line;
    };
    ImGui::TextDisabled("%s  %s: %s", document.clips[timeline.clip].name.c_str(), T("mix.priorities"),
                        priorities(timeline.clip).c_str());

    std::optional<usize> removed;
    for (usize i = 0; i < timeline.extra.size(); ++i) {
        edit::MixPlay& play = timeline.extra[i];
        const u32 clip = edit::MixClipOf(document, model, play);
        ImGui::PushID(static_cast<int>(i));
        if (clip == wem::kInvalidIndex) {
            // Deleted or renamed since: it plays nothing.
            ImGui::TextDisabled("%s", play.name.c_str());
        } else {
            play.clip = clip;
            ImGui::TextUnformatted(play.name.c_str());
            ImGui::SameLine();
            ImGui::TextDisabled("%s: %s", T("mix.priorities"), priorities(clip).c_str());
        }
        ImGui::SetNextItemWidth(ui::kSettingsFieldWidth);
        ImGui::SliderFloat(T("mix.weight"), &play.weight, 0.0f, 1.0f, "%.2f");
        ImGui::SetNextItemWidth(ui::kSettingsFieldWidth);
        ImGui::DragInt(T("mix.offset"), &play.offsetMs, 5.0f);
        if (ImGui::Button(T("mix.sync")))
            play.offsetMs = 0;
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", T("mix.sync.tip"));
        ImGui::SameLine();
        if (ImGui::Button(T("mix.remove")))
            removed = i;
        ImGui::PopID();
    }
    if (removed)
        timeline.extra.erase(timeline.extra.begin() + static_cast<std::ptrdiff_t>(*removed));

    // Another animation of the model, beside this one.
    if (ImGui::BeginCombo("##mixadd", T("mix.add"))) {
        for (const u32 c : edit::ListTimelineClips(document, model).animations) {
            if (c == timeline.clip)
                continue;
            char label[256];
            std::snprintf(label, sizeof(label), "%s##mixclip%u", document.clips[c].name.c_str(), c);
            if (ImGui::Selectable(label))
                timeline.extra.push_back(edit::MixPlay{c, document.clips[c].name});
        }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("mix.add.tip"));

    ImGui::BeginDisabled(timeline.extra.empty());
    if (ImGui::Button(T("mix.bake"))) {
        wem::Diagnostics report;
        const std::string name = document.clips[timeline.clip].name + " " + T("mix.baked_suffix");
        session.Commit(edit::BakeMixClip(document, model, timeline, name, &report));
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", T("mix.bake.tip"));
    ImGui::PopID();
}

void AnimationPanel::BuildNode(edit::EditSession& session, u32 node) {
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::NodeTree* tree = session.Nodes();
    if (!tree || node >= tree->size())
        return;
    const wem::Node& self = tree->nodes[node];

    // The node, and its kind against the right edge.
    const char* kind = T(NodeKindKey(self.kind));
    ImGui::TextUnformatted(self.name.empty() ? kind : self.name.c_str());
    ImGui::SameLine(std::max(ImGui::GetCursorPosX(),
                             ImGui::GetWindowContentRegionMax().x - ImGui::CalcTextSize(kind).x));
    ImGui::TextDisabled("%s", kind);
    // The timeline's animation and playhead: what every value below is at.
    const edit::TimelineState& timeline = session.Timeline();
    if (edit::IsModelClip(document, model, timeline.clip)) {
        ImGui::TextDisabled("%s · %.3f s", document.clips[timeline.clip].name.c_str(),
                            static_cast<double>(timeline.ms) / 1000.0);
    } else {
        ImGui::TextDisabled("%s", T("timeline.no_animation"));
    }
    // The Curve Editor on this node's rows: its tree follows the view's
    // selection (§3.1).
    if (ImGui::Button(T("animpanel.curve_editor")))
        curveEditor_.OpenTool({}, true);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("animpanel.curve_editor.tip"));

    if (eulerNode_ != node) {
        euler_ = {};
        eulerNode_ = node;
    }
    // Under a Warcraft III bone's or helper's transform, where its visibility
    // would be. StarCraft II's has one.
    const auto note = [&] {
        if ((self.kind == wem::NodeKind::Bone || self.kind == wem::NodeKind::Helper) &&
            !wem::IsStarCraft(session.DrawnProfile()))
            ImGui::TextWrapped("%s", T("animpanel.bone_visibility"));
    };
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_Text));
    const char* section = nullptr;
    bool noted = false;
    for (const edit::TrackRow& row : edit::NodeTracks(document, model, node)) {
        if (!section || std::string(section) != row.sectionKey) {
            if (section && !noted) {
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                note();
                ImGui::PopStyleColor();
                noted = true;
            }
            section = row.sectionKey;
            ImGui::SeparatorText(T(section));
        }
        BuildRow(session, row);
    }
    if (!noted) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        note();
        ImGui::PopStyleColor();
    }
    if (const std::optional<edit::TrackRow> events = edit::EventTrack(document, model, node)) {
        ImGui::SeparatorText(T(events->sectionKey));
        BuildEvents(session, *events);
    }
    ImGui::PopStyleColor();
    BuildIk(session, node);
}

void AnimationPanel::BuildEvents(edit::EditSession& session, const edit::TrackRow& row) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const edit::TimelineState& timeline = session.Timeline();
    const u32 node = row.target.node;
    const bool clipOk = edit::IsModelClip(document, model, timeline.clip);
    ImGui::PushID("events");

    // The name, with where it fires on hover.
    std::string firesIn;
    for (u32 c = 0; c < document.clips.size(); ++c) {
        const usize times = document.clips[c].model == model ? edit::EventTimes(document, c, node).size() : 0;
        if (times > 0)
            firesIn += (firesIn.empty() ? "" : ", ") + document.clips[c].name + " (" + std::to_string(times) + ")";
    }
    const f32 width = ImGui::GetContentRegionAvail().x;
    const f32 button = ImGui::GetFrameHeight();
    const f32 spacing = ImGui::GetStyle().ItemSpacing.x;
    const f32 x0 = ImGui::GetCursorPosX();
    ImGui::AlignTextToFramePadding();
    const std::string name = track_ui::TrackName(row);
    if (firesIn.empty())
        ImGui::TextDisabled("%s", name.c_str());
    else
        ImGui::TextUnformatted(name.c_str());
    if (ImGui::IsItemHovered()) {
        char line[512];
        std::snprintf(line, sizeof(line), T("animpanel.events.tip"), firesIn.c_str());
        ImGui::SetTooltip("%s", firesIn.empty() ? T("animpanel.events.none") : line);
    }

    // ◆ n, or the loop chip, as a track's (§2.2).
    ImGui::SameLine(x0 + width * 0.42f);
    const edit::KeyGate gate = edit::CanKeyEvents(document, model, timeline.clip, node);
    std::vector<u32> times = clipOk ? edit::EventTimes(document, timeline.clip, node) : std::vector<u32>{};
    if (gate.refusal == edit::KeyRefusal::OnGlobalLoop && gate.loop < document.clips.size()) {
        char label[160];
        std::snprintf(label, sizeof(label), T("animpanel.on_loop"), document.clips[gate.loop].name.c_str());
        if (ImGui::SmallButton(label))
            ctx_.app.Edit().SetTimelineClip(gate.loop);
    } else if (!times.empty()) {
        KeyCount(times.size());
    } else {
        ImGui::Dummy(ImVec2(1.0f, ImGui::GetFrameHeight()));
    }

    // An event at the playhead added, or the one there taken away; ⤴.
    ImGui::SameLine(x0 + width - button * 2.0f - spacing);
    const edit::EventRef here{node, timeline.ms};
    const bool at = clipOk && edit::HasEvent(document, timeline.clip, here);
    const bool playing = ctx_.app.Edit().TimelinePlaying();
    const std::string refusal = playing ? std::string() : track_ui::KeyRefusal(session, row);
    const bool locked = playing || !refusal.empty();
    if (track_ui::IconButton("##event", at ? ui::Icon::Delete : ui::Icon::AddKey, !locked))
        session.Commit(at ? edit::EraseEvents(document, model, timeline.clip, std::span<const edit::EventRef>(&here, 1))
                          : edit::AddEvent(document, model, timeline.clip, node, timeline.ms));
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", locked ? refusal.c_str() : T(at ? "animpanel.event_remove.tip" : "animpanel.event_add.tip"));
    ImGui::SameLine(0.0f, spacing);
    if (track_ui::IconButton("##curves", ui::Icon::Curve))
        curveEditor_.OpenTrack(row);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", T("animpanel.open_curve.tip"));

    // Its times in this animation, each putting the playhead there.
    ImGui::Indent();
    for (usize i = 0; i < times.size(); ++i) {
        char label[32];
        std::snprintf(label, sizeof(label), "%.3f", static_cast<double>(times[i]) / 1000.0);
        if (i > 0) {
            ImGui::SameLine();
            if (ImGui::GetContentRegionAvail().x < ImGui::CalcTextSize(label).x + ImGui::GetStyle().FramePadding.x * 2.0f)
                ImGui::NewLine();
        }
        ImGui::PushID(static_cast<int>(i));
        if (ImGui::SmallButton(label))
            ctx_.app.Edit().SeekTimeline(times[i]);
        ImGui::PopID();
    }
    ImGui::Unindent();
    ImGui::PopID();
}

void AnimationPanel::BuildKeys(edit::EditSession& session, const edit::TrackRow& row) {
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 clip = session.Timeline().clip;
    const wem::AnimChannel* channel = edit::FindChannel(document.models[model], row.target);
    const u32 owner = channel ? ClockOf(document, model, channel->id) : wem::kInvalidIndex;
    if (owner == wem::kInvalidIndex) {
        ImGui::Dummy(ImVec2(1.0f, ImGui::GetFrameHeight()));
        return;
    }
    if (edit::IsGlobalLoop(document.clips[owner]) && owner != clip) {
        // On a clock of its own: the chip puts the timeline there (ANIM §1.4).
        char label[160];
        std::snprintf(label, sizeof(label), T("animpanel.on_loop"), document.clips[owner].name.c_str());
        if (ImGui::SmallButton(label))
            ctx_.app.Edit().SetTimelineClip(owner);
        if (ImGui::IsItemHovered()) {
            char tip[256];
            std::snprintf(tip, sizeof(tip), T("animpanel.on_loop.tip"), document.clips[owner].name.c_str());
            ImGui::SetTooltip("%s", tip);
        }
        return;
    }
    const usize keys = edit::IsModelClip(document, model, clip) ? edit::KeyTimes(document, clip, channel->id).size() : 0;
    if (keys == 0) {
        ImGui::Dummy(ImVec2(1.0f, ImGui::GetFrameHeight()));
        return;
    }
    KeyCount(keys);
}

void AnimationPanel::BuildRow(edit::EditSession& session, const edit::TrackRow& row) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const edit::TimelineState& timeline = session.Timeline();
    // The whole sub: a constraint source's index sits in its high half.
    ImGui::PushID(static_cast<int>(row.target.channel));
    ImGui::PushID(static_cast<int>(row.target.sub));
    const wem::AnimChannel* channel = edit::FindChannel(document.models[model], row.target);
    const bool animated = channel && edit::KeyedAnywhere(document, model, channel->id);

    // The name, with where it is keyed on hover.
    const f32 width = ImGui::GetContentRegionAvail().x;
    const f32 comboWidth = track_ui::ControllerComboWidth();
    const f32 button = ImGui::GetFrameHeight();
    const f32 spacing = ImGui::GetStyle().ItemSpacing.x;
    const f32 x0 = ImGui::GetCursorPosX();
    ImGui::AlignTextToFramePadding();
    const std::string name = track_ui::TrackName(row);
    if (animated)
        ImGui::TextUnformatted(name.c_str());
    else
        ImGui::TextDisabled("%s", name.c_str());
    const bool notPlayed =
        row.target.channel == wem::Channel::AttenuationStart || row.target.channel == wem::Channel::AttenuationEnd;
    if (ImGui::IsItemHovered()) {
        std::string tip;
        if (channel && animated) {
            char line[512];
            std::snprintf(line, sizeof(line), T("animpanel.keys.tip"), KeyedIn(document, model, channel->id).c_str());
            tip = line;
        }
        if (notPlayed)
            tip += (tip.empty() ? "" : "\n") + std::string(T("animpanel.not_played.tip"));
        if (!tip.empty())
            ImGui::SetTooltip("%s", tip.c_str());
    }

    // ◆ n, or the loop chip; the controller; ⤴.
    ImGui::SameLine(x0 + width * 0.42f);
    BuildKeys(session, row);
    ImGui::SameLine(x0 + width - comboWidth - button - spacing);
    ImGui::SetNextItemWidth(comboWidth);
    track_ui::ControllerCombo("##controller", session, row, noneConfirm_);
    ImGui::SameLine(0.0f, spacing);
    // A track window, keyed or not: one the animation does not key shows its
    // rest, and Add keys it there (§4.7).
    if (track_ui::IconButton("##curves", ui::Icon::Curve))
        curveEditor_.OpenTrack(row);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", T("animpanel.open_curve.tip"));

    // The value at the playhead, which keys the track when changed (§2.3).
    const edit::PoseTime when = ctx_.app.Edit().PlayheadTime();
    std::vector<u8> value =
        channel ? edit::SampleChannel(document, model, *channel, when) : edit::RestValue(document, model, row);
    const bool playing = ctx_.app.Edit().TimelinePlaying();
    const std::string refusal = playing ? std::string() : track_ui::KeyRefusal(session, row);
    const bool locked = playing || !refusal.empty();
    ImGui::Indent();
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::BeginDisabled(locked);
    if (!animated)
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    track_ui::EulerHold scratch;
    const bool rotation = row.type == wem::geom::AttrType::Quat;
    const bool changed = track_ui::ValueField("##value", row, value, rotation ? euler_ : scratch);
    if (!animated)
        ImGui::PopStyleColor();
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", locked ? refusal.c_str() : T("animpanel.value.tip"));
    const bool ours = gesture_ && edit::SameTarget(gestureRow_.target, row.target);
    if (changed && !locked) {
        if (!gesture_)
            BeginValue(session, row);
        if (gesture_ && edit::SameTarget(gestureRow_.target, row.target)) {
            edit::WriteTrackKey(document, model, timeline.clip, row.target, row.type, timeline.ms, value, before_,
                                false, timeline.container);
            session.MarkWritten();
        }
    }
    if (ours && ImGui::IsItemDeactivated())
        EndValue(session);
    ImGui::Unindent();
    ImGui::PopID();
    ImGui::PopID();
}

void AnimationPanel::BeginValue(edit::EditSession& session, const edit::TrackRow& row) {
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 clip = session.Timeline().clip;
    gesture_ = true;
    gestureSession_ = &session;
    gestureRow_ = row;
    // Every clip the edit may write, before the first write: the hold keys of
    // §7.2 land in the other animations, and ride in this entry (§11.1).
    capture_ = edit::CaptureClips(document, model, edit::ClipsForTrack(document, model, clip, row.target, row.type));
    const wem::AnimChannel* channel = edit::FindChannel(document.models[model], row.target);
    before_ = channel ? edit::SampleChannel(document, model, *channel, ctx_.app.Edit().PlayheadTime())
                      : edit::RestValue(document, model, row);
}

void AnimationPanel::EndValue(edit::EditSession& session) {
    if (!gesture_)
        return;
    gesture_ = false;
    session.Commit(edit::DiffClips(session.Document(), session.ModelIndex(), capture_));
    session.MarkWritten();
    capture_ = {};
    before_.clear();
}

} // namespace whiteout::flakes

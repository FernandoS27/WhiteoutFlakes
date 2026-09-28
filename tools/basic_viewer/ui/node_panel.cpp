#include "ui/node_panel.h"
#include "ui/hotkeys.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/anim_curves.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/node_create.h"
#include "edit/node_shapes.h"
#include "edit/tpose_edits.h"
#include "localization.h"
#include "ui/file_dialogs.h"
#include "ui/node_glyphs.h"
#include "ui/node_overlay.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"
#include "ui/widgets.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <variant>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

namespace {

const char* T(const char* key) {
    return i18n::tr(key);
}

constexpr f32 kPi = 3.14159265358979323846f;
constexpr f32 kDegToRad = kPi / 180.0f;
constexpr f32 kRadToDeg = 180.0f / kPi;

/// What a label gets; the field takes the rest of the panel's width.
constexpr f32 kLabelWidth = 96.0f;

constexpr const char* kKindKeys[] = {
    "edit.kind.helper",        "edit.kind.bone",          "edit.kind.attachment",
    "edit.kind.light",         "edit.kind.camera",        "edit.kind.particle",
    "edit.kind.ribbon",        "edit.kind.event",         "edit.kind.collision",
    "edit.kind.wc3_particle1", "edit.kind.wc3_particle2", "edit.kind.wc3_ribbon",
    "edit.kind.sc2_particle",  "edit.kind.sc2_ribbon",    "edit.kind.wc3_corn",
    "edit.kind.m2_particle",   "edit.kind.sc2_force",     "edit.kind.sc2_warp",
};
static_assert(std::size(kKindKeys) == static_cast<usize>(wem::NodeKind::Count));

constexpr const char* kCategoryKeys[] = {
    "edit.create.category.skeleton",  "edit.create.category.ingame",
    "edit.create.category.scene",     "edit.create.category.collision",
    "edit.create.category.effects",
};
static_assert(std::size(kCategoryKeys) == static_cast<usize>(edit::CreateCategory::Count));

/// The kind whose icon a category's button wears.
constexpr wem::NodeKind kCategoryIcons[] = {
    wem::NodeKind::Bone,           wem::NodeKind::Attachment,          wem::NodeKind::Light,
    wem::NodeKind::CollisionShape, wem::NodeKind::Wc3ParticleEmitter2,
};
static_assert(std::size(kCategoryIcons) == std::size(kCategoryKeys));

/// What each type asks of the view, and what it still needs afterwards.
constexpr const char* kToolNoteKeys[] = {
    "edit.create.note.bone",     "edit.create.note.helper",    "edit.create.note.attachment",
    "edit.create.note.event",    "edit.create.note.omni",      "edit.create.note.camera",
    "edit.create.note.box",      "edit.create.note.sphere",    "edit.create.note.cylinder",
    "edit.create.note.particle", "edit.create.note.particle2", "edit.create.note.ribbon",
    "edit.create.note.corn",
};
static_assert(std::size(kToolNoteKeys) == static_cast<usize>(edit::CreateTool::Count));

/// A button drawn lit while what it names is on.
bool LitButton(const char* label, bool lit, ImVec2 size) {
    if (lit)
        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
    const bool pressed = ImGui::Button(label, size);
    if (lit)
        ImGui::PopStyleColor();
    return pressed;
}

/// Two quaternions that differ only by the sign of every component are the same
/// rotation, so a euler scratch that produced either one is still current.
bool SameRotation(const Quaternion& a, const Quaternion& b) {
    const f32 d = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    return std::abs(std::abs(d) - 1.0f) < 1e-5f;
}

bool FlagCheckbox(const char* key, wem::NodeFlags& flags, wem::NodeFlags bit) {
    bool on = wem::hasFlag(flags, bit);
    if (!ImGui::Checkbox(T(key), &on))
        return false;
    flags = static_cast<wem::NodeFlags>(on ? static_cast<u32>(flags) | static_cast<u32>(bit)
                                           : static_cast<u32>(flags) & ~static_cast<u32>(bit));
    return true;
}

bool Drag3(const char* key, Vector3f& value, f32 speed) {
    return ImGui::DragFloat3(T(key), value.data.data(), speed, 0.0f, 0.0f, "%.3f");
}

} // namespace

const char* NodeKindKey(wem::NodeKind kind) {
    const usize index = static_cast<usize>(kind);
    return index < std::size(kKindKeys) ? kKindKeys[index] : "edit.kind.helper";
}

NodeInspector::NodeInspector(UiContext& ctx, NodeOverlay& overlay)
    : ctx_(ctx), overlay_(overlay) {}

std::string NodeInspector::NodeLabel(const wem::NodeTree& tree, u32 node) {
    if (node >= tree.size())
        return T("edit.panel.parent.root");
    const wem::Node& self = tree.nodes[node];
    char buffer[192];
    std::snprintf(buffer, sizeof(buffer), "%s  [%u]",
                  self.name.empty() ? wem::ToString(self.kind) : self.name.c_str(), node);
    return buffer;
}

void NodeInspector::Build() {
    ViewerApp& app = ctx_.app;
    const DocumentState& state = app.Documents().ActiveState();
    if (state.mode != ViewerMode::Edit || state.workspace != Workspace::Nodes)
        return;
    edit::EditSession* session = app.Edit().Session();
    if (!session)
        return;

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const f32 top = ui::ChromeTop(app);
    const ImVec2 pos(vp->WorkPos.x + vp->WorkSize.x - ui::kNodePanelWidth, vp->WorkPos.y + top);
    const ImVec2 size(ui::kNodePanelWidth, vp->WorkSize.y - top);

    ImGui::SetNextWindowPos(pos);
    ImGui::SetNextWindowSize(size);
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                                        ImGuiWindowFlags_NoCollapse |
                                        ImGuiWindowFlags_NoSavedSettings |
                                        ImGuiWindowFlags_NoBringToFrontOnFocus;
    if (ImGui::Begin(T("edit.panel.title"), nullptr, kFlags))
        BuildBody(*session);
    ImGui::End();
}

void NodeInspector::BuildBody(edit::EditSession& session) {
    wem::NodeTree* tree = session.Nodes();
    if (!tree) {
        ImGui::TextUnformatted(T("edit.refused.no_model"));
        return;
    }
    if (!ImGui::BeginTabBar("##nodepanel"))
        return;

    // The T-Pose section IS its tab (R§4.1): the ribbon's button selects the
    // tab on the way in and leaves it on the way out, so the button never
    // shows the section closed under a tab that still says it is armed.
    const bool open = ctx_.app.Edit().TPoseOpen();
    const bool entering = open && !wasOpen_;
    const bool leaving = !open && wasOpen_;
    wasOpen_ = open;

    const ImGuiTabItemFlags createFlags =
        shotTab_ == 0 ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
    const ImGuiTabItemFlags editFlags =
        shotTab_ == 1 || (leaving && sawTPose_) ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;

    bool creating = false;
    if (ImGui::BeginTabItem(T("edit.panel.tab.create"), nullptr, createFlags)) {
        creating = true;
        BuildCreateTab(session, *tree);
        ImGui::EndTabItem();
    }
    // The third question a node editor asks, after what to add and what one
    // node is: what the whole rig should REST as
    // (EDIT_MODE_TPOSE_DESIGN.md §6). The ribbon's T-Pose button selects it.
    const ImGuiTabItemFlags tposeFlags =
        shotTab_ == 2 || entering ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
    bool posing = false;
    if (ImGui::BeginTabItem(T("edit.panel.tab.tpose"), nullptr, tposeFlags)) {
        posing = true;
        BuildTPoseTab(session, *tree);
        ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem(T("edit.panel.tab.edit"), nullptr, editFlags)) {
        const edit::NodeSelection& selection = session.Selection();
        const u32 node = selection.Count() == 1 ? selection.Nodes().front() : wem::kInvalidNode;
        if (node < tree->size()) {
            BuildEditTab(session, *tree, node);
        } else {
            // A form that greys out eleven fields says less than one sentence.
            ImGui::TextWrapped("%s", selection.Empty() ? T("edit.panel.pick_one")
                                                       : T("edit.panel.pick_one_of_many"));
            formNode_ = wem::kInvalidNode;
        }
        ImGui::EndTabItem();
    }
    ImGui::EndTabBar();
    // A click in the view places a node only while the form that says so is up.
    if (!creating)
        overlay_.EndCreate();
    // The section IS the tab: leaving it closes it, which takes the Auto IK
    // switch out of Nodes with it (the plan's P4).
    //
    // Latched, because a tab asked for with `SetSelected` does not come up
    // until the frame after: closing on the first frame that is not it would
    // shut the section the ribbon's button had just opened.
    if (posing) {
        sawTPose_ = true;
        // Picked by its tab rather than the button: open, and armed.
        if (!open && !leaving) {
            ctx_.app.Edit().SetTPoseOpen(true);
            wasOpen_ = true;
        }
    } else if (sawTPose_) {
        sawTPose_ = false;
        ctx_.app.Edit().SetTPoseOpen(false);
        wasOpen_ = false;
    }
}


// ---- T-Pose (EDIT_MODE_TPOSE_DESIGN.md §6) ----------------------------------

namespace {

const char* TPoseSourceKey(wem::TPoseSource source) {
    switch (source) {
    case wem::TPoseSource::Donor:
        return "edit.tpose.source.donor";
    case wem::TPoseSource::Record:
        return "edit.tpose.source.record";
    case wem::TPoseSource::Clips:
        return "edit.tpose.source.clips";
    case wem::TPoseSource::BindFrame:
        return "edit.tpose.source.bind_frame";
    case wem::TPoseSource::You:
        return "edit.tpose.source.you";
    case wem::TPoseSource::None:
        break;
    }
    return "edit.tpose.source.none";
}

const char* HingeKey(wem::HingeSource source) {
    switch (source) {
    case wem::HingeSource::Joint:
        return "edit.tpose.hinge.joint";
    case wem::HingeSource::Clips:
        return "edit.tpose.hinge.clips";
    case wem::HingeSource::Fallback:
        return "edit.tpose.hinge.fallback";
    case wem::HingeSource::None:
        break;
    }
    return "edit.tpose.hinge.none";
}

const char* RefusalKey(wem::TPoseRefusal refusal) {
    switch (refusal) {
    case wem::TPoseRefusal::NoChain:
        return "edit.tpose.refusal.no_chain";
    case wem::TPoseRefusal::ZeroLength:
        return "edit.tpose.refusal.zero_length";
    case wem::TPoseRefusal::NoHinge:
        return "edit.tpose.refusal.no_hinge";
    case wem::TPoseRefusal::JointLimits:
        return "edit.tpose.refusal.joint_limits";
    case wem::TPoseRefusal::Unreachable:
        return "edit.tpose.refusal.unreachable";
    case wem::TPoseRefusal::Overlaps:
        return "edit.tpose.refusal.overlaps";
    case wem::TPoseRefusal::None:
        break;
    }
    return "";
}

const char* CaseKey(wem::RebindCase which) {
    switch (which) {
    case wem::RebindCase::NonUniformScale:
        return "edit.tpose.case.non_uniform_scale";
    case wem::RebindCase::DontInherit:
        return "edit.tpose.case.dont_inherit";
    case wem::RebindCase::Billboard:
        return "edit.tpose.case.billboard";
    case wem::RebindCase::CollisionShape:
        return "edit.tpose.case.collision_shape";
    case wem::RebindCase::GlobalSequence:
        return "edit.tpose.case.global_sequence";
    case wem::RebindCase::Count:
        break;
    }
    return "";
}

const char* ScoreKindKey(wem::TPoseScoreKind kind) {
    switch (kind) {
    case wem::TPoseScoreKind::Aim:
        return "edit.tpose.score.aim";
    case wem::TPoseScoreKind::Heading:
        return "edit.tpose.score.heading";
    case wem::TPoseScoreKind::Level:
        return "edit.tpose.score.level";
    case wem::TPoseScoreKind::Roll:
        return "edit.tpose.score.roll";
    case wem::TPoseScoreKind::Mirror:
        return "edit.tpose.score.mirror";
    case wem::TPoseScoreKind::AnkleHeight:
        return "edit.tpose.score.ankle";
    case wem::TPoseScoreKind::Head:
        return "edit.tpose.score.head";
    case wem::TPoseScoreKind::Hips:
        return "edit.tpose.score.hips";
    }
    return "edit.tpose.score.aim";
}

const char* SideKey(wem::RigSide side) {
    return side == wem::RigSide::Left    ? "edit.tpose.side.left"
           : side == wem::RigSide::Right ? "edit.tpose.side.right"
                                         : "edit.tpose.side.centre";
}

/// A limb's own name: which side, and which kind. A row has to say which arm.
std::string LimbLabel(const wem::TPoseLimb& limb) {
    const char* kind =
        limb.limb == wem::RigLimb::Leg ? T("edit.tpose.limb.leg") : T("edit.tpose.limb.arm");
    return std::string(T(SideKey(limb.side))) + " " + kind;
}

} // namespace

void NodeInspector::BuildTPoseTab(edit::EditSession& session, wem::NodeTree& tree) {
    EditService& service = ctx_.app.Edit();
    TPoseState& state = service.TPose();
    const u32 model = session.ModelIndex();
    const wem::Model* owner =
        model < session.Document().models.size() ? &session.Document().models[model] : nullptr;
    if (owner == nullptr) {
        ImGui::TextUnformatted(T("edit.refused.no_model"));
        return;
    }

    // §3.2's table, one switch a row. Every row is a rule, because "T-pose" is
    // not one thing.
    ImGui::Spacing();
    if (ImGui::CollapsingHeader(T("edit.tpose.rules"), ImGuiTreeNodeFlags_DefaultOpen)) {
        wem::TPoseRules& rules = state.rules;
        ImGui::Checkbox(T("edit.tpose.rules.arms"), &rules.arms);
        ImGui::Checkbox(T("edit.tpose.rules.legs"), &rules.legs);
        ImGui::Checkbox(T("edit.tpose.rules.spine"), &rules.spineAndHead);
        ImGui::Checkbox(T("edit.tpose.rules.hands"), &rules.handsAndFeet);
        ImGui::Checkbox(T("edit.tpose.rules.symmetry"), &rules.symmetry);
        // R§2: the canon is HD's relaxed A, measured, and a strict T stays one
        // button away for a retarget. The arms' droop is the one number a
        // person tunes, so it is a slider; the rest of the canon is the
        // measurement's or the twin's, never a slider.
        if (ImGui::Button(T("edit.tpose.canon.hd"))) {
            rules.canon = wem::TPoseCanon{};
            service.ClearTPoseTwin(); // and the twin is looked for again
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", T("edit.tpose.canon.hd.tip"));
        ImGui::SameLine();
        if (ImGui::Button(T("edit.tpose.strict_t"))) {
            rules.canon = wem::TPoseCanon::StrictT();
            // A T is asked for (R§3.0's last rung): no twin answers it.
            service.ClearTPoseTwin(true);
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", T("edit.tpose.strict_t.tip"));
        ImGui::SetNextItemWidth(ui::kEditSnapStepWidth * 2.0f);
        ImGui::SliderFloat(T("edit.tpose.a_pose"), &rules.canon.armDownDeg, 0.0f, 90.0f, "%.0f deg");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", T("edit.tpose.a_pose.tip"));
    }

    // R§3.0: the twin, named or its absence. A DE unit out of the install finds
    // its HD twin by key; anything else can be handed one from disk (Q6).
    ImGui::Spacing();
    service.FindTPoseTwin();
    if (state.twinFrom == TPoseState::TwinFrom::Itself)
        ImGui::TextUnformatted(T("edit.tpose.twin.itself"));
    else if (state.twin.has_value())
        ImGui::Text(T("edit.tpose.twin"), state.twinName.c_str());
    else
        ImGui::TextUnformatted(T("edit.tpose.twin.none"));
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("edit.tpose.twin.tip"));
    ImGui::SameLine();
    if (ImGui::SmallButton(T("edit.tpose.twin.pick"))) {
        if (const std::optional<std::filesystem::path> file = PickModelToOpen())
            service.PickTPoseTwin(*file);
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("edit.tpose.twin.pick.tip"));
    if (state.twinFrom == TPoseState::TwinFrom::Picked) {
        ImGui::SameLine();
        if (ImGui::SmallButton(T("edit.tpose.twin.forget")))
            service.ClearTPoseTwin();
    }

    const wem::TPoseResult stored = edit::StoredTPose(*owner);
    // Solve says what it keeps: the joints set by hand survive it (§3.1).
    u32 yours = 0;
    for (const wem::TPoseJoint& joint : stored.joints)
        yours += joint.source == wem::TPoseSource::You ? 1u : 0u;
    char solveLabel[128];
    if (yours > 0)
        std::snprintf(solveLabel, sizeof solveLabel, T("edit.tpose.solve.keeps"), yours);
    else
        std::snprintf(solveLabel, sizeof solveLabel, "%s", T("edit.tpose.solve"));
    ImGui::Spacing();
    if (ImGui::Button(solveLabel, ImVec2(-FLT_MIN, 0.0f)))
        service.SolveTPose();
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("edit.tpose.solve.tip"));
    // A solve that found every limb already in the canon has rows and no
    // joints: the rows say so below, and that is not "no limbs".
    if (stored.empty() && state.solved.empty() && state.solved.limbs.empty()) {
        // A model with no limbs says so and offers nothing (§6).
        ImGui::Spacing();
        ImGui::TextWrapped("%s", T("edit.tpose.no_limbs"));
        return;
    }

    // R§4.1: open is armed. The pose is shown and every gesture corrects it;
    // Space held shows the rest beside it. The gestures have no control of
    // their own, so this is the one place that says they are there.
    ImGui::Spacing();
    if (!state.preview) {
        if (ImGui::Button(T("edit.tpose.show_pose")))
            state.preview = true;
    } else {
        ImGui::TextWrapped("%s", hotkeys::Expand(T(state.comparing ? "edit.tpose.comparing" : "edit.tpose.correct")).c_str());
        // The bones' colours while armed, named once.
        const auto swatch = [](u32 rgba, const char* key) {
            const ImVec4 c = ImGui::ColorConvertU32ToFloat4(rgba);
            ImGui::TextColored(c, "%s", T(key));
        };
        swatch(edit::kTPoseTwinRgba, "edit.tpose.legend.twin");
        ImGui::SameLine();
        swatch(edit::kTPoseSolvedRgba, "edit.tpose.legend.solved");
        ImGui::SameLine();
        swatch(edit::kTPoseYoursRgba, "edit.tpose.legend.yours");
        ImGui::Checkbox(T("edit.tpose.mirror_drag"), &state.mirrorDrag);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", T("edit.tpose.mirror_drag.tip"));
    }

    // Per limb: where the target came from, how far it turns, which rung the
    // hinge came off, and why a limb that could not be solved was not.
    if (!state.solved.limbs.empty()) {
        ImGui::Spacing();
        if (ImGui::CollapsingHeader(T("edit.tpose.limbs"), ImGuiTreeNodeFlags_DefaultOpen)) {
            for (const wem::TPoseLimb& limb : state.solved.limbs) {
                const std::string label = LimbLabel(limb);
                // R§3.8's three states: never applied, and the refusal says
                // why; applied and on target; applied, so far off, and why.
                if (limb.landing == wem::TPoseLanding::Refused) {
                    ImGui::TextWrapped("%s — %s", label.c_str(), T(RefusalKey(limb.refusal)));
                    continue;
                }
                // R§2: a limb the table found already in the canon is left as it is.
                if (limb.inCanon) {
                    ImGui::TextWrapped("%s — %s", label.c_str(), T("edit.tpose.in_canon"));
                    continue;
                }
                wem::TPoseSource source = wem::TPoseSource::None;
                for (const wem::TPoseJoint& joint : state.solved.joints)
                    if (joint.node == limb.end)
                        source = joint.source;
                // The hinge, and whose it was when the pair shares one (R§3.2).
                char hinge[256];
                if (limb.hinge.from != wem::RigSide::Centre && limb.hinge.from != limb.side)
                    std::snprintf(hinge, sizeof hinge, T("edit.tpose.hinge.from"),
                                  T(HingeKey(limb.hinge.source)), T(SideKey(limb.hinge.from)));
                else
                    std::snprintf(hinge, sizeof hinge, "%s", T(HingeKey(limb.hinge.source)));
                char landed[256];
                if (limb.landing == wem::TPoseLanding::Off)
                    std::snprintf(landed, sizeof landed, T("edit.tpose.landed.off"),
                                  static_cast<double>(limb.landedDeg), T(RefusalKey(limb.refusal)));
                else
                    std::snprintf(landed, sizeof landed, "%s", T("edit.tpose.landed.on_target"));
                // R§3.5: a leg bent further to stand level says by how much.
                char raised[128] = "";
                if (limb.raised > 0.0f)
                    std::snprintf(raised, sizeof raised, T("edit.tpose.raised"), static_cast<double>(limb.raised));
                ImGui::TextWrapped("%s — %.1f deg, %s, %s; %s%s", label.c_str(),
                                   static_cast<double>(limb.turnDeg), T(TPoseSourceKey(source)),
                                   hinge, landed, raised);
            }
        }
    }

    // R§4.2: every joint the pose turns, what turned it, and the two things a
    // person does to one: keep it through a re-solve, or put it back.
    if (!stored.joints.empty()) {
        ImGui::Spacing();
        if (ImGui::CollapsingHeader(T("edit.tpose.joints"))) {
            for (const wem::TPoseJoint& joint : stored.joints) {
                if (joint.node >= tree.size())
                    continue;
                ImGui::PushID(static_cast<int>(joint.node));
                char row[256];
                std::snprintf(row, sizeof row, "%s — %.1f deg, %s", tree.nodes[joint.node].name.c_str(),
                              static_cast<double>(joint.turnDeg), T(TPoseSourceKey(joint.source)));
                if (ImGui::Selectable(row, session.Selection().Contains(joint.node), 0,
                                      ImVec2(ImGui::GetContentRegionAvail().x - 120.0f, 0.0f)))
                    session.Selection().Set(joint.node);
                ImGui::SameLine();
                ImGui::BeginDisabled(joint.source == wem::TPoseSource::You);
                if (ImGui::SmallButton(T("edit.tpose.joint.lock"))) {
                    edit::SkinSetupEdit step = edit::LockTPoseJoint(session.Document().models[model], joint.node);
                    if (!step.empty())
                        session.Commit(edit::EditStep{std::move(step)});
                }
                ImGui::EndDisabled();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("%s", T("edit.tpose.joint.lock.tip"));
                ImGui::SameLine();
                if (ImGui::SmallButton(T("edit.tpose.joint.reset"))) {
                    edit::SkinSetupEdit step = edit::ResetTPoseJoint(session.Document().models[model], joint.node);
                    if (!step.empty()) {
                        session.Commit(edit::EditStep{std::move(step)});
                        state.report.reset();
                        service.ScoreTPose();
                    }
                }
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("%s", T("edit.tpose.joint.reset.tip"));
                ImGui::PopID();
            }
        }
    }

    // R§4.5: what is still off, from the same measurement the gates read.
    // Degrees over 5, an ankle gap over half a unit; a row selects its node.
    if (state.score.has_value()) {
        ImGui::Spacing();
        f32 ankles = 0;
        for (const wem::TPoseScoreRow& row : state.score->rows)
            if (row.kind == wem::TPoseScoreKind::AnkleHeight)
                ankles = std::max(ankles, row.value);
        ImGui::Text(T("edit.tpose.feet_level"), static_cast<double>(ankles));
        if (ImGui::CollapsingHeader(T("edit.tpose.still_off"), ImGuiTreeNodeFlags_DefaultOpen)) {
            u32 listed = 0;
            for (const wem::TPoseScoreRow& row : state.score->rows) {
                const bool units = row.kind == wem::TPoseScoreKind::AnkleHeight;
                if (row.value <= (units ? 0.5f : 5.0f) || row.node >= tree.size())
                    continue;
                ++listed;
                char line[256];
                std::snprintf(line, sizeof line, T(units ? "edit.tpose.still_off.units" : "edit.tpose.still_off.deg"),
                              tree.nodes[row.node].name.c_str(), T(ScoreKindKey(row.kind)),
                              static_cast<double>(row.value));
                ImGui::PushID(static_cast<int>(listed));
                if (ImGui::Selectable(line, session.Selection().Contains(row.node)))
                    session.Selection().Set(row.node);
                ImGui::PopID();
            }
            if (listed == 0)
                ImGui::TextWrapped("%s", T("edit.tpose.still_off.none"));
        }
    }

    // Make this the rest pose: the report FIRST, so nothing is rewritten
    // before it has been read.
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    // Q3: whether the figure also goes on the grid. Off, and its own switch.
    ImGui::Checkbox(T("edit.tpose.favour"), &state.favourAnimations);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("edit.tpose.favour.tip"));
    ImGui::Checkbox(T("edit.tpose.snap_grid"), &state.snapToGrid);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("edit.tpose.snap_grid.tip"));
    if (ImGui::Button(T("edit.tpose.make_rest"), ImVec2(-FLT_MIN, 0.0f)))
        service.MakeTPoseRest();
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("edit.tpose.make_rest.tip"));

    if (state.report.has_value()) {
        const wem::RebindResult& report = *state.report;
        ImGui::Spacing();
        ImGui::Text("%s", T("edit.tpose.report"));
        // R§4.6: what a person turned, and what moves with it, first.
        ImGui::BulletText(T("edit.tpose.report.joints"), static_cast<u32>(stored.joints.size()),
                          report.nodesMoved);
        ImGui::BulletText(T("edit.tpose.report.vertices"), report.verticesMoved);
        ImGui::BulletText(T("edit.tpose.report.keys"), report.keysRewritten, report.keysAdded);
        if (report.shapesMoved > 0)
            ImGui::BulletText(T("edit.tpose.report.shapes"), report.shapesMoved);
        ImGui::BulletText(T("edit.tpose.report.worst"),
                          static_cast<double>(report.worstVertexFraction * 100.0f));
        if (report.restDrift > 0.0f)
            ImGui::BulletText(T("edit.tpose.report.drift"),
                              static_cast<double>(report.restDrift * 100.0f));
        // Every structural row that applies, named and never worked around.
        for (const wem::RebindStructural& row : report.cases) {
            const std::string node = NodeLabel(tree, row.node);
            ImGui::TextWrapped("%s — %s", T(CaseKey(row.which)), node.c_str());
        }
    }
}

// ---- Create -----------------------------------------------------------------

void NodeInspector::BuildCreateTab(edit::EditSession& session, wem::NodeTree& tree) {
    NodeCreateTool& create = overlay_.Create();
    create.SyncForm(tree, session);
    // The armed type's category is the one showing, however it was armed.
    if (create.Armed())
        category_ = static_cast<i32>(edit::CategoryOf(create.Tool()));

    // The categories as 3ds Max's Create panel opens: a row of icons, the one
    // chosen named under it, and its types under that.
    ImGui::Spacing();
    const ImGuiStyle& style = ImGui::GetStyle();
    constexpr i32 kCategories = static_cast<i32>(edit::CreateCategory::Count);
    const ImVec2 cell((ImGui::GetContentRegionAvail().x - style.ItemSpacing.x * (kCategories - 1)) /
                          kCategories,
                      ImGui::GetFrameHeight() * 1.6f);
    for (i32 c = 0; c < kCategories; ++c) {
        if (c > 0)
            ImGui::SameLine();
        ImGui::PushID(c);
        if (LitButton("##category", category_ == c, cell) && category_ != c) {
            category_ = c;
            overlay_.EndCreate();
        }
        wem::Node icon;
        icon.kind = kCategoryIcons[c];
        icon.resetPayloadForKind();
        const ImVec2 lo = ImGui::GetItemRectMin();
        const ImVec2 hi = ImGui::GetItemRectMax();
        ui::DrawNodeIcon(ImGui::GetWindowDrawList(), icon.kind,
                         ImVec2((lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f),
                         std::min(cell.x, cell.y) * 0.8f, edit::NodeKindColorRgba(icon));
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", T(kCategoryKeys[c]));
        ImGui::PopID();
    }
    ImGui::SeparatorText(T(kCategoryKeys[category_]));

    // Its types, two to a row, lit while the view is waiting to place one.
    const f32 half = (ImGui::GetContentRegionAvail().x - style.ItemSpacing.x) * 0.5f;
    i32 column = 0;
    for (u32 t = 0; t < static_cast<u32>(edit::CreateTool::Count); ++t) {
        const auto tool = static_cast<edit::CreateTool>(t);
        if (static_cast<i32>(edit::CategoryOf(tool)) != category_ ||
            !edit::ToolOffered(session.DrawnProfile(), tool))
            continue;
        if (column++ % 2 != 0)
            ImGui::SameLine();
        const bool armed = create.Armed() && create.Tool() == tool;
        if (LitButton(T(edit::CreateToolNameKey(tool)), armed, ImVec2(half, 0.0f))) {
            if (armed)
                overlay_.EndCreate();
            else
                overlay_.BeginCreate(tool);
        }
    }

    ImGui::SeparatorText(T("edit.create.name_parent"));
    ImGui::PushItemWidth(-kLabelWidth);
    // The name is the next node's, so there is none until a type is picked.
    if (create.Armed()) {
        ImGui::InputText(T("edit.panel.name"), &create.Name());
    } else {
        std::string none;
        ImGui::BeginDisabled();
        ImGui::InputText(T("edit.panel.name"), &none);
        ImGui::EndDisabled();
    }
    // A camera is always a root (`CreateParent`), so its parent is no choice.
    const bool camera = create.Armed() && create.Tool() == edit::CreateTool::Camera;
    u32& parent = create.Parent();
    ImGui::BeginDisabled(camera);
    if (ImGui::BeginCombo(T("edit.panel.parent"),
                          NodeLabel(tree, camera ? wem::kInvalidNode : parent).c_str())) {
        if (ImGui::Selectable(T("edit.panel.parent.root"), parent == wem::kInvalidNode))
            parent = wem::kInvalidNode;
        for (u32 i = 0; i < tree.size(); ++i) {
            ImGui::PushID(static_cast<i32>(i));
            if (ImGui::Selectable(NodeLabel(tree, i).c_str(), parent == i))
                parent = i;
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
    ImGui::PopItemWidth();

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::TextWrapped("%s", create.Armed() ? T(kToolNoteKeys[static_cast<usize>(create.Tool())])
                                            : T("edit.create.pick"));
}

// ---- Edit -------------------------------------------------------------------

void NodeInspector::BuildEditTab(edit::EditSession& session, wem::NodeTree& tree, u32 node) {
    // A change can arrive with no widget ever activated — a colour picker's
    // popup writes the swatch it was opened from — and the gesture it opened
    // then has no deactivation to close it. Nothing held is nothing being
    // dragged, so it closes here, one frame after the pointer let go.
    if (gesture_ != Gesture::None && !ImGui::IsAnyItemActive())
        EndGesture(session, tree);
    SyncScratch(tree, node);

    ImGui::Spacing();
    ImGui::PushItemWidth(-kLabelWidth);
    BuildIdentity(session, tree, node);
    BuildTransform(session, tree, node);
    BuildFlags(session, tree, node);
    ImGui::SeparatorText(T(kKindKeys[static_cast<usize>(tree.nodes[node].kind)]));
    BuildPayload(session, tree, node);
    BuildConstraints(session, tree, node);
    ImGui::PopItemWidth();
}

void NodeInspector::SyncScratch(const wem::NodeTree& tree, u32 node) {
    const wem::Node& self = tree.nodes[node];
    const bool moved = formNode_ != node;
    if (moved) {
        // A gesture belongs to the node it was opened on. Nothing can move the
        // selection mid-drag, so this is the safety net for the paths that can
        // take a widget away under an open one — a kind combo that changes which
        // fields exist, an undo that drops the node.
        gesture_ = Gesture::None;
        gestureNode_ = wem::kInvalidNode;
        gestureRest_.clear();
        formNode_ = node;
        nameBuffer_ = self.name;
        euler_ = edit::EulerOf(self.local.rotation) * kRadToDeg;
        return;
    }
    // Nothing is being typed or dragged, and the node's own values have moved on
    // (a gizmo drag, an undo): the scratch is stale, not authoritative.
    if (ImGui::IsAnyItemActive())
        return;
    if (nameBuffer_ != self.name)
        nameBuffer_ = self.name;
    if (!SameRotation(edit::QuatOfEuler(euler_ * kDegToRad), self.local.rotation))
        euler_ = edit::EulerOf(self.local.rotation) * kRadToDeg;
}

void NodeInspector::BuildIdentity(edit::EditSession& session, wem::NodeTree& tree, u32 node) {
    const wem::Node& self = tree.nodes[node];
    ImGui::SeparatorText(T("edit.panel.section.identity"));

    ImGui::InputText(T("edit.panel.name"), &nameBuffer_);
    // On the way out, not on every keystroke: a name typed letter by letter is
    // one edit, not eleven.
    if (ImGui::IsItemDeactivatedAfterEdit() && nameBuffer_ != self.name) {
        edit::NodeProps props = edit::CaptureNodeProps(tree, node);
        props.name = nameBuffer_;
        CommitProps(session, tree, node, std::move(props));
    }

    // Kind and parent are read-only here: both are structural, and both have a
    // consequence a form cannot show. Changing a kind throws its payload away,
    // and a new parent is the Hierarchy group's Link — picked in the view, with
    // the node kept where it is and a loop refused before it can be made.
    ImGui::LabelText(T("edit.panel.kind"), "%s", T(kKindKeys[static_cast<usize>(self.kind)]));
    ImGui::LabelText(T("edit.panel.parent"), "%s", NodeLabel(tree, self.parent).c_str());

    bool uniform = self.uniformScaleOnly;
    if (ImGui::Checkbox(T("edit.panel.uniform_scale"), &uniform)) {
        edit::NodeProps props = edit::CaptureNodeProps(tree, node);
        props.uniformScaleOnly = uniform;
        CommitProps(session, tree, node, std::move(props));
    }

    // The view's own two bits for THIS node (EDIT_MODE_WHEEL_PLAN.md §3): what
    // the wheel sets over a whole selection, per node and in the form that
    // names it. They are view state, not properties, so neither is journalled
    // and neither goes near `CommitProps`. Ticking either drops the node from
    // the selection, as the wheel's commands do — a gizmo standing on a node
    // nobody can see or touch is the question §3.5 exists to avoid.
    edit::NodeViewOptions& view = session.View();
    bool hidden = view.hidden.Contains(node);
    if (ImGui::Checkbox(T("edit.node.hidden"), &hidden)) {
        if (hidden) {
            view.hidden.Add(node);
            session.Selection().Remove(node);
        } else {
            view.hidden.Remove(node);
        }
    }
    if (ImGui::IsItemHovered())
        ui::Tooltip(hotkeys::WithKeys(T("edit.node.hide.tip"), hotkeys::Hotkey::Hide).c_str());
    ImGui::SameLine();
    bool frozen = view.frozen.Contains(node);
    if (ImGui::Checkbox(T("edit.node.frozen"), &frozen)) {
        if (frozen) {
            view.frozen.Add(node);
            session.Selection().Remove(node);
        } else {
            view.frozen.Remove(node);
        }
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("edit.node.freeze.tip"));
}

void NodeInspector::BuildTransform(edit::EditSession& session, wem::NodeTree& tree, u32 node) {
    ImGui::SeparatorText(T("edit.panel.section.transform"));

    wem::Transform local = tree.nodes[node].local;
    bool write = false;

    if (Drag3("edit.panel.translation", local.translation, 0.05f))
        write = true;
    TrackGesture(session, tree, node, Gesture::Rest);

    Vector3f degrees = euler_;
    if (Drag3("edit.panel.rotation", degrees, 0.5f)) {
        euler_ = degrees;
        // The exact inverse of the angles shown: `from_euler_angles` composes
        // the other way round and turned a typed angle into another rotation.
        local.rotation = edit::QuatOfEuler(euler_ * kDegToRad);
        write = true;
    }
    TrackGesture(session, tree, node, Gesture::Rest);

    if (Drag3("edit.panel.scale", local.scale, 0.01f))
        write = true;
    TrackGesture(session, tree, node, Gesture::Rest);

    if (write) {
        edit::SetNodeLocal(tree, node, local);
        session.MarkWritten();
    }

    // Derived, and shown because it is what a `.mdx` exporter writes (§9.3): if
    // this disagrees with the translation above, the file will not match the
    // picture.
    ImGui::BeginDisabled();
    Vector3f pivot = tree.nodes[node].pivot;
    Drag3("edit.panel.pivot", pivot, 0.0f);
    ImGui::EndDisabled();
}

void NodeInspector::BuildFlags(edit::EditSession& session, wem::NodeTree& tree, u32 node) {
    ImGui::SeparatorText(T("edit.panel.section.flags"));

    wem::NodeFlags flags = tree.nodes[node].flags;
    bool changed = false;
    changed |= FlagCheckbox("edit.panel.flag.hidden", flags, wem::NodeFlags::Hidden);
    changed |= FlagCheckbox("edit.panel.flag.no_translation", flags,
                            wem::NodeFlags::DontInheritTranslation);
    changed |=
        FlagCheckbox("edit.panel.flag.no_rotation", flags, wem::NodeFlags::DontInheritRotation);
    changed |= FlagCheckbox("edit.panel.flag.no_scale", flags, wem::NodeFlags::DontInheritScale);
    changed |= FlagCheckbox("edit.panel.flag.billboarded", flags, wem::NodeFlags::Billboarded);
    changed |= FlagCheckbox("edit.panel.flag.billboard_x", flags, wem::NodeFlags::BillboardLockX);
    changed |= FlagCheckbox("edit.panel.flag.billboard_y", flags, wem::NodeFlags::BillboardLockY);
    changed |= FlagCheckbox("edit.panel.flag.billboard_z", flags, wem::NodeFlags::BillboardLockZ);
    // `ModelSpace` is not here: only a Warcraft III PRE2 gives it a meaning,
    // so its form owns it (node_payload_forms.cpp).

    if (!changed)
        return;
    // An inherit bit moves the node's world bind without touching a local, so
    // this goes through `SetNodeProps` — which carries the pivot and the pose
    // rows with it — rather than writing the field.
    edit::NodeProps props = edit::CaptureNodeProps(tree, node);
    props.flags = flags;
    CommitProps(session, tree, node, std::move(props));
}

// ---- Gestures ---------------------------------------------------------------

void NodeInspector::BeginGesture(const wem::NodeTree& tree, u32 node, Gesture kind) {
    if (gesture_ != Gesture::None)
        return;
    gesture_ = kind;
    gestureNode_ = node;
    if (kind == Gesture::Rest)
        gestureRest_ = edit::CaptureNodeRests(tree, edit::NodesTouchedBy(tree, {node}));
    else
        gestureProps_ = edit::CaptureNodeProps(tree, node);
}

void NodeInspector::EndGesture(edit::EditSession& session, const wem::NodeTree& tree) {
    const Gesture kind = gesture_;
    const u32 node = gestureNode_;
    gesture_ = Gesture::None;
    gestureNode_ = wem::kInvalidNode;
    if (kind == Gesture::Rest) {
        session.Commit(edit::MakeRestEdit(std::move(gestureRest_), tree));
        gestureRest_.clear();
    } else if (kind == Gesture::Payload) {
        session.Commit(edit::MakePropsEdit(tree, node, std::move(gestureProps_)));
        gestureProps_ = {};
    }
}

void NodeInspector::TrackGesture(edit::EditSession& session, wem::NodeTree& tree, u32 node,
                                 Gesture kind) {
    // Activation, not the first change: a drag's first frame has already moved
    // the value, so capturing then would record the second state as the first.
    if (ImGui::IsItemActivated())
        BeginGesture(tree, node, kind);
    // Deactivation, edited or not: a click that changed nothing still has to
    // close the gesture, and the pair it makes is empty and never journalled.
    if (ImGui::IsItemDeactivated())
        EndGesture(session, tree);
}

void NodeInspector::CommitProps(edit::EditSession& session, wem::NodeTree& tree, u32 node,
                                edit::NodeProps props) {
    session.Commit(edit::SetNodeProps(tree, node, std::move(props)));
}

} // namespace whiteout::flakes

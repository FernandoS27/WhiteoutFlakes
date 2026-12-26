#include "edit/anim_clip_read.h"
#include "edit/rig_edits.h"
#include "imgui_ribbon.h"
#include "ui/hotkeys.h"
#include "ui/pick_lists.h"
#include "ui/services/node_panel.h"
#include "ui/services/rig_words.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/repose_state.h"
#include "edit/anim_curves.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/node_create.h"
#include "edit/node_limbs.h"
#include "edit/node_shapes.h"
#include "edit/pose_stage_edits.h"
#include "edit/profile_edits.h"
#include "edit/profile_mask.h"
#include "edit/rig_repose.h"
#include "edit/tpose_edits.h"
#include "edit/wheel_commands.h"
#include "imgui_palette.h"
#include "localization.h"
#include "number_fields.h"
#include "texture_thumbnail_cache.h"
#include "ui/file_dialogs.h"
#include "ui/form_kit.h"
#include "ui/game_names_ui.h"
#include "ui/mixed_fields.h"
#include "ui/node_glyphs.h"
#include "ui/services/ik_section.h"
#include "ui/services/node_overlay.h"
#include "ui/text_layout.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"
#include "ui/widgets.h"
#include "ui/workspace_layout.h"

#include <imgui.h>
// The mixed state of a checkbox: ImGuiItemFlags_MixedValue lives here.
#include <imgui_internal.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <variant>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

namespace {

using form_kit::T;
using form_kit::Id;
using form_kit::LitButton;

constexpr f32 kPi = 3.14159265358979323846f;
constexpr f32 kDegToRad = kPi / 180.0f;
constexpr f32 kRadToDeg = 180.0f / kPi;

/// What a label gets; the field takes the rest of the panel's width.
constexpr ui::Dp kLabelWidth{96.0f};

constexpr const char* kKindKeys[] = {
    "edit.kind.helper",        "edit.kind.bone",          "edit.kind.attachment",
    "edit.kind.light",         "edit.kind.camera",        "edit.kind.particle",
    "edit.kind.ribbon",        "edit.kind.event",         "edit.kind.collision",
    "edit.kind.wc3_particle1", "edit.kind.wc3_particle2", "edit.kind.wc3_ribbon",
    "edit.kind.sc2_particle",  "edit.kind.sc2_ribbon",    "edit.kind.wc3_corn",
    "edit.kind.m2_particle",   "edit.kind.sc2_force",     "edit.kind.sc2_warp",
    "edit.kind.facefx",        "edit.kind.projector",     "edit.kind.m2_ribbon",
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
    "edit.create.note.event",    "edit.create.note.omni",      "edit.create.note.aimed_light",
    "edit.create.note.aimed_light", "edit.create.note.camera",
    "edit.create.note.box",      "edit.create.note.sphere",    "edit.create.note.cylinder",
    "edit.create.note.particle", "edit.create.note.particle2", "edit.create.note.ribbon",
    "edit.create.note.corn",     "edit.create.note.facefx",    "edit.create.note.sc2_particle",
    "edit.create.note.sc2_ribbon", "edit.create.note.spline_ribbon", "edit.create.note.force_field",
    "edit.create.note.vertex_warp", "edit.create.note.hit_test", "edit.create.note.projector",
};
static_assert(std::size(kToolNoteKeys) == static_cast<usize>(edit::CreateTool::Count));

/// Two quaternions that differ only by the sign of every component are the same
/// rotation, so a euler scratch that produced either one is still current.
bool SameRotation(const Quaternion& a, const Quaternion& b) {
    const f32 d = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    return std::abs(std::abs(d) - 1.0f) < 1e-5f;
}

bool Drag3(const char* key, Vector3f& value, f32 speed) {
    return ui::DragFloat3(Id(key).c_str(), value.data.data(), speed, 0.0f, 0.0f, "%.3f");
}

/// One of the view's switches for a node: its icon alone, lit while it is on.
bool ViewToggle(const char* name, ui::Icon icon, bool on, const char* tip, hotkeys::Hotkey hotkey) {
    const f32 side = ImGui::GetFrameHeight();
    ImGui::PushID(name);
    const bool pressed = ui::SoftButton("##view", ImVec2(side, side), on);
    ImGui::PopID();
    const ImVec2 lo = ImGui::GetItemRectMin();
    ui::DrawIcon(ImGui::GetWindowDrawList(), icon, ImVec2(lo.x + side * 0.5f, lo.y + side * 0.5f), ui::IconSmall(),
                 ui::SoftButtonPaint(on));
    if (ImGui::IsItemHovered()) {
        const std::string words = std::string(T(name)) + "\n" + T(tip);
        ui::Tooltip(hotkey == hotkeys::Hotkey::Count ? words.c_str()
                                                     : hotkeys::WithKeys(words.c_str(), hotkey).c_str());
    }
    return pressed;
}

/// The turn the Rotation field shows. On a pivot rig, whose rest turns are its
/// bind frames, it is the frame against its parent's, a joint orient
/// (EDIT_MODE_BIND_ORIENTATION_PLAN.md BO5); elsewhere the rest's own.
Quaternion ShownTurn(const wem::NodeTree& tree, u32 node) {
    if (tree.rig != wem::RigConvention::PivotRelative)
        return tree.nodes[node].local.rotation;
    const Quaternion own = wem::FromMatrix(tree.bindFrame(node)).rotation;
    const u32 parent = tree.nodes[node].parent;
    if (parent >= tree.size())
        return own;
    return wem::FromMatrix(tree.bindFrame(parent)).rotation.inverse() * own;
}

} // namespace

const char* NodeKindKey(wem::NodeKind kind) {
    const usize index = static_cast<usize>(kind);
    return index < std::size(kKindKeys) ? kKindKeys[index] : "edit.kind.helper";
}

NodeInspector::NodeInspector(UiContext& ctx, NodeOverlay& overlay, CurveEditor& curves)
    : ctx_(ctx), overlay_(overlay), ik_(std::make_unique<IkSection>(ctx, IkSection::Host::Nodes)), curves_(curves) {}

NodeInspector::~NodeInspector() = default;

tools::TextureThumbnailCache* NodeInspector::Thumbnails() {
    const Document* doc = ctx_.app.Documents().Active();
    const void* provider = doc ? doc->provider.get() : nullptr;
    if (!thumbnails_ || thumbnailsProvider_ != provider) {
        thumbnails_.reset();
        thumbnailsProvider_ = provider;
        // The document's provider, so a texture missing from the model is
        // missing in the combo too.
        if (doc && doc->provider)
            thumbnails_ = std::make_unique<tools::TextureThumbnailCache>(ctx_.app.Service(), doc->provider, 64, 64);
    }
    const u64 frame = static_cast<u64>(ImGui::GetFrameCount());
    if (thumbnails_ && thumbnailsFrame_ != frame) {
        thumbnailsFrame_ = frame;
        thumbnails_->BeginFrame(frame);
    }
    return thumbnails_.get();
}

void NodeInspector::RenderOffscreen() {
    if (thumbnails_)
        thumbnails_->EndFrame();
}

void NodeInspector::Shutdown() {
    thumbnails_.reset();
    thumbnailsProvider_ = nullptr;
}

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

    if (ui::BeginSidePanel(app, Workspace::Nodes, T("edit.panel.title"))) {
        BuildBody(*session);
        // *Add IK*'s window, opened from the Edit tab's IK section.
        ik_->BuildWindow(*session);
    }
    ImGui::End();
}

namespace {

/// A FaceFX actor has no node chunk in its file: its own form is what it is
/// for, so it comes first. An event is what it plays before it is where it
/// stands: its form leads too.
bool FormLeads(wem::NodeKind kind) {
    return kind == wem::NodeKind::Wc3FaceFx || kind == wem::NodeKind::Event;
}

/// Whether @p node's kind has values of its own in the drawn profile, for a
/// form over several: a helper has none but StarCraft II's.
bool HasKindForm(const edit::EditSession& session, const wem::NodeTree& tree, u32 node) {
    return node < tree.size() && session.PresenceOf(node) != wem::NodePresence::Placement &&
           (tree.nodes[node].kind != wem::NodeKind::Helper || wem::IsStarCraft(session.DrawnProfile()));
}

} // namespace

void NodeInspector::BuildBody(edit::EditSession& session) {
    wem::NodeTree* tree = session.Nodes();
    if (!tree) {
        ImGui::TextUnformatted(T("edit.refused.no_model"));
        return;
    }
    if (!ImGui::BeginTabBar("##nodepanel"))
        return;

    // Reposing's button selects its tab on the way in and leaves it on the way
    // out, so the button never shows it off under a tab that still says it is
    // armed. The other tabs leave it on: a bone is looked up in Edit and the
    // pose goes on.
    const bool open = ctx_.app.Edit().ReposeOpen();
    const bool entering = open && !wasOpen_;
    const bool leaving = !open && wasOpen_;
    wasOpen_ = open;

    const ImGuiTabItemFlags createFlags =
        shotTab_ == 0 ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
    const bool showEdit = std::exchange(showEdit_, false);
    const ImGuiTabItemFlags editFlags =
        shotTab_ == 1 || (leaving && posedLast_) || showEdit ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;

    bool creating = false;
    if (ImGui::BeginTabItem(T("edit.panel.tab.create"), nullptr, createFlags)) {
        creating = true;
        BuildCreateTab(session, *tree);
        ImGui::EndTabItem();
    }
    // The third question a node editor asks, after what to add and what one
    // node is: what the whole rig should REST as (EDIT_MODE_REPOSING_DESIGN.md
    // §6). The ribbon's Reposing button selects it.
    const ImGuiTabItemFlags reposeFlags =
        shotTab_ == 2 || entering ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
    bool posing = false;
    if (ImGui::BeginTabItem(T("edit.panel.tab.repose"), nullptr, reposeFlags)) {
        posing = true;
        BuildReposeTab(session, *tree);
        ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem(T("edit.panel.tab.edit"), nullptr, editFlags)) {
        const edit::NodeSelection& selection = session.Selection();
        const u32 node = selection.Count() == 1 ? selection.Nodes().front() : wem::kInvalidNode;
        if (node < tree->size()) {
            BuildEditTab(session, *tree, node);
        } else {
            // A form that greys out eleven fields says less than one sentence.
            ui::WrappedText(selection.Empty() ? T("edit.panel.pick_one")
                                              : T("edit.panel.pick_one_of_many"));
            // Of the picked ones of the primary's kind, its form edits every
            // one (edit/node_spread.h).
            const u32 primary = selection.Primary();
            const bool alike = HasKindForm(session, *tree, primary) && !edit::NodesLike(session, primary).empty();
            if (alike)
                GuardGesture(session, *tree, primary);
            else
                formNode_ = wem::kInvalidNode;
            // What a whole selection is set at once: its place in the rig, its
            // flags, the profiles that hold it, and how its bones and helpers
            // are drawn.
            EndDisplayGesture(session, *tree);
            ImGui::PushItemWidth(-kLabelWidth);
            const bool leads = alike && FormLeads(tree->nodes[primary].kind);
            if (leads)
                BuildKindSection(session, *tree, primary);
            BuildRig(session, *tree);
            BuildFlags(session, *tree);
            BuildProfiles(session, *tree);
            BuildDisplay(session, *tree, wem::NodeKind::Bone, selection.Primary());
            BuildDisplay(session, *tree, wem::NodeKind::Helper, selection.Primary());
            if (alike && !leads)
                BuildKindSection(session, *tree, primary);
            ImGui::PopItemWidth();
        }
        ImGui::EndTabItem();
    }
    const ImGuiTabItemFlags groupFlags = shotTab_ == 3 ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
    if (ImGui::BeginTabItem(T("edit.panel.tab.groups"), nullptr, groupFlags)) {
        BuildGroupsTab(session, *tree);
        ImGui::EndTabItem();
    }
    ImGui::EndTabBar();
    // A click in the view places a node only while the form that says so is up.
    if (!creating)
        overlay_.EndCreate();
    if (posing) {
        sawRepose_ = true;
        // Picked by its tab rather than the button: open, and armed.
        if (!open && !leaving) {
            ctx_.app.Edit().SetReposeOpen(true);
            wasOpen_ = true;
        }
    } else if (creating && open && sawRepose_) {
        // A new node stands at the rest, so the rest is what is shown. Latched,
        // because a tab asked for with `SetSelected` does not come up until the
        // frame after: the button pressed here would turn off what it turned on.
        ctx_.app.Edit().SetReposeOpen(false);
        wasOpen_ = false;
    }
    if (!wasOpen_)
        sawRepose_ = false;
    posedLast_ = posing;
}

// ---- Reposing (EDIT_MODE_REPOSING_DESIGN.md §6) ------------------------------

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
        return "edit.repose.case.non_uniform_scale";
    case wem::RebindCase::DontInherit:
        return "edit.repose.case.dont_inherit";
    case wem::RebindCase::Billboard:
        return "edit.repose.case.billboard";
    case wem::RebindCase::CollisionShape:
        return "edit.repose.case.collision_shape";
    case wem::RebindCase::GlobalSequence:
        return "edit.repose.case.global_sequence";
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
    case wem::TPoseScoreKind::Curl:
        return "edit.tpose.score.curl";
    case wem::TPoseScoreKind::Palm:
        return "edit.tpose.score.palm";
    case wem::TPoseScoreKind::Trunk:
        return "edit.tpose.score.trunk";
    case wem::TPoseScoreKind::Twist:
        return "edit.tpose.score.twist";
    case wem::TPoseScoreKind::Facing:
        return "edit.tpose.score.facing";
    }
    return "edit.tpose.score.aim";
}

/// An arm's fingers, as its row ends (EDIT_MODE_TPOSE_NEXT_PLAN.md N6): how
/// many were bent and how many kept as set by hand. Empty for a leg, or for a
/// hand whose fingers were left as they are.
std::string FingersOf(const wem::TPoseLimb& limb) {
    std::string out;
    char text[128];
    if (limb.limb == wem::RigLimb::Arm && limb.digits > 0) {
        std::snprintf(text, sizeof text, T("edit.tpose.fingers"), limb.digits);
        out += text;
    }
    if (limb.limb == wem::RigLimb::Arm && limb.digitsHeld > 0) {
        std::snprintf(text, sizeof text, T("edit.tpose.fingers.held"), limb.digitsHeld);
        out += text;
    }
    return out;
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

void NodeInspector::BuildReposeTab(edit::EditSession& session, wem::NodeTree& tree) {
    EditService& service = ctx_.app.Edit();
    ReposeState& state = service.Repose();
    TPoseTool& tool = state.tpose;
    const u32 model = session.ModelIndex();
    const wem::Model* owner =
        model < session.Document().models.size() ? &session.Document().models[model] : nullptr;
    if (owner == nullptr) {
        ImGui::TextUnformatted(T("edit.refused.no_model"));
        return;
    }
    // An explicit-bind rig reposes by hand and by clip; the T-pose is hidden.
    const bool tposes = edit::TPoseRigRefusal(*owner) == nullptr;

    // What is posed and what is yours, read off the deltas and their sources
    // rather than the solve's rows: a node that was only moved counts (§0 row 9).
    std::vector<u32> posed;
    u32 yours = 0;
    for (u32 n = 0; n < tree.size(); ++n) {
        const wem::PoseDelta delta = edit::ReposeDeltaOf(*owner, n);
        const wem::TPoseSource source = edit::ReposeSourceOf(*owner, n);
        const bool turned = std::fabs(std::fabs(delta.rotation.w) - 1.0f) > 1e-6f;
        if (turned || delta.translation.length() > 1e-6f || source != wem::TPoseSource::None)
            posed.push_back(n);
        yours += source == wem::TPoseSource::You ? 1u : 0u;
    }

    // The mode, and what a gesture does in it (§4).
    ImGui::Spacing();
    char header[128];
    i18n::Format(header, sizeof header, "edit.repose.header", static_cast<u32>(posed.size()),
                 yours);
    ImGui::TextUnformatted(header);
    ui::WrappedText(
        hotkeys::Expand(T(state.comparing ? "edit.repose.comparing" : "edit.repose.correct"))
            .c_str());
    // The bones' colours while armed, named once.
    const auto swatch = [](u32 rgba, const char* key) {
        const ImVec4 c = ImGui::ColorConvertU32ToFloat4(rgba);
        ImGui::TextColored(ui::ChromeInk(c), "%s", T(key));
    };
    if (tposes) {
        swatch(edit::kTPoseTwinRgba, "edit.repose.legend.twin");
        ImGui::SameLine();
        swatch(edit::kTPoseSolvedRgba, "edit.repose.legend.solved");
        ImGui::SameLine();
    }
    swatch(edit::kTPoseClipRgba, "edit.repose.legend.clip");
    ImGui::SameLine();
    swatch(edit::kTPoseYoursRgba, "edit.repose.legend.yours");
    // Its own ID: in Korean it reads as the T-Pose rules' Symmetry.
    ImGui::PushID("mirrordrag");
    ImGui::Checkbox(T("edit.repose.mirror_drag"), &state.mirrorDrag);
    ImGui::PopID();
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("edit.repose.mirror_drag.tip"));

    // ▸ T-Pose (§6.1): the solver's section, whole, as a tool.
    ImGui::Spacing();
    if (tposes && shotTPoseOpen_)
        ImGui::SetNextItemOpen(true);
    if (tposes && ImGui::CollapsingHeader(T("edit.tpose"))) {
        // §3.2's table, one switch a row. Every row is a rule, because
        // "T-pose" is not one thing.
        wem::TPoseRules& rules = tool.rules;
        ImGui::Checkbox(T("edit.tpose.rules.arms"), &rules.arms);
        ImGui::Checkbox(T("edit.tpose.rules.legs"), &rules.legs);
        ImGui::Checkbox(T("edit.tpose.rules.spine"), &rules.spineAndHead);
        ImGui::Checkbox(T("edit.tpose.rules.hands"), &rules.handsAndFeet);
        // Q2: a switch of its own, so a hand can be turned and its grip kept.
        ImGui::Checkbox(T("edit.tpose.rules.fingers"), &rules.fingers);
        ImGui::Checkbox(T("edit.tpose.rules.symmetry"), &rules.symmetry);
        // R§2: the canon is HD's relaxed A, measured, and a strict T stays one
        // button away for a retarget. The arms' droop is the one number a
        // person tunes, so it is a slider.
        if (ImGui::Button(T("edit.tpose.canon.hd"))) {
            rules.canon = wem::TPoseCanon{};
            // The install's twin is looked for again; one picked stays.
            if (tool.twinFrom != TPoseTool::TwinFrom::Picked)
                service.ClearTPoseTwin();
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
        ui::SliderFloat(T("edit.tpose.a_pose"), &rules.canon.armDownDeg, 0.0f, 90.0f, "%.0f deg");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", T("edit.tpose.a_pose.tip"));

        // R§3.0: the twin, named or its absence.
        service.FindTPoseTwin();
        if (tool.twinFrom == TPoseTool::TwinFrom::Itself)
            ImGui::TextUnformatted(T("edit.tpose.twin.itself"));
        else if (tool.twin.has_value())
            ImGui::Text(T(tool.twinFrom == TPoseTool::TwinFrom::Install ? "edit.tpose.twin.hd" : "edit.tpose.twin"),
                        tool.twinName.c_str());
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
        // Any twin can be let go of: a picked one gives way to the install's,
        // and the install's or the rig's own to the canon, until HD's A-pose
        // looks again.
        if (tool.twinFrom != TPoseTool::TwinFrom::None) {
            ImGui::SameLine();
            if (ImGui::SmallButton(T("edit.tpose.twin.forget")))
                service.ClearTPoseTwin(tool.twinFrom != TPoseTool::TwinFrom::Picked);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", T("edit.tpose.twin.forget.tip"));
        }

        // Solve says what it keeps: the joints set by hand survive it (§3.1).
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
        // A rig the record names no limb on says so and solves nothing (§6).
        bool anyLimb = false;
        for (u32 n = 0; n < tree.size() && !anyLimb; ++n)
            anyLimb = tree.nodes[n].rig.role == wem::RigRole::End && wem::LimbOf(tree, n).has_value();
        if (!anyLimb)
            ui::WrappedText(T("edit.tpose.no_limbs"));

        // Per limb: where the target came from, how far it turns, which rung
        // the hinge came off, and why a limb that could not be solved was not.
        for (const wem::TPoseLimb& limb : tool.solved.limbs) {
            const std::string label = LimbLabel(limb);
            // R§3.8's three states: never applied, and the refusal says why;
            // applied and on target; applied, so far off, and why.
            if (limb.landing == wem::TPoseLanding::Refused) {
                char line[512];
                std::snprintf(line, sizeof line, "%s — %s", label.c_str(),
                              T(RefusalKey(limb.refusal)));
                ui::WrappedText(line);
                continue;
            }
            // R§2: a limb the table found already in the canon is left as it
            // is, and so is one with a joint set by hand (§3.1).
            if (limb.inCanon || limb.held) {
                char line[512];
                std::snprintf(line, sizeof line, "%s — %s%s", label.c_str(),
                              T(limb.held ? "edit.tpose.held" : "edit.tpose.in_canon"),
                              FingersOf(limb).c_str());
                ui::WrappedText(line);
                continue;
            }
            wem::TPoseSource source = wem::TPoseSource::None;
            for (const wem::TPoseJoint& joint : tool.solved.joints)
                if (joint.node == limb.end)
                    source = joint.source;
            // The hinge, and whose it was when the pair shares one (R§3.2).
            char hinge[256];
            if (limb.hinge.from != wem::RigSide::Centre && limb.hinge.from != limb.side)
                i18n::Format(hinge, sizeof hinge, "edit.tpose.hinge.from",
                             T(HingeKey(limb.hinge.source)), T(SideKey(limb.hinge.from)));
            else
                std::snprintf(hinge, sizeof hinge, "%s", T(HingeKey(limb.hinge.source)));
            char landed[256];
            if (limb.landing == wem::TPoseLanding::Off)
                i18n::Format(landed, sizeof landed, "edit.tpose.landed.off",
                             static_cast<double>(limb.landedDeg), T(RefusalKey(limb.refusal)));
            else
                std::snprintf(landed, sizeof landed, "%s", T("edit.tpose.landed.on_target"));
            // R§3.5: a leg bent further to stand level says by how much.
            char raised[128] = "";
            if (limb.raised > 0.0f)
                std::snprintf(raised, sizeof raised, T("edit.tpose.raised"), static_cast<double>(limb.raised));
            char line[1024];
            std::snprintf(line, sizeof line, "%s — %.1f deg, %s, %s; %s%s%s", label.c_str(),
                          static_cast<double>(limb.turnDeg), T(TPoseSourceKey(source)), hinge,
                          landed, raised, FingersOf(limb).c_str());
            ui::WrappedText(line);
        }
        // N3: the trunk, one line — where its shape came from, and whether its
        // twist came out; a tree with no bind frames and no twin is left as bound.
        if (const wem::TPoseTrunk& trunk = tool.solved.trunk; trunk.tip != wem::kInvalidNode) {
            if (!trunk.fromTwin && !trunk.frames) {
                ui::WrappedText(T("edit.tpose.trunk.no_frames"));
            } else {
                char line[256];
                i18n::Format(line, sizeof line, "edit.tpose.trunk", trunk.joints,
                             static_cast<double>(trunk.turnDeg));
                std::string text = line;
                text += "; ";
                text += T(trunk.fromTwin ? "edit.tpose.trunk.twin" : "edit.tpose.trunk.lean_kept");
                if (trunk.frames) {
                    text += "; ";
                    text += T("edit.tpose.trunk.frames");
                }
                ui::WrappedText(text.c_str());
            }
        }

        // R§4.5: what is still off, from the same measurement the gates read.
        // Degrees over 5, an ankle gap over half a unit; a row selects its node.
        if (tool.score.has_value()) {
            f32 ankles = 0;
            for (const wem::TPoseScoreRow& row : tool.score->rows)
                if (row.kind == wem::TPoseScoreKind::AnkleHeight)
                    ankles = std::max(ankles, row.value);
            ImGui::Text(T("edit.tpose.feet_level"), static_cast<double>(ankles));
            ImGui::TextDisabled("%s", T("edit.tpose.still_off"));
            u32 listed = 0;
            for (const wem::TPoseScoreRow& row : tool.score->rows) {
                const bool units = row.kind == wem::TPoseScoreKind::AnkleHeight;
                if (row.value <= (units ? 0.5f : 5.0f) || row.node >= tree.size())
                    continue;
                ++listed;
                char line[256];
                i18n::Format(line, sizeof line,
                             units ? "edit.tpose.still_off.units" : "edit.tpose.still_off.deg",
                             tree.nodes[row.node].name.c_str(), T(ScoreKindKey(row.kind)),
                             static_cast<double>(row.value));
                ImGui::PushID(static_cast<int>(listed));
                if (ui::PickRow(line, session.Selection().Contains(row.node)))
                    session.Selection().Set(row.node);
                ImGui::PopID();
            }
            if (listed == 0)
                ui::WrappedText(T("edit.tpose.still_off.none"));
        }
    }

    // ▸ From a clip (§6.2): a frame of an animation as the whole pose, then a
    // pose like any other, to correct by hand and make the rest.
    if (shotClipOpen_)
        ImGui::SetNextItemOpen(true);
    if (ImGui::CollapsingHeader(T("edit.repose.clip"))) {
        const wem::Document& document = session.Document();
        const bool picked = edit::IsModelClip(document, model, state.clip);
        // A global loop is a clock of its own, never a pose.
        const std::vector<u32> animations = edit::ListTimelineClips(document, model).animations;
        if (ui::SearchCombo combo(T("edit.repose.clip.pick"),
                                  picked ? document.clips[state.clip].name.c_str() : T("edit.repose.clip.none"),
                                  animations.size());
            combo && ui::AnimationRows(combo, document, animations, state.clip))
            state.clipMs = 0;
        if (picked) {
            const i32 length = static_cast<i32>(edit::ClipMs(document.clips[state.clip]));
            i32 ms = std::min(static_cast<i32>(state.clipMs), length);
            if (ui::SliderInt(T("edit.repose.clip.frame"), &ms, 0, length, "%d ms", ImGuiSliderFlags_AlwaysClamp))
                state.clipMs = static_cast<u32>(std::max(ms, 0));
            if (ImGui::Button(T("edit.repose.clip.take"), ImVec2(-FLT_MIN, 0.0f)))
                service.TakeReposeClipFrame();
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", T("edit.repose.clip.take.tip"));
        }
        if (!state.clipScaled.empty()) {
            char line[256];
            std::snprintf(line, sizeof line, T("edit.repose.clip.scaled"), static_cast<u32>(state.clipScaled.size()));
            ui::WrappedText(line);
        }
    }

    // The selection's verbs, as the wheel's Repose ▸ fires them (§6.3).
    ImGui::Spacing();
    ImGui::TextDisabled("%s", T("edit.repose.selection"));
    {
        const std::vector<u32> picked = session.Selection().Nodes();
        const bool limbs = tposes && !edit::TPoseLimbJoints(*owner, picked).empty();
        // A row that wraps where the panel is too narrow for the next one.
        const f32 right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
        bool first = true;
        const auto verb = [&](const char* key, bool enabled, edit::wheel::ReposeCommand command) {
            const f32 width = ImGui::CalcTextSize(T(key)).x + ImGui::GetStyle().FramePadding.x * 2.0f;
            if (!first) {
                ImGui::SameLine();
                if (ImGui::GetCursorScreenPos().x + width > right)
                    ImGui::NewLine();
            }
            first = false;
            ImGui::BeginDisabled(!enabled);
            if (ImGui::SmallButton(T(key)))
                service.ReposeVerb(command);
            ImGui::EndDisabled();
            if (!enabled && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s", T(picked.empty() ? "edit.panel.pick_one" : "edit.wheel.repose.no_limb"));
        };
        verb("edit.wheel.repose.zero", !picked.empty(), edit::wheel::kReposeZero);
        if (tposes) {
            verb("edit.wheel.repose.mirror", limbs, edit::wheel::kReposeMirror);
            verb("edit.wheel.repose.straighten", limbs, edit::wheel::kReposeStraighten);
            verb("edit.wheel.repose.match", limbs, edit::wheel::kReposeMatch);
        }
    }

    // Every node the pose holds, what put it there, and the two things a
    // person does to one: keep it through a re-solve, or put it back.
    if (!posed.empty()) {
        ImGui::Spacing();
        if (ImGui::CollapsingHeader(T("edit.repose.joints"))) {
            for (const u32 n : posed) {
                const wem::PoseDelta delta = edit::ReposeDeltaOf(*owner, n);
                const wem::TPoseSource source = edit::ReposeSourceOf(*owner, n);
                const f32 turnDeg = 2.0f * std::acos(std::min(1.0f, std::fabs(delta.rotation.w))) * 180.0f / 3.14159265f;
                char moved[64] = "";
                if (delta.translation.length() > 1e-6f)
                    std::snprintf(moved, sizeof moved, T("edit.repose.moved"),
                                  static_cast<double>(delta.translation.length()));
                const std::string role =
                    T((std::string("rig.role.") + wem::ToString(tree.nodes[n].rig.role)).c_str());
                char row[320];
                std::snprintf(row, sizeof row, "%s — %s, %.1f deg%s%s, %s", tree.nodes[n].name.c_str(), role.c_str(),
                              static_cast<double>(turnDeg), moved[0] ? ", " : "", moved, T(TPoseSourceKey(source)));
                ImGui::PushID(static_cast<int>(n));
                if (ui::PickRow(row, session.Selection().Contains(n), 0,
                                ImVec2(ImGui::GetContentRegionAvail().x - ui::Dp(tposes ? 120.0f : 60.0f), 0.0f)))
                    session.Selection().Set(n);
                // Lock keeps a turn through a re-solve, which a rig without
                // the T-pose never runs.
                if (tposes) {
                    ImGui::SameLine();
                    ImGui::BeginDisabled(source == wem::TPoseSource::You);
                    if (ImGui::SmallButton(T("edit.repose.joint.lock"))) {
                        edit::SkinSetupEdit step = edit::LockReposeJoint(session.Document().models[model], n);
                        if (!step.empty())
                            session.Commit(std::move(step));
                    }
                    ImGui::EndDisabled();
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                        ImGui::SetTooltip("%s", T("edit.repose.joint.lock.tip"));
                }
                ImGui::SameLine();
                if (ImGui::SmallButton(T("edit.repose.joint.reset"))) {
                    edit::SkinSetupEdit step = edit::ResetReposeJoint(session.Document().models[model], n);
                    if (!step.empty()) {
                        session.Commit(std::move(step));
                        service.ScoreTPose();
                    }
                }
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("%s", T("edit.repose.joint.reset.tip"));
                ImGui::PopID();
            }
        }
    } else {
        ImGui::Spacing();
        ui::WrappedText(T(tposes ? "edit.repose.empty" : "edit.repose.empty.no_tpose"));
    }

    // Make this the rest pose: the report FIRST, so nothing is rewritten
    // before it has been read.
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    // §5.3: one choice per press. The grid lift is on the rest alone, so it
    // plays as before either way.
    ImGui::TextUnformatted(T("edit.repose.animations"));
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("edit.repose.animations.tip"));
    ImGui::SameLine();
    if (ImGui::RadioButton(T("edit.repose.animations.before"), !state.takeTheChange))
        state.takeTheChange = false;
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("edit.repose.animations.before.tip"));
    ImGui::SameLine();
    if (ImGui::RadioButton(T("edit.repose.animations.change"), state.takeTheChange))
        state.takeTheChange = true;
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("edit.repose.animations.change.tip"));
    ImGui::Checkbox(T("edit.repose.favour"), &state.favourAnimations);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("edit.repose.favour.tip"));
    ImGui::Checkbox(T("edit.repose.snap_grid"), &state.snapToGrid);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("edit.repose.snap_grid.tip"));

    if (state.measuring) {
        ImGui::TextDisabled("%s", T("edit.repose.report.measuring"));
    } else if (state.report.has_value()) {
        const wem::RebindResult& report = *state.report;
        if (!report.ok) {
            ui::WrappedText(T("edit.repose.refused"));
        } else {
            ImGui::Text("%s", T("edit.repose.report"));
            // R§4.6: what a person turned and moved, and what moves with it, first.
            ImGui::BulletText("%s",
                              i18n::Formatted("edit.repose.report.joints",
                                              static_cast<u32>(posed.size()), report.nodesMoved)
                                  .c_str());
            ImGui::BulletText(T("edit.repose.report.vertices"), report.verticesMoved);
            ImGui::BulletText("%s", i18n::Formatted("edit.repose.report.keys", report.keysRewritten,
                                                    report.keysAdded)
                                        .c_str());
            if (report.shapesMoved > 0)
                ImGui::BulletText(T("edit.repose.report.shapes"), report.shapesMoved);
            ImGui::BulletText(T("edit.repose.report.worst"), static_cast<double>(report.worstVertexFraction * 100.0f));
            if (report.restDrift > 0.0f)
                ImGui::BulletText(T("edit.repose.report.drift"), static_cast<double>(report.restDrift * 100.0f));
            // Every structural row that applies, named and never worked around.
            for (const wem::RebindStructural& row : report.cases) {
                const std::string node = NodeLabel(tree, row.node);
                char line[512];
                std::snprintf(line, sizeof line, "%s — %s", T(CaseKey(row.which)), node.c_str());
                ui::WrappedText(line);
            }
        }
    }
    const f32 half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
    ImGui::BeginDisabled(posed.empty() && !state.snapToGrid);
    if (ImGui::Button(T("edit.repose.make_rest"), ImVec2(half, 0.0f)))
        service.MakeReposeRest();
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", T(state.takeTheChange ? "edit.repose.make_rest.tip.carry" : "edit.repose.make_rest.tip"));
    ImGui::SameLine();
    ImGui::BeginDisabled(posed.empty());
    if (ImGui::Button(T("edit.repose.discard"), ImVec2(-FLT_MIN, 0.0f)))
        service.DiscardRepose();
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", T("edit.repose.discard.tip"));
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
        // On the accent the kind's own ink reads; on the panel it is darkened.
        const ImU32 ink = edit::NodeKindColorRgba(icon);
        ui::DrawNodeIcon(ImGui::GetWindowDrawList(), icon.kind,
                         ImVec2((lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f),
                         std::min(cell.x, cell.y) * 0.8f, category_ == c ? ink : ui::ChromeInk(ink));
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
    // Under the Camera type: one made where the view stands, looking where it
    // looks. A press, not a tool to place, so it is a row of its own.
    if (static_cast<i32>(edit::CategoryOf(edit::CreateTool::Camera)) == category_ &&
        edit::ToolOffered(session.DrawnProfile(), edit::CreateTool::Camera)) {
        if (ImGui::Button(T("viewport.view.create_camera"), ImVec2(-FLT_MIN, 0.0f)))
            overlay_.CreateCameraFromView();
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", T("viewport.view.create_camera.tip"));
    }

    // The Particle System's shape, which its steps draw (D§16.3); a spline
    // or a mesh is set after, in the form.
    if (create.Armed() && create.Tool() == edit::CreateTool::Sc2Particle) {
        static constexpr std::pair<wem::Sc2EmitterShape, const char*> kShapes[] = {
            {wem::Sc2EmitterShape::Point, "edit.shape.point"},       {wem::Sc2EmitterShape::Sphere, "edit.shape.sphere"},
            {wem::Sc2EmitterShape::Box, "edit.shape.box"},           {wem::Sc2EmitterShape::Cylinder, "edit.shape.cylinder"},
            {wem::Sc2EmitterShape::Disc, "edit.shape.disc"},         {wem::Sc2EmitterShape::Plane, "edit.shape.plane"}};
        ImGui::PushItemWidth(-kLabelWidth);
        const char* shown = "edit.shape.point";
        for (const auto& [shape, key] : kShapes)
            if (shape == create.Sc2Shape())
                shown = key;
        if (ImGui::BeginCombo(T("edit.create.shape"), T(shown))) {
            for (const auto& [shape, key] : kShapes)
                if (ImGui::Selectable(T(key), shape == create.Sc2Shape()))
                    create.SetSc2Shape(shape, tree, session);
            ImGui::EndCombo();
        }
        ImGui::PopItemWidth();
    }
    // The Hit Test's shape, the same way; a mesh has no steps to draw it by.
    if (create.Armed() && create.Tool() == edit::CreateTool::HitTest) {
        using HitShape = wem::native::M3HitTestShapeType;
        static constexpr std::pair<HitShape, const char*> kShapes[] = {{HitShape::Sphere, "edit.shape.sphere"},
                                                                       {HitShape::Box, "edit.shape.box"},
                                                                       {HitShape::Capsule, "edit.shape.capsule"},
                                                                       {HitShape::Cylinder, "edit.shape.cylinder"}};
        ImGui::PushItemWidth(-kLabelWidth);
        const char* shown = "edit.shape.sphere";
        for (const auto& [shape, key] : kShapes)
            if (shape == create.HitShape())
                shown = key;
        if (ImGui::BeginCombo(T("edit.create.shape"), T(shown))) {
            for (const auto& [shape, key] : kShapes)
                if (ImGui::Selectable(T(key), shape == create.HitShape()))
                    create.SetHitShape(shape, tree, session);
            ImGui::EndCombo();
        }
        ImGui::PopItemWidth();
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
    // A camera or a FaceFX actor is always a root (`RootOnly`): no choice.
    const bool rooted = create.Armed() && edit::RootOnly(create.Tool());
    u32& parent = create.Parent();
    ImGui::BeginDisabled(rooted);
    ImGui::SetNextItemWidth(ui::GoToFieldWidth());
    if (ui::SearchCombo combo("##parent", NodeLabel(tree, rooted ? wem::kInvalidNode : parent).c_str(), tree.size());
        combo) {
        const u32 was = parent;
        if (combo.Row(T("edit.panel.parent.root"), was == wem::kInvalidNode))
            parent = wem::kInvalidNode;
        for (u32 i = 0; i < tree.size(); ++i) {
            if (tree.nodes[i].removed)
                continue;
            ImGui::PushID(static_cast<i32>(i));
            if (combo.Row(NodeLabel(tree, i).c_str(), was == i))
                parent = i;
            ImGui::PopID();
        }
    }
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
    if (const bool asking = overlay_.Asking("create.parent"); ui::PickInViewButton("parent", asking)) {
        if (asking)
            overlay_.CancelLinkPick();
        else
            overlay_.BeginNodeAsk({.id = "create.parent",
                                   .label = "edit.panel.parent",
                                   .fits = [](const wem::NodeTree&, u32) { return true; },
                                   .take = [this](edit::EditSession&, u32 node) { overlay_.Create().Parent() = node; }});
    }
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
    ImGui::TextUnformatted(T("edit.panel.parent"));
    ImGui::EndDisabled();
    ImGui::PopItemWidth();

    ImGui::Spacing();
    ImGui::Separator();
    // Which step a shape is on, said here as well as at the pointer, as Mesh
    // Create's tab says it: the hand is on the mouse, the eye often here.
    if (create.Armed() && create.StepCount() > 1) {
        char step[192];
        i18n::Format(step, sizeof(step), "edit.mesh.step.of", static_cast<int>(create.StepNumber()),
                     static_cast<int>(create.StepCount()),
                     hotkeys::Expand(T(create.StepKey())).c_str());
        ui::WrappedText(step);
    }
    ui::WrappedText(create.Armed() ? T(kToolNoteKeys[static_cast<usize>(create.Tool())])
                                   : T("edit.create.pick"));
}

// ---- Edit -------------------------------------------------------------------

void NodeInspector::GuardGesture(edit::EditSession& session, const wem::NodeTree& tree, u32 node) {
    // A change can arrive with no widget ever activated — a colour picker's
    // popup writes the swatch it was opened from — and the gesture it opened
    // then has no deactivation to close it. Nothing held is nothing being
    // dragged, so it closes here, one frame after the pointer let go.
    if (gesture_ != Gesture::None && !ImGui::IsAnyItemActive())
        EndGesture(session, tree);
    SyncScratch(tree, node);
}

void NodeInspector::BuildKindForm(edit::EditSession& session, wem::NodeTree& tree, u32 node) {
    // A node the drawn profile writes as a helper is one there: what its kind
    // holds is the other profiles', and not this one's to edit.
    if (session.PresenceOf(node) == wem::NodePresence::Placement) {
        char note[256];
        std::snprintf(note, sizeof(note), T("edit.mask.placement"), T(edit::ProfileNameKey(session.Profile())));
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ui::WrappedText(note);
        ImGui::PopStyleColor();
    } else {
        BuildPayload(session, tree, node);
    }
}

void NodeInspector::BuildKindSection(edit::EditSession& session, wem::NodeTree& tree, u32 node) {
    // How many of the picked ones the form edits, in its name.
    const char* const key = kKindKeys[static_cast<usize>(tree.nodes[node].kind)];
    const usize several = edit::NodesLike(session, node).size() + 1;
    const std::string title =
        several > 1 ? i18n::Formatted("edit.panel.counted", T(key), static_cast<i32>(several)) : std::string(T(key));
    const bool open = ui::KindSection(key, tree.nodes[node].kind, true, title.c_str());
    if (several > 1 && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ui::Tooltip(T("edit.panel.several.tip"));
    if (!open)
        return;
    // A StarCraft II effect's other tools are the Effects workspace's
    // (EDIT_MODE_SC2_EFFECTS_DESIGN.md §16.2): one press, the node kept.
    const wem::NodeKind kind = tree.nodes[node].kind;
    if (kind == wem::NodeKind::Sc2ParticleEmitter || kind == wem::NodeKind::Sc2RibbonEmitter) {
        if (ImGui::SmallButton(T("edit.panel.edit_in_effects")))
            ctx_.app.Edit().SetWorkspace(Workspace::Effects);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("%s", T("edit.panel.edit_in_effects.tip"));
    }
    BuildKindForm(session, tree, node);
}

void NodeInspector::BuildEditTab(edit::EditSession& session, wem::NodeTree& tree, u32 node) {
    GuardGesture(session, tree, node);
    EndDisplayGesture(session, tree);

    ImGui::Spacing();
    ImGui::PushItemWidth(-kLabelWidth);
    BuildIdentity(session, tree, node);
    // An IK goal or pole is the editor's and in no written file
    // (EDIT_MODE_LIMB_IK_DESIGN.md §5.2): how it is drawn comes first, and a
    // file's flags and kind form are not its. An action in the IK section may
    // renumber nodes, so nothing is drawn after one.
    if (edit::IsIkControl(session.Document().models[session.ModelIndex()], node)) {
        BuildDisplay(session, tree, tree.nodes[node].kind, node);
        BuildProfiles(session, tree);
        BuildTransform(session, tree, node);
        BuildConstraints(session, tree, node);
        ik_->Build(session, node);
        ImGui::PopItemWidth();
        return;
    }
    const bool leads = FormLeads(tree.nodes[node].kind);
    if (leads)
        BuildKindSection(session, tree, node);
    BuildTransform(session, tree, node);
    BuildRig(session, tree);
    BuildFlags(session, tree);
    BuildProfiles(session, tree);
    BuildDisplay(session, tree, tree.nodes[node].kind, node);
    BuildConstraints(session, tree, node);
    if (!ik_->Build(session, node) && !leads)
        BuildKindSection(session, tree, node);
    ImGui::PopItemWidth();
}

void NodeInspector::BuildEmbeddedForm(u32 node) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    wem::NodeTree* tree = session ? session->Nodes() : nullptr;
    if (!tree || node >= tree->size())
        return;
    GuardGesture(*session, *tree, node);
    ImGui::PushItemWidth(-kLabelWidth);
    embedded_ = true;
    BuildKindForm(*session, *tree, node);
    embedded_ = false;
    // A field this form does not have is not looked for again.
    revealSection_ = revealField_ = nullptr;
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
        gestureOthers_.clear();
        formNode_ = node;
        nameBuffer_ = self.name;
        euler_ = edit::EulerOf(ShownTurn(tree, node)) * kRadToDeg;
        return;
    }
    // Nothing is being typed or dragged, and the node's own values have moved on
    // (a gizmo drag, an undo): the scratch is stale, not authoritative.
    if (ImGui::IsAnyItemActive())
        return;
    if (nameBuffer_ != self.name)
        nameBuffer_ = self.name;
    if (!SameRotation(edit::QuatOfEuler(euler_ * kDegToRad), ShownTurn(tree, node)))
        euler_ = edit::EulerOf(ShownTurn(tree, node)) * kRadToDeg;
}

void NodeInspector::BuildIdentity(edit::EditSession& session, wem::NodeTree& tree, u32 node) {
    const wem::Node& self = tree.nodes[node];
    if (focusName_)
        ImGui::SetNextItemOpen(true);
    if (!ui::Section("edit.panel.section.identity", ui::Icon::Nodes))
        return;

    if (std::exchange(focusName_, false))
        ImGui::SetKeyboardFocusHere();
    ImGui::InputText(T("edit.panel.name"), &nameBuffer_);
    ImGui::SetItemTooltip("%s", hotkeys::Expand(T("edit.panel.name.tip")).c_str());
    // On the way out, not on every keystroke: a name typed letter by letter is
    // one edit, not eleven.
    if (ImGui::IsItemDeactivatedAfterEdit() && nameBuffer_ != self.name) {
        edit::NodeProps props = edit::CaptureNodeProps(tree, node);
        props.name = nameBuffer_;
        CommitProps(session, tree, node, std::move(props));
    }
    // StarCraft II's and Heroes' attachment points and special bones are the
    // game's own names (EDIT_MODE_SC2_PROFILE_PLAN.md S6.0), offered beside it.
    const wem::ProfileId drawn = session.DrawnProfile();
    if (wem::IsStarCraft(drawn) && (self.kind == wem::NodeKind::Attachment || self.kind == wem::NodeKind::Bone)) {
        std::string picked = nameBuffer_;
        const auto list =
            self.kind == wem::NodeKind::Attachment ? edit::GameNameList::Attachments : edit::GameNameList::Bones;
        if (ui::GameNamePicker(ctx_.app, "name", picked, drawn, list) && picked != self.name) {
            nameBuffer_ = picked;
            edit::NodeProps props = edit::CaptureNodeProps(tree, node);
            props.name = picked;
            CommitProps(session, tree, node, std::move(props));
        }
    }

    // Kind and parent are read-only here: both are structural, and both have a
    // consequence a form cannot show. Changing a kind throws its payload away,
    // and a new parent is the Hierarchy group's Link — picked in the view, with
    // the node kept where it is and a loop refused before it can be made.
    ImGui::LabelText(T("edit.panel.kind"), "%s", T(kKindKeys[static_cast<usize>(self.kind)]));
    ImGui::SetNextItemWidth(ui::GoToFieldWidth() - ImGui::GetFrameHeight() - ImGui::GetStyle().ItemInnerSpacing.x);
    ImGui::LabelText("##parent", "%s", NodeLabel(tree, self.parent).c_str());
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
    if (ui::PickInViewButton("parent", overlay_.Linking())) {
        if (overlay_.Linking())
            overlay_.CancelLinkPick();
        else
            overlay_.BeginLinkPick();
    }
    ui::GoToThenLabel(ctx_, T("edit.panel.parent"), UiContext::GoToRequest::Kind::Node, self.parent,
                      self.parent < tree.size());

    // The view's own three bits for THIS node (EDIT_MODE_WHEEL_PLAN.md §3): what
    // the wheel sets over a whole selection, per node and in the form that
    // names it. They are view state, not properties, so none is journalled and
    // none goes near `CommitProps`. Hiding or freezing drops the node from the
    // selection, as the wheel's commands do — a gizmo standing on a node nobody
    // can see or touch is the question §3.5 exists to avoid. A node seen
    // through stays selected: it is still picked and moved.
    edit::NodeViewOptions& view = session.View();
    const auto toggle = [&](const char* name, ui::Icon icon, auto& set, bool deselects, const char* tip,
                            hotkeys::Hotkey hotkey = hotkeys::Hotkey::Count) {
        const bool on = set.Contains(node);
        if (ViewToggle(name, icon, on, tip, hotkey)) {
            if (on)
                set.Remove(node);
            else
                set.Add(node);
            if (!on && deselects)
                session.Selection().Remove(node);
        }
        ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
    };
    toggle("edit.node.hidden", ui::Icon::Hidden, view.hidden, true, "edit.node.hide.tip", hotkeys::Hotkey::Hide);
    toggle("edit.node.frozen", ui::Icon::Frozen, view.frozen, true, "edit.node.freeze.tip");
    toggle("edit.node.see_through", ui::Icon::SeeThrough, view.seeThrough, false, "edit.node.see_through.tip");
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(T("edit.panel.in_view"));
}

void NodeInspector::BuildProfiles(edit::EditSession& session, const wem::NodeTree& tree) {
    const std::vector<u32> nodes = session.Selection().Nodes();
    if (nodes.empty())
        return;
    if (!ui::Section("edit.mask.section", ui::Icon::Profiles))
        return;
    std::vector<wem::ProfileMask> masks;
    for (const u32 node : nodes)
        if (node < tree.size())
            masks.push_back(tree.nodes[node].profiles);
    const wem::Document& document = session.Document();
    for (const wem::ProfileId profile : edit::kWorkspaceProfiles) {
        if (!document.carries(profile))
            continue;
        const wem::ProfileMask bits = edit::ProfileMaskBits(document, profile);
        const edit::MaskShare share = edit::ShareOf(masks, bits);
        bool on = share == edit::MaskShare::All;
        ImGui::PushID(static_cast<int>(profile));
        ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, share == edit::MaskShare::Some);
        const bool clicked = ImGui::Checkbox(T(edit::ProfileNameKey(profile)), &on);
        ImGui::PopItemFlag();
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", T("edit.mask.node.tip"));
        ImGui::PopID();
        // A mixed box takes every node in on its click.
        if (clicked)
            session.Commit(edit::SetNodeProfiles(session.Document(), session.ModelIndex(), nodes, bits,
                                                 share != edit::MaskShare::All));
    }
}

void NodeInspector::BuildTransform(edit::EditSession& session, wem::NodeTree& tree, u32 node) {
    if (!ui::Section("edit.panel.section.transform", ui::Icon::Transform))
        return;
    if (ctx_.app.Edit().ReposeOpen())
        form_kit::Note("edit.repose.rest_note");

    wem::Transform local = tree.nodes[node].local;
    bool write = false;

    if (Drag3("edit.panel.translation", local.translation, 0.05f))
        write = true;
    TrackGesture(session, tree, node, Gesture::Rest);

    // On a pivot rig the field is the joint orient, and a turn of it turns the
    // frame: the subtree with it, or the joint alone under Rigging (BO4), and
    // a turn of its own frame answers to the profile (the user's Q4).
    const bool pivotRig = tree.rig == wem::RigConvention::PivotRelative;
    const edit::TurnMode mode = session.Gizmo().rigging ? edit::TurnMode::Orient : edit::TurnMode::Rotate;
    const edit::OrientVerdict verdict = pivotRig && edit::TurnsOwnFrame(tree, node, mode)
                                            ? edit::OrientRefusal(session.Document(), session.Profile(), tree, node)
                                            : edit::OrientVerdict{};
    Vector3f degrees = euler_;
    ImGui::BeginDisabled(verdict.refused != nullptr);
    const bool turned = Drag3("edit.panel.rotation", degrees, 0.5f);
    ImGui::EndDisabled();
    if (verdict.refused && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", T(verdict.refused));
    if (turned) {
        euler_ = degrees;
        // The exact inverse of the angles shown: `from_euler_angles` composes
        // the other way round and turned a typed angle into another rotation.
        const Quaternion typed = edit::QuatOfEuler(euler_ * kDegToRad);
        if (pivotRig) {
            const u32 parent = tree.nodes[node].parent;
            const Quaternion above =
                parent < tree.size() ? wem::FromMatrix(tree.bindFrame(parent)).rotation : Quaternion{0, 0, 0, 1};
            const Quaternion was = wem::FromMatrix(tree.bindFrame(node)).rotation;
            wem::Transform turn;
            turn.rotation = (above * typed) * was.inverse();
            const Vector3f at = tree.nodes[node].pivot;
            edit::TurnRests(tree, {node},
                            Matrix44f::translation(at * -1.0f) * wem::ToMatrix(turn) * Matrix44f::translation(at),
                            mode);
            session.MarkWritten();
        } else {
            local.rotation = typed;
            write = true;
        }
    }
    TrackGesture(session, tree, node, Gesture::Rest);
    for (const char* said : {verdict.note, verdict.aim})
        if (said) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            ui::WrappedText(T(said));
            ImGui::PopStyleColor();
        }

    if (Drag3("edit.panel.scale", local.scale, 0.01f))
        write = true;
    TrackGesture(session, tree, node, Gesture::Rest);

    if (write) {
        if (session.Gizmo().rigging) {
            // Rigging (EDIT_MODE_RIGGING_DESIGN.md §1): the children keep
            // where they stand.
            const edit::RigMove move = edit::BeginRigMove(tree, std::span<const u32>(&node, 1));
            const Matrix44f target = wem::ToMatrix(local) * wem::ToMatrix(edit::EffectiveParentBind(tree, node));
            edit::ApplyRigMove(tree, move, std::span<const Matrix44f>(&target, 1));
        } else {
            edit::SetNodeLocal(tree, node, local);
        }
        session.MarkWritten();
    }

    bool uniform = tree.nodes[node].uniformScaleOnly;
    if (ImGui::Checkbox(T("edit.panel.uniform_scale"), &uniform)) {
        edit::NodeProps props = edit::CaptureNodeProps(tree, node);
        props.uniformScaleOnly = uniform;
        CommitProps(session, tree, node, std::move(props));
    }
    form_kit::Tip("edit.panel.uniform_scale.tip");

    // Derived, and shown because it is what a `.mdx` exporter writes (§9.3): if
    // this disagrees with the translation above, the file will not match the
    // picture.
    ImGui::BeginDisabled();
    Vector3f pivot = tree.nodes[node].pivot;
    Drag3("edit.panel.pivot", pivot, 0.0f);
    ImGui::EndDisabled();
}

namespace {

/// The selected records a display form edits (EDIT_MODE_RIGGING_DESIGN.md §6):
/// whether they share a field, and whether any holds something.
struct DisplayMix {
    const wem::NodeTree& tree;
    std::span<const u32> nodes;

    /// Some selected node holds another value of @p field than the first.
    template <class Field>
    bool Mixed(Field&& field) const {
        const auto first = field(tree.nodes[nodes.front()].display);
        return std::any_of(nodes.begin(), nodes.end(),
                           [&](u32 one) { return !(field(tree.nodes[one].display) == first); });
    }
    template <class Test>
    bool Any(Test&& test) const {
        return std::any_of(nodes.begin(), nodes.end(), [&](u32 one) { return test(tree.nodes[one].display); });
    }
};

/// A swatch over a colour packed as `NodeDisplay::color` packs one; what it
/// writes is opaque.
bool PackedSwatch(const char* id, u32& rgba) {
    f32 rgb[3] = {static_cast<f32>(rgba & 0xFFu) / 255.0f, static_cast<f32>((rgba >> 8) & 0xFFu) / 255.0f,
                  static_cast<f32>((rgba >> 16) & 0xFFu) / 255.0f};
    if (!ui::ColorEdit3(id, rgb, ImGuiColorEditFlags_NoInputs))
        return false;
    const auto byte = [](f32 v) { return static_cast<u32>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
    rgba = byte(rgb[0]) | (byte(rgb[1]) << 8) | (byte(rgb[2]) << 16) | 0xFF000000u;
    return true;
}

/// A bone's own fields of the display section: its size, a box's taper, the
/// fins and the length of a body no linked child ends. @p write sets one
/// field over the selection.
template <class Write>
void BoneDisplayFields(const DisplayMix& mix, const wem::NodeDisplay& shown, Write&& write) {
    const wem::NodeTree& tree = mix.tree;
    // Model units; 0 is the length's own, as an untouched bone has it.
    f32 width = shown.width;
    if (ui::DragFloat(T("edit.display.width"), &width, 0.01f, 0.0f, FLT_MAX,
                      ui::ShownAs(width > 0.0f ? "%.3f" : T("edit.display.auto"), mix.Mixed([](const wem::NodeDisplay& d) { return d.width; }))))
        write([&](wem::NodeDisplay& d, u32) { d.width = std::max(width, 0.0f); });
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("edit.display.width.tip"));
    f32 height = shown.height;
    if (ui::DragFloat(T("edit.display.height"), &height, 0.01f, 0.0f, FLT_MAX,
                      ui::ShownAs(height > 0.0f ? "%.3f" : T("edit.display.as_width"), mix.Mixed([](const wem::NodeDisplay& d) { return d.height; }))))
        write([&](wem::NodeDisplay& d, u32) { d.height = std::max(height, 0.0f); });
    ImGui::BeginDisabled(!mix.Any([](const wem::NodeDisplay& d) { return d.shape == wem::BoneShape::Box; }));
    f32 taper = shown.taper * 100.0f;
    if (ui::SliderFloat(T("edit.display.taper"), &taper, 0.0f, 100.0f,
                        ui::ShownAs("%.0f %%", mix.Mixed([](const wem::NodeDisplay& d) { return d.taper; }))))
        write([&](wem::NodeDisplay& d, u32) { d.taper = std::clamp(taper / 100.0f, 0.0f, 1.0f); });
    ImGui::EndDisabled();

    // Max's fins: side, front and back, and how far they stand off.
    static constexpr std::pair<const char*, u8> kFins[] = {{"edit.display.fin.side", wem::kBoneFinSide},
                                                           {"edit.display.fin.front", wem::kBoneFinFront},
                                                           {"edit.display.fin.back", wem::kBoneFinBack}};
    for (usize i = 0; i < std::size(kFins); ++i) {
        if (i > 0)
            ImGui::SameLine();
        const u8 bit = kFins[i].second;
        const auto has = [bit](const wem::NodeDisplay& d) { return (d.fins & bit) != 0; };
        bool on = !mix.Any([&](const wem::NodeDisplay& d) { return !has(d); });
        if (ui::MixedCheckbox(T(kFins[i].first), on, mix.Mixed(has))) {
            write([&](wem::NodeDisplay& d, u32) {
                d.fins = static_cast<u8>(on ? d.fins | bit : d.fins & ~bit);
                // A fin switched on with no size stands out a quarter of the
                // width, so it is seen.
                if (on && d.finSize <= 0.0f)
                    d.finSize = std::max(d.width, 0.01f) * 0.25f;
            });
        }
    }
    ImGui::BeginDisabled(!mix.Any([](const wem::NodeDisplay& d) { return d.fins != 0; }));
    f32 finSize = shown.finSize;
    if (ui::DragFloat(T("edit.display.fin_size"), &finSize, 0.01f, 0.0f, FLT_MAX,
                      ui::ShownAs("%.3f", mix.Mixed([](const wem::NodeDisplay& d) { return d.finSize; }))))
        write([&](wem::NodeDisplay& d, u32) { d.finSize = std::max(finSize, 0.0f); });
    ImGui::EndDisabled();

    // The length of a body no linked child ends; one that has a child runs
    // to it, and keeps the length it has.
    const auto ended = [&](u32 bone) { return edit::BodyChildOf(tree, bone) < tree.size(); };
    const bool toChild = std::all_of(mix.nodes.begin(), mix.nodes.end(), ended);
    ImGui::BeginDisabled(toChild);
    f32 length = shown.tip.length();
    if (ui::DragFloat(T("edit.display.length"), &length, 0.05f, 0.0f, FLT_MAX,
                      ui::ShownAs(length > 0.0f ? "%.3f" : T("edit.display.none"), mix.Mixed([](const wem::NodeDisplay& d) { return d.tip.length(); }))))
        write([&](wem::NodeDisplay& d, u32 bone) {
            if (!ended(bone))
                d.tip = edit::TipAtLength(tree, bone, std::max(length, 0.0f));
        });
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", T(toChild ? "edit.display.length.child" : "edit.display.length.tip"));
}

/// A helper's own fields (EDIT_MODE_RIGGING_DESIGN.md §8): its size end to
/// end, the axis a flat shape faces, and a star's points.
template <class Write>
void HelperDisplayFields(const DisplayMix& mix, const wem::HelperDisplay& shown, Write&& write) {
    const auto flatShape = [](wem::HelperShape shape) {
        return shape == wem::HelperShape::Square || shape == wem::HelperShape::Circle ||
               shape == wem::HelperShape::Star;
    };
    const bool anyFlat = mix.Any([&](const wem::NodeDisplay& d) { return flatShape(d.helper.shape); });
    const bool anySolid = mix.Any([&](const wem::NodeDisplay& d) { return !flatShape(d.helper.shape); });
    const auto size = [&](const char* key, f32 value, const char* zero, f32 wem::HelperDisplay::*field) {
        const bool mixed = mix.Mixed([field](const wem::NodeDisplay& d) { return d.helper.*field; });
        if (ui::DragFloat(T(key), &value, 0.01f, 0.0f, FLT_MAX, ui::ShownAs(value > 0.0f ? "%.3f" : T(zero), mixed)))
            write([&](wem::NodeDisplay& d, u32) { d.helper.*field = std::max(value, 0.0f); });
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", T("edit.display.size.tip"));
    };
    size("edit.display.width", shown.width, "edit.display.auto", &wem::HelperDisplay::width);
    size("edit.display.length", shown.length, "edit.display.as_width", &wem::HelperDisplay::length);
    ImGui::BeginDisabled(!anySolid);
    size("edit.display.height", shown.height, "edit.display.as_width", &wem::HelperDisplay::height);
    ImGui::EndDisabled();

    ImGui::BeginDisabled(!anyFlat);
    static constexpr const char* kAxes[] = {"X", "Y", "Z"};
    const bool facingMixed = mix.Mixed([](const wem::NodeDisplay& d) { return d.helper.facing; });
    i32 facing = std::min<i32>(shown.facing, 2);
    if (ImGui::BeginCombo(T("edit.display.facing"), facingMixed ? ui::kMixed : kAxes[facing])) {
        for (i32 axis = 0; axis < 3; ++axis)
            if (ImGui::Selectable(kAxes[axis], !facingMixed && axis == facing))
                write([&](wem::NodeDisplay& d, u32) { d.helper.facing = static_cast<u8>(axis); });
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", T("edit.display.facing.tip"));

    ImGui::BeginDisabled(!mix.Any([](const wem::NodeDisplay& d) { return d.helper.shape == wem::HelperShape::Star; }));
    i32 points = std::clamp<i32>(shown.points, 3, 32);
    if (ui::SliderInt(T("edit.display.points"), &points, 3, 32,
                      ui::ShownAs("%d", mix.Mixed([](const wem::NodeDisplay& d) { return d.helper.points; }))))
        write([&](wem::NodeDisplay& d, u32) { d.helper.points = static_cast<u8>(std::clamp(points, 3, 32)); });
    f32 inner = shown.inner * 100.0f;
    if (ui::SliderFloat(T("edit.display.inner"), &inner, 5.0f, 100.0f,
                        ui::ShownAs("%.0f %%", mix.Mixed([](const wem::NodeDisplay& d) { return d.helper.inner; }))))
        write([&](wem::NodeDisplay& d, u32) { d.helper.inner = std::clamp(inner / 100.0f, 0.05f, 1.0f); });
    ImGui::EndDisabled();
}

} // namespace

void NodeInspector::BuildRig(edit::EditSession& session, wem::NodeTree& tree) {
    // A bone's and a helper's; another kind's node only where it has a record.
    std::vector<u32> nodes;
    for (const u32 picked : session.Selection().Nodes())
        if (picked < tree.size() && (tree.nodes[picked].kind == wem::NodeKind::Bone ||
                                     tree.nodes[picked].kind == wem::NodeKind::Helper || !tree.nodes[picked].rig.empty()))
            nodes.push_back(picked);
    if (nodes.empty())
        return;
    const wem::NodeRig shown = tree.nodes[nodes.front()].rig;
    const auto mixed = [&](auto field) {
        return std::any_of(nodes.begin(), nodes.end(),
                           [&](u32 one) { return tree.nodes[one].rig.*field != shown.*field; });
    };
    const auto any = [&](wem::RigRole role) {
        return std::any_of(nodes.begin(), nodes.end(), [&](u32 one) { return tree.nodes[one].rig.role == role; });
    };
    const bool roles = mixed(&wem::NodeRig::role);
    const usize role = static_cast<usize>(shown.role);
    const std::string title =
        !roles && shown.role != wem::RigRole::None && role < std::size(rig_words::kRoles)
            ? i18n::Formatted("app.label_value", T("edit.wheel.rig"), T(rig_words::kRoles[role]))
            : std::string(T("edit.wheel.rig"));
    if (!ui::Section("edit.wheel.rig", ui::Icon::Rigging, true, title.c_str()))
        return;
    ImGui::PushID("rig");
    wem::Model& model = session.Document().models[session.ModelIndex()];

    const auto field = [&](const char* name, const char* tip, std::span<const char* const> keys, i32 index, bool mix,
                           edit::RigField which) {
        if (ui::MixedKeyCombo(T(name), index, keys, mix))
            session.Commit(edit::SetRig(model, nodes, which, static_cast<u32>(index)));
        form_kit::Tip(tip);
    };
    field("edit.wheel.rig.role", "edit.rig.role.tip", rig_words::kRoles, static_cast<i32>(role), roles,
          edit::RigField::Role);
    // Left before right, which is not the enum's order.
    i32 side = 0;
    for (usize i = 0; i < std::size(rig_words::kSideOf); ++i)
        if (rig_words::kSideOf[i] == shown.side)
            side = static_cast<i32>(i);
    if (ui::MixedKeyCombo(T("edit.wheel.rig.side"), side, rig_words::kSides, mixed(&wem::NodeRig::side)))
        session.Commit(edit::SetRig(model, nodes, edit::RigField::Side, static_cast<u32>(rig_words::kSideOf[side])));
    form_kit::Tip("edit.rig.side.tip");
    field("edit.wheel.rig.limb", "edit.rig.limb.tip", rig_words::kLimbs, static_cast<i32>(shown.limb),
          mixed(&wem::NodeRig::limb), edit::RigField::Limb);
    // Only a hand or a foot plants, and only a twist bone shares a turn.
    if (any(wem::RigRole::End))
        field("edit.wheel.rig.plant", "edit.rig.plant.tip", rig_words::kPlants, static_cast<i32>(shown.plant),
              mixed(&wem::NodeRig::plant), edit::RigField::Plant);
    if (any(wem::RigRole::Twist)) {
        i32 share = -1;
        for (usize i = 0; i < std::size(rig_words::kTwistShareOf); ++i)
            if (rig_words::kTwistShareOf[i] == shown.twistShare)
                share = static_cast<i32>(i);
        if (ui::MixedKeyCombo(T("edit.wheel.rig.twist"), share, rig_words::kTwists,
                         share < 0 || mixed(&wem::NodeRig::twistShare)))
            session.Commit(edit::SetTwistShare(model, nodes, rig_words::kTwistShareOf[share]));
        form_kit::Tip("edit.rig.twist.tip");
    }

    // What it moves with though it hangs from something else, picked in the
    // view as the parent is.
    const bool ridesMixed = mixed(&wem::NodeRig::ridesWith);
    const bool rides = shown.ridesWith < tree.size();
    ImGui::SetNextItemWidth(ui::GoToFieldWidth() - ImGui::GetFrameHeight() - ImGui::GetStyle().ItemInnerSpacing.x);
    ImGui::LabelText("##rides", "%s",
                     ridesMixed ? ui::kMixed
                     : rides    ? NodeLabel(tree, shown.ridesWith).c_str()
                                : T("edit.panel.none"));
    form_kit::Tip("edit.rig.rides.tip");
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
    if (ui::PickInViewButton("rides", overlay_.PickingRide())) {
        if (overlay_.PickingRide())
            overlay_.CancelLinkPick();
        else
            overlay_.BeginRidePick();
    }
    ui::GoToThenLabel(ctx_, T("edit.rig.rides"), UiContext::GoToRequest::Kind::Node, shown.ridesWith,
                      rides && !ridesMixed);
    if (rides || ridesMixed) {
        if (ImGui::Button(T("edit.wheel.rig.not_riding")))
            session.Commit(edit::SetRig(model, nodes, edit::RigField::RidesWith, wem::kInvalidNode));
        form_kit::Tip("edit.rig.not_riding.tip");
    }

    if (ImGui::Button(T("edit.wheel.rig.detect")))
        session.Commit(edit::DetectAgain(session.Document(), session.ModelIndex()));
    form_kit::Tip("edit.rig.detect.tip");
    // Who said so, beside the button that would ask again.
    const std::string source =
        mixed(&wem::NodeRig::source) ? std::string(ui::kMixed) : rig_words::Source(shown.source);
    ui::SameLineIfRoom(ImGui::CalcTextSize(source.c_str()).x);
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", source.c_str());
    ImGui::PopID();
}

void NodeInspector::BuildFlags(edit::EditSession& session, wem::NodeTree& tree) {
    // A FaceFX actor has no node chunk in its file for anything to read them
    // from.
    std::vector<u32> nodes;
    for (const u32 picked : session.Selection().Nodes())
        if (picked < tree.size() && tree.nodes[picked].kind != wem::NodeKind::Wc3FaceFx)
            nodes.push_back(picked);
    if (nodes.empty() || !ui::Section("edit.panel.section.flags", ui::Icon::Settings))
        return;

    // An inherit bit moves the node's world bind without touching a local, so
    // this goes through `SetNodeProps` — which carries the pivot and the pose
    // rows with it — rather than writing the field.
    const auto set = [&](wem::NodeFlags bit, bool on) {
        if (nodes.size() > 1)
            session.BeginGroup(T("edit.panel.section.flags"));
        for (const u32 node : nodes) {
            edit::NodeProps props = edit::CaptureNodeProps(tree, node);
            if (wem::hasFlag(props.flags, bit) == on)
                continue;
            props.flags = on ? props.flags | bit : props.flags & ~bit;
            CommitProps(session, tree, node, std::move(props));
        }
        if (nodes.size() > 1)
            session.EndGroup();
    };
    struct Flag {
        const char* name;
        const char* tip;
        wem::NodeFlags bit;
        bool starts; ///< A line of its own.
    };
    // `ModelSpace` is not here: only a Warcraft III PRE2 gives it a meaning,
    // so its form owns it (node_payload_forms.cpp).
    static constexpr Flag kFlags[] = {
        {"edit.panel.flag.no_translation", "edit.panel.flag.no_translation.tip", wem::NodeFlags::DontInheritTranslation, true},
        {"edit.panel.flag.no_rotation", "edit.panel.flag.no_rotation.tip", wem::NodeFlags::DontInheritRotation, false},
        {"edit.panel.flag.no_scale", "edit.panel.flag.no_scale.tip", wem::NodeFlags::DontInheritScale, false},
        {"edit.panel.flag.billboarded", "edit.panel.flag.billboarded.tip", wem::NodeFlags::Billboarded, true},
        {"edit.panel.flag.billboard_x", "edit.panel.flag.billboard_x.tip", wem::NodeFlags::BillboardLockX, false},
        {"edit.panel.flag.billboard_y", "edit.panel.flag.billboard_y.tip", wem::NodeFlags::BillboardLockY, false},
        {"edit.panel.flag.billboard_z", "edit.panel.flag.billboard_z.tip", wem::NodeFlags::BillboardLockZ, false},
        {"edit.panel.flag.hidden", "edit.panel.flag.hidden.tip", wem::NodeFlags::Hidden, true},
    };
    for (const Flag& flag : kFlags) {
        const usize holds = static_cast<usize>(std::count_if(
            nodes.begin(), nodes.end(), [&](u32 one) { return wem::hasFlag(tree.nodes[one].flags, flag.bit); }));
        bool on = holds == nodes.size();
        if (!flag.starts)
            ui::SameLineForCheckbox(T(flag.name));
        if (ui::MixedCheckbox(Id(flag.name).c_str(), on, holds != 0 && holds != nodes.size()))
            set(flag.bit, on);
        form_kit::Tip(flag.tip);
    }
}

void NodeInspector::EndDisplayGesture(edit::EditSession& session, const wem::NodeTree& tree) {
    if (!displayGesture_ || ImGui::IsAnyItemActive())
        return;
    displayGesture_ = false;
    if (displaySession_ == session.Serial())
        session.Commit(edit::MakeDisplayEdit(tree, displayBefore_));
    displayBefore_.clear();
}

void NodeInspector::BuildDisplay(edit::EditSession& session, wem::NodeTree& tree, wem::NodeKind kind, u32 node) {
    if (kind != wem::NodeKind::Bone && kind != wem::NodeKind::Helper)
        return;
    const bool helper = kind == wem::NodeKind::Helper;
    std::vector<u32> nodes;
    for (const u32 picked : session.Selection().Nodes())
        if (picked < tree.size() && tree.nodes[picked].kind == kind)
            nodes.push_back(picked);
    if (nodes.empty())
        return;
    // The record shown: @p node's where it is one of them, else the first.
    if (std::find(nodes.begin(), nodes.end(), node) == nodes.end())
        node = nodes.front();
    const char* name = helper ? "edit.display.helper_section" : "edit.display.section";
    const std::string title = nodes.size() > 1
                                  ? i18n::Formatted("edit.panel.counted", T(name), static_cast<int>(nodes.size()))
                                  : std::string(T(name));
    if (!ui::Section(name, helper ? ui::Icon::Cube : ui::Icon::ViewBone, true, title.c_str()))
        return;
    const wem::NodeDisplay shown = tree.nodes[node].display;
    const DisplayMix mix{tree, nodes};
    ImGui::PushID(helper ? "helperdisplay" : "bonedisplay");
    // One field, written to every selected node of the kind, the rest of each
    // one's record left as it was. The first write of a gesture captures them all.
    const auto write = [&](auto&& set) {
        if (!displayGesture_) {
            displayBefore_ = edit::CaptureDisplays(tree, nodes);
            displayGesture_ = true;
            displaySession_ = session.Serial();
        }
        for (const u32 one : nodes) {
            wem::NodeDisplay& display = tree.nodes[one].display;
            set(display, one);
            display.source = wem::DisplaySource::You;
        }
        session.MarkWritten();
    };

    if (helper) {
        static constexpr const char* kHelperKeys[] = {
            "edit.display.shape.box",  "edit.display.shape.square", "edit.display.shape.circle",
            "edit.display.shape.sphere", "edit.display.shape.star", "edit.display.shape.cross",
            "edit.display.shape.diamond"};
        i32 shape = static_cast<i32>(shown.helper.shape);
        if (ui::MixedKeyCombo(T("edit.display.shape"), shape, kHelperKeys,
                         mix.Mixed([](const wem::NodeDisplay& d) { return d.helper.shape; })))
            write([&](wem::NodeDisplay& d, u32) { d.helper.shape = static_cast<wem::HelperShape>(shape); });
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", T("edit.display.helper.tip"));
    } else {
        static constexpr const char* kShapeKeys[] = {"edit.display.shape.fin", "edit.display.shape.box",
                                                     "edit.display.shape.stick"};
        i32 shape = static_cast<i32>(shown.shape);
        if (ui::MixedKeyCombo(T("edit.display.shape"), shape, kShapeKeys,
                         mix.Mixed([](const wem::NodeDisplay& d) { return d.shape; })))
            write([&](wem::NodeDisplay& d, u32) { d.shape = static_cast<wem::BoneShape>(shape); });
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", T("edit.display.shape.tip"));
    }

    // The kind's ink, or one of the node's own. Ticked from mixed, a node that
    // has its own keeps it.
    const bool someOwn = mix.Any([](const wem::NodeDisplay& d) { return d.color != 0; });
    bool own = !mix.Any([](const wem::NodeDisplay& d) { return d.color == 0; });
    if (ui::MixedCheckbox(T("edit.display.own_color"), own, someOwn && !own))
        write([&](wem::NodeDisplay& d, u32 one) {
            d.color = !own ? 0u : d.color != 0 ? d.color : edit::NodeKindColorRgba(tree.nodes[one]) | 0xFF000000u;
        });
    if (someOwn) {
        ImGui::SameLine();
        u32 color = shown.color;
        for (const u32 one : nodes)
            if (color == 0)
                color = tree.nodes[one].display.color;
        if (PackedSwatch("##displaycolor", color))
            write([&](wem::NodeDisplay& d, u32) { d.color = color; });
        if (mix.Mixed([](const wem::NodeDisplay& d) { return d.color; })) {
            ImGui::SameLine();
            ImGui::TextDisabled("%s", ui::kMixed);
        }
    }
    // 3ds Max's Bone Tools gradient: the first colour at the top of the
    // selection's hierarchy, the second at its deepest. One undo step.
    if (!helper && nodes.size() > 1) {
        PackedSwatch("##gradientfrom", gradientFrom_);
        ImGui::SameLine();
        PackedSwatch("##gradientto", gradientTo_);
        ImGui::SameLine();
        if (ImGui::Button(T("edit.display.gradient"))) {
            EndDisplayGesture(session, tree);
            const edit::DisplayRecords before = edit::CaptureDisplays(tree, nodes);
            const std::vector<u32> colors = edit::GradientColors(tree, nodes, gradientFrom_, gradientTo_);
            for (usize i = 0; i < nodes.size(); ++i) {
                wem::NodeDisplay& display = tree.nodes[nodes[i]].display;
                display.color = colors[i];
                display.source = wem::DisplaySource::You;
            }
            session.Commit(edit::MakeDisplayEdit(tree, before));
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", T("edit.display.gradient.tip"));
    }

    if (helper)
        HelperDisplayFields(mix, shown.helper, write);
    else
        BoneDisplayFields(mix, shown, write);

    const bool rooted = std::any_of(nodes.begin(), nodes.end(), [&](u32 one) { return tree.nodes[one].parent < tree.size(); });
    ImGui::BeginDisabled(!rooted);
    bool linked = !mix.Any([](const wem::NodeDisplay& d) { return !d.linked; });
    if (ui::MixedCheckbox(T("edit.display.linked"), linked, mix.Mixed([](const wem::NodeDisplay& d) { return d.linked; })))
        write([&](wem::NodeDisplay& d, u32) { d.linked = linked; });
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", T("edit.display.linked.tip"));

    if (!helper) {
        if (ImGui::Button(T("edit.display.fit"))) {
            EndDisplayGesture(session, tree);
            session.Commit(edit::FitDisplayToSkin(session.Document().models[session.ModelIndex()], nodes));
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", T("edit.display.fit.tip"));
    }
    ImGui::PopID();
}

// ---- Gestures ---------------------------------------------------------------

namespace {

/// @p edits, the shown @p node's first, as the one entry they were set as.
void CommitTogether(edit::EditSession& session, const wem::NodeTree& tree, u32 node,
                    std::vector<edit::NodePropsEdit> edits) {
    std::erase_if(edits, [](const edit::NodePropsEdit& one) { return one.empty(); });
    const bool several = edits.size() > 1;
    if (several)
        session.BeginGroup(i18n::Formatted("edit.panel.counted", T(kKindKeys[static_cast<usize>(tree.nodes[node].kind)]),
                                           static_cast<i32>(edits.size())));
    for (edit::NodePropsEdit& one : edits)
        session.Commit(std::move(one));
    if (several)
        session.EndGroup();
}

} // namespace

void NodeInspector::BeginGesture(const wem::NodeTree& tree, u32 node, Gesture kind) {
    if (gesture_ != Gesture::None)
        return;
    gesture_ = kind;
    gestureNode_ = node;
    if (kind == Gesture::Rest)
        gestureRest_ = edit::CaptureNodeRests(tree, edit::NodesTouchedBy(tree, {node}));
    else {
        gestureProps_ = edit::CaptureNodeProps(tree, node);
        gestureOthers_.clear();
        for (const u32 other : spread_.Others())
            if (other < tree.size())
                gestureOthers_.emplace_back(other, edit::CaptureNodeProps(tree, other));
    }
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
        std::vector<edit::NodePropsEdit> edits;
        edits.push_back(edit::MakePropsEdit(tree, node, std::move(gestureProps_)));
        for (auto& [other, was] : std::exchange(gestureOthers_, {}))
            if (other < tree.size())
                edits.push_back(edit::MakePropsEdit(tree, other, std::move(was)));
        CommitTogether(session, tree, node, std::move(edits));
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

void NodeInspector::CommitForm(edit::EditSession& session, wem::NodeTree& tree, edit::NodePropsEdit edit) {
    std::vector<edit::NodePropsEdit> edits = spread_.Write(tree);
    edits.insert(edits.begin(), std::move(edit));
    CommitTogether(session, tree, formNode_, std::move(edits));
}

} // namespace whiteout::flakes

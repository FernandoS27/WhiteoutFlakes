#include "ui/button_grid.h"
#include "ui/pick_lists.h"
#include "ui/text_layout.h"
#include "ui/workspaces/physics/physics_rig_panel.h"

#include "app/viewer_app.h"
#include "edit/anim_curves.h"
#include "edit/bake_status.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/element_selection.h"
#include "edit/element_view.h"
#include "edit/physics_click.h"
#include "edit/physics_cloth.h"
#include "edit/physics_create.h"
#include "edit/physics_death.h"
#include "edit/physics_edits.h"
#include "edit/physics_forces.h"
#include "edit/physics_list.h"
#include "edit/physics_modes.h"
#include "edit/physics_simulate.h"
#include "edit/physics_wheel_commands.h"
#include "edit/pose_stage_edits.h"
#include "imgui_palette.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "number_fields.h"
#include "ui/force_channels.h"
#include "ui/hotkeys.h"
#include "ui/select_glyphs.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"
#include "ui/widgets.h"
#include "ui/workspace_layout.h"
#include "ui/workspaces/physics/physics_create_tool.h"
#include "ui/workspaces/physics/physics_inspector.h"
#include "ui/workspaces/physics/physics_list_window.h"
#include "ui/workspaces/physics/physics_overlay.h"
#include "ui/workspaces/physics/physics_ribbon.h"
#include "ui/workspaces/physics/physics_widgets.h"

#include <imgui.h>
#include <imgui_stdlib.h>
#include <whiteout/models/wem/physics/crossing.h>
#include <whiteout/models/wem/physics/materials.h>
#include <whiteout/models/wem/reflect_bytes.h>
#include <whiteout/models/wem/skinning/mirror.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>
namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
namespace geom = wem::geom;
namespace fit = edit::fit;

using physics_ui::T;
using physics_ui::Id;
using physics_ui::Note;
using physics_ui::StartKey;
using physics_ui::NodeName;
using physics_ui::LitButton;
using physics_ui::GlyphButton;
using physics_ui::TipOrRefusal;
using physics_ui::EnumCombo;
using physics_ui::kLabelWidth;
using physics_ui::kRangeKeys;
using physics_ui::RangeKey;
using physics_ui::PivotKey;

using Kind = edit::PhysicsPick::Kind;
using Shape = wem::PhysicsShapeKind;

/// What each target makes of a body kind (§7.2).
const char* BodyTip(Shape kind) {
    switch (kind) {
    case Shape::Sphere:
        return "physics.create.sphere.tip";
    case Shape::Box:
        return "physics.create.box.tip";
    case Shape::Cylinder:
        return "physics.create.cylinder.tip";
    case Shape::ConvexHull:
        return "physics.create.hull.tip";
    case Shape::TriangleMesh:
        return "physics.create.mesh.tip";
    default:
        return "physics.create.capsule.tip";
    }
}

/// What each joint kind is for, and which targets keep it (§7.4).
const char* JointTip(wem::JointKind kind) {
    switch (kind) {
    case wem::JointKind::Revolute:
        return "physics.create.hinge.tip";
    case wem::JointKind::Spherical:
        return "physics.create.ball.tip";
    case wem::JointKind::Weld:
        return "physics.create.weld.tip";
    case wem::JointKind::Prismatic:
        return "physics.create.slider.tip";
    case wem::JointKind::Distance:
        return "physics.create.distance.tip";
    default:
        return "physics.create.cone_twist.tip";
    }
}

/// Commits @p edit and picks the bodies it made.
void CommitMade(edit::EditSession& session, edit::PhysicsEdit edit, const std::vector<u32>& made) {
    if (session.Commit(std::move(edit)))
        session.PhysicsPicks().SetAll(
            edit::PicksOfMade(session.Document().models[session.ModelIndex()].physics, made, Kind::Body));
}

} // namespace

PhysicsRigPanel::PhysicsRigPanel(UiContext& ctx, PhysicsOverlay& overlay, PhysicsRibbon& ribbon,
                                 PhysicsInspector& inspector)
    : ctx_(ctx), overlay_(overlay), ribbon_(ribbon), inspector_(inspector) {}

edit::PhysicsTool PhysicsRigPanel::Lit() const {
    if (autoLit_)
        return edit::PhysicsTool::Auto;
    switch (overlay_.Create().ArmedMode()) {
    case PhysicsCreateTool::Mode::Body:
        return edit::PhysicsTool::Body;
    case PhysicsCreateTool::Mode::Join:
        return edit::PhysicsTool::Joint;
    case PhysicsCreateTool::Mode::Force:
        return edit::PhysicsTool::Field;
    default:
        return edit::PhysicsTool::None;
    }
}

void PhysicsRigPanel::LightAuto(bool on) {
    if (on)
        overlay_.Create().Disarm();
    autoLit_ = on;
}

void PhysicsRigPanel::Press(edit::EditSession& session, edit::PhysicsTool which) {
    PhysicsCreateTool& create = overlay_.Create();
    if (Lit() == which) {
        LightAuto(false);
        create.Disarm();
        return;
    }
    LightAuto(which == edit::PhysicsTool::Auto);
    edit::PhysicsViewOptions& view = session.PhysicsView();
    if (which == edit::PhysicsTool::Body)
        create.ArmBody(view.bodyKind, view);
    else if (which == edit::PhysicsTool::Joint)
        create.ArmJoin(view.jointKind, view);
    else if (which == edit::PhysicsTool::Field)
        create.ArmForce(view.forceKind, view.forceVolume, view);
}

void PhysicsRigPanel::Leave() {
    if (ragdollShowing_)
        overlay_.SetGhosts({});
    ragdollShowing_ = false;
}

void PhysicsRigPanel::Build(edit::EditSession& session) {
    PhysicsCreateTool& create = overlay_.Create();
    create.SyncForm(session);
    edit::PhysicsViewOptions& view = session.PhysicsView();
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    // Rig opened anew on a model with no bodies opens with Body lit (§5.2).
    const int frame = ImGui::GetFrameCount();
    if ((drawnFrame_ != frame - 1 || drawnSession_ != session.Serial()) && model.physics.bodies.empty() &&
        !create.Armed() && !autoLit_)
        create.ArmBody(wem::PhysicsShapeKind::Capsule, view);
    drawnFrame_ = frame;
    drawnSession_ = session.Serial();
    // A Create tool armed from anywhere puts Auto ragdoll down.
    if (create.Armed())
        autoLit_ = false;
    ImGui::Spacing();
    BuildJoinRow(session);
    ImGui::Separator();
    BuildShelf(session);
    ImGui::Separator();
    inspector_.BuildInspector(session);
    inspector_.BuildGameLine(session);
    inspector_.BuildProblems(session, edit::ProblemArea::Rigid);
}

void PhysicsRigPanel::BuildJoinRow(edit::EditSession& session) {
    const wem::Document& document = session.Document();
    const u32 m = session.ModelIndex();
    const wem::Model& model = document.models[m];
    edit::PhysicsViewOptions& view = session.PhysicsView();
    using JoinKind = edit::PhysicsJoinTarget::Kind;
    const edit::PhysicsJoinTarget target = edit::JoinTargetOf(document, m, view.join);
    const auto rigLabel = [&](const wem::PhysicsRig& rig) {
        return rig.name + " \xC2\xB7 " + T(StartKey(rig.start)) + "##rig" + std::to_string(rig.id);
    };
    const wem::PhysicsRig* named = target.kind == JoinKind::Rig ? model.physics.rig(target.rig) : nullptr;
    ImGui::TextUnformatted(T("physics.join.title"));
    // A click on its name picks it: its own fields hold its Starts.
    if (named != nullptr) {
        ImGui::SameLine();
        if (ImGui::SmallButton(Id("physics.join.pick").c_str()))
            session.PhysicsPicks().Set({Kind::Rig, named->id});
        if (ImGui::IsItemHovered())
            ui::Tooltip(T("physics.join.pick.tip"));
    }
    // Under StarCraft II and Heroes, None: each body switches itself, as a
    // shipped unit's does (§5.6). Warcraft III has no such row.
    const bool starcraft = wem::IsStarCraft(session.Profile());
    const bool none = starcraft && target.kind == JoinKind::None;
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("##join", named  ? rigLabel(*named).c_str()
                                    : none ? T("physics.join.none")
                                           : T("physics.join.new"))) {
        for (const wem::PhysicsRig& rig : model.physics.rigs)
            if (ImGui::Selectable(rigLabel(rig).c_str(), named != nullptr && named->id == rig.id))
                view.join = edit::PhysicsJoinTarget{JoinKind::Rig, rig.id, rig.start};
        if (ImGui::Selectable(Id("physics.join.new").c_str(), target.kind == JoinKind::NewRagdoll))
            view.join = edit::PhysicsJoinTarget{JoinKind::NewRagdoll, 0, target.start};
        if (starcraft && ImGui::Selectable(Id("physics.join.none").c_str(), none))
            view.join = edit::PhysicsJoinTarget{JoinKind::None, 0, target.start};
        if (starcraft && ImGui::IsItemHovered())
            ui::Tooltip(T("physics.join.none.tip"));
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered())
        ui::Tooltip(T("physics.join.tip"));
    // Starts, for a new ragdoll alone: what its first body makes (§5.5).
    const wem::RigStart start = named ? named->start : target.start;
    if (target.kind == JoinKind::NewRagdoll) {
        static constexpr wem::RigStart kStarts[] = {wem::RigStart::OnDeath, wem::RigStart::Always,
                                                    wem::RigStart::Animated, wem::RigStart::Never};
        const f32 quarter = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * 3.0f) / 4.0f;
        for (u32 i = 0; i < std::size(kStarts); ++i) {
            if (i > 0)
                ImGui::SameLine();
            ImGui::PushID(static_cast<int>(i));
            if (LitButton(Id(StartKey(kStarts[i])).c_str(), target.start == kStarts[i], ImVec2(quarter, 0.0f)))
                view.join = edit::PhysicsJoinTarget{JoinKind::NewRagdoll, 0, kStarts[i]};
            ImGui::PopID();
        }
    }
    if (none) {
        BuildNoneLines(session);
        return;
    }
    // What the start means in this game; a Death animation's absence.
    const bool sc2 = !wem::IsWc3(session.Profile());
    const char* line = start == wem::RigStart::OnDeath
                           ? (sc2 ? "physics.join.on_death.sc2" : "physics.join.on_death.wc3")
                       : start == wem::RigStart::Always ? "physics.start.always.tip"
                       : start == wem::RigStart::Never  ? "physics.start.never.tip"
                                                        : "physics.start.animated.tip";
    Note(line);
    if (start == wem::RigStart::OnDeath) {
        bool death = false;
        for (const wem::Clip& clip : document.clips)
            death = death || (clip.model == m && wem::IsDeathClipName(clip.name));
        if (!death)
            Note("physics.join.no_death");
    }
}

void PhysicsRigPanel::BuildNoneLines(edit::EditSession& session) {
    Note("physics.join.none.line");
    // What lets these go in Death: one Evt_Simulate key, the game's own way;
    // a death model, throughout (§5.6).
    const edit::DeathSimulate death = edit::DeathSimulateOf(session.Document(), session.ModelIndex());
    if (death.deathModel) {
        Note("physics.join.death_model");
        return;
    }
    if (death.at >= 0.0f) {
        char text[384];
        std::snprintf(text, sizeof text, T("physics.join.simulate_at"), static_cast<double>(death.at));
        ui::WrappedTextDisabled(text);
    }
    if (death.missing.empty())
        return;
    if (death.keyed.empty())
        Note("physics.join.nothing_lets_go");
    if (ImGui::Button(Id("physics.join.add_simulate").c_str()))
        edit::AddDeathSimulate(session);
    if (ImGui::IsItemHovered())
        ui::Tooltip(T("physics.join.add_simulate.tip"));
}

void PhysicsRigPanel::BuildShelf(edit::EditSession& session) {
    struct Tool {
        edit::PhysicsTool tool;
        ui::Icon icon;
        const char* key;
        const char* tip;
    };
    static constexpr Tool kTools[] = {
        {edit::PhysicsTool::Body, ui::Icon::Capsule, "physics.tool.body", "physics.tool.body.tip"},
        {edit::PhysicsTool::Joint, ui::Icon::ConeTwist, "physics.tool.joint", "physics.tool.joint.tip"},
        {edit::PhysicsTool::Field, ui::Icon::ForceField, "physics.tool.field", "physics.tool.field.tip"},
        {edit::PhysicsTool::Auto, ui::Icon::Ragdoll, "physics.tool.auto", "physics.tool.auto.tip"},
    };
    // Each a toggle: a click on the lit one puts it down (§5.2).
    const edit::PhysicsTool lit = Lit();
    ui::ButtonGrid grid;
    for (const Tool& tool : kTools)
        if (grid(tool.key, tool.icon, tool.tip, hotkeys::Hotkey::Count, lit == tool.tool))
            Press(session, tool.tool);
    // The lit tool's rows, as tall as the tallest yet, so the fields below
    // do not jump when the tool changes.
    const edit::PhysicsTool now = Lit();
    if (now == edit::PhysicsTool::Auto) {
        BuildRagdollTab(session);
        ragdollShowing_ = true;
        return;
    }
    if (ragdollShowing_)
        overlay_.SetGhosts({});
    ragdollShowing_ = false;
    const f32 top = ImGui::GetCursorPosY();
    ImGui::BeginGroup();
    ImGui::PushID("tool"); // The inspector below has some of the same buttons.
    if (now == edit::PhysicsTool::Body)
        BuildBodyForm(session);
    else if (now == edit::PhysicsTool::Joint)
        BuildJointForm(session);
    else if (now == edit::PhysicsTool::Field)
        BuildForceForm(session);
    else
        Note("physics.tool.none");
    ImGui::PopID();
    ImGui::EndGroup();
    if (now != edit::PhysicsTool::None) {
        const f32 drawn = ImGui::GetCursorPosY() - top;
        rowsHeight_ = std::max(rowsHeight_, drawn);
        if (drawn < rowsHeight_)
            ImGui::Dummy(ImVec2(0.0f, rowsHeight_ - drawn));
    }
}

void PhysicsRigPanel::BuildBodyMore(edit::EditSession& session) {
    PhysicsCreateTool& create = overlay_.Create();
    edit::PhysicsCreateForm& form = create.Form();
    edit::PhysicsViewOptions& view = session.PhysicsView();
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::NodeTree& tree = document.models[model].nodes;
    ImGui::PushItemWidth(ui::kPhysicsTargetComboWidth);
    const std::string bone = fit::Live(tree, form.bone) ? NodeName(tree, form.bone) : T("physics.create.no_bone");
    if (ui::SearchCombo combo(Id("physics.create.on_bone").c_str(), bone.c_str(), tree.size()); combo)
        for (u32 i = 0; i < tree.size(); ++i) {
            if (!fit::Live(tree, i))
                continue;
            ImGui::PushID(static_cast<i32>(i));
            if (combo.Row(NodeName(tree, i).c_str(), form.bone == i))
                form.bone = i;
            ImGui::PopID();
        }
    if (ImGui::IsItemHovered())
        ui::Tooltip(T("physics.create.on_bone.tip"));
    if (ImGui::BeginCombo(Id("physics.create.material").c_str(), T(edit::MaterialKey(form.material).c_str()))) {
        for (const wem::PhysicsMaterialPreset& preset : wem::Sc2PhysicsMaterials())
            if (ImGui::Selectable(Id(edit::MaterialKey(preset.id).c_str()).c_str(), form.material == preset.id))
                form.material = preset.id;
        ImGui::EndCombo();
    }
    if (ImGui::BeginCombo(Id("physics.create.state").c_str(), T(edit::BodyStateKey(form.state)))) {
        for (const auto state : {edit::BodyState::Dynamic, edit::BodyState::Follows, edit::BodyState::Static,
                                 edit::BodyState::Inherit})
            if (ImGui::Selectable(Id(edit::BodyStateKey(state)).c_str(), form.state == state))
                form.state = state;
        ImGui::EndCombo();
    }
    // The least share of a vertex's weight *Bone's vertices* counts; the ghost
    // follows it (§5.3).
    ui::SliderFloat(Id("physics.create.influence").c_str(), &view.influence, 0.05f, 1.0f, "%.2f");
    if (ImGui::IsItemHovered())
        ui::Tooltip(T("physics.create.influence.tip"));
    i32 hullPoints = static_cast<i32>(form.hullPoints);
    if (ui::SliderInt(Id("physics.create.hull_points").c_str(), &hullPoints, 4, 64, "%d", ImGuiSliderFlags_AlwaysClamp))
        form.hullPoints = static_cast<u32>(hullPoints);
    if (ImGui::IsItemHovered())
        ui::Tooltip(T("physics.create.hull_points.tip"));
    ImGui::PopItemWidth();

    // A second body on a bone that has one: today's Shift+click (§5.2).
    const char* own = fit::Live(tree, form.bone) ? nullptr : "physics.create.hint.nobone";
    ImGui::BeginDisabled(own != nullptr);
    if (ImGui::MenuItem(Id("physics.create.own_body").c_str())) {
        std::vector<u32> made;
        CommitMade(session, edit::AddBody(document, model, form.bone, view.bodyKind, form, true, &made), made);
    }
    ImGui::EndDisabled();
    TipOrRefusal("physics.create.own_body.tip", own);

    // Blizzard's *Pick Mesh* and *Add Mesh*, for the kinds made of points.
    if (view.bodyKind == Shape::ConvexHull || view.bodyKind == Shape::TriangleMesh) {
        const std::vector<Vector3f> points = MeshPickPoints(session);
        const char* from = points.empty()                ? "physics.refused.no_mesh_picks"
                           : !fit::Live(tree, form.bone) ? "physics.create.hint.nobone"
                                                         : nullptr;
        ImGui::BeginDisabled(from != nullptr);
        if (ImGui::MenuItem(Id("physics.create.from_mesh").c_str())) {
            std::vector<u32> made;
            CommitMade(session, edit::BodyFromMesh(document, model, form.bone, view.bodyKind, points, form, false, &made),
                       made);
        }
        ImGui::EndDisabled();
        TipOrRefusal("physics.create.from_mesh.tip", from);
        // Into the primary body's active shape, when that is a hull or a mesh.
        const edit::PhysicsSelection& picks = session.PhysicsPicks();
        const edit::PhysicsPick* primary = picks.Primary();
        const wem::PhysicsBody* body = primary != nullptr && primary->kind == Kind::Body
                                           ? document.models[model].physics.body(primary->id)
                                           : nullptr;
        const bool pointed = body != nullptr && picks.shape < body->shapes.size() &&
                             (body->shapes[picks.shape].kind == Shape::ConvexHull ||
                              body->shapes[picks.shape].kind == Shape::TriangleMesh);
        const char* add = points.empty() ? "physics.refused.no_mesh_picks"
                          : !pointed     ? "physics.refused.no_hull"
                                         : nullptr;
        ImGui::BeginDisabled(add != nullptr);
        if (ImGui::MenuItem(Id("physics.create.add_mesh").c_str()))
            session.Commit(edit::AddMeshPoints(document, model, body->id, picks.shape, points, form.hullPoints));
        ImGui::EndDisabled();
        TipOrRefusal("physics.create.add_mesh.tip", add);
    }
}

void PhysicsRigPanel::BuildBodyForm(edit::EditSession& session) {
    PhysicsCreateTool& create = overlay_.Create();
    edit::PhysicsCreateForm& form = create.Form();
    edit::PhysicsViewOptions& view = session.PhysicsView();
    // The six kinds, two to a row: a click makes it the kind the tool places.
    const f32 half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
    for (u32 i = 0; i < edit::kCreateBodyKinds.size(); ++i) {
        const Shape kind = edit::kCreateBodyKinds[i];
        if (i % 2 != 0)
            ImGui::SameLine();
        ImGui::PushID(static_cast<i32>(i));
        if (GlyphButton(Id(edit::ShapeKindKey(kind)).c_str(), edit::ShapeKindIcon(kind), create.BodyKind() == kind,
                        ImVec2(half, 0.0f)) &&
            create.BodyKind() != kind)
            create.ArmBody(kind, view);
        if (ImGui::IsItemHovered())
            ui::Tooltip(T(BodyTip(kind)));
        ImGui::PopID();
    }
    // How a click places it (§5.3): the bone's own vertices first.
    struct Placing {
        edit::PhysicsPlacing placing;
        ui::Icon icon;
        const char* key;
    };
    static constexpr Placing kPlacings[] = {
        {edit::PhysicsPlacing::BoneVertices, ui::Icon::BonesHere, "physics.create.bone_vertices"},
        {edit::PhysicsPlacing::Skin, ui::Icon::Auto, "physics.create.fit_skin"},
        {edit::PhysicsPlacing::Free, ui::Icon::Paint, "physics.create.draw"},
    };
    const std::vector<f32> widths =
        physics_ui::RowWidths(std::array{kPlacings[0].key, kPlacings[1].key, kPlacings[2].key}, true);
    static_assert(std::size(kPlacings) == 3);
    for (u32 i = 0; i < std::size(kPlacings); ++i) {
        if (i > 0)
            ui::SameLineIfRoom(widths[i]);
        const Placing& each = kPlacings[i];
        if (GlyphButton(Id(each.key).c_str(), each.icon, view.placing == each.placing, ImVec2(widths[i], 0.0f)))
            view.placing = each.placing;
        if (ImGui::IsItemHovered())
            ui::Tooltip(T((std::string(each.key) + ".tip").c_str()));
    }
    // Under None the State is where a body starts, the first thing to decide
    // (§5.6): on the tool's own rows.
    const edit::PhysicsJoinTarget target =
        edit::JoinTargetOf(session.Document(), session.ModelIndex(), view.join);
    if (wem::IsStarCraft(session.Profile()) && target.kind == edit::PhysicsJoinTarget::Kind::None) {
        static constexpr edit::BodyState kStates[] = {edit::BodyState::Dynamic, edit::BodyState::Follows,
                                                      edit::BodyState::Inherit, edit::BodyState::Static};
        std::array<const char*, std::size(kStates)> stateKeys;
        std::transform(std::begin(kStates), std::end(kStates), stateKeys.begin(),
                       [](edit::BodyState state) { return edit::BodyStateKey(state); });
        const std::vector<f32> stateWidths = physics_ui::RowWidths(stateKeys, false);
        for (u32 i = 0; i < std::size(kStates); ++i) {
            if (i > 0)
                ui::SameLineIfRoom(stateWidths[i]);
            ImGui::PushID(300 + static_cast<i32>(i));
            if (LitButton(Id(edit::BodyStateKey(kStates[i])).c_str(), form.state == kStates[i], ImVec2(stateWidths[i], 0.0f)))
                form.state = kStates[i];
            ImGui::PopID();
        }
        Note("physics.create.none_state.note");
    }
    // Joins, and as what; the rest under More.
    ImGui::Checkbox(Id("physics.create.join").c_str(), &form.join);
    if (ImGui::IsItemHovered())
        ui::Tooltip(T("physics.create.join.tip"));
    ImGui::SameLine();
    ImGui::BeginDisabled(!form.join);
    const auto kindKey = [](wem::JointKind kind) {
        return kind < wem::JointKind::Count ? edit::JointKindKey(kind) : "physics.create.by_role";
    };
    const edit::PhysicsOffers offers = edit::OffersFor(session.Profile());
    // A kind left from another profile's session is By role here.
    if (view.jointKind < wem::JointKind::Count && !offers.Joint(view.jointKind))
        view.jointKind = wem::JointKind::Count;
    const f32 more = ImGui::CalcTextSize(T("physics.create.more")).x + ImGui::GetStyle().FramePadding.x * 4.0f +
                     ImGui::GetFontSize();
    ImGui::SetNextItemWidth(std::max(ImGui::GetContentRegionAvail().x - more - ImGui::GetStyle().ItemSpacing.x,
                                     ImGui::GetFontSize() * 4.0f));
    if (ImGui::BeginCombo("##joinkind", T(kindKey(view.jointKind)))) {
        for (u32 k = 0; k <= static_cast<u32>(wem::JointKind::Count); ++k) {
            const auto kind = static_cast<wem::JointKind>(k);
            if (kind < wem::JointKind::Count && !offers.Joint(kind))
                continue;
            if (ImGui::Selectable(Id(kindKey(kind)).c_str(), view.jointKind == kind))
                view.jointKind = kind;
        }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ui::Tooltip(T("physics.create.kind.tip"));
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button((std::string(T("physics.create.more")) + "\xE2\x80\xA6###physics.create.more").c_str()))
        ImGui::OpenPopup("##body.more");
    if (ImGui::BeginPopup("##body.more")) {
        BuildBodyMore(session);
        ImGui::EndPopup();
    }
    const bool drawn = !edit::StepsOf(create.BodyKind()).empty();
    const std::string kind = T(edit::ShapeKindKey(create.BodyKind()));
    char note[512];
    std::snprintf(note, sizeof note,
                  T(!drawn                                                 ? "physics.create.note.points"
                    : view.placing == edit::PhysicsPlacing::Free         ? "physics.create.note.draw"
                    : view.placing == edit::PhysicsPlacing::BoneVertices ? "physics.create.note.bone"
                                                                           : "physics.create.note.body"),
                  kind.c_str());
    ImGui::Spacing();
    ui::WrappedText(note);
}

void PhysicsRigPanel::BuildJointForm(edit::EditSession& session) {
    PhysicsCreateTool& create = overlay_.Create();
    edit::PhysicsCreateForm& form = create.Form();
    edit::PhysicsViewOptions& view = session.PhysicsView();
    // The profile's kinds: a click makes it the kind the tool joins with.
    const f32 half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
    const edit::PhysicsOffers offers = edit::OffersFor(session.Profile());
    u32 drawn = 0;
    for (u32 i = 0; i < edit::kCreateJointKinds.size(); ++i) {
        const wem::JointKind kind = edit::kCreateJointKinds[i];
        if (!offers.Joint(kind))
            continue;
        if (drawn++ % 2 != 0)
            ImGui::SameLine();
        ImGui::PushID(static_cast<i32>(i));
        if (GlyphButton(Id(edit::JointKindKey(kind)).c_str(), edit::JointKindIcon(kind), view.jointKind == kind,
                        ImVec2(half, 0.0f)) &&
            view.jointKind != kind)
            create.ArmJoin(kind, view);
        if (ImGui::IsItemHovered())
            ui::Tooltip(T(JointTip(kind)));
        ImGui::PopID();
    }
    // The range as chips, and the pivot.
    const ImGuiStyle& style = ImGui::GetStyle();
    const f32 fifth = (ImGui::GetContentRegionAvail().x - style.ItemSpacing.x * 4.0f) / 5.0f;
    for (u32 r = 0; r < static_cast<u32>(edit::RangePreset::Count); ++r) {
        const auto preset = static_cast<edit::RangePreset>(r);
        if (r > 0)
            ImGui::SameLine();
        ImGui::PushID(200 + static_cast<i32>(r));
        if (LitButton(Id(RangeKey(preset)).c_str(), form.range == preset, ImVec2(fifth, 0.0f)))
            form.range = preset;
        if (ImGui::IsItemHovered())
            ui::Tooltip(T("physics.create.range.tip"));
        ImGui::PopID();
    }
    ImGui::PushItemWidth(-kLabelWidth);
    if (ImGui::BeginCombo(Id("physics.create.pivot").c_str(), T(PivotKey(form.pivot)))) {
        for (u32 p = 0; p < static_cast<u32>(edit::JoinPivot::Count); ++p) {
            const auto pivot = static_cast<edit::JoinPivot>(p);
            if (ImGui::Selectable(Id(PivotKey(pivot)).c_str(), form.pivot == pivot))
                form.pivot = pivot;
        }
        ImGui::EndCombo();
    }
    ImGui::PopItemWidth();
    ImGui::Checkbox(Id("physics.create.collide").c_str(), &form.collide);
    if (ImGui::IsItemHovered())
        ui::Tooltip(T("physics.create.collide.tip"));
    // SC2's *Add Cone Joint To Selected*, in the kind lit.
    const u32 joinable = edit::JoinableCount(session.PhysicsPicks().items);
    char label[128];
    std::snprintf(label, sizeof label, T("physics.create.join_selected"), static_cast<int>(joinable));
    ImGui::BeginDisabled(joinable == 0);
    if (ImGui::Button(label, ImVec2(-FLT_MIN, 0.0f)))
        ribbon_.Connect();
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ui::Tooltip(joinable == 0 ? T("physics.refused.no_nodes")
                                  : hotkeys::WithKeys(T("physics.create.join_selected.tip"),
                                                      hotkeys::Hotkey::PhysicsConnect)
                                        .c_str());
    ImGui::Spacing();
    ui::WrappedText(T("physics.create.note.join"));
}

void PhysicsRigPanel::BuildForceForm(edit::EditSession& session) {
    PhysicsCreateTool& create = overlay_.Create();
    edit::PhysicsViewOptions& view = session.PhysicsView();
    const f32 half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
    // The four kinds: a click makes it the kind the tool draws.
    for (u32 i = 0; i < edit::kCreateForceKinds.size(); ++i) {
        const wem::ForceKind kind = edit::kCreateForceKinds[i];
        if (i % 2 != 0)
            ImGui::SameLine();
        ImGui::PushID(static_cast<i32>(i));
        if (GlyphButton(Id(edit::ForceKindKey(kind)).c_str(), edit::ForceKindIcon(kind), create.ForceKind() == kind,
                        ImVec2(half, 0.0f)) &&
            create.ForceKind() != kind)
            create.ArmForce(kind, view.forceVolume, view);
        if (ImGui::IsItemHovered())
            ui::Tooltip(T((std::string(edit::ForceKindKey(kind)) + ".tip").c_str()));
        ImGui::PopID();
    }
    ImGui::SeparatorText(T("physics.force.volume"));
    for (u32 i = 0; i < edit::kCreateForceVolumes.size(); ++i) {
        const wem::ForceVolume volume = edit::kCreateForceVolumes[i];
        if (i % 2 != 0)
            ImGui::SameLine();
        ImGui::PushID(100 + static_cast<i32>(i));
        if (GlyphButton(Id(edit::ForceVolumeKey(volume)).c_str(), edit::ForceVolumeIcon(volume),
                        view.forceVolume == volume, ImVec2(half, 0.0f)) &&
            view.forceVolume != volume) {
            view.forceVolume = volume;
            create.ArmForce(create.ForceKind(), volume, view);
        }
        ImGui::PopID();
    }
    ImGui::Spacing();
    Note("physics.create.note.force");
    Note("physics.create.note.channels");
}

// ---- Ragdoll ----------------------------------------------------------------

void PhysicsRigPanel::BuildRagdollTab(edit::EditSession& session) {
    wem::Document& document = session.Document();
    const u32 m = session.ModelIndex();
    const wem::Model& model = document.models[m];
    edit::PhysicsViewOptions& view = session.PhysicsView();
    edit::PhysicsSelection& picks = session.PhysicsPicks();
    // The points are bones while the tab shows (§8.1).
    overlay_.PickPoints();
    u32 rig = edit::ChosenRagdoll(model.physics, view.ragdoll);
    // Opening the tab, or choosing a ragdoll, makes its bones the points and
    // its recipe the form. *New* leaves the points as they are.
    const auto choose = [&](u32 id) {
        view.ragdoll = id;
        rig = id;
        if (model.physics.rig(id) != nullptr)
            picks.SetAll(edit::PointPicks(edit::RagdollBones(model, id)));
        recipeRig_ = ~0u;
        planKey_ = {};
    };
    if (!ragdollShowing_)
        choose(rig);
    if (recipeRig_ != rig) {
        const wem::PhysicsRig* found = model.physics.rig(rig);
        recipe_ = found && found->recipe ? *found->recipe : wem::RagdollRecipe{};
        start_ = found ? found->start : wem::RigStart::OnDeath;
        recipeRig_ = rig;
    }
    const auto rigLabel = [&](const wem::PhysicsRig& each) {
        return each.name + " (" + T(StartKey(each.start)) + ")##rig" + std::to_string(each.id);
    };

    ImGui::Spacing();
    ImGui::PushItemWidth(-kLabelWidth);
    const wem::PhysicsRig* current = model.physics.rig(rig);
    if (ImGui::BeginCombo(Id("physics.ragdoll.rig").c_str(),
                          current ? rigLabel(*current).c_str() : T("physics.ragdoll.new_rig"))) {
        for (const wem::PhysicsRig& each : model.physics.rigs)
            if (ImGui::Selectable(rigLabel(each).c_str(), each.id == rig))
                choose(each.id);
        if (ImGui::Selectable(Id("physics.ragdoll.new_rig").c_str(), rig == 0))
            choose(0);
        ImGui::EndCombo();
    }
    ImGui::PopItemWidth();

    // The points: the bones picked, and under Symmetric each one's mirror
    // too: a dot toggled on one side toggles the other (§13.9).
    std::vector<u32> bones = edit::Resolve(model, picks, edit::PhysicsNeed::Bones).ids;
    if (view.symmetric && bones != pointsSeen_) {
        const std::vector<wem::skinning::BoneMirror> mirror = wem::skinning::BuildBoneMirror(model.nodes);
        const auto partner = [&](u32 node) {
            return node < mirror.size() && mirror[node].source != wem::skinning::MirrorSource::None ? mirror[node].node
                                                                                                    : wem::kInvalidNode;
        };
        const auto has = [](const std::vector<u32>& list, u32 node) {
            return std::find(list.begin(), list.end(), node) != list.end();
        };
        std::vector<u32> next = bones;
        for (const u32 node : bones)
            if (!has(pointsSeen_, node) && partner(node) < model.nodes.size() && !has(next, partner(node)))
                next.push_back(partner(node));
        for (const u32 node : pointsSeen_)
            if (!has(bones, node))
                std::erase(next, partner(node));
        if (next != bones) {
            picks.SetAll(edit::PointPicks(next));
            bones = std::move(next);
        }
    }
    pointsSeen_ = bones;
    ImGui::SeparatorText(T("physics.ragdoll.points"));
    char count[96];
    std::snprintf(count, sizeof count, T("physics.ragdoll.points_count"), static_cast<int>(bones.size()));
    ImGui::TextUnformatted(count);
    ImGui::SameLine();
    if (ImGui::SmallButton(Id("physics.ragdoll.select_figure").c_str()))
        picks.SetAll(edit::PointPicks(edit::SelectFigure(model, recipe_)));
    if (ImGui::IsItemHovered())
        ui::Tooltip(T("physics.ragdoll.select_figure.tip"));
    ImGui::SameLine();
    if (ImGui::SmallButton(Id("physics.ragdoll.clear").c_str()))
        picks.Clear();
    Note("physics.ragdoll.points_note");

    // What Apply will do, and its shapes drawn dim.
    PlanKey key{session.Serial(), session.Generation(), rig, bones, wem::ReflectBytes(recipe_)};
    if (!(key == planKey_)) {
        plan_ = edit::PlanRagdoll(document, m, rig, bones, recipe_);
        planKey_ = std::move(key);
        std::vector<GhostShape> ghosts;
        for (const edit::PlannedShape& shape : plan_.shapes)
            ghosts.push_back({shape.shape, shape.node, shape.removal});
        overlay_.SetGhosts(std::move(ghosts));
    }
    ImGui::SeparatorText(T("physics.ragdoll.planned"));
    std::string planned;
    const auto part = [&](const char* key, u32 value) {
        if (value == 0)
            return;
        char text[160];
        std::snprintf(text, sizeof text, T(key), static_cast<int>(value));
        planned += planned.empty() ? "" : "   ";
        planned += text;
    };
    part("physics.ragdoll.planned.added", plan_.added);
    part("physics.ragdoll.planned.removed", plan_.removed);
    part("physics.ragdoll.planned.refitted", plan_.refitted);
    part("physics.ragdoll.planned.rejoined", plan_.rejoined);
    part("physics.ragdoll.planned.locked", plan_.lockedKept);
    part("physics.ragdoll.planned.rebuilt", plan_.lockedRebuilt);
    part("physics.ragdoll.planned.props", plan_.propsLeftOut);
    // Under StarCraft II the bodies it takes in stop switching themselves:
    // that line is the asking (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §5.6).
    if (wem::IsStarCraft(session.Profile()))
        part("physics.ragdoll.planned.adopted", plan_.adopted);
    ui::WrappedText(planned.empty() ? T(bones.empty() ? "physics.refused.no_nodes"
                                                      : "physics.ragdoll.planned.nothing")
                                    : planned.c_str());

    // The recipe (§8.3, §8.8).
    ImGui::PushItemWidth(-kLabelWidth);
    ImGui::SeparatorText(T("physics.ragdoll.shapes"));
    const auto shapeCombo = [&](const char* key, wem::PhysicsShapeKind& kind) {
        if (ImGui::BeginCombo(Id(key).c_str(), T(edit::ShapeKindKey(kind)))) {
            for (const wem::PhysicsShapeKind option : edit::kCreateBodyKinds)
                if (ImGui::Selectable(Id(edit::ShapeKindKey(option)).c_str(), option == kind))
                    kind = option;
            ImGui::EndCombo();
        }
    };
    shapeCombo("physics.ragdoll.torso", recipe_.torso);
    shapeCombo("physics.ragdoll.head", recipe_.head);
    shapeCombo("physics.ragdoll.limbs", recipe_.limbs);
    shapeCombo("physics.ragdoll.props", recipe_.props);
    i32 hullPoints = recipe_.hullPoints;
    if (ui::SliderInt(Id("physics.create.hull_points").c_str(), &hullPoints, 4, 64, "%d", ImGuiSliderFlags_AlwaysClamp))
        recipe_.hullPoints = static_cast<u8>(hullPoints);
    f32 tightness = recipe_.tightness * 100.0f;
    if (ui::SliderFloat(Id("physics.ragdoll.tightness").c_str(), &tightness, 10.0f, 100.0f, "%.0f %%"))
        recipe_.tightness = tightness / 100.0f;
    if (ImGui::IsItemHovered())
        ui::Tooltip(T("physics.ragdoll.tightness.tip"));
    f32 thickness = recipe_.thickness * 100.0f;
    if (ui::SliderFloat(Id("physics.ragdoll.thickness").c_str(), &thickness, 10.0f, 300.0f, "%.0f %%"))
        recipe_.thickness = thickness / 100.0f;
    if (ImGui::IsItemHovered())
        ui::Tooltip(T("physics.ragdoll.thickness.tip"));

    ImGui::SeparatorText(T("physics.ragdoll.joints"));
    if (ImGui::BeginCombo(Id("physics.create.range").c_str(), T(kRangeKeys[std::min<u32>(recipe_.range, 2)]))) {
        for (u8 r = 0; r < 3; ++r)
            if (ImGui::Selectable(Id(kRangeKeys[r]).c_str(), recipe_.range == r))
                recipe_.range = r;
        ImGui::EndCombo();
    }
    ImGui::Checkbox(Id("physics.ragdoll.hinges").c_str(), &recipe_.hinges);
    if (ImGui::IsItemHovered())
        ui::Tooltip(T("physics.ragdoll.hinges.tip"));
    ImGui::Checkbox(Id("physics.create.collide").c_str(), &recipe_.collideConnected);

    ImGui::SeparatorText(T("physics.ragdoll.mass"));
    if (ImGui::BeginCombo(Id("physics.create.material").c_str(), T(edit::MaterialKey(recipe_.material).c_str()))) {
        for (const wem::PhysicsMaterialPreset& preset : wem::Sc2PhysicsMaterials())
            if (ImGui::Selectable(Id(edit::MaterialKey(preset.id).c_str()).c_str(), recipe_.material == preset.id))
                recipe_.material = preset.id;
        ImGui::EndCombo();
    }
    ui::DragFloat(Id("physics.body.linear_damping").c_str(), &recipe_.linearDamping, 0.01f, 0.0f, 100.0f, "%.2f");
    ui::DragFloat(Id("physics.body.angular_damping").c_str(), &recipe_.angularDamping, 0.01f, 0.0f, 100.0f, "%.2f");

    ImGui::SeparatorText(T("physics.ragdoll.select_figure"));
    ImGui::Checkbox(Id("physics.ragdoll.weld_props").c_str(), &recipe_.weldProps);
    if (ImGui::IsItemHovered())
        ui::Tooltip(T("physics.ragdoll.weld_props.tip"));
    ImGui::Checkbox(Id("physics.ragdoll.fold").c_str(), &recipe_.foldShortLinks);
    if (ImGui::IsItemHovered())
        ui::Tooltip(T("physics.ragdoll.fold.tip"));

    // When it starts: the chosen ragdoll's, at once; a new one's, on Apply.
    ImGui::SeparatorText(T("physics.ragdoll.starts"));
    wem::RigStart start = current ? current->start : start_;
    if (EnumCombo(Id("physics.rig.start").c_str(), start, static_cast<u32>(wem::RigStart::Count), &StartKey)) {
        start_ = start;
        if (current != nullptr) {
            wem::PhysicsRig changed = *current;
            changed.start = start;
            session.Commit(edit::SetRig(document, m, changed));
        }
    }
    ImGui::PopItemWidth();
    Note(start == wem::RigStart::OnDeath ? "physics.start.on_death.tip"
         : start == wem::RigStart::Always ? "physics.start.always.tip"
         : start == wem::RigStart::Never  ? "physics.start.never.tip"
                                          : "physics.start.animated.tip");

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::BeginDisabled(bones.empty());
    if (GlyphButton(Id("physics.ragdoll.apply").c_str(), ui::Icon::Ragdoll, false,
                    ImVec2(ImGui::GetContentRegionAvail().x * 0.5f, 0.0f)))
        ApplyRagdoll();
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ui::Tooltip(bones.empty() ? T("physics.refused.no_nodes")
                                  : hotkeys::WithKeys(T("physics.ragdoll.apply.tip"), hotkeys::Hotkey::Apply).c_str());
    ImGui::SameLine();
    ImGui::Checkbox(Id("physics.ragdoll.as_i_click").c_str(), &applyAsClick_);
    if (ImGui::IsItemHovered())
        ui::Tooltip(T("physics.ragdoll.as_i_click.tip"));
    // Each change of the points its own entry, on a ragdoll that exists.
    if (applyAsClick_ && rig != 0 && bones != applied_ && !bones.empty())
        ApplyRagdoll();
    applied_ = bones;
}

void PhysicsRigPanel::ApplyRagdoll() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || session->ModelIndex() >= session->Document().models.size())
        return;
    wem::Document& document = session->Document();
    const u32 m = session->ModelIndex();
    edit::PhysicsViewOptions& view = session->PhysicsView();
    const u32 rig = edit::ChosenRagdoll(document.models[m].physics, view.ragdoll);
    const std::vector<u32> bones =
        edit::Resolve(document.models[m], session->PhysicsPicks(), edit::PhysicsNeed::Bones).ids;
    if (bones.empty())
        return;
    if (rig != 0) {
        session->Commit(edit::UpdateRagdoll(document, m, rig, bones, recipe_));
        return;
    }
    std::vector<u32> made;
    if (session->Commit(edit::BuildRagdoll(document, m, bones, recipe_, start_, T("physics.rig.ragdoll"), &made)) &&
        !made.empty()) {
        // The new one is the chosen one, its form the one it was made with.
        view.ragdoll = made.back();
        recipeRig_ = view.ragdoll;
    }
}

} // namespace whiteout::flakes

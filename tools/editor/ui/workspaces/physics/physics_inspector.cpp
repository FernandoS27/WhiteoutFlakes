#include "ui/workspaces/physics/physics_inspector.h"

#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/physics_death.h"
#include "edit/physics_edits.h"
#include "edit/physics_simulate.h"
#include "imgui_ribbon.h"
#include "ui/hotkeys.h"
#include "ui/ui_context.h"
#include "ui/widgets.h"
#include "ui/workspaces/physics/physics_create_tool.h"
#include "ui/workspaces/physics/physics_list_window.h"
#include "ui/workspaces/physics/physics_overlay.h"
#include "ui/workspaces/physics/physics_panel.h"
#include "ui/workspaces/physics/physics_ribbon.h"
#include "ui/workspaces/physics/physics_widgets.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>
namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

using physics_ui::T;
using physics_ui::Id;
using physics_ui::Note;
using physics_ui::StartKey;
using physics_ui::NodeName;
using physics_ui::GlyphButton;
using physics_ui::EnumCombo;

using Kind = edit::PhysicsPick::Kind;

} // namespace

PhysicsInspector::PhysicsInspector(UiContext& ctx, PhysicsListWindow& list, PhysicsRibbon& ribbon, PhysicsPanel& panel)
    : ctx_(ctx), list_(list), ribbon_(ribbon), panel_(panel) {}

void PhysicsInspector::BuildInspector(edit::EditSession& session) {
    const wem::PhysicsSet& physics = session.Document().models[session.ModelIndex()].physics;
    const edit::PhysicsPick* primary = session.PhysicsPicks().Primary();
    ImGui::Spacing();
    if (primary == nullptr) {
        Note("physics.inspector.none");
        draftEditing_ = false;
        return;
    }
    if (primary->kind == Kind::Force) {
        BuildForce(session, primary->id);
        draftEditing_ = false;
        return;
    }
    forceEditing_ = false;
    // A bone shows its first body; one with none, what can be made on it
    // (§11.5).
    u32 id = primary->kind != Kind::Bone ? primary->id : 0;
    if (primary->kind == Kind::Bone) {
        const wem::PhysicsBody* body = physics.firstBodyOn(primary->id);
        if (body == nullptr) {
            BuildBone(session, primary->id);
            draftEditing_ = false;
            return;
        }
        id = body->id;
    }
    if (!physics.hasId(id)) {
        Note("physics.inspector.none");
        draftEditing_ = false;
        return;
    }
    if (draftId_ != id || !draftEditing_) {
        if (const wem::PhysicsBody* body = physics.body(id))
            body_ = *body;
        if (const wem::PhysicsJoint* joint = physics.joint(id))
            joint_ = *joint;
        if (const wem::ClothCollider* collider = physics.collider(id))
            collider_ = *collider;
        if (const wem::Cloth* cloth = physics.cloth(id))
            cloth_ = *cloth;
        if (const wem::PhysicsRig* rig = physics.rig(id))
            rig_ = *rig;
    }
    draftId_ = id;
    bool editing = false;
    ImGui::PushID("physics.inspector");
    BuildHeader(session, id);
    {
        const form_kit::LabelRoom room({"physics.body.angular_damping", "physics.body.gravity_scale",
                                        "physics.inspector.frequency", "physics.inspector.damping_ratio",
                                        "physics.joint.upper_distance", "physics.joint.break_force"});
        if (physics.body(id))
            BuildBody(session, editing);
        else if (physics.joint(id))
            BuildJoint(session, editing);
        else if (physics.collider(id))
            BuildCollider(session, editing);
        else if (physics.cloth(id))
            BuildCloth(session, editing);
        else if (physics.rig(id))
            BuildRig(session, editing);
    }
    ImGui::Spacing();
    // All that is picked, as the Delete key and the ribbon do.
    if (ImGui::Button(Id("physics.delete").c_str()))
        ribbon_.Delete();
    if (ImGui::IsItemHovered())
        ui::Tooltip(hotkeys::WithKeys(T("physics.delete.tip"), hotkeys::Hotkey::Delete).c_str());
    ImGui::PopID();
    draftEditing_ = editing;
}

void PhysicsInspector::BuildHeader(edit::EditSession& session, u32 id) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const wem::PhysicsSet& physics = model.physics;
    edit::PhysicsSelection& picks = session.PhysicsPicks();
    // Each name a link that picks what it names (§11.1).
    const auto link = [&](const std::string& name, const edit::PhysicsPick& pick, int which) {
        ImGui::PushID(which);
        if (ImGui::SmallButton(name.c_str()))
            picks.Set(pick);
        ImGui::PopID();
        ImGui::SameLine();
    };
    const auto bodyName = [&](u32 body) {
        const wem::PhysicsBody* found = physics.body(body);
        return NodeName(model.nodes, found ? found->node : wem::kInvalidNode);
    };
    const char* kind = "physics.inspector.body";
    if (const wem::PhysicsBody* body = physics.body(id)) {
        link(NodeName(model.nodes, body->node), {Kind::Bone, body->node}, 0);
        // And the bone itself, where the rig is edited.
        ui::GoToButton(ctx_, "##gotobone", UiContext::GoToRequest::Kind::Node, body->node,
                       body->node < model.nodes.size());
        ImGui::SameLine();
    } else if (const wem::PhysicsJoint* joint = physics.joint(id)) {
        // The held body first, then what holds it, as Blizzard names a joint.
        link(bodyName(joint->bodyB), {Kind::Body, joint->bodyB}, 1);
        ImGui::TextUnformatted(T("physics.inspector.held_by"));
        ImGui::SameLine();
        link(bodyName(joint->bodyA), {Kind::Body, joint->bodyA}, 2);
        kind = "physics.inspector.joint";
    } else if (const wem::PhysicsRig* rig = physics.rig(id)) {
        ImGui::TextUnformatted(rig->name.c_str());
        ImGui::SameLine();
        kind = "physics.inspector.ragdoll";
    } else {
        kind = physics.cloth(id) ? "physics.inspector.cloth" : "physics.inspector.collider";
    }
    // How many of that kind the edits reach (§11.6).
    const std::vector<u32> records = edit::Resolve(model, picks, edit::PhysicsNeed::Records).ids;
    const auto kindOf = [&](u32 record) {
        return physics.body(record)       ? 1
               : physics.joint(record)    ? 2
               : physics.collider(record) ? 3
               : physics.cloth(record)    ? 4
               : physics.rig(record)      ? 5
                                          : 0;
    };
    const u32 same = static_cast<u32>(std::count_if(records.begin(), records.end(),
                                                    [&](u32 record) { return kindOf(record) == kindOf(id); }));
    std::string label = std::string("\xC2\xB7 ") + T(kind);
    if (same > 1) {
        char count[64];
        std::snprintf(count, sizeof count, T("physics.inspector.of_many"), static_cast<int>(same));
        label += count;
    }
    ImGui::TextUnformatted(label.c_str());
    // The lock, for a body or a joint: every one picked locked, else none.
    if (physics.body(id) == nullptr && physics.joint(id) == nullptr)
        return;
    const bool locked = edit::AllLocked(physics, records);
    const f32 side = ImGui::GetFrameHeight();
    ImGui::SameLine(ImGui::GetContentRegionMax().x - side);
    if (GlyphButton("##lock", ui::Icon::Padlock, locked, ImVec2(side, side)))
        session.Commit(edit::SetLocked(session.Document(), session.ModelIndex(), records, !locked));
    if (ImGui::IsItemHovered())
        ui::Tooltip(hotkeys::WithKeys(T(locked ? "physics.list.unlock.tip" : "physics.list.lock.tip"),
                                      hotkeys::Hotkey::PhysicsLock)
                        .c_str());
}

void PhysicsInspector::BuildRig(edit::EditSession& session, bool& editing) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    wem::PhysicsRig& rig = rig_;
    const auto commit = [&] { session.Commit(edit::SetRig(document, model, rig)); };
    ImGui::InputText(Id("physics.rig.name").c_str(), &rig.name);
    editing |= ImGui::IsItemActive();
    if (ImGui::IsItemDeactivatedAfterEdit() && !rig.name.empty())
        commit();
    if (EnumCombo(Id("physics.rig.start").c_str(), rig.start, static_cast<u32>(wem::RigStart::Count), &StartKey))
        commit();
    Note(rig.start == wem::RigStart::OnDeath ? "physics.start.on_death.tip"
         : rig.start == wem::RigStart::Always ? "physics.start.always.tip"
         : rig.start == wem::RigStart::Never  ? "physics.start.never.tip"
                                              : "physics.start.animated.tip");
    char count[96];
    std::snprintf(count, sizeof count, T("physics.rig.bodies"), static_cast<int>(rig.bodies.size()));
    ImGui::TextUnformatted(count);
    if (ImGui::Button(Id("physics.rig.pick_bodies").c_str()) && !rig.bodies.empty()) {
        session.PhysicsPicks().Clear();
        for (const u32 body : rig.bodies)
            session.PhysicsPicks().Add({Kind::Body, body});
    }
    // The whole-ragdoll tools (§13.7, §13.8).
    if (ImGui::Button(Id("physics.wheel.balance").c_str()))
        ribbon_.Balance();
    if (ImGui::IsItemHovered())
        ui::Tooltip(T("physics.wheel.balance.tip"));
    ImGui::SameLine();
    if (ImGui::Button(Id("physics.wheel.clear_overlaps").c_str()))
        ribbon_.ClearOverlaps();
    if (ImGui::IsItemHovered())
        ui::Tooltip(T("physics.wheel.clear_overlaps.tip"));
    // Its recipe is the Ragdoll tab's form (§11.4).
    if (ImGui::Button(Id("physics.inspector.open_ragdoll").c_str())) {
        session.PhysicsView().ragdoll = rig.id;
        panel_.ShowTab(PhysicsPanel::Tab::Ragdoll);
    }
}

} // namespace whiteout::flakes

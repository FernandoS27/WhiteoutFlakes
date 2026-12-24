// The Physics inspector's body forms: the body, the joint that holds it, its
// shapes, and a bone with none (physics_inspector.h).

#include "ui/text_layout.h"
#include "ui/widgets.h"
#include "ui/workspaces/physics/physics_inspector.h"

#include "edit/anim_curves.h"
#include "edit/edit_session.h"
#include "edit/physics_cloth.h"
#include "edit/physics_create.h"
#include "edit/physics_death.h"
#include "edit/physics_edits.h"
#include "edit/physics_forces.h"
#include "edit/physics_list.h"
#include "edit/physics_simulate.h"
#include "edit/physics_wheel_commands.h"
#include "imgui_palette.h"
#include "imgui_ribbon.h"
#include "number_fields.h"
#include "ui/hotkeys.h"
#include "ui/workspaces/physics/physics_create_tool.h"
#include "ui/workspaces/physics/physics_list_window.h"
#include "ui/workspaces/physics/physics_overlay.h"
#include "ui/workspaces/physics/physics_panel.h"
#include "ui/workspaces/physics/physics_ribbon.h"
#include "ui/workspaces/physics/physics_widgets.h"

#include <imgui.h>
#include <whiteout/models/wem/physics/materials.h>
#include <whiteout/models/wem/reflect_bytes.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
using Kind = edit::PhysicsPick::Kind;

using physics_ui::T;
using physics_ui::Id;
using physics_ui::Note;
using physics_ui::NodeName;
using physics_ui::LitButton;
using physics_ui::GlyphButton;
using physics_ui::TipOrRefusal;
using physics_ui::EnumCombo;
using physics_ui::KeyTip;
using physics_ui::MixedCheckbox;
using physics_ui::ShownAs;
using physics_ui::kRangeKeys;
using physics_ui::JointKey;
using physics_ui::ChannelGridOf;
using physics_ui::ReframeTip;
using physics_ui::kDegrees;

const char* MotionKey(wem::BodyMotion motion) {
    switch (motion) {
    case wem::BodyMotion::Dynamic:
        return "physics.motion.dynamic";
    case wem::BodyMotion::Static:
        return "physics.motion.static";
    default:
        return "physics.motion.kinematic";
    }
}

/// @p id's name: its preset's, or "Material {id}" for an id no preset has,
/// which shipped bodies carry (the client's default for an upgraded body, 24).
std::string MaterialName(u32 id) {
    for (const wem::PhysicsMaterialPreset& preset : wem::Sc2PhysicsMaterials())
        if (preset.id == id)
            return T(edit::MaterialKey(id).c_str());
    char text[128];
    std::snprintf(text, sizeof text, T("physics.material.other"), id);
    return text;
}

/// What each State means (§11.2).
const char* StateTip(edit::BodyState state) {
    switch (state) {
    case edit::BodyState::Dynamic:
        return "physics.state.dynamic.tip";
    case edit::BodyState::Follows:
        return "physics.state.follows.tip";
    case edit::BodyState::Static:
        return "physics.state.static.tip";
    default:
        return "physics.state.inherit.tip";
    }
}

/// What each Pivot & axes operation is called, as the wheel's rows name it.
const char* ReframeKey(edit::JointFrameOp op) {
    switch (op) {
    case edit::JointFrameOp::PivotOnChild:
        return "physics.pivot.child";
    case edit::JointFrameOp::PivotOnParent:
        return "physics.pivot.parent";
    case edit::JointFrameOp::PivotAtContact:
        return "physics.pivot.contact";
    case edit::JointFrameOp::AxisAlongBone:
        return "physics.axis.along";
    case edit::JointFrameOp::AxisAcrossBend:
        return "physics.axis.across";
    case edit::JointFrameOp::AxisOfHolder:
        return "physics.axis.holder";
    case edit::JointFrameOp::AxisOfHeld:
        return "physics.axis.held";
    case edit::JointFrameOp::TurnAboutBone:
        return "physics.axis.turn_bone";
    case edit::JointFrameOp::TurnAboutUp:
        return "physics.axis.turn_up";
    case edit::JointFrameOp::Flip:
        return "physics.axis.flip";
    default:
        return "physics.axis.reset";
    }
}

/// The mass of @p body, and against what holds it: red past 10 : 1, or heavier
/// than its holder (§11.2, §15).
void MassLine(const wem::Model& model, const wem::PhysicsBody& body) {
    const wem::PhysicsSet& physics = model.physics;
    const f32 mass = edit::fit::MassOf(model.nodes, body);
    char text[192];
    std::snprintf(text, sizeof text, T("physics.inspector.mass"), edit::MassWords(mass).c_str());
    std::string line = text;
    bool warn = false;
    const std::vector<u32> above = edit::JointsAbove(physics, body.id);
    if (!above.empty())
        if (const wem::PhysicsBody* holder = physics.body(physics.joint(above.front())->bodyA)) {
            const f32 held = edit::fit::MassOf(model.nodes, *holder);
            i18n::Format(text, sizeof text, "physics.inspector.holder_mass",
                         NodeName(model.nodes, holder->node).c_str(),
                         edit::MassWords(held).c_str(),
                         static_cast<double>(mass > 0.0f ? held / mass : 0.0f));
            line += "   ";
            line += text;
            warn = mass > held || (mass > 0.0f && held / mass > 10.0f);
        }
    if (warn)
        ImGui::PushStyleColor(ImGuiCol_Text, ui::ChromeInk(IM_COL32(235, 90, 80, 255)));
    ui::WrappedText(line.c_str());
    if (warn)
        ImGui::PopStyleColor();
}

} // namespace

void PhysicsInspector::BuildBody(edit::EditSession& session, bool& editing) {
    wem::Document& document = session.Document();
    const u32 m = session.ModelIndex();
    const wem::Model& model = document.models[m];
    const wem::PhysicsSet& physics = model.physics;
    wem::PhysicsBody& body = body_;
    const std::vector<u32> ids = edit::Resolve(model, session.PhysicsPicks(), edit::PhysicsNeed::Bodies).ids;
    const auto settled = [&] {
        editing |= ImGui::IsItemActive();
        return ImGui::IsItemDeactivatedAfterEdit();
    };
    // Whether the picked bodies disagree on what @p get reads: shown as —, but
    // while one of the fields is being edited.
    const auto differ = [&](auto get) {
        return !draftEditing_ && std::any_of(ids.begin(), ids.end(), [&](u32 other) {
            const wem::PhysicsBody* found = physics.body(other);
            return found != nullptr && get(*found) != get(body);
        });
    };
    // @p change on every picked body, one entry (§11.6).
    const auto changeAll = [&](auto change) {
        std::vector<wem::PhysicsBody> changed;
        for (const u32 other : ids)
            if (const wem::PhysicsBody* found = physics.body(other)) {
                changed.push_back(*found);
                change(changed.back());
            }
        session.Commit(edit::SetRecords(document, m, changed, {}));
    };
    const auto number = [&](const char* key, f32& value, f32 speed, f32 low, f32 high, const char* format, auto get,
                            auto set) {
        ui::DragFloat(Id(key).c_str(), &value, speed, low, high,
                      ShownAs(format, differ(get)));
        KeyTip(key);
        if (settled()) {
            const f32 now = value;
            changeAll([&](wem::PhysicsBody& each) { set(each, now); });
        }
    };

    // State (§11.2): one control, the four fields together.
    if (ui::Section("physics.inspector.state", ui::Icon::Physics)) {
        const wem::Game game = wem::GameOf(document.defaultProfile);
        const edit::BodyState state = edit::BodyStateOf(physics, body, game);
        const bool mixed = differ([&](const wem::PhysicsBody& b) { return edit::BodyStateOf(physics, b, game); });
        const f32 half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
        const edit::BodyState states[] = {edit::BodyState::Dynamic, edit::BodyState::Follows, edit::BodyState::Static,
                                          edit::BodyState::Inherit};
        for (u32 s = 0; s < std::size(states); ++s) {
            if (s % 2 != 0)
                ImGui::SameLine();
            ImGui::PushID(static_cast<i32>(s));
            if (LitButton(Id(edit::BodyStateKey(states[s])).c_str(), !mixed && state == states[s], ImVec2(half, 0.0f)))
                session.Commit(edit::SetBodiesState(document, m, ids, states[s]));
            if (ImGui::IsItemHovered())
                ui::Tooltip(T(StateTip(states[s])));
            ImGui::PopID();
        }
        if (!mixed && state == edit::BodyState::Custom)
            Note("physics.state.custom.note");
        if (edit::SwitchesItself(physics, body, game)) {
            Note("physics.state.own_switch.note");
            // What goes over where it starts (EDIT_MODE_PHYSICS_MODES_REDESIGN.md
            // §5.6): the animations that key it, an Evt_Simulate key, a death
            // model.
            const edit::DeathSimulate death = edit::DeathSimulateOf(document, m);
            char text[512];
            if (death.deathModel) {
                Note("physics.state.over.death_model");
            } else {
                std::string names;
                for (const u32 clip : edit::ClipsKeyingBody(document, m, body.id))
                    names += (names.empty() ? "" : ", ") + document.clips[clip].name;
                if (!names.empty()) {
                    std::snprintf(text, sizeof text, T("physics.state.over.keyed"), names.c_str());
                    ImGui::TextDisabled("%s", text);
                }
                if (death.at >= 0.0f) {
                    std::snprintf(text, sizeof text, T("physics.state.over.simulate"), static_cast<double>(death.at));
                    ImGui::TextDisabled("%s", text);
                }
            }
        }
        bool exempt = body.exemptFromRagdoll;
        if (MixedCheckbox(Id("physics.body.exempt").c_str(), exempt,
                          differ([](const wem::PhysicsBody& b) { return b.exemptFromRagdoll; })))
            changeAll([exempt](wem::PhysicsBody& each) { each.exemptFromRagdoll = exempt; });
        // Under StarCraft II it is Evt_Simulate's drop it stays out of (§5.7).
        if (ImGui::IsItemHovered())
            ui::Tooltip(T(game == wem::Game::StarCraft ? "physics.body.exempt.tip.sc2" : "physics.body.exempt.tip"));
    }

    if (session.PhysicsView().mode == edit::PhysicsMode::Rig)
        BuildHeldBy(session, body);

    // Material: a preset, its values, and the mass against the holder's.
    if (ui::Section("physics.inspector.material", ui::Icon::Material)) {
        const bool mixedShapes = std::any_of(body.shapes.begin(), body.shapes.end(), [&](const wem::PhysicsShape& s) {
            return wem::ReflectBytes(s.material) != wem::ReflectBytes(body.shapes.front().material);
        });
        const std::optional<u32> preset = wem::MatchSc2Preset(body);
        std::string current;
        if (mixedShapes)
            current = T("physics.material.mixed");
        else if (preset)
            current = T(edit::MaterialKey(*preset).c_str());
        else if (body.sc2)
            current = MaterialName(body.sc2->physicsMaterial) + T("physics.material.customised");
        else
            current = T("physics.material.custom");
        if (ImGui::BeginCombo(Id("physics.create.material").c_str(), current.c_str())) {
            for (const wem::PhysicsMaterialPreset& each : wem::Sc2PhysicsMaterials())
                if (ImGui::Selectable(Id(edit::MaterialKey(each.id).c_str()).c_str(), preset == each.id))
                    session.Commit(edit::SetBodiesMaterial(document, m, ids, each.id));
            ImGui::EndCombo();
        }
        ImGui::Checkbox(Id("physics.material.custom_values").c_str(), &customMaterial_);
        KeyTip("physics.material.custom_values");
        ImGui::BeginDisabled(!customMaterial_ && !mixedShapes && preset.has_value());
        if (!body.shapes.empty() && !mixedShapes) {
            wem::PhysicsMaterial& material = body.shapes.front().material;
            const auto shaped = [](auto field) {
                return [field](const wem::PhysicsBody& b) { return b.shapes.empty() ? 0.0f : b.shapes.front().material.*field; };
            };
            const auto setShapes = [](auto field) {
                return [field](wem::PhysicsBody& b, f32 v) {
                    for (wem::PhysicsShape& shape : b.shapes)
                        shape.material.*field = v;
                };
            };
            number("physics.shape.density", material.density, 1.0f, 0.0f, 1.0e6f, "%.2f",
                   shaped(&wem::PhysicsMaterial::density), setShapes(&wem::PhysicsMaterial::density));
            number("physics.shape.friction", material.friction, 0.01f, 0.0f, 10.0f, "%.2f",
                   shaped(&wem::PhysicsMaterial::friction), setShapes(&wem::PhysicsMaterial::friction));
            number("physics.shape.restitution", material.restitution, 0.01f, 0.0f, 1.0f, "%.2f",
                   shaped(&wem::PhysicsMaterial::restitution), setShapes(&wem::PhysicsMaterial::restitution));
        }
        number("physics.body.linear_damping", body.linearDamping, 0.01f, 0.0f, 100.0f, "%.3f",
               [](const wem::PhysicsBody& b) { return b.linearDamping; },
               [](wem::PhysicsBody& b, f32 v) { b.linearDamping = v; });
        number("physics.body.angular_damping", body.angularDamping, 0.01f, 0.0f, 100.0f, "%.3f",
               [](const wem::PhysicsBody& b) { return b.angularDamping; },
               [](wem::PhysicsBody& b, f32 v) { b.angularDamping = v; });
        ImGui::EndDisabled();
        MassLine(model, body);
        // Under StarCraft II the material's id ships, and the game picks the
        // impact sound by it (§5.7).
        if (wem::IsStarCraft(document.defaultProfile))
            Note("physics.material.sc2_line");
    }

    // Shapes: one tab each, and +.
    if (ui::Section("physics.inspector.shapes", ui::Icon::Primitive))
        BuildShape(session, editing);

    if (ui::Section("physics.inspector.more", ui::Icon::More, false)) {
        number("physics.body.gravity_scale", body.gravityScale, 0.01f, -10.0f, 10.0f, "%.2f",
               [](const wem::PhysicsBody& b) { return b.gravityScale; },
               [](wem::PhysicsBody& b, f32 v) { b.gravityScale = v; });
        number("physics.body.inertia_scale", body.inertiaScale, 0.01f, 0.01f, 100.0f, "%.2f",
               [](const wem::PhysicsBody& b) { return b.inertiaScale; },
               [](wem::PhysicsBody& b, f32 v) { b.inertiaScale = v; });
        // The four raw fields, for a body none of the States names.
        wem::BodyMotion motion = body.motion;
        if (EnumCombo(Id("physics.body.motion").c_str(), motion, static_cast<u32>(wem::BodyMotion::Count), &MotionKey,
                      differ([](const wem::PhysicsBody& b) { return b.motion; })))
            changeAll([motion](wem::PhysicsBody& each) { each.motion = motion; });
        KeyTip("physics.body.motion");
        bool simulates = body.simulates, inherit = body.inheritDynamic;
        if (MixedCheckbox(Id("physics.body.simulates").c_str(), simulates,
                          differ([](const wem::PhysicsBody& b) { return b.simulates; })))
            changeAll([simulates](wem::PhysicsBody& each) { each.simulates = simulates; });
        KeyTip("physics.body.simulates");
        if (MixedCheckbox(Id("physics.body.inherit").c_str(), inherit,
                          differ([](const wem::PhysicsBody& b) { return b.inheritDynamic; })))
            changeAll([inherit](wem::PhysicsBody& each) { each.inheritDynamic = inherit; });
        KeyTip("physics.body.inherit");
    }

    // The channels the model's fields and the world's push it on (R§25.2),
    // `localForces | worldForces << 16` in StarCraft II and read by every game's
    // Test and bake.
    if (ui::Section("physics.inspector.forces", ui::Icon::ForceField)) {
        u32 mixed = 0;
        for (const u32 other : ids)
            if (const wem::PhysicsBody* found = physics.body(other))
                mixed |= found->forceChannels ^ body.forceChannels;
        if (const i32 bit = ChannelGridOf(body.forceChannels, mixed); bit >= 0) {
            const bool on = (body.forceChannels >> bit & 1u) == 0 || (mixed >> bit & 1u) != 0;
            changeAll([bit, on](wem::PhysicsBody& each) {
                each.forceChannels = on ? each.forceChannels | (1u << bit) : each.forceChannels & ~(1u << bit);
            });
        }
        std::string names;
        for (const u32 field : edit::FieldsPushing(model, body))
            names += (names.empty() ? "" : ", ") + NodeName(model.nodes, field);
        if (names.empty()) {
            Note("physics.forces.pushed_by_none");
        } else {
            char text[512];
            std::snprintf(text, sizeof text, T("physics.forces.pushed_by"), names.c_str());
            ui::WrappedText(text);
        }
    }

    // StarCraft II's own: the collision filter and the bone bit.
    // Open under StarCraft II, where these fields ship (§5.7).
    if (ui::Section("physics.inspector.sc2", ui::Icon::Gamepad, wem::IsStarCraft(document.defaultProfile))) {
        const wem::Sc2BodyExtension sc2 = body.sc2.value_or(wem::Sc2BodyExtension{});
        const auto flag = [&](const char* key, bool value, auto field) {
            bool on = value;
            const bool mixed = differ([field](const wem::PhysicsBody& b) {
                return b.sc2.value_or(wem::Sc2BodyExtension{}).*field;
            });
            if (MixedCheckbox(Id(key).c_str(), on, mixed))
                changeAll([&](wem::PhysicsBody& each) {
                    if (!each.sc2)
                        each.sc2 = wem::Sc2BodyExtension{};
                    (*each.sc2).*field = on;
                });
            KeyTip(key);
        };
        flag("physics.sc2.collidable", sc2.collidable, &wem::Sc2BodyExtension::collidable);
        flag("physics.sc2.stackable", sc2.stackable, &wem::Sc2BodyExtension::stackable);
        flag("physics.sc2.walkable", sc2.walkable, &wem::Sc2BodyExtension::walkable);
        flag("physics.sc2.bone_driven", sc2.keepsBoneDriven, &wem::Sc2BodyExtension::keepsBoneDriven);
    }
}

void PhysicsInspector::BuildHeldBy(edit::EditSession& session, const wem::PhysicsBody& body) {
    wem::Document& document = session.Document();
    const u32 m = session.ModelIndex();
    const wem::Model& model = document.models[m];
    const std::vector<u32> above = edit::JointsAbove(model.physics, body.id);
    const wem::PhysicsJoint* joint = above.empty() ? nullptr : model.physics.joint(above.front());
    const wem::PhysicsBody* holder =
        joint != nullptr ? model.physics.body(joint->bodyA == body.id ? joint->bodyB : joint->bodyA) : nullptr;
    char title[192];
    if (holder != nullptr)
        std::snprintf(title, sizeof title, T("physics.held_by.title"), NodeName(model.nodes, holder->node).c_str());
    else
        std::snprintf(title, sizeof title, "%s", T("physics.held_by.nothing"));
    if (!ui::Section("physics.held_by.title", ui::Icon::Link, true, title))
        return;
    edit::PhysicsViewOptions& view = session.PhysicsView();
    if (joint == nullptr) {
        // What holds it is named by the next click, as the Join pick's.
        if (ImGui::Button(Id("physics.held_by.join_to").c_str()))
            panel_.Overlay().Create().ArmJoinFrom(view.jointKind, view, {Kind::Body, body.id});
        if (ImGui::IsItemHovered())
            ui::Tooltip(T("physics.held_by.join_to.tip"));
        // The anchor, where it simulates all the time with nothing above it.
        const u32 parent = edit::NeedsAnchor(document, m, body.id);
        if (parent != wem::kInvalidNode) {
            ImGui::SameLine();
            char anchor[160];
            std::snprintf(anchor, sizeof anchor, T("physics.held_by.anchor"), NodeName(model.nodes, parent).c_str());
            if (ImGui::Button((std::string(anchor) + "###physics.held_by.anchor").c_str()))
                AnchorPicked(session);
            if (ImGui::IsItemHovered())
                ui::Tooltip(hotkeys::WithKeys(T("physics.held_by.anchor.tip"), hotkeys::Hotkey::PhysicsAnchor).c_str());
        }
        return;
    }
    const std::vector<u32> ids{joint->id};
    ImGui::PushID("physics.held_by");
    // Its kind, from the profile's; a link to the joint itself.
    const edit::PhysicsOffers offers = edit::OffersFor(session.Profile());
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
    if (ImGui::BeginCombo("##kind", T(JointKey(joint->kind)))) {
        for (const wem::JointKind kind : edit::kCreateJointKinds)
            if (offers.Joint(kind) && ImGui::Selectable(Id(JointKey(kind)).c_str(), joint->kind == kind) &&
                joint->kind != kind)
                session.Commit(edit::RetypeJoints(document, m, ids, kind));
        ImGui::EndCombo();
    }
    KeyTip("physics.joint.kind");
    ImGui::SameLine();
    if (ImGui::SmallButton(Id("physics.held_by.pick").c_str()))
        session.PhysicsPicks().Set({Kind::Joint, joint->id});
    KeyTip("physics.held_by.pick");
    // The range as chips, the angles under them.
    const f32 fifth = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * 4.0f) / 5.0f;
    for (u32 r = 0; r < static_cast<u32>(edit::RangePreset::Count); ++r) {
        if (r > 0)
            ImGui::SameLine();
        ImGui::PushID(static_cast<int>(r));
        if (ImGui::Button(Id(kRangeKeys[r]).c_str(), ImVec2(fifth, 0.0f)))
            session.Commit(edit::ApplyRangeTo(document, m, ids, static_cast<edit::RangePreset>(r)));
        KeyTip("physics.create.range");
        ImGui::PopID();
    }
    if (joint->limitEnabled) {
        char range[96];
        std::snprintf(range, sizeof range, "%.0f\xC2\xB0 .. %.0f\xC2\xB0", static_cast<double>(joint->lower * kDegrees),
                      static_cast<double>(joint->upper * kDegrees));
        ImGui::TextDisabled("%s", range);
        ImGui::SameLine();
    }
    // Pivot & axes, and whether the two touch.
    if (ImGui::SmallButton((std::string(T("physics.inspector.pivot_axes")) + "\xE2\x80\xA6###pivot").c_str()))
        ImGui::OpenPopup("##pivot");
    if (ImGui::BeginPopup("##pivot")) {
        for (u32 op = 0; op < static_cast<u32>(edit::JointFrameOp::Count); ++op) {
            const auto which = static_cast<edit::JointFrameOp>(op);
            const char* refusal = edit::CanReframe(model, *joint, which);
            if (ImGui::MenuItem(T(ReframeKey(which)), nullptr, false, refusal == nullptr))
                session.Commit(edit::ReframeJoints(document, m, ids, which));
            TipOrRefusal(ReframeTip(which), refusal);
        }
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    bool collide = joint->collideConnected;
    if (ImGui::Checkbox(Id("physics.create.collide").c_str(), &collide))
        session.Commit(edit::SetCollide(document, m, ids, collide));
    KeyTip("physics.create.collide");
    ImGui::PopID();
}

void PhysicsInspector::AnchorPicked(edit::EditSession& session) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const std::vector<u32> bodies = edit::Resolve(model, session.PhysicsPicks(), edit::PhysicsNeed::Bodies).ids;
    if (!bodies.empty())
        session.Commit(edit::AnchorBody(session.Document(), session.ModelIndex(), bodies.front(),
                                        edit::PhysicsCreateForm{}, nullptr));
}

void PhysicsInspector::BuildShape(edit::EditSession& session, bool& editing) {
    wem::Document& document = session.Document();
    const u32 m = session.ModelIndex();
    wem::PhysicsBody& body = body_;
    u32& active = session.PhysicsPicks().shape;
    if (active >= body.shapes.size())
        active = 0;
    const auto settled = [&] {
        editing |= ImGui::IsItemActive();
        return ImGui::IsItemDeactivatedAfterEdit();
    };
    // A typed shape is a hand edit: it locks the body (§8.7).
    const auto commit = [&] {
        body.locked = true;
        session.Commit(edit::SetBody(document, m, body));
    };
    if (ImGui::BeginTabBar("##shapes", ImGuiTabBarFlags_FittingPolicyScroll)) {
        for (u32 s = 0; s < body.shapes.size(); ++s) {
            const std::string tab =
                std::to_string(s + 1) + " " + T(edit::ShapeKindKey(body.shapes[s].kind)) + "##shape" + std::to_string(s);
            const ImGuiTabItemFlags flags = s == active && ImGui::IsWindowAppearing() ? ImGuiTabItemFlags_SetSelected
                                                                                     : ImGuiTabItemFlags_None;
            if (ImGui::BeginTabItem(tab.c_str(), nullptr, flags)) {
                active = s;
                ImGui::EndTabItem();
            }
        }
        if (ImGui::TabItemButton("+", ImGuiTabItemFlags_Trailing | ImGuiTabItemFlags_NoTooltip))
            ImGui::OpenPopup("##addshape");
        if (ImGui::IsItemHovered())
            ui::Tooltip(T("physics.inspector.add_shape.tip"));
        ImGui::EndTabBar();
    }
    if (ImGui::BeginPopup("##addshape")) {
        for (const wem::PhysicsShapeKind kind : edit::kCreateBodyKinds)
            if (ImGui::MenuItem(Id(edit::ShapeKindKey(kind)).c_str()))
                session.Commit(edit::AddShape(document, m, body.id, kind, hullPoints_));
        ImGui::EndPopup();
    }
    if (active >= body.shapes.size())
        return;
    wem::PhysicsShape& shape = body.shapes[active];
    ImGui::PushID(static_cast<i32>(active));
    wem::PhysicsShapeKind kind = shape.kind;
    if (ImGui::BeginCombo(Id("physics.inspector.kind").c_str(), T(edit::ShapeKindKey(kind)))) {
        for (const wem::PhysicsShapeKind option : edit::kCreateBodyKinds)
            if (ImGui::Selectable(Id(edit::ShapeKindKey(option)).c_str(), option == kind) && option != kind)
                session.Commit(edit::ChangeShape(document, m, body.id, active, option, hullPoints_));
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered())
        ui::Tooltip(T("physics.inspector.kind.tip"));
    const f32 speed = std::max(shape.radius * 0.01f, 0.01f);
    const auto amount = [&](const char* key, f32& value, f32 scale = 1.0f) {
        f32 shown = value * scale;
        if (ui::DragFloat(Id(key).c_str(), &shown, speed, 0.0f, 1.0e6f, "%.3f"))
            value = shown / scale;
        if (settled())
            commit();
    };
    const bool ends = shape.kind == wem::PhysicsShapeKind::Capsule && shape.points.size() == 2;
    switch (shape.kind) {
    case wem::PhysicsShapeKind::Capsule:
        amount("physics.shape.radius", shape.radius);
        if (ends) {
            ui::DragFloat3(Id("physics.shape.end_a").c_str(), &shape.points[0].x, speed);
            if (settled())
                commit();
            ui::DragFloat3(Id("physics.shape.end_b").c_str(), &shape.points[1].x, speed);
            if (settled())
                commit();
        } else {
            amount("physics.shape.length", shape.length);
        }
        break;
    case wem::PhysicsShapeKind::Sphere:
        amount("physics.shape.radius", shape.radius);
        break;
    case wem::PhysicsShapeKind::Box:
        amount("physics.shape.width", shape.halfExtents.x, 2.0f);
        amount("physics.shape.box_length", shape.halfExtents.y, 2.0f);
        amount("physics.shape.height", shape.halfExtents.z, 2.0f);
        break;
    case wem::PhysicsShapeKind::Cylinder:
        amount("physics.shape.radius", shape.radius);
        amount("physics.shape.height", shape.length);
        break;
    case wem::PhysicsShapeKind::ConvexHull:
    case wem::PhysicsShapeKind::TriangleMesh: {
        char count[96];
        const bool hull = shape.kind == wem::PhysicsShapeKind::ConvexHull;
        std::snprintf(count, sizeof count, T(hull ? "physics.inspector.points" : "physics.inspector.triangles"),
                      static_cast<int>(hull ? shape.points.size() : shape.triangles.size() / 3));
        ImGui::TextUnformatted(count);
        if (hull) {
            Note("physics.inspector.hull_handles");
            i32 points = static_cast<i32>(hullPoints_);
            if (ui::SliderInt(Id("physics.create.hull_points").c_str(), &points, 4, 64,
                              "%d", ImGuiSliderFlags_AlwaysClamp))
                hullPoints_ = static_cast<u32>(points);
        }
        const std::vector<Vector3f> picked = MeshPickPoints(session);
        ImGui::BeginDisabled(picked.empty());
        if (ImGui::Button(Id("physics.create.add_mesh").c_str()))
            session.Commit(edit::AddMeshPoints(document, m, body.id, active, picked, hullPoints_));
        ImGui::EndDisabled();
        TipOrRefusal("physics.create.add_mesh.tip", picked.empty() ? "physics.refused.no_mesh_picks" : nullptr);
        break;
    }
    default:
        break;
    }
    // Where it stands on its bone, unless its two ends say so already.
    if (!ends) {
        const wem::Transform place = wem::FromMatrix(shape.transform);
        Vector3f at = place.translation;
        ui::DragFloat3(Id("physics.shape.position").c_str(), &at.x, speed);
        if (ImGui::IsItemEdited()) {
            shape.transform.data[3][0] = at.x;
            shape.transform.data[3][1] = at.y;
            shape.transform.data[3][2] = at.z;
        }
        if (settled())
            commit();
        if (!draftEditing_)
            rotation_ = edit::EulerOf(place.rotation) * (180.0f / 3.14159265f);
        if (ui::DragFloat3(Id("physics.shape.rotation").c_str(), &rotation_.x, 0.5f, -360.0f, 360.0f,
                           "%.1f\xC2\xB0")) {
            wem::Transform turned = place;
            turned.rotation = edit::QuatOfEuler(rotation_ * (3.14159265f / 180.0f));
            shape.transform = wem::ToMatrix(turned);
        }
        if (settled())
            commit();
        // StarCraft II squashes a shape by its own rows, each kind as the game
        // reads them (`RoundShapeScale`); a hull's are not read but its longest.
        if (wem::GameOf(session.Profile()) == wem::Game::StarCraft && shape.kind != wem::PhysicsShapeKind::ConvexHull &&
            shape.kind != wem::PhysicsShapeKind::TriangleMesh) {
            Vector3f scale = place.scale;
            if (ui::DragFloat3(Id("edit.panel.scale").c_str(), &scale.x, 0.01f, 0.0f, 0.0f, "%.3f")) {
                // A row of no length would lose the shape's turn with it.
                const auto kept = [](f32 typed, f32 was) { return std::abs(typed) > 1e-3f ? typed : was; };
                wem::Transform sized = wem::FromMatrix(shape.transform);
                sized.scale = Vector3f{kept(scale.x, sized.scale.x), kept(scale.y, sized.scale.y),
                                       kept(scale.z, sized.scale.z)};
                shape.transform = wem::ToMatrix(sized);
            }
            if (settled())
                commit();
        }
    }
    // Blizzard's colliders are bodies' capsules marked so (§7).
    if (wem::CollidesCloth(shape)) {
        bool drapes = wem::ShapeCollider(document.models[m].physics, body.id, active) != nullptr;
        if (ImGui::Checkbox(Id("physics.shape.cloth_collider").c_str(), &drapes))
            session.Commit(edit::SetShapeCollider(document, m, body.id, active, drapes));
        if (ImGui::IsItemHovered())
            ui::Tooltip(T("physics.shape.cloth_collider.tip"));
    }
    if (ImGui::Button(Id("physics.fit").c_str()))
        session.Commit(edit::RefitShape(document, m, body.id, active, hullPoints_));
    if (ImGui::IsItemHovered())
        ui::Tooltip(T("physics.inspector.fit_shape.tip"));
    ImGui::SameLine();
    ImGui::BeginDisabled(body.shapes.size() < 2);
    if (ImGui::Button(Id("physics.inspector.remove_shape").c_str()))
        session.Commit(edit::RemoveShape(document, m, body.id, active));
    ImGui::EndDisabled();
    if (ImGui::Button(Id("physics.fit.grow").c_str()))
        ribbon_.Scale(true);
    if (ImGui::IsItemHovered())
        ui::Tooltip(hotkeys::WithKeys(T("physics.fit.grow.tip"), hotkeys::Hotkey::PhysicsGrow).c_str());
    ImGui::SameLine();
    if (ImGui::Button(Id("physics.fit.shrink").c_str()))
        ribbon_.Scale(false);
    if (ImGui::IsItemHovered())
        ui::Tooltip(hotkeys::WithKeys(T("physics.fit.shrink.tip"), hotkeys::Hotkey::PhysicsShrink).c_str());
    ImGui::PopID();
}

void PhysicsInspector::BuildBone(edit::EditSession& session, u32 bone) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    edit::PhysicsViewOptions& view = session.PhysicsView();
    ImGui::TextUnformatted(NodeName(model.nodes, bone).c_str());
    Note("physics.inspector.no_body");
    // A body of each kind, fitted, straight from here (§11.5).
    const f32 half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
    for (u32 i = 0; i < edit::kCreateBodyKinds.size(); ++i) {
        const wem::PhysicsShapeKind kind = edit::kCreateBodyKinds[i];
        if (i % 2 != 0)
            ImGui::SameLine();
        ImGui::PushID(static_cast<i32>(i));
        if (GlyphButton(Id(edit::ShapeKindKey(kind)).c_str(), edit::ShapeKindIcon(kind), false, ImVec2(half, 0.0f))) {
            view.bodyKind = kind;
            ribbon_.AddBodies();
        }
        ImGui::PopID();
    }
    ImGui::Spacing();
    if (ImGui::Button(Id("physics.create.join").c_str(), ImVec2(-FLT_MIN, 0.0f)))
        ribbon_.Connect();
    const bool ragdoll = edit::ChosenRagdoll(model.physics, view.ragdoll) != 0;
    ImGui::BeginDisabled(!ragdoll);
    if (ImGui::Button(Id("physics.wheel.add_to").c_str(), ImVec2(-FLT_MIN, 0.0f)))
        ribbon_.RunRagdoll(edit::RagdollCommand::Add);
    ImGui::EndDisabled();
    // Only why it cannot run: its label says what it does, as the wheel's sector does.
    if (!ragdoll && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ui::Tooltip(T("physics.refused.no_ragdoll"));
}

} // namespace whiteout::flakes

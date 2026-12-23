// The Physics inspector's joint form (physics_inspector.h).

#include "ui/text_layout.h"
#include "ui/widgets.h"
#include "ui/workspaces/physics/physics_inspector.h"

#include "edit/anim_curves.h"
#include "edit/edit_session.h"
#include "edit/physics_death.h"
#include "edit/physics_edits.h"
#include "imgui_palette.h"
#include "imgui_ribbon.h"
#include "ui/workspaces/physics/physics_create_tool.h"
#include "ui/workspaces/physics/physics_list_window.h"
#include "ui/workspaces/physics/physics_overlay.h"
#include "ui/workspaces/physics/physics_panel.h"
#include "ui/workspaces/physics/physics_ribbon.h"
#include "ui/workspaces/physics/physics_widgets.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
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
using physics_ui::TipOrRefusal;
using physics_ui::EnumCombo;
using physics_ui::KeyTip;
using physics_ui::MixedCheckbox;
using physics_ui::ShownAs;
using physics_ui::kRangeKeys;
using physics_ui::JointKey;
using physics_ui::ReframeTip;
using physics_ui::kDegrees;

const char* FrictionKey(wem::JointFriction friction) {
    switch (friction) {
    case wem::JointFriction::Torque:
        return "physics.friction.torque";
    case wem::JointFriction::GravityHold:
        return "physics.friction.gravity_hold";
    default:
        return "physics.friction.none";
    }
}

const char* MotorKey(wem::JointMotorMode mode) {
    switch (mode) {
    case wem::JointMotorMode::Position:
        return "physics.motor.position";
    case wem::JointMotorMode::Velocity:
        return "physics.motor.velocity";
    default:
        return "physics.motor.off";
    }
}

} // namespace

void PhysicsInspector::BuildJointFrame(edit::EditSession& session, bool& editing) {
    wem::Document& document = session.Document();
    const u32 m = session.ModelIndex();
    const wem::Model& model = document.models[m];
    const wem::PhysicsSet& physics = model.physics;
    wem::PhysicsJoint& joint = joint_;
    const auto settled = [&] {
        editing |= ImGui::IsItemActive();
        return ImGui::IsItemDeactivatedAfterEdit();
    };
    // Numbers: the pivot and its axes in the holding bone's frame, the
    // held frame restated to meet it (§11.3).
    if (const wem::PhysicsBody* holder = physics.body(joint.bodyA)) {
        char title[160];
        std::snprintf(title, sizeof title, T("physics.inspector.numbers"), NodeName(model.nodes, holder->node).c_str());
        ImGui::TextDisabled("%s", title);
        const wem::Transform place = wem::FromMatrix(joint.frameA);
        Vector3f at = place.translation;
        if (ImGui::DragFloat3(Id("physics.shape.position").c_str(), &at.x, 0.05f, 0.0f, 0.0f, "%.3f")) {
            joint.frameA.data[3][0] = at.x;
            joint.frameA.data[3][1] = at.y;
            joint.frameA.data[3][2] = at.z;
        }
        if (settled())
            session.Commit(edit::SetJointFrame(document, m, joint.id, joint.frameA));
        if (!draftEditing_)
            jointRotation_ = edit::EulerOf(place.rotation) * kDegrees;
        if (ImGui::DragFloat3(Id("physics.shape.rotation").c_str(), &jointRotation_.x, 0.5f, -360.0f, 360.0f,
                              "%.1f\xC2\xB0")) {
            wem::Transform turned = place;
            turned.rotation = edit::QuatOfEuler(jointRotation_ * (1.0f / kDegrees));
            joint.frameA = wem::ToMatrix(turned);
        }
        if (settled())
            session.Commit(edit::SetJointFrame(document, m, joint.id, joint.frameA));
    }
    // When an imported joint's two frames disagree at rest (§11.3).
    const auto [angle, gap] = edit::FramesDisagree(model, joint);
    if (angle > 0.1f || gap > 1e-3f) {
        char text[160];
        i18n::Format(text, sizeof text, "physics.inspector.frames_disagree",
                     static_cast<double>(angle), static_cast<double>(gap));
        ImGui::PushStyleColor(ImGuiCol_Text, ui::ChromeInk(IM_COL32(235, 90, 80, 255)));
        ui::WrappedText(text);
        ImGui::PopStyleColor();
        for (const bool holder : {true, false}) {
            if (!holder)
                ImGui::SameLine();
            const char* snap = holder ? "physics.inspector.snap_holder" : "physics.inspector.snap_held";
            if (ImGui::SmallButton(Id(snap).c_str())) {
                wem::PhysicsJoint snapped = *physics.joint(joint.id);
                edit::SnapFrames(model, snapped, holder);
                snapped.locked = true;
                session.Commit(edit::SetJoint(document, m, snapped));
            }
        }
    }
}

void PhysicsInspector::BuildJoint(edit::EditSession& session, bool& editing) {
    wem::Document& document = session.Document();
    const u32 m = session.ModelIndex();
    const wem::Model& model = document.models[m];
    const wem::PhysicsSet& physics = model.physics;
    wem::PhysicsJoint& joint = joint_;
    const std::vector<u32> ids = edit::Resolve(model, session.PhysicsPicks(), edit::PhysicsNeed::Joints).ids;
    const auto settled = [&] {
        editing |= ImGui::IsItemActive();
        return ImGui::IsItemDeactivatedAfterEdit();
    };
    // @p change on every picked joint of this one's kind, one entry; a range
    // typed by hand locks each (§8.7, §11.6).
    const auto changeAll = [&](auto change, bool lock) {
        std::vector<wem::PhysicsJoint> changed;
        for (const u32 other : ids)
            if (const wem::PhysicsJoint* found = physics.joint(other); found != nullptr && found->kind == joint.kind) {
                changed.push_back(*found);
                change(changed.back());
                changed.back().locked = changed.back().locked || lock;
            }
        session.Commit(edit::SetRecords(document, m, {}, changed));
    };
    const bool kindsDiffer = std::any_of(ids.begin(), ids.end(), [&](u32 other) {
        const wem::PhysicsJoint* found = physics.joint(other);
        return found != nullptr && found->kind != joint.kind;
    });
    // Whether the picked joints a change reaches disagree on what @p of names:
    // shown as —, but while one of the fields is being edited.
    const auto differ = [&](auto of) {
        return !draftEditing_ && std::any_of(ids.begin(), ids.end(), [&](u32 other) {
            const wem::PhysicsJoint* found = physics.joint(other);
            return found != nullptr && found->kind == joint.kind && of(*found) != of(joint);
        });
    };
    // A number each joint has, @p of its member; @p tip where it is not @p key's.
    const auto number = [&](const char* key, auto of, f32 speed, f32 low, f32 high, const char* format, bool lock,
                            const char* tip = nullptr) {
        ImGui::DragFloat(Id(key).c_str(), &of(joint), speed, low, high, ShownAs(format, differ(of)));
        KeyTip(tip != nullptr ? tip : key);
        if (settled()) {
            const f32 now = of(joint);
            changeAll([&](wem::PhysicsJoint& each) { of(each) = now; }, lock);
        }
    };
    const auto degrees = [&](const char* key, auto of, f32 low, f32 high, const char* tip, auto also) {
        f32 value = of(joint) * kDegrees;
        if (ImGui::DragFloat(Id(key).c_str(), &value, 0.5f, low, high, ShownAs("%.1f\xC2\xB0", differ(of))))
            of(joint) = value / kDegrees;
        KeyTip(tip);
        if (settled()) {
            const f32 now = of(joint);
            changeAll(
                [&](wem::PhysicsJoint& each) {
                    of(each) = now;
                    also(each, now);
                },
                true);
        }
    };
    const auto alone = [](wem::PhysicsJoint&, f32) {};

    // Kind: the four StarCraft II keeps, and More for World of Warcraft's two,
    // of what the profile carries (K7).
    const edit::PhysicsOffers offers = edit::OffersFor(session.Profile());
    const wem::JointKind main[] = {wem::JointKind::ConeTwist, wem::JointKind::Revolute, wem::JointKind::Spherical,
                                   wem::JointKind::Weld};
    static constexpr const char* kKindTips[] = {"physics.create.cone_twist", "physics.create.hinge",
                                                "physics.create.ball", "physics.create.weld"};
    static_assert(std::size(kKindTips) == std::size(main));
    const f32 third = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * 2.0f) / 3.0f;
    u32 drawn = 0;
    for (u32 k = 0; k < std::size(main); ++k) {
        if (!offers.Joint(main[k]))
            continue;
        if (drawn++ % 3 != 0)
            ImGui::SameLine();
        ImGui::PushID(static_cast<i32>(k));
        const bool lit = !kindsDiffer && joint.kind == main[k];
        if (LitButton(Id(JointKey(main[k])).c_str(), lit, ImVec2(third, 0.0f)) && !lit)
            session.Commit(edit::RetypeJoints(document, m, ids, main[k]));
        KeyTip(kKindTips[k]);
        ImGui::PopID();
    }
    const bool more = joint.kind == wem::JointKind::Prismatic || joint.kind == wem::JointKind::Distance;
    if (offers.Joint(wem::JointKind::Prismatic) || offers.Joint(wem::JointKind::Distance)) {
        if (drawn % 3 != 0)
            ImGui::SameLine();
        if (LitButton(Id("physics.inspector.more_kinds").c_str(), more && !kindsDiffer, ImVec2(third, 0.0f)))
            ImGui::OpenPopup("##morekinds");
    }
    if (ImGui::BeginPopup("##morekinds")) {
        for (const wem::JointKind kind : {wem::JointKind::Prismatic, wem::JointKind::Distance})
            if (const bool lit = !kindsDiffer && joint.kind == kind;
                offers.Joint(kind) && ImGui::MenuItem(Id(JointKey(kind)).c_str(), nullptr, lit) && !lit)
                session.Commit(edit::RetypeJoints(document, m, ids, kind));
        ImGui::EndPopup();
    }

    // Range: the presets, then the kind's own fields.
    if (ui::Section("physics.inspector.range", ui::Icon::ConeTwist)) {
        for (u32 r = 0; r < static_cast<u32>(edit::RangePreset::Count); ++r) {
            if (r > 0)
                ImGui::SameLine();
            ImGui::PushID(static_cast<i32>(r));
            if (ImGui::SmallButton(Id(kRangeKeys[r]).c_str()))
                session.Commit(edit::ApplyRangeTo(document, m, ids, static_cast<edit::RangePreset>(r)));
            KeyTip("physics.create.range");
            ImGui::PopID();
        }
        // From animation (§13.10): the clips to sample, and the margin.
        if (ImGui::SmallButton(Id("physics.wheel.from_animation").c_str()))
            ImGui::OpenPopup("##fromanimation");
        if (ImGui::IsItemHovered())
            ui::Tooltip(T("physics.inspector.from_animation.tip"));
        if (ImGui::BeginPopup("##fromanimation")) {
            clipChecks_.resize(document.clips.size(), 1);
            for (u32 c = 0; c < document.clips.size(); ++c) {
                if (document.clips[c].model != m)
                    continue;
                bool on = clipChecks_[c] != 0;
                ImGui::PushID(static_cast<i32>(c));
                if (ImGui::Checkbox(document.clips[c].name.c_str(), &on))
                    clipChecks_[c] = on ? 1 : 0;
                ImGui::PopID();
            }
            ImGui::DragFloat(Id("physics.inspector.margin").c_str(), &marginDegrees_, 0.5f, 0.0f, 45.0f,
                             "%.1f\xC2\xB0");
            if (ImGui::Button(Id("physics.ragdoll.apply").c_str())) {
                std::vector<u32> clips;
                for (u32 c = 0; c < clipChecks_.size(); ++c)
                    if (clipChecks_[c] != 0 && document.clips[c].model == m)
                        clips.push_back(c);
                // None checked samples the rest pose alone, not every clip.
                if (!clips.empty())
                    ribbon_.LimitsFromAnimation(clips, marginDegrees_ / kDegrees);
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
        const auto lower = [](auto& j) -> auto& { return j.lower; };
        const auto upper = [](auto& j) -> auto& { return j.upper; };
        const auto limits = [&] {
            bool on = joint.limitEnabled;
            if (MixedCheckbox(Id("physics.joint.limits").c_str(), on, differ([](auto& j) { return j.limitEnabled; })))
                changeAll([on](wem::PhysicsJoint& each) { each.limitEnabled = on; }, true);
            KeyTip("physics.joint.limits");
        };
        switch (joint.kind) {
        case wem::JointKind::ConeTwist:
            degrees(
                "physics.joint.cone", [](auto& j) -> auto& { return j.cone; }, edit::kMinCone * kDegrees,
                edit::kMaxCone * kDegrees, "physics.joint.cone", alone);
            limits();
            if (joint.limitEnabled) {
                ImGui::Checkbox(Id("physics.inspector.symmetric").c_str(), &symmetric_);
                KeyTip("physics.inspector.symmetric");
                degrees("physics.joint.twist_lower", lower, -180.0f, 0.0f, "physics.joint.twist",
                        [this](wem::PhysicsJoint& j, f32 v) {
                            if (symmetric_)
                                j.upper = -v;
                        });
                degrees("physics.joint.twist_upper", upper, 0.0f, 180.0f, "physics.joint.twist",
                        [this](wem::PhysicsJoint& j, f32 v) {
                            if (symmetric_)
                                j.lower = -v;
                        });
            }
            break;
        case wem::JointKind::Revolute: {
            limits();
            if (joint.limitEnabled) {
                degrees("physics.inspector.opens_to", lower, -180.0f, joint.upper * kDegrees,
                        "physics.inspector.opens_to", alone);
                degrees("physics.inspector.closes_to", upper, joint.lower * kDegrees, 180.0f,
                        "physics.inspector.closes_to", alone);
            }
            // The presets count from straight; the stored range from rest.
            const wem::PhysicsBody* a = physics.body(joint.bodyA);
            const wem::PhysicsBody* b = physics.body(joint.bodyB);
            if (a != nullptr && b != nullptr) {
                const edit::fit::Figure figure(model);
                const f32 bend = edit::fit::RestBend(figure, a->node, b->node, edit::fit::BoneOut(figure, *a, *b));
                if (std::abs(bend) * kDegrees > 1.0f) {
                    char text[128];
                    std::snprintf(text, sizeof text, T("physics.inspector.rest_bent"),
                                  static_cast<double>(std::abs(bend) * kDegrees));
                    ImGui::TextDisabled("%s", text);
                }
            }
            break;
        }
        case wem::JointKind::Spherical:
            Note("physics.inspector.ball_note");
            break;
        case wem::JointKind::Weld:
        case wem::JointKind::Distance: {
            const bool weld = joint.kind == wem::JointKind::Weld;
            if (!weld)
                number(
                    "physics.inspector.rest_length", [](auto& j) -> auto& { return j.restLength; }, 0.1f, 0.0f, 1.0e6f,
                    "%.2f", true);
            const auto spring = [weld](auto& j) -> auto& { return weld ? j.angularSpring : j.linearSpring; };
            number(
                "physics.inspector.frequency", [spring](auto& j) -> auto& { return spring(j).hz; }, 0.05f, 0.0f,
                1000.0f, "%.2f", true);
            number(
                "physics.inspector.damping_ratio", [spring](auto& j) -> auto& { return spring(j).damping; }, 0.01f,
                0.0f, 10.0f, "%.2f", true);
            break;
        }
        case wem::JointKind::Prismatic:
            limits();
            if (joint.limitEnabled) {
                number("physics.joint.lower_distance", lower, 0.1f, 0.0f, 0.0f, "%.3f", true, "physics.joint.slide");
                number("physics.joint.upper_distance", upper, 0.1f, 0.0f, 0.0f, "%.3f", true, "physics.joint.slide");
            }
            break;
        default:
            break;
        }
    }

    // Pivot & axes (§13.6): each writes both frames from one.
    if (ui::Section("physics.inspector.pivot_axes", ui::Icon::Transform)) {
        const auto row = [&](const char* key, std::initializer_list<std::pair<edit::JointFrameOp, const char*>> ops) {
            ImGui::TextUnformatted(T(key));
            const ImGuiStyle& style = ImGui::GetStyle();
            const f32 right = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
            for (const auto& [op, label] : ops) {
                const f32 wide = ImGui::CalcTextSize(T(label)).x + style.FramePadding.x * 2.0f;
                if (ImGui::GetItemRectMax().x + style.ItemSpacing.x + wide <= right)
                    ImGui::SameLine();
                const char* refusal = edit::CanReframe(model, joint, op);
                ImGui::BeginDisabled(refusal != nullptr);
                if (ImGui::SmallButton(Id(label).c_str()))
                    session.Commit(edit::ReframeJoints(document, m, ids, op));
                ImGui::EndDisabled();
                TipOrRefusal(ReframeTip(op), refusal);
            }
        };
        using Op = edit::JointFrameOp;
        row("physics.inspector.pivot", {{Op::PivotOnChild, "physics.pivot.child"},
                                        {Op::PivotOnParent, "physics.pivot.parent"},
                                        {Op::PivotAtContact, "physics.pivot.contact"}});
        row("physics.inspector.axis", {{Op::AxisAlongBone, "physics.axis.along"},
                                       {Op::AxisAcrossBend, "physics.axis.across"},
                                       {Op::AxisOfHolder, "physics.axis.holder"},
                                       {Op::AxisOfHeld, "physics.axis.held"}});
        row("physics.inspector.turn", {{Op::TurnAboutBone, "physics.axis.turn_bone"},
                                       {Op::TurnAboutUp, "physics.axis.turn_up"},
                                       {Op::Flip, "physics.axis.flip"}});
        if (ImGui::Button(Id("physics.axis.reset").c_str()))
            session.Commit(edit::ReframeJoints(document, m, ids, Op::ResetToRig));
        if (ImGui::IsItemHovered())
            ui::Tooltip(T(ReframeTip(Op::ResetToRig)));
        BuildJointFrame(session, editing);
    }

    // How it holds: collision, friction, and for a joint that moves one way,
    // a motor.
    if (ui::Section("physics.inspector.behaviour", ui::Icon::JointBall)) {
        bool collide = joint.collideConnected;
        if (MixedCheckbox(Id("physics.joint.collide").c_str(), collide,
                          differ([](auto& j) { return j.collideConnected; })))
            session.Commit(edit::SetCollide(document, m, ids, collide));
        KeyTip("physics.create.collide");
        if (EnumCombo(Id("physics.joint.friction").c_str(), joint.friction, static_cast<u32>(wem::JointFriction::Count),
                      &FrictionKey, differ([](auto& j) { return j.friction; }))) {
            const wem::JointFriction now = joint.friction;
            changeAll([now](wem::PhysicsJoint& j) { j.friction = now; }, false);
        }
        KeyTip("physics.joint.friction");
        if (joint.friction != wem::JointFriction::None)
            number(
                "physics.joint.friction_amount", [](auto& j) -> auto& { return j.frictionAmount; },
                std::max(joint.frictionAmount * 0.01f, 0.01f), 0.0f, 1.0e12f, "%.3g", false);
        const bool turns = joint.kind == wem::JointKind::ConeTwist || joint.kind == wem::JointKind::Revolute;
        if (offers.motors && (turns || joint.kind == wem::JointKind::Prismatic)) {
            if (EnumCombo(Id("physics.joint.motor").c_str(), joint.motor, static_cast<u32>(wem::JointMotorMode::Count),
                          &MotorKey, differ([](auto& j) { return j.motor; }))) {
                const wem::JointMotorMode now = joint.motor;
                changeAll([now](wem::PhysicsJoint& j) { j.motor = now; }, false);
            }
            if (ImGui::IsItemHovered())
                ui::Tooltip(T("physics.joint.motor.tip"));
            if (joint.motor != wem::JointMotorMode::Off)
                number(
                    "physics.joint.strength", [](auto& j) -> auto& { return j.maxMotorForce; },
                    std::max(joint.maxMotorForce * 0.01f, 0.01f), 0.0f, 1.0e12f, "%.3g", false);
            if (joint.motor == wem::JointMotorMode::Velocity) {
                f32 speed = joint.kind == wem::JointKind::Prismatic ? joint.motorSpeed : joint.motorSpeed * kDegrees;
                if (ImGui::DragFloat(Id("physics.joint.speed").c_str(), &speed, 1.0f, 0.0f, 0.0f,
                                     ShownAs("%.3f", differ([](auto& j) { return j.motorSpeed; }))))
                    joint.motorSpeed = joint.kind == wem::JointKind::Prismatic ? speed : speed / kDegrees;
                KeyTip("physics.joint.speed");
                if (settled()) {
                    const f32 now = joint.motorSpeed;
                    changeAll([now](wem::PhysicsJoint& j) { j.motorSpeed = now; }, false);
                }
            }
        }
    }
    if (offers.jointBreaking && ui::Section("physics.inspector.more", ui::Icon::More, false)) {
        number(
            "physics.joint.break_force", [](auto& j) -> auto& { return j.breakForce; }, 1.0f, 0.0f, 1.0e12f, "%.1f",
            false);
        number(
            "physics.inspector.break_torque", [](auto& j) -> auto& { return j.breakTorque; }, 1.0f, 0.0f, 1.0e12f,
            "%.1f", false);
        Note("physics.joint.break_note");
    }
}

} // namespace whiteout::flakes

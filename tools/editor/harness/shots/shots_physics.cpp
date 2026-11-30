// The Physics workspace's shot scenarios, a friend of its module, and the
// answers its walked shots read back.

#include "harness/shots/shots_physics.h"
#include "edit/anim_clip_read.h"
#include "harness/shots/shot_host.h"
#include "harness/shots/shot_table.h"
#include "harness/shots/shots_common.h"

#include "app/viewer_app.h"
#include "camera_project.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/edit_units.h"
#include "edit/node_edits.h"
#include "edit/physics_fit.h"
#include "edit/physics_tune.h"
#include "edit/timeline_state.h"
#include "edit/transform_options.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "settings_ini.h"
#include "ui/workspaces/physics/physics_list_window.h"
#include "ui/workspaces/physics/physics_overlay.h"
#include "ui/workspaces/physics/physics_panel.h"
#include "ui/workspaces/physics/physics_ribbon.h"
#include "ui/workspaces/physics/physics_timeline.h"
#include "ui/workspaces/physics/physics_wheel.h"
#include "ui/workspaces/physics/physics_workspace.h"

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <optional>
#include <thread>
#include <utility>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

namespace {

PhysicsWorkspace& PhysicsOf(const shots::ShotHost& host) {
    return static_cast<PhysicsWorkspace&>(host.Module(Workspace::Physics));
}

} // namespace

// *In the game* comes from a worker: a shot waits for it, so its panel never
// depends on timing.
bool shots::PhysicsShots::Open(const ShotHost& host, std::string_view panel) {
    const bool opened = Prepare(host, panel);
    while (opened && host.app.Edit().Session() != nullptr && !host.app.Edit().PhysicsGameLine().current)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    return opened;
}

void shots::PhysicsShots::HoldWheel(PhysicsWheel& wheel) {
    wheel.shotHold_ = true;
    wheel.shotSubmenu_ = edit::PhysicsSubmenu::None;
}

bool shots::PhysicsShots::Prepare(const ShotHost& host, std::string_view panel) {
    ViewerApp& app = host.app;
    PhysicsWorkspace& workspace = PhysicsOf(host);
    if (!app.Edit().Enter())
        return false;
    app.Edit().SetWorkspace(Workspace::Physics);
    edit::EditSession* session = app.Edit().Session();
    if (!session)
        return false;
    const wem::PhysicsSet& physics = session->Document().models[session->ModelIndex()].physics;
    // Each shot in the mode its controls are in (EDIT_MODE_PHYSICS_MODES_PLAN.md
    // M0); a Simulate shot enters Simulate where it is set up, below.
    const auto starts = [&](std::string_view prefix) { return panel.rfind(prefix, 0) == 0; };
    if (starts("edit-physics-cloth") || panel == "edit-physics-mode-cloth")
        app.Edit().SetPhysicsMode(edit::PhysicsMode::Cloth);
    else if ((starts("edit-physics-test-") && panel != "edit-physics-test-row") || panel == "edit-physics-preview" ||
             panel == "edit-physics-rest" || panel == "edit-physics-constraint-test" ||
             panel == "edit-physics-wheel-test" || panel == "edit-physics-mode-test")
        app.Edit().SetPhysicsMode(edit::PhysicsMode::Test);
    if (panel == "edit-physics")
        return true;
    if (panel == "edit-physics-rig-tool" || panel == "edit-physics-rig-anchor") {
        // Rig (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §5): -tool, the ragdoll from
        // the rig, Body lit and a shin picked, its handles and its holder's;
        // -anchor, a thigh made alone in a new ragdoll that starts always,
        // offering its anchor.
        const wem::Model& model = session->Document().models[session->ModelIndex()];
        const auto leg = [&](wem::RigRole role) {
            for (u32 n = 0; n < model.nodes.size(); ++n)
                if (model.nodes.nodes[n].rig.role == role && model.nodes.nodes[n].rig.limb == wem::RigLimb::Leg)
                    return n;
            return wem::kInvalidNode;
        };
        if (panel == "edit-physics-rig-tool") {
            workspace.ribbon_.Ragdoll();
            const u32 shin = leg(wem::RigRole::Lower);
            const wem::PhysicsBody* body = shin < model.nodes.size() ? physics.firstBodyOn(shin) : nullptr;
            if (body == nullptr)
                return false;
            session->PhysicsPicks().Set({edit::PhysicsPick::Kind::Body, body->id});
            workspace.overlay_.Create().ArmBody(wem::PhysicsShapeKind::Capsule, session->PhysicsView());
            return true;
        }
        const u32 thigh = leg(wem::RigRole::Upper);
        if (thigh == wem::kInvalidNode)
            return false;
        session->PhysicsView().join =
            edit::PhysicsJoinTarget{edit::PhysicsJoinTarget::Kind::NewRagdoll, 0, wem::RigStart::Always};
        session->PhysicsPicks().Set({edit::PhysicsPick::Kind::Bone, thigh});
        workspace.ribbon_.AddBodies();
        return physics.firstBodyOn(thigh) != nullptr;
    }
    if (starts("edit-physics-mode-") || panel == "edit-physics-test-row") {
        // Each mode on the ragdoll made from the rig, nothing picked: its ribbon
        // groups and its panel; Test's with a Report of two seconds, waited for.
        // -test-row: Rig, the row playing the first animation as it has them.
        workspace.ribbon_.Ragdoll();
        session->PhysicsPicks().Clear();
        if (panel == "edit-physics-mode-test") {
            app.Edit().MeasurePhysicsTest(2.0f);
            while (app.Edit().PhysicsTestReport().running)
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        if (panel == "edit-physics-test-row") {
            edit::PhysicsTestOptions& test = session->PhysicsView().test;
            for (u32 c = 0; c < session->Document().clips.size() && test.start != edit::PhysicsTestOptions::Start::Clip; ++c)
                if (session->Document().clips[c].model == session->ModelIndex()) {
                    test.start = edit::PhysicsTestOptions::Start::Clip;
                    test.clip = c;
                }
            test.ragdolls = edit::PhysicsTestOptions::Ragdolls::AsAnimated;
            app.Edit().SetPhysicsPreview(true);
        }
        return !physics.rigs.empty();
    }
    // Simulate (EDIT_MODE_PHYSICS_BAKE_DESIGN.md §3): the ragdoll, its first
    // body picked, over the first Death clip, which drops it On death; with
    // none (Kael'thas has none), over the first clip played once, the ragdoll
    // made Always so it runs there.
    if (panel.rfind("edit-physics-simulate", 0) == 0) {
        const wem::Document& document = session->Document();
        // WDX_SIM_CLIP names the animation instead, by how its name starts, on
        // the model as its file holds it: no ragdoll made, nothing picked.
        if (const char* named = std::getenv("WDX_SIM_CLIP"); named && *named) {
            for (const u32 c : edit::ListTimelineClips(document, session->ModelIndex()).animations) {
                if (document.clips[c].name.rfind(named, 0) != 0)
                    continue;
                app.Edit().SetPhysicsMode(edit::PhysicsMode::Simulate);
                app.Edit().SetSimulateClip(c);
                workspace.panel_.ShowTab(PhysicsPanel::Tab::Clip);
                return true;
            }
            return false;
        }
        workspace.ribbon_.Ragdoll();
        u32 death = wem::kInvalidIndex, once = wem::kInvalidIndex;
        for (u32 c = 0; c < document.clips.size(); ++c) {
            if (document.clips[c].model != session->ModelIndex())
                continue;
            if (death == wem::kInvalidIndex && wem::BaseSequenceName(document.clips[c].name).rfind("Death", 0) == 0)
                death = c;
            if (once == wem::kInvalidIndex && !wem::BakeLoops(document.clips[c]))
                once = c;
        }
        if (physics.rigs.empty() || physics.bodies.empty() || (death == wem::kInvalidIndex && once == wem::kInvalidIndex))
            return false;
        if (death == wem::kInvalidIndex) {
            wem::PhysicsRig rig = physics.rigs.front();
            rig.start = wem::RigStart::Always;
            session->Commit(edit::SetRig(session->Document(), session->ModelIndex(), rig));
        }
        app.Edit().SetPhysicsMode(edit::PhysicsMode::Simulate);
        app.Edit().SetSimulateClip(death != wem::kInvalidIndex ? death : once);
        session->PhysicsPicks().Set({edit::PhysicsPick::Kind::Body, physics.bodies.front().id});
        workspace.panel_.ShowTab(panel == "edit-physics-simulate" || panel == "edit-physics-simulate-keyed"
                                     ? PhysicsPanel::Tab::Edit
                                     : PhysicsPanel::Tab::Clip);
        return true;
    }
    // The inspector is the Edit tab's.
    if (panel != "edit-physics-list" && panel != "edit-physics-create-armed" && panel != "edit-physics-create-drawing" &&
        panel != "edit-physics-ragdoll-planned" && panel != "edit-physics-test-drop" &&
        panel != "edit-physics-create-force" && panel != "edit-physics-test-wind" &&
        panel != "edit-physics-cloth-choose" && panel.rfind("edit-physics-wheel", 0) != 0)
        workspace.panel_.ShowTab(PhysicsPanel::Tab::Edit);
    if (panel.rfind("edit-physics-wheel", 0) == 0 && panel != "edit-physics-wheel-test" &&
        panel != "edit-physics-wheel-cloth" && panel != "edit-physics-wheel-collider") {
        // A ragdoll, and the pick each ring opens on (R§9.3).
        workspace.ribbon_.Ragdoll();
        const wem::Model& model = session->Document().models[session->ModelIndex()];
        edit::PhysicsSelection& picks = session->PhysicsPicks();
        picks.Clear();
        if (panel == "edit-physics-wheel-bone" || panel == "edit-physics-wheel-body") {
            const wem::PhysicsBody* body = model.physics.bodies.empty() ? nullptr : &model.physics.bodies.back();
            if (body == nullptr)
                return false;
            picks.Set(panel == "edit-physics-wheel-bone" ? edit::PhysicsPick{edit::PhysicsPick::Kind::Bone, body->node}
                                                         : edit::PhysicsPick{edit::PhysicsPick::Kind::Body, body->id});
        } else if (panel == "edit-physics-wheel-joint") {
            if (model.physics.joints.empty())
                return false;
            picks.Set({edit::PhysicsPick::Kind::Joint, model.physics.joints.back().id});
        } else if (panel != "edit-physics-wheel-empty") {
            return false;
        }
        HoldWheel(workspace.wheel_);
        return true;
    }
    if (panel == "edit-physics-test-drop" || panel == "edit-physics-wheel-test") {
        // The ragdoll dropped from 50 and tilted, playing (R§14); the wheel's
        // Test ring over it.
        workspace.ribbon_.Ragdoll();
        edit::PhysicsTestOptions& test = session->PhysicsView().test;
        test.drop = 50.0f;
        test.tiltX = 30.0f;
        session->PhysicsPicks().Clear();
        app.Edit().ResetPhysicsPreview();
        app.Edit().SetPhysicsPreview(true);
        if (panel == "edit-physics-wheel-test")
            HoldWheel(workspace.wheel_);
        return true;
    }
    if (panel == "edit-physics-limit-readout") {
        // The ragdoll and a hinge picked: the script drags its Closes handle,
        // measured on the still, for the readout beside it (R§12.3).
        workspace.ribbon_.Ragdoll();
        const wem::PhysicsSet& made = session->Document().models[session->ModelIndex()].physics;
        const auto hinge = std::find_if(made.joints.begin(), made.joints.end(), [](const wem::PhysicsJoint& j) {
            return j.kind == wem::JointKind::Revolute && j.limitEnabled;
        });
        if (hinge == made.joints.end())
            return false;
        session->PhysicsPicks().Set({edit::PhysicsPick::Kind::Joint, hinge->id});
        return true;
    }
    if (panel == "edit-physics-cloth-choose" || panel == "edit-physics-cloth-made" ||
        panel == "edit-physics-cloth-test" || panel.rfind("edit-physics-cloth-sim", 0) == 0 ||
        panel == "edit-physics-cloth-baked") {
        // The faces of the bones whose name holds WDX_CLOTH_BONE ("loin": the
        // Footman's loincloth), chosen by bone; made a cloth and picked for
        // -made (EDIT_MODE_PHYSICS_CLOTH_DESIGN.md §4.2, §6.1).
        const char* named = std::getenv("WDX_CLOTH_BONE");
        std::string part = named && *named ? named : "loin";
        for (char& c : part)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        const wem::Model& model = session->Document().models[session->ModelIndex()];
        std::vector<u32> bones;
        for (u32 n = 0; n < model.nodes.size(); ++n) {
            std::string name = model.nodes.nodes[n].name;
            for (char& c : name)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (model.nodes.nodes[n].kind == wem::NodeKind::Bone && name.find(part) != std::string::npos)
                bones.push_back(n);
        }
        if (bones.empty())
            return false;
        workspace.ribbon_.ChooseFaces();
        workspace.overlay_.Faces().ByBone(*session, bones, false);
        if (panel != "edit-physics-cloth-choose") {
            workspace.ribbon_.MakeCloth();
            if (physics.cloths.empty())
                return false;
        }
        // Simulate over a walk, so the cloth swings; its *Active* row picked,
        // or with -clip the Clip tab's prediction of its bake; -baked bakes it
        // in full detail.
        if (panel.rfind("edit-physics-cloth-sim", 0) == 0 || panel == "edit-physics-cloth-baked") {
            const wem::Document& document = session->Document();
            u32 walk = wem::kInvalidIndex, first = wem::kInvalidIndex;
            for (u32 c = 0; c < document.clips.size(); ++c) {
                if (document.clips[c].model != session->ModelIndex())
                    continue;
                std::string name = document.clips[c].name;
                for (char& ch : name)
                    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                if (first == wem::kInvalidIndex)
                    first = c;
                if (walk == wem::kInvalidIndex && name.find("walk") != std::string::npos)
                    walk = c;
            }
            if (walk == wem::kInvalidIndex)
                walk = first;
            if (walk == wem::kInvalidIndex)
                return false;
            app.Edit().SetPhysicsMode(edit::PhysicsMode::Simulate);
            app.Edit().SetSimulateClip(walk);
            session->PhysicsPicks().Set({edit::PhysicsPick::Kind::Cloth, physics.cloths.front().id});
            workspace.panel_.ShowTab(panel == "edit-physics-cloth-sim-clip" || panel == "edit-physics-cloth-baked"
                                         ? PhysicsPanel::Tab::Clip
                                         : PhysicsPanel::Tab::Edit);
            if (panel == "edit-physics-cloth-baked") {
                wem::Cloth full = physics.cloths.front();
                if (full.recipe)
                    full.recipe->bakeInto = wem::ClothBakeInto::FullDetail;
                session->Commit(edit::SetCloth(session->Document(), session->ModelIndex(), full));
            }
        }
        // In a steady wind, so the drape shows it moves.
        if (panel == "edit-physics-cloth-test") {
            session->PhysicsView().test.wind = true;
            session->PhysicsView().test.windStrength = 0.3f;
            app.Edit().ResetPhysicsPreview();
            app.Edit().SetPhysicsPreview(true);
        }
        return true;
    }
    if (panel == "edit-physics-cloth-menu") {
        // Cloth ▾, held open: its commands and the Targets moved into it (R§10).
        ui::HoldGroupOpen(i18n::tr("ribbon.group.physics_cloth"));
        return true;
    }
    if (panel == "edit-physics-problems") {
        // The ragdoll, a hinge of it let turn freely, nothing picked: the Edit
        // tab's Problems, and the count on the list button (R§15).
        workspace.ribbon_.Ragdoll();
        const wem::PhysicsSet& made = session->Document().models[session->ModelIndex()].physics;
        const auto hinge = std::find_if(made.joints.begin(), made.joints.end(), [](const wem::PhysicsJoint& j) {
            return j.kind == wem::JointKind::Revolute;
        });
        if (hinge == made.joints.end())
            return false;
        const u32 id = hinge->id;
        session->Commit(edit::ApplyRangeTo(session->Document(), session->ModelIndex(), {&id, 1}, edit::RangePreset::Free));
        session->PhysicsPicks().Clear();
        return true;
    }
    if (panel == "edit-physics-body" || panel == "edit-physics-joint-arrows") {
        // The ragdoll, and in the Edit tab a torso body, or a cone-twist with
        // its three arrows (R§11.2, §12.2).
        workspace.ribbon_.Ragdoll();
        const wem::PhysicsSet& made = session->Document().models[session->ModelIndex()].physics;
        if (panel == "edit-physics-body") {
            if (made.bodies.size() < 2)
                return false;
            session->PhysicsPicks().Set({edit::PhysicsPick::Kind::Body, made.bodies[1].id});
            return true;
        }
        const auto cone = std::find_if(made.joints.begin(), made.joints.end(), [](const wem::PhysicsJoint& j) {
            return j.kind == wem::JointKind::ConeTwist;
        });
        if (cone == made.joints.end())
            return false;
        session->PhysicsPicks().Set({edit::PhysicsPick::Kind::Joint, cone->id});
        return true;
    }
    if (panel == "edit-physics-ragdoll-planned") {
        // A new ragdoll planned over the figure: its ghosts and its line.
        session->PhysicsView().ragdoll = 0;
        session->PhysicsPicks().SetAll(edit::PointPicks(
            edit::SelectFigure(session->Document().models[session->ModelIndex()], wem::RagdollRecipe{})));
        workspace.panel_.ShowTab(PhysicsPanel::Tab::Ragdoll);
        return true;
    }
    if (panel == "edit-physics-force-field") {
        // The ragdoll, and a radial field drawn at the first spine bone,
        // picked: its sphere and arrows, and its inspector (R§25.3).
        workspace.ribbon_.Ragdoll();
        const wem::Model& model = session->Document().models[session->ModelIndex()];
        u32 bone = wem::kInvalidNode;
        for (u32 n = 0; n < model.nodes.size() && bone == wem::kInvalidNode; ++n)
            if (model.nodes.nodes[n].rig.role == wem::RigRole::Spine)
                bone = n;
        if (bone == wem::kInvalidNode)
            return false;
        const Vector3f at = edit::fit::PivotOf(model.nodes, bone);
        edit::PhysicsSteps steps;
        steps.normal = Vector3f{1, 0, 0};
        steps.points = {at + Vector3f{30, 0, 0}, at + Vector3f{30, 0, 40}};
        const std::optional<wem::ForceFieldPayload> field = edit::ForceFromSteps(
            model.nodes, bone,
            edit::NewForceField(wem::ForceKind::Radial, wem::ForceVolume::Sphere, edit::OneG(session->Document()),
                                edit::EditSize(session->Document(), 1.0f)),
            steps);
        u32 node = wem::kInvalidNode;
        if (!field || !session->Commit(edit::AddForceField(session->Document(), session->ModelIndex(), bone, *field,
                                                           &node)))
            return false;
        session->PhysicsPicks().Set({edit::PhysicsPick::Kind::Force, node});
        return true;
    }
    if (panel == "edit-physics-create-force") {
        // A directional field armed, the Create tab at Forces: the hint
        // under the pointer (R§25.3).
        workspace.overlay_.Create().ArmForce(wem::ForceKind::Directional, wem::ForceVolume::Sphere,
                                             session->PhysicsView());
        return true;
    }
    if (panel == "edit-physics-world-menu") {
        // Test's World ▾, held open: the wind's and the blast's settings
        // (R§25.4), out of its group should that fold.
        app.Edit().SetPhysicsMode(edit::PhysicsMode::Test);
        session->PhysicsView().test.wind = true;
        ui::HoldGroupOpen(i18n::tr("physics.test.world"));
        workspace.ribbon_.holdWorld_ = true;
        return true;
    }
    if (panel == "edit-physics-test-wind") {
        // The ragdoll falling in a steady wind along +X, a second and a half
        // in: the wind's arrows over it, and the fall pushed along (R§25.4).
        workspace.ribbon_.Ragdoll();
        edit::PhysicsTestOptions& test = session->PhysicsView().test;
        test.wind = true;
        test.windHeading = 0.0f;
        test.gusts = 0.0f;
        session->PhysicsPicks().Clear();
        app.Edit().ResetPhysicsPreview();
        app.Edit().SetPhysicsPreview(true);
        return true;
    }
    if (panel == "edit-physics-hull-handles") {
        // A hull drawn by hand on the first spine bone, picked:
        // its eight points, each a handle (R§24.2).
        const wem::Model& model = session->Document().models[session->ModelIndex()];
        u32 bone = wem::kInvalidNode;
        for (u32 n = 0; n < model.nodes.size() && bone == wem::kInvalidNode; ++n)
            if (model.nodes.nodes[n].rig.role == wem::RigRole::Spine)
                bone = n;
        if (bone == wem::kInvalidNode)
            return false;
        const Vector3f at = edit::fit::PivotOf(model.nodes, bone);
        edit::PhysicsSteps steps;
        steps.normal = Vector3f{1, 0, 0};
        steps.points = {at + Vector3f{0, -12, -10}, at + Vector3f{0, 12, 10}, at + Vector3f{16, 12, 10}};
        std::vector<u32> made;
        if (!session->Commit(edit::BodyFromSteps(session->Document(), session->ModelIndex(), bone,
                                                 wem::PhysicsShapeKind::ConvexHull, steps, {}, true, &made)) ||
            made.empty())
            return false;
        session->PhysicsPicks().Set({edit::PhysicsPick::Kind::Body, made.front()});
        return true;
    }
    if (panel == "edit-physics-create-armed" || panel == "edit-physics-create-drawing") {
        // A capsule armed, drawn by hand: the hint under the pointer, or
        // with a drag held, its ghost from the press (R§7.3, §24.1).
        workspace.overlay_.Create().ArmBody(wem::PhysicsShapeKind::Capsule, session->PhysicsView());
        return true;
    }
    if (panel == "edit-physics-constraint" || panel == "edit-physics-constraint-test") {
        // The constraint the Animations shot plays, at rest and in the Test.
        if (!ConstrainForShot(*session))
            return false;
        if (panel == "edit-physics-constraint-test") {
            workspace.ribbon_.Ragdoll();
            app.Edit().SetPhysicsPreview(true);
        }
        return true;
    }
    if (panel == "edit-physics-ragdoll" || panel == "edit-physics-preview" || panel == "edit-physics-rest") {
        workspace.ribbon_.Ragdoll();
        if (panel != "edit-physics-ragdoll")
            app.Edit().SetPhysicsPreview(true);
        return !physics.rigs.empty();
    }
    if (panel == "edit-physics-list") {
        // The ragdoll in the list, nothing picked in the view, a forearm staged.
        workspace.ribbon_.Ragdoll();
        session->PhysicsPicks().Clear();
        workspace.list_.Open();
        return !physics.rigs.empty();
    }
    if (panel == "edit-physics-joint") {
        // A body on an arm's upper and lower bones, which Add Body joins by a
        // hinge, picked with its handles and its inspector.
        const wem::NodeTree& tree = session->Document().models[session->ModelIndex()].nodes;
        edit::PhysicsSelection& picks = session->PhysicsPicks();
        for (u32 n = 0; n < tree.size() && picks.Empty(); ++n) {
            if (tree.nodes[n].rig.role != wem::RigRole::Lower || tree.nodes[n].rig.limb != wem::RigLimb::Arm)
                continue;
            for (u32 up = tree.nodes[n].parent; up < tree.size(); up = tree.nodes[up].parent)
                if (tree.nodes[up].rig.role == wem::RigRole::Upper) {
                    picks.Set({edit::PhysicsPick::Kind::Bone, up});
                    picks.Add({edit::PhysicsPick::Kind::Bone, n});
                    break;
                }
        }
        workspace.ribbon_.AddBodies();
        const auto hinge = std::find_if(physics.joints.begin(), physics.joints.end(), [](const wem::PhysicsJoint& j) {
            return j.kind == wem::JointKind::Revolute;
        });
        if (hinge == physics.joints.end())
            return false;
        session->PhysicsPicks().Set({edit::PhysicsPick::Kind::Joint, hinge->id});
        session->Gizmo().tool = edit::TransformTool::Rotate;
        return true;
    }
    if (panel == "edit-physics-cloth" || starts("edit-physics-cloth-step-") || panel == "edit-physics-cloth-file" ||
        panel == "edit-physics-wheel-cloth" || panel == "edit-physics-wheel-collider") {
        // The first section that can be cloth, made cloth and left picked; a
        // step shot opens its step (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §6.3),
        // -file takes its recipe away as a shipped cape has none, and the
        // wheel's two hold the cloth's ring, or a collider's, open.
        wem::Document& document = session->Document();
        const u32 index = session->ModelIndex();
        const wem::Model& model = document.models[index];
        for (u32 m = 0; m < model.meshes.size() && physics.cloths.empty(); ++m)
            for (u32 s = 0; s < model.meshes[m].sections.size(); ++s)
                if (edit::CanMakeCloth(document, index, m, s) == nullptr) {
                    std::vector<u32> made;
                    if (session->Commit(edit::MakeCloth(document, index, m, s, &made)) && !made.empty())
                        session->PhysicsPicks().Set({edit::PhysicsPick::Kind::Cloth, made.front()});
                    break;
                }
        if (physics.cloths.empty())
            return false;
        if (panel == "edit-physics-cloth")
            return true;
        app.Edit().SetPhysicsMode(edit::PhysicsMode::Cloth);
        // A capsule on the bone the cloth hangs from, else the first bone below
        // the root, for Collide's checklist and the collider's ring.
        if (panel == "edit-physics-cloth-step-collide" || panel == "edit-physics-wheel-collider") {
            u32 bone = edit::ClothCountsOf(model, physics.cloths.front()).hangsFrom;
            for (u32 n = 0; bone >= model.nodes.size() && n < model.nodes.size(); ++n)
                if (model.nodes.nodes[n].kind == wem::NodeKind::Bone && model.nodes.nodes[n].parent < model.nodes.size())
                    bone = n;
            std::vector<u32> made;
            const u32 nodes[1] = {bone};
            if (!session->Commit(edit::AddColliders(document, index, nodes, &made)) || made.empty())
                return false;
            if (panel == "edit-physics-wheel-collider")
                session->PhysicsPicks().Set({edit::PhysicsPick::Kind::Collider, made.front()});
        }
        if (panel == "edit-physics-cloth-file") {
            wem::Cloth shipped = physics.cloths.front();
            shipped.recipe.reset();
            session->Commit(edit::SetCloth(document, index, shipped));
        }
        constexpr std::pair<std::string_view, edit::ClothStep> kSteps[] = {
            {"edit-physics-cloth-step-faces", edit::ClothStep::Faces},
            {"edit-physics-cloth-step-hang", edit::ClothStep::Hang},
            {"edit-physics-cloth-step-collide", edit::ClothStep::Collide},
            {"edit-physics-cloth-step-feel", edit::ClothStep::Feel},
        };
        for (const auto& [name, step] : kSteps)
            if (panel == name)
                workspace.panel_.Cloth().OpenStep(*session, step);
        if (starts("edit-physics-wheel-"))
            HoldWheel(workspace.wheel_);
        return true;
    }
    return false;
}

std::optional<ImVec2> shots::PhysicsShots::BoneScreen(const ShotHost& host, std::string_view name, bool dot) {
    // Where a model-space point, or a node's pivot, stood as the overlay last drew it.
    const PhysicsOverlay& overlay = PhysicsOf(host).overlay_;
    const auto pointScreen = [&](const Vector3f& point) -> std::optional<ImVec2> {
        ImVec2 at;
        if (!tools::WorldToScreen(overlay.camera_, transform_point(point, overlay.toRender_), &at))
            return std::nullopt;
        return at;
    };
    const auto nodeScreen = [&](u32 node) -> std::optional<ImVec2> {
        if (node >= overlay.frames_.size())
            return std::nullopt;
        return pointScreen(edit::fit::Origin(overlay.frames_[node]));
    };
    const edit::EditSession* session = host.app.Edit().Session();
    const wem::NodeTree* tree = session ? session->Nodes() : nullptr;
    for (u32 n = 0; tree && n < tree->size(); ++n) {
        if (tree->nodes[n].name != name)
            continue;
        if (dot)
            return nodeScreen(n);
        // A click is on the skin: the middle of the bone's own cloud, at rest.
        const std::vector<Vector3f> cloud =
            edit::fit::BoneCloud(session->Document().models[session->ModelIndex()], n, 0.25f);
        if (!cloud.empty()) {
            Vector3f sum{0, 0, 0};
            for (const Vector3f& p : cloud)
                sum = sum + p;
            return pointScreen(sum * (1.0f / static_cast<f32>(cloud.size())));
        }
        const std::optional<ImVec2> pivot = nodeScreen(n);
        if (!pivot)
            return std::nullopt;
        // Towards the bone the limb goes on to, through its twist bones; else
        // towards any child.
        std::optional<ImVec2> toward;
        for (u32 from = n, depth = 0; depth < 4 && from < tree->size(); ++depth) {
            u32 passenger = wem::kInvalidNode;
            bool found = false;
            for (u32 c = 0; c < tree->size() && !found; ++c) {
                if (tree->nodes[c].parent != from)
                    continue;
                const wem::RigRole role = tree->nodes[c].rig.role;
                if (role == wem::RigRole::Twist || role == wem::RigRole::Pad) {
                    passenger = passenger < tree->size() ? passenger : c;
                    continue;
                }
                const std::optional<ImVec2> at = nodeScreen(c);
                if (at && (role != wem::RigRole::None && role != wem::RigRole::Prop)) {
                    toward = at;
                    found = true;
                } else if (at && !toward && depth == 0) {
                    toward = at;
                }
            }
            if (found)
                break;
            from = passenger;
        }
        return toward ? ImVec2((pivot->x + toward->x) * 0.5f, (pivot->y + toward->y) * 0.5f) : *pivot;
    }
    return std::nullopt;
}

std::string shots::PhysicsShots::State(const ShotHost& host) {
    const edit::EditSession* session = host.app.Edit().Session();
    if (!session || session->ModelIndex() >= session->Document().models.size())
        return "no document";
    const wem::Model& model = session->Document().models[session->ModelIndex()];
    static constexpr const char* kModes[] = {"Rig", "Cloth", "Test", "Simulate"};
    static constexpr const char* kTools[] = {"none", "Body", "Joint", "Field", "Auto"};
    static constexpr const char* kKinds[] = {"bone", "body", "joint", "ragdoll", "collider", "cloth", "field"};
    const usize mode = static_cast<usize>(session->PhysicsView().mode);
    const usize tool = static_cast<usize>(PhysicsOf(host).panel_.Rig().Lit());
    std::string out = std::string("mode ") + (mode < std::size(kModes) ? kModes[mode] : "?") + ", tool " +
                      (tool < std::size(kTools) ? kTools[tool] : "?") + ", " + std::to_string(model.physics.bodies.size()) +
                      " bodies, " + std::to_string(model.physics.joints.size()) + " joints, " +
                      std::to_string(model.physics.rigs.size()) + " ragdolls, " +
                      std::to_string(model.physics.cloths.size()) + " cloths, " +
                      std::to_string(model.physics.colliders.size()) + " colliders; filter " +
                      std::to_string(session->PhysicsView().filter);
    static constexpr const char* kSteps[] = {"Faces", "Hang", "Collide", "Feel"};
    if (const std::optional<edit::ClothStep> step = session->PhysicsView().clothStep)
        out += std::string(", step ") + (static_cast<usize>(*step) < std::size(kSteps) ? kSteps[static_cast<usize>(*step)] : "?");
    out += "; picked";
    const auto nodeName = [&](u32 node) { return node < model.nodes.size() ? model.nodes.nodes[node].name : "?"; };
    for (const edit::PhysicsPick& pick : session->PhysicsPicks().items) {
        const usize kind = static_cast<usize>(pick.kind);
        out += std::string(" ") + (kind < std::size(kKinds) ? kKinds[kind] : "?");
        if (pick.kind == edit::PhysicsPick::Kind::Bone)
            out += ":" + nodeName(pick.id);
        else if (const wem::PhysicsBody* body = model.physics.body(pick.id))
            out += ":" + nodeName(body->node);
        else if (const wem::PhysicsJoint* joint = model.physics.joint(pick.id))
            if (const wem::PhysicsBody* held = model.physics.body(joint->bodyB))
                out += ":" + nodeName(held->node);
    }
    if (session->PhysicsPicks().items.empty())
        out += " nothing";
    return out;
}

bool shots::PhysicsShots::AfterSettle(const ShotHost& host, std::string_view panel) {
    PhysicsWorkspace& workspace = PhysicsOf(host);
    // Simulate's recording, finished, and the playhead 40 % into the clip, or
    // at WDX_SIM_MS;
    // -keyed switches the first body there with K, -menu holds its row menu,
    // -chooser picks the ragdoll and opens *Choose animations…* on it.
    if (panel.rfind("edit-physics-simulate", 0) == 0 || panel.rfind("edit-physics-cloth-sim", 0) == 0 ||
        panel == "edit-physics-cloth-baked") {
        EditService& editor = host.app.Edit();
        editor.WaitSimulateForShot();
        const edit::EditSession* session = editor.Session();
        if (!session || !editor.SimulateRecording())
            return false;
        const u32 ms = edit::ClipMs(session->Document().clips[session->Timeline().clip]);
        const char* at = std::getenv("WDX_SIM_MS");
        editor.SeekSimulate(at && *at ? std::atoi(at) : static_cast<i32>(ms * 2 / 5));
        if (panel == "edit-physics-simulate-keyed") {
            workspace.timeline_.SwitchSelection();
            editor.WaitSimulateForShot();
        }
        if (panel == "edit-physics-simulate-menu")
            workspace.timeline_.shotMenu_ = true;
        if (panel == "edit-physics-simulate-chooser") {
            // The ragdoll and its last body picked, as the view picks: every
            // member's row reads picked, and the strip scrolls to the last.
            edit::EditSession* picking = editor.Session();
            const wem::PhysicsSet& physics = picking->Document().models[picking->ModelIndex()].physics;
            if (!physics.rigs.empty() && !physics.rigs.front().bodies.empty())
                picking->PhysicsPicks().SetAll({{edit::PhysicsPick::Kind::Rig, physics.rigs.front().id},
                                                {edit::PhysicsPick::Kind::Body, physics.rigs.front().bodies.back()}});
            // *Choose animations…* open on the first body's row.
            for (const edit::SimulateRow& row :
                 edit::SimulateRows(picking->Document(), picking->ModelIndex(), picking->Timeline().clip,
                                    picking->PhysicsView()))
                if (row.kind == edit::SimulateRow::Kind::Member || row.kind == edit::SimulateRow::Kind::Loose) {
                    workspace.timeline_.OpenChooser(*picking, workspace.timeline_.TargetsOf(*picking, row));
                    break;
                }
        }
        if (panel == "edit-physics-simulate-baked" || panel == "edit-physics-cloth-baked") {
            editor.StartBake({session->Timeline().clip});
            editor.WaitBakeForShot();
            editor.WaitSimulateForShot();
        }
        // As its keys play: the drivers drawn, the faces through them.
        if (panel == "edit-physics-cloth-baked")
            if (edit::EditSession* baked = editor.Session())
                baked->PhysicsView().sim.showBaked = true;
        return true;
    }
    // A second of the ragdoll falling: the shot's frames take no time.
    if (panel == "edit-physics-preview" || panel == "edit-physics-rest" || panel == "edit-physics-test-drop" ||
        panel == "edit-physics-wheel-test" || panel == "edit-physics-test-wind" ||
        panel == "edit-physics-constraint-test" || panel == "edit-physics-cloth-test") {
        host.app.Edit().AdvancePhysicsPreview(panel == "edit-physics-rest" ? 5.0f
                                              : panel == "edit-physics-test-drop" || panel == "edit-physics-test-wind" ||
                                                        panel == "edit-physics-cloth-test"
                                                  ? 1.5f
                                                  : 1.0f);
        return true;
    }
    return false;
}

namespace shots {

namespace {

// The shots this file takes, as scripts/ui-shots.ps1 runs them (shot_table.h).
constexpr ShotInstance kRows[] = {
    {.name = "edit-physics"},

    // The four modes (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §4); Simulate's are below.
    {.name = "edit-physics-mode-rig"},
    {.name = "edit-physics-mode-cloth"},
    {.name = "edit-physics-mode-test"},
    {.name = "edit-physics-test-row"},

    // Rig's tool in hand with a body picked, and the anchor a lone body offers.
    {.name = "edit-physics-rig-tool"},
    {.name = "edit-physics-rig-anchor"},
    {.name = "edit-physics-ragdoll"},
    {.name = "edit-physics-preview"},
    {.name = "edit-physics-rest"},
    {.name = "edit-physics-joint"},
    {.name = "edit-physics-cloth"},
    {.name = "edit-physics-cloth-step-faces"},
    {.name = "edit-physics-cloth-step-hang"},
    {.name = "edit-physics-cloth-step-collide"},
    {.name = "edit-physics-cloth-step-feel"},
    {.name = "edit-physics-cloth-file"},
    {.name = "edit-physics-list"},
    {.name = "edit-physics-create-armed", .args = "--ui-shot-pointer 560 430"},
    {.name = "edit-physics-create-drawing", .args = "--ui-shot-drag 560 430 620 330"},
    {.name = "edit-physics-hull-handles"},
    {.name = "edit-physics-force-field"},
    {.name = "edit-physics-create-force", .args = "--ui-shot-pointer 560 430"},
    {.name = "edit-physics-world-menu"},
    {.name = "edit-physics-test-wind"},
    {.name = "edit-physics-simulate"},
    {.name = "edit-physics-simulate-clip"},
    {.name = "edit-physics-simulate-keyed"},
    {.name = "edit-physics-simulate-menu"},
    {.name = "edit-physics-simulate-chooser"},
    {.name = "edit-physics-simulate-baked"},
    {.name = "edit-physics-constraint"},
    {.name = "edit-physics-constraint-test"},
    {.name = "edit-physics-ragdoll-planned"},
    {.name = "edit-physics-body"},
    {.name = "edit-physics-joint-arrows"},
    {.name = "edit-physics-test-drop"},
    {.name = "edit-physics-problems"},
    {.name = "edit-physics-cloth-menu"},

    // The knee's lower limit dot, measured on the still of this shot at 1280
    // on Kael'thas (694, 496), dragged along its arc; held, for the readout.
    {.name = "edit-physics-limit-readout", .args = "--ui-shot-drag 694 496 665 488"},
    {.name = "edit-physics-wheel-test"},
    {.name = "edit-physics-wheel-empty"},
    {.name = "edit-physics-wheel-bone"},
    {.name = "edit-physics-wheel-body"},
    {.name = "edit-physics-wheel-joint"},
    {.name = "edit-physics-wheel-cloth"},
    {.name = "edit-physics-wheel-collider"},

    // Cloth over the faces of the knight's loincloth bones (WDX_CLOTH_BONE's
    // "loin"), each step on; and Choose faces on Kael'thas's cape by name.
    {.name = "edit-physics-cloth-choose", .model = "$SAMPLES/two_handed_obsidian_knight.wem"},
    {.name = "edit-physics-cloth-made", .model = "$SAMPLES/two_handed_obsidian_knight.wem"},
    {.name = "edit-physics-cloth-test", .model = "$SAMPLES/two_handed_obsidian_knight.wem"},
    {.name = "edit-physics-cloth-sim", .model = "$SAMPLES/two_handed_obsidian_knight.wem"},
    {.name = "edit-physics-cloth-sim-clip", .model = "$SAMPLES/two_handed_obsidian_knight.wem"},
    {.name = "edit-physics-cloth-baked", .model = "$SAMPLES/two_handed_obsidian_knight.wem"},
    {.id = "edit-physics-cloth-choose-cape",
     .name = "edit-physics-cloth-choose",
     .env = "WDX_CLOTH_BONE=cape"},

    // Simulate at a playhead of its own, and on an animation as the file holds
    // it: the hero knight's Dissipate at its first frame, where the corpse lies
    // (EDIT_MODE_PHYSICS_BAKE_PLAN.md, the Dissipate fix).
    {.id = "edit-physics-simulate-ms", .name = "edit-physics-simulate", .env = "WDX_SIM_MS=200"},
    {.id = "edit-physics-simulate-clip-named",
     .name = "edit-physics-simulate-clip",
     .model = "$SAMPLES/two_handed_obsidian_knight_hero.wem",
     .env = "WDX_SIM_CLIP=Dissipate\nWDX_SIM_MS=0"},
    {.id = "walk-physics-cloth-bone-filter",
     .name = "edit-physics-cloth-choose",
     .args = "--ui-shot-steps $WALKS/walk-physics-cloth-bone-filter.txt",
     .model = "$SAMPLES/two_handed_obsidian_knight.wem"},
    {.id = "walk-physics-add-to-ragdoll-tip",
     .name = "edit-physics-problems",
     .args = "--ui-shot-steps $WALKS/walk-physics-add-to-ragdoll-tip.txt"},
};

} // namespace

const ShotScenario kPhysicsShots{"physics", kRows, &PhysicsShots::Open, &PhysicsShots::AfterSettle};

} // namespace shots

} // namespace whiteout::flakes

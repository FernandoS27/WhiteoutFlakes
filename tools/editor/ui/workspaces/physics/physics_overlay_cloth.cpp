// A cloth's pins in the Physics workspace's view: painted, chosen and drawn.

#include "ui/workspaces/physics/physics_overlay.h"

#include "documents/playback_controller.h"
#include "edit/anim_clip_read.h"
#include "edit/edit_session.h"
#include "edit/node_edits.h"
#include "edit/node_shapes.h"
#include "edit/physics_cloth.h"
#include "edit/physics_modes.h"
#include "edit/physics_wire.h"
#include "export/pose_stage_physics.h"
#include "imgui_theme.h"
#include "localization.h"
#include "renderer/camera.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_service.h"
#include "ui/ui_metrics.h"
#include "ui/widgets.h"
#include "ui/workspaces/physics/physics_overlay_shared.h"

#include <whiteout/models/wem/physics/cloth_bake.h>
#include <whiteout/models/wem/physics/physics.h>

#include <cmath>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

using Kind = edit::PhysicsPick::Kind;

using physics_view::kDotPick;
using physics_view::Hidden;

} // namespace

void PhysicsOverlay::RefreshSkin(const edit::EditSession& session) {
    if (skinGeneration_ == session.Generation() && skinSession_ == session.Serial())
        return;
    skin_.Build(session.Document().models[session.ModelIndex()]);
    skinGeneration_ = session.Generation();
    skinSession_ = session.Serial();
}

void PhysicsOverlay::RefreshClouds(const edit::EditSession& session) {
    const f32 influence = session.PhysicsView().influence;
    if (cloudGeneration_ == session.Generation() && cloudSession_ == session.Serial() && cloudInfluence_ == influence)
        return;
    clouds_ = edit::fit::CloudSizes(session.Document().models[session.ModelIndex()], influence);
    cloudGeneration_ = session.Generation();
    cloudSession_ = session.Serial();
    cloudInfluence_ = influence;
}

bool PhysicsOverlay::FitsBoneVertices(const edit::EditSession& session) const {
    const edit::PhysicsViewOptions& view = session.PhysicsView();
    return view.mode == edit::PhysicsMode::Rig && create_.ArmedMode() == PhysicsCreateTool::Mode::Body &&
           view.placing == edit::PhysicsPlacing::BoneVertices && !points_;
}

bool PhysicsOverlay::DotTakes(const edit::EditSession& session) const {
    const edit::PhysicsViewOptions& view = session.PhysicsView();
    const ImGuiIO& io = ImGui::GetIO();
    // A drag in flight keeps the button; Shift and Ctrl pick, and never make.
    if (moving_ || limiting_ || shaping_ || io.KeyShift || io.KeyCtrl || !ImGui::IsMousePosValid())
        return false;
    const bool rig = view.mode == edit::PhysicsMode::Rig && create_.Armed();
    const bool fit = view.mode == edit::PhysicsMode::Cloth && view.clothStep == edit::ClothStep::Collide &&
                     view.fitOnClick && !create_.Armed();
    if (!rig && !fit)
        return false;
    const wem::PhysicsSet& physics = session.Document().models[session.ModelIndex()].physics;
    for (const NodeDot& dot : nodeDots_)
        if (std::hypot(dot.at.x - io.MousePos.x, dot.at.y - io.MousePos.y) <= kDotPick * ImGuiDpiScale() &&
            (fit || physics.firstBodyOn(dot.node) == nullptr))
            return true;
    return false;
}

u32 PhysicsOverlay::BoneAt(edit::EditSession& session, ImVec2 mouse) {
    f32 best = kDotPick * ImGuiDpiScale();
    u32 bone = wem::kInvalidNode;
    for (const NodeDot& dot : nodeDots_)
        if (const f32 d = std::hypot(dot.at.x - mouse.x, dot.at.y - mouse.y); d <= best) {
            best = d;
            bone = dot.node;
        }
    if (bone != wem::kInvalidNode)
        return bone;
    RefreshSkin(session);
    return skin_.BoneAt(RayAt(mouse));
}

bool PhysicsOverlay::RunFacesByBone(edit::EditSession& session, bool blocked) {
    const edit::PhysicsViewOptions& view = session.PhysicsView();
    const ImGuiIO& io = ImGui::GetIO();
    if (!(io.KeyAlt || view.byBone) || blocked || !ImGui::IsMousePosValid()) {
        bonePress_ = false;
        return false;
    }
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const u32 bone = BoneAt(session, io.MousePos);
    if (bone < model.nodes.size()) {
        hovered_ = edit::PhysicsPick{Kind::Bone, bone};
        const wem::Node& node = model.nodes.nodes[bone];
        ui::DrawPointerHint(ImGui::GetBackgroundDrawList(),
                            node.name.empty() ? wem::ToString(node.kind) : node.name.c_str(), ui::PointerWaiting(),
                            i18n::tr("physics.cloth.hint.by_bone"));
    }
    if (!bonePress_ && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && bone < model.nodes.size()) {
        bonePress_ = true;
        bonePressAt_ = io.MousePos;
        bonePressed_ = bone;
        boneTwice_ = ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
    }
    if (!bonePress_)
        return false;
    if (ImGui::IsMouseDown(ImGuiMouseButton_Left))
        return true;
    bonePress_ = false;
    // A press that travelled was the camera's, which Alt still is.
    if (std::hypot(io.MousePos.x - bonePressAt_.x, io.MousePos.y - bonePressAt_.y) <= ui::kMarqueeThreshold)
        faces_.ByBone(session, edit::BonesOfClick(model, bonePressed_, boneTwice_), io.KeyShift);
    return true;
}

bool PhysicsOverlay::RunClothCollide(edit::EditSession& session, bool blocked) {
    const edit::PhysicsViewOptions& view = session.PhysicsView();
    if (view.mode != edit::PhysicsMode::Cloth || view.clothStep != edit::ClothStep::Collide ||
        !(view.fitOnClick || view.fromBodies) || create_.Armed() || blocked || !ImGui::IsMousePosValid())
        return false;
    wem::Document& document = session.Document();
    const u32 m = session.ModelIndex();
    const wem::Model& model = document.models[m];
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const std::vector<edit::PhysicsHit> hits =
        edit::HitsAlong(model, frames_, RayAt(mouse), edit::kPickEverything, view.hidden);
    const auto nearest = [&](Kind kind) -> const edit::PhysicsHit* {
        for (const edit::PhysicsHit& hit : hits)
            if (hit.pick.kind == kind)
                return &hit;
        return nullptr;
    };
    const edit::PhysicsHit* collider = nearest(Kind::Collider);
    const bool clicked = ImGui::IsMouseClicked(ImGuiMouseButton_Left);
    if (view.fromBodies) {
        // The body's shape under the pointer, when it is a capsule or a sphere
        // and no collider stands in front of it.
        const edit::PhysicsHit* hit = nearest(Kind::Body);
        const wem::PhysicsBody* body = hit ? model.physics.body(hit->pick.id) : nullptr;
        if (body == nullptr || hit->shape >= body->shapes.size() || !wem::CollidesCloth(body->shapes[hit->shape]) ||
            (collider != nullptr && collider->t <= hit->t))
            return false;
        hovered_ = hit->pick;
        if (clicked) {
            const u32 id = body->id, shape = hit->shape;
            if (session.Commit(edit::SetShapeCollider(document, m, id, shape, true)))
                if (const wem::ClothCollider* made = wem::ShapeCollider(document.models[m].physics, id, shape))
                    session.PhysicsPicks().Set({Kind::Collider, made->id});
        }
        return true;
    }
    // *Fit on click*: the bone under the pointer gets a capsule fitted to the
    // vertices it moves (`AddColliders`), offered to every cloth.
    if (collider != nullptr)
        return false;
    const u32 bone = BoneAt(session, mouse);
    if (bone >= model.nodes.size())
        return false;
    // A bone with its fitted collider already: the click picks that one, as a
    // second fitted to the same vertices would only lie on it.
    for (const wem::ClothCollider& own : model.physics.colliders)
        if (own.node == bone && own.body == 0 && !Hidden(view, own.id)) {
            hovered_ = edit::PhysicsPick{Kind::Collider, own.id};
            if (clicked)
                session.PhysicsPicks().Set(*hovered_);
            return true;
        }
    hovered_ = edit::PhysicsPick{Kind::Bone, bone};
    const wem::Node& node = model.nodes.nodes[bone];
    ui::DrawPointerHint(ImGui::GetBackgroundDrawList(), node.name.empty() ? wem::ToString(node.kind) : node.name.c_str(),
                        ui::PointerWaiting(), i18n::tr("physics.cloth.hint.fit_on_click"));
    if (clicked) {
        std::vector<u32> made;
        const u32 nodes[1] = {bone};
        if (session.Commit(edit::AddColliders(document, m, nodes, &made)) && !made.empty())
            session.PhysicsPicks().Set({Kind::Collider, made.front()});
    }
    return true;
}

} // namespace whiteout::flakes

#include "ui/physics_create_tool.h"

#include "edit/edit_session.h"
#include "edit/edit_units.h"
#include "edit/element_view.h"
#include "edit/node_create.h"
#include "edit/node_edits.h"
#include "edit/physics_fit.h"
#include "edit/physics_list.h"
#include "edit/transform_options.h"
#include "localization.h"
#include "ui/ui_metrics.h"
#include "ui/widgets.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
namespace fit = edit::fit;
using Kind = edit::PhysicsPick::Kind;

constexpr ImU32 kBand = IM_COL32(255, 242, 170, 230);
/// A target that already has a holder: legal, and worth a second look.
constexpr ImU32 kSecondHolder = IM_COL32(255, 176, 60, 240);

const char* T(const char* key) {
    return i18n::tr(key);
}

std::string NodeName(const wem::NodeTree& tree, u32 node) {
    if (node >= tree.size())
        return "?";
    return tree.nodes[node].name.empty() ? std::string(wem::ToString(tree.nodes[node].kind)) : tree.nodes[node].name;
}

Vector3f AxisVector(u32 axis) {
    return Vector3f{axis == 0 ? 1.0f : 0.0f, axis == 1 ? 1.0f : 0.0f, axis == 2 ? 1.0f : 0.0f};
}

f32 Snapped(f32 value, f32 step) {
    return step > 0.0f ? std::round(value / step) * step : value;
}

/// The snap step a drawn point takes: the Transform group's, Ctrl inverting
/// it as `SnapStep` does in the other create tools.
f32 SnapOf(const edit::EditSession& session) {
    const edit::TransformOptions& opts = session.Gizmo();
    return opts.snapTranslate != ImGui::GetIO().KeyCtrl ? std::max(opts.translateStep, 0.001f) : 0.0f;
}

/// Where a pick stands, model space: a body's first shape's middle, a bone's
/// pivot, in @p frames.
std::optional<Vector3f> PointOf(const wem::Model& model, std::span<const Matrix44f> frames,
                                const edit::PhysicsPick& pick) {
    if (pick.kind == Kind::Bone)
        return pick.id < frames.size() ? std::optional<Vector3f>(fit::Origin(frames[pick.id])) : std::nullopt;
    const wem::PhysicsBody* body = pick.kind == Kind::Body ? model.physics.body(pick.id) : nullptr;
    if (body == nullptr || body->node >= frames.size())
        return std::nullopt;
    if (body->shapes.empty())
        return fit::Origin(frames[body->node]);
    return fit::Origin(fit::ShapeFrame(body->shapes.front()).first * frames[body->node]);
}

/// The body a join target already hangs from, when any.
bool Held(const wem::Model& model, const edit::PhysicsPick& pick) {
    const wem::PhysicsBody* body = pick.kind == Kind::Body   ? model.physics.body(pick.id)
                                   : pick.kind == Kind::Bone ? model.physics.firstBodyOn(pick.id)
                                                             : nullptr;
    return body != nullptr && !edit::JointsAbove(model.physics, body->id).empty();
}

/// Commits @p edit and picks what it made that is of @p kind.
void Commit(edit::EditSession& session, edit::PhysicsEdit edit, const std::vector<u32>& made, Kind kind) {
    if (session.Commit(std::move(edit)))
        session.PhysicsPicks().SetAll(
            edit::PicksOfMade(session.Document().models[session.ModelIndex()].physics, made, kind));
}

} // namespace

void PhysicsCreateTool::ArmBody(wem::PhysicsShapeKind kind, edit::PhysicsViewOptions& view) {
    Disarm();
    mode_ = Mode::Body;
    kind_ = kind;
    view.bodyKind = kind;
}

void PhysicsCreateTool::ArmJoin(wem::JointKind kind, edit::PhysicsViewOptions& view) {
    Disarm();
    mode_ = Mode::Join;
    view.jointKind = kind;
    form_.jointKind = kind < wem::JointKind::Count ? std::optional<wem::JointKind>(kind) : std::nullopt;
}

void PhysicsCreateTool::ArmForce(wem::ForceKind kind, wem::ForceVolume volume, edit::PhysicsViewOptions& view) {
    Disarm();
    mode_ = Mode::Force;
    forceKind_ = kind;
    forceVolume_ = volume;
    view.forceKind = kind;
    view.forceVolume = volume;
}

void PhysicsCreateTool::ArmCollider(edit::ColliderShape shape) {
    Disarm();
    mode_ = Mode::Collider;
    collider_ = shape;
}

void PhysicsCreateTool::Disarm() {
    mode_ = Mode::None;
    pressing_ = dragging_ = false;
    steps_.points.clear();
    holder_.reset();
    ghosts_.clear();
    fieldGhost_.reset();
}

void PhysicsCreateTool::StepBack() {
    // A drawn body or field loses its last point; a press in hand, all of them.
    if ((mode_ == Mode::Body || mode_ == Mode::Force || mode_ == Mode::Collider) &&
        (pressing_ || !steps_.points.empty())) {
        if (pressing_)
            steps_.points.clear();
        else
            steps_.points.pop_back();
        pressing_ = dragging_ = false;
        return;
    }
    if (mode_ == Mode::Join && holder_) {
        holder_.reset();
        return;
    }
    Disarm();
}

void PhysicsCreateTool::SyncForm(const edit::EditSession& session) {
    form_.rigName = T("physics.rig.ragdoll");
    form_.fitBare = !session.PhysicsView().drawByHand;
    const wem::JointKind saved = session.PhysicsView().jointKind;
    form_.jointKind = saved < wem::JointKind::Count ? std::optional<wem::JointKind>(saved) : std::nullopt;
    const edit::PhysicsPick* primary = session.PhysicsPicks().Primary();
    u32 bone = wem::kInvalidNode;
    if (primary != nullptr && primary->kind == Kind::Bone)
        bone = primary->id;
    if (primary != nullptr && primary->kind == Kind::Body)
        if (const wem::PhysicsBody* body =
                session.Document().models[session.ModelIndex()].physics.body(primary->id))
            bone = body->node;
    // It follows the primary when that moves, and keeps a choice made in the
    // form otherwise.
    if (bone != formPrimary_) {
        formPrimary_ = bone;
        if (bone != wem::kInvalidNode)
            form_.bone = bone;
    }
}

u32 PhysicsCreateTool::BoneAt(const Context& context) const {
    const wem::Model& model = context.session.Document().models[context.session.ModelIndex()];
    if (context.under && context.under->kind == Kind::Bone)
        return context.under->id;
    if (context.under && context.under->kind == Kind::Body)
        if (const wem::PhysicsBody* body = model.physics.body(context.under->id))
            return body->node;
    if (context.skinBone < model.nodes.size())
        return context.skinBone;
    return fit::Live(model.nodes, form_.bone) ? form_.bone : wem::kInvalidNode;
}

std::optional<Vector3f> PhysicsCreateTool::OnPlane(const Context& context) const {
    const Vector3f n = steps_.normal;
    const f32 facing = context.ray.direction.dot(n);
    if (std::abs(facing) < 1e-6f)
        return std::nullopt;
    const f32 t = (planeOrigin_ - context.ray.origin).dot(n) / facing;
    if (t < 0.0f)
        return std::nullopt;
    const Vector3f off = context.ray.origin + context.ray.direction * t - planeOrigin_;
    const f32 step = SnapOf(context.session);
    return planeOrigin_ + Vector3f{Snapped(off.x, step), Snapped(off.y, step), Snapped(off.z, step)};
}

std::optional<Vector3f> PhysicsCreateTool::UpFrom(const Context& context) const {
    if (steps_.points.empty())
        return std::nullopt;
    const Vector3f last = steps_.points.back();
    const f32 facing = context.ray.direction.dot(context.forward);
    if (std::abs(facing) < 1e-6f)
        return std::nullopt;
    const Vector3f hit =
        context.ray.origin + context.ray.direction * ((last - context.ray.origin).dot(context.forward) / facing);
    const f32 up = Snapped((hit - last).dot(steps_.normal), SnapOf(context.session));
    return last + steps_.normal * up;
}

const std::optional<wem::PhysicsShape>& PhysicsCreateTool::FittedGhost(const Context& context, u32 bone) {
    const edit::EditSession& session = context.session;
    if (fitted_.bone != bone || fitted_.kind != kind_ || fitted_.generation != session.Generation() ||
        fitted_.session != session.Serial()) {
        fitted_ = Fitted{bone, kind_, session.Generation(), session.Serial(), std::nullopt};
        fitted_.shape = edit::FittedShape(session.Document().models[session.ModelIndex()], bone, kind_, form_.hullPoints);
    }
    return fitted_.shape;
}

bool PhysicsCreateTool::Run(const Context& context) {
    ghosts_.clear();
    fieldGhost_.reset();
    if (!Armed()) {
        finish_ = false;
        return false;
    }
    const bool took = mode_ == Mode::Body       ? RunBody(context)
                      : mode_ == Mode::Force    ? RunForce(context)
                      : mode_ == Mode::Collider ? RunCollider(context)
                                                : RunJoin(context);
    finish_ = false;
    return took;
}

namespace {

/// What @p step asks for, as the pointer's hint: the @p first with the kind's
/// word and the bone's name (two %s), the rest alone.
const char* StepHintKey(wem::PhysicsShapeKind kind, edit::PhysicsStep step, bool first) {
    switch (step) {
    case edit::PhysicsStep::Centre:
        return "physics.create.hint.draw_centre";
    case edit::PhysicsStep::End:
        return first ? "physics.create.hint.draw_end" : "physics.create.hint.other_end";
    case edit::PhysicsStep::Corner:
        return first ? "physics.create.hint.draw_corner" : "physics.create.hint.other_corner";
    case edit::PhysicsStep::Radius:
        return kind == wem::PhysicsShapeKind::Capsule ? "physics.create.hint.thickness" : "physics.create.hint.radius";
    case edit::PhysicsStep::Height:
        return "physics.create.hint.height";
    }
    return "physics.create.hint.drag";
}

} // namespace

bool PhysicsCreateTool::RunBody(const Context& context) {
    edit::EditSession& session = context.session;
    wem::Document& document = session.Document();
    const u32 m = session.ModelIndex();
    const wem::Model& model = document.models[m];
    const ImGuiIO& io = ImGui::GetIO();
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const std::span<const edit::PhysicsStep> steps = edit::StepsOf(kind_);
    const f32 unit = edit::EditSize(document, 1.0f);
    const std::string kindWord = T(edit::ShapeKindKey(kind_));
    const auto ghost = [&](const edit::PhysicsSteps& drawn) {
        if (const std::optional<wem::PhysicsShape> shape = edit::ShapeFromSteps(model.nodes, bone_, kind_, drawn, unit))
            ghosts_.push_back({*shape, bone_, false});
    };
    const auto made = [&](edit::PhysicsEdit edit, const std::vector<u32>& ids) {
        Commit(session, std::move(edit), ids, Kind::Body);
        pressing_ = dragging_ = false;
        steps_.points.clear();
    };
    // Drawn by hand (§24.1): every step a click or a drag, nothing fitted.
    const bool draw = session.PhysicsView().drawByHand && !steps.empty();
    // The steps so far and the pointer's, the last guessed small when one is
    // still to come, so the ghost has a size before it is given one.
    const auto guessed = [&](const Vector3f& pointer) {
        edit::PhysicsSteps drawn = steps_;
        drawn.points.push_back(pointer);
        if (drawn.points.size() >= 2 && drawn.points.size() < steps.size()) {
            const Vector3f span = drawn.points[1] - drawn.points[0];
            const Vector3f side = std::abs(steps_.normal.z) < 0.9f ? Vector3f{0, 0, 1} : Vector3f{1, 0, 0};
            drawn.points.push_back(kind_ == wem::PhysicsShapeKind::Capsule
                                       ? drawn.points[1] + cross(span, side).normalized() * (span.length() * 0.15f)
                                       : drawn.points[1] + steps_.normal * (span.length() * 0.1f + 0.01f * unit));
        }
        return drawn;
    };

    // Waiting for a drawn body's next step, each a click: the other end or
    // corner, how wide, how thick, how tall.
    if (!pressing_ && !steps_.points.empty() && steps_.points.size() < steps.size()) {
        const edit::PhysicsStep step = steps[steps_.points.size()];
        const std::optional<Vector3f> point = step == edit::PhysicsStep::Height ? UpFrom(context) : OnPlane(context);
        if (point)
            ghost(guessed(*point));
        ui::DrawPointerHint(dl, T(StepHintKey(kind_, step, false)), ui::PointerWaiting(), T("physics.create.hint.back"));
        if (!context.blocked && point && (finish_ || ImGui::IsMouseClicked(ImGuiMouseButton_Left))) {
            steps_.points.push_back(*point);
            if (steps_.points.size() >= steps.size()) {
                std::vector<u32> ids;
                made(edit::BodyFromSteps(document, m, bone_, kind_, steps_, form_, separate_, &ids), ids);
            }
        }
        return !context.blocked;
    }

    if (pressing_) {
        const f32 dx = io.MousePos.x - pressAt_.x, dy = io.MousePos.y - pressAt_.y;
        if (!steps.empty() && !steps_.points.empty() && std::sqrt(dx * dx + dy * dy) > ui::kMarqueeThreshold)
            dragging_ = true;
        const std::optional<Vector3f> point = OnPlane(context);
        if (dragging_ && point) {
            ghost(guessed(*point));
            ui::DrawPointerHint(dl, T("physics.create.hint.drag"), ui::PointerWaiting(), T("physics.create.hint.back"));
        }
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            if (!dragging_ && draw && !steps_.points.empty()) {
                // A click: the first point, the rest clicked in turn.
                pressing_ = false;
            } else if (!dragging_) {
                std::vector<u32> ids;
                made(edit::AddBody(document, m, bone_, kind_, form_, separate_, &ids), ids);
            } else if (point) {
                steps_.points.push_back(*point);
                pressing_ = dragging_ = false;
                if (steps_.points.size() >= steps.size()) {
                    std::vector<u32> ids;
                    made(edit::BodyFromSteps(document, m, bone_, kind_, steps_, form_, separate_, &ids), ids);
                }
            } else {
                pressing_ = dragging_ = false;
                steps_.points.clear();
            }
        }
        return true;
    }

    // Hovering: what a click would make, where.
    const u32 bone = BoneAt(context);
    if (bone == wem::kInvalidNode) {
        ui::DrawPointerHint(dl, T("physics.create.hint.nobone"), ui::kPointerRefused, T("physics.create.hint.back"));
        return !context.blocked;
    }
    const bool compound = model.physics.firstBodyOn(bone) != nullptr && !io.KeyShift;
    char text[256];
    if (draw) {
        std::snprintf(text, sizeof text, T(StepHintKey(kind_, steps.front(), true)), kindWord.c_str(),
                      NodeName(model.nodes, bone).c_str());
    } else {
        if (const std::optional<wem::PhysicsShape>& shape = FittedGhost(context, bone))
            ghosts_.push_back({*shape, bone, false});
        std::snprintf(text, sizeof text, T(compound ? "physics.create.hint.add" : "physics.create.hint.fit"),
                      kindWord.c_str(), NodeName(model.nodes, bone).c_str());
    }
    ui::DrawPointerHint(dl, text, ui::PointerWaiting(), T("physics.create.hint.back"));
    if (context.blocked || !ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        return !context.blocked;
    pressing_ = true;
    dragging_ = false;
    pressAt_ = io.MousePos;
    bone_ = bone;
    separate_ = io.KeyShift;
    steps_.points.clear();
    if (!steps.empty() && bone < context.frames.size()) {
        // The drag plane faces the view through the bone's pivot (R§7.3).
        planeOrigin_ = fit::Origin(context.frames[bone]);
        steps_.normal = AxisVector(edit::FacingPlane(planeOrigin_, context.forward).axis);
        if (const std::optional<Vector3f> first = OnPlane(context))
            steps_.points.push_back(*first);
    }
    return true;
}

bool PhysicsCreateTool::RunForce(const Context& context) {
    edit::EditSession& session = context.session;
    wem::Document& document = session.Document();
    const u32 m = session.ModelIndex();
    const wem::Model& model = document.models[m];
    const ImGuiIO& io = ImGui::GetIO();
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const std::span<const edit::PhysicsStep> steps = edit::StepsOf(forceVolume_);
    const f32 unit = edit::EditSize(document, 1.0f);
    const wem::ForceFieldPayload start = edit::NewForceField(forceKind_, forceVolume_, edit::OneG(document), unit);
    const auto ghost = [&](const edit::PhysicsSteps& drawn) {
        if (const std::optional<wem::ForceFieldPayload> field = edit::ForceFromSteps(model.nodes, bone_, start, drawn))
            fieldGhost_ = FieldGhost{*field, bone_};
    };
    const auto finish = [&] {
        const std::optional<wem::ForceFieldPayload> field = edit::ForceFromSteps(model.nodes, bone_, start, steps_);
        pressing_ = dragging_ = false;
        steps_.points.clear();
        u32 node = wem::kInvalidNode;
        if (field && session.Commit(edit::AddForceField(document, m, bone_, *field, &node)) &&
            node != wem::kInvalidNode)
            session.PhysicsPicks().Set({Kind::Force, node});
    };
    // The last step guessed small while it is still to come, as a body's is.
    const auto guessed = [&](const Vector3f& pointer) {
        edit::PhysicsSteps drawn = steps_;
        drawn.points.push_back(pointer);
        if (drawn.points.size() >= 2 && drawn.points.size() < steps.size())
            drawn.points.push_back(drawn.points[1] +
                                   steps_.normal * ((drawn.points[1] - drawn.points[0]).length() * 0.1f + 0.01f * unit));
        return drawn;
    };
    const auto hintOf = [](edit::PhysicsStep step) {
        return step == edit::PhysicsStep::Corner   ? "physics.create.hint.other_corner"
               : step == edit::PhysicsStep::Height ? "physics.create.hint.height"
                                                   : "physics.create.hint.reach";
    };

    if (!pressing_ && !steps_.points.empty() && steps_.points.size() < steps.size()) {
        const edit::PhysicsStep step = steps[steps_.points.size()];
        const std::optional<Vector3f> point = step == edit::PhysicsStep::Height ? UpFrom(context) : OnPlane(context);
        if (point)
            ghost(guessed(*point));
        ui::DrawPointerHint(dl, T(hintOf(step)), ui::PointerWaiting(), T("physics.create.hint.back"));
        if (!context.blocked && point && (finish_ || ImGui::IsMouseClicked(ImGuiMouseButton_Left))) {
            steps_.points.push_back(*point);
            if (steps_.points.size() >= steps.size())
                finish();
        }
        return !context.blocked;
    }

    if (pressing_) {
        const f32 dx = io.MousePos.x - pressAt_.x, dy = io.MousePos.y - pressAt_.y;
        if (!steps_.points.empty() && std::sqrt(dx * dx + dy * dy) > ui::kMarqueeThreshold)
            dragging_ = true;
        const std::optional<Vector3f> point = OnPlane(context);
        if (dragging_ && point) {
            ghost(guessed(*point));
            ui::DrawPointerHint(dl, T("physics.create.hint.drag"), ui::PointerWaiting(), T("physics.create.hint.back"));
        }
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            if (!dragging_ && !steps_.points.empty()) {
                // A click: the first point, the rest clicked in turn.
                pressing_ = false;
            } else if (dragging_ && point) {
                steps_.points.push_back(*point);
                pressing_ = dragging_ = false;
                if (steps_.points.size() >= steps.size())
                    finish();
            } else {
                pressing_ = dragging_ = false;
                steps_.points.clear();
            }
        }
        return true;
    }

    // Hovering: where the first step lands, as deep as the bone under the
    // pointer, which the field is not tied to.
    const u32 bone = BoneAt(context);
    char text[256];
    std::snprintf(text, sizeof text,
                  T(steps.front() == edit::PhysicsStep::Corner ? "physics.create.hint.force_corner"
                                                               : "physics.create.hint.force_centre"),
                  T(edit::ForceKindKey(forceKind_)));
    ui::DrawPointerHint(dl, text, ui::PointerWaiting(), T("physics.create.hint.back"));
    if (context.blocked || !ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        return !context.blocked;
    pressing_ = true;
    dragging_ = false;
    pressAt_ = io.MousePos;
    bone_ = bone;
    steps_.points.clear();
    // The drag plane faces the view through the bone's pivot, or the origin.
    planeOrigin_ = bone < context.frames.size() ? fit::Origin(context.frames[bone]) : Vector3f{0, 0, 0};
    steps_.normal = AxisVector(edit::FacingPlane(planeOrigin_, context.forward).axis);
    if (const std::optional<Vector3f> first = OnPlane(context))
        steps_.points.push_back(*first);
    return true;
}

bool PhysicsCreateTool::RunCollider(const Context& context) {
    edit::EditSession& session = context.session;
    wem::Document& document = session.Document();
    const u32 m = session.ModelIndex();
    const wem::Model& model = document.models[m];
    const ImGuiIO& io = ImGui::GetIO();
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const std::span<const edit::PhysicsStep> steps = edit::StepsOf(collider_);
    const f32 unit = edit::EditSize(document, 1.0f);
    const bool plane = collider_ == edit::ColliderShape::Plane;
    const wem::PhysicsShapeKind kind =
        collider_ == edit::ColliderShape::Sphere ? wem::PhysicsShapeKind::Sphere : wem::PhysicsShapeKind::Capsule;
    // The ghost is the shape it is drawn as; a plane's, a thin square as wide
    // as the drag, facing where it faces.
    const auto ghost = [&](const edit::PhysicsSteps& drawn) {
        if (!plane) {
            if (const std::optional<wem::PhysicsShape> shape = edit::ShapeFromSteps(model.nodes, bone_, kind, drawn, unit))
                ghosts_.push_back({*shape, bone_, false});
            return;
        }
        const std::optional<wem::ClothCollider> made = edit::ColliderFromSteps(model.nodes, bone_, collider_, drawn, unit);
        if (!made)
            return;
        wem::PhysicsShape square;
        square.kind = wem::PhysicsShapeKind::Box;
        square.transform = made->transform;
        const f32 size = (drawn.points[1] - drawn.points[0]).length();
        square.halfExtents = Vector3f{size, size, size * 0.01f};
        ghosts_.push_back({square, bone_, false});
    };
    const auto finish = [&] {
        const std::optional<wem::ClothCollider> made = edit::ColliderFromSteps(model.nodes, bone_, collider_, steps_, unit);
        pressing_ = dragging_ = false;
        steps_.points.clear();
        if (made) {
            std::vector<u32> ids;
            Commit(session, edit::AddCollider(document, m, *made, &ids), ids, Kind::Collider);
        }
    };
    // How thick a capsule is, guessed small while it is still to come.
    const auto guessed = [&](const Vector3f& pointer) {
        edit::PhysicsSteps drawn = steps_;
        drawn.points.push_back(pointer);
        if (drawn.points.size() == 2 && drawn.points.size() < steps.size()) {
            const Vector3f span = drawn.points[1] - drawn.points[0];
            const Vector3f side = std::abs(steps_.normal.z) < 0.9f ? Vector3f{0, 0, 1} : Vector3f{1, 0, 0};
            drawn.points.push_back(drawn.points[1] + cross(span, side).normalized() * (span.length() * 0.15f));
        }
        return drawn;
    };
    const auto hintOf = [&](edit::PhysicsStep step) {
        return plane ? "physics.create.hint.facing" : StepHintKey(kind, step, false);
    };

    if (!pressing_ && !steps_.points.empty() && steps_.points.size() < steps.size()) {
        const edit::PhysicsStep step = steps[steps_.points.size()];
        const std::optional<Vector3f> point = OnPlane(context);
        if (point)
            ghost(guessed(*point));
        ui::DrawPointerHint(dl, T(hintOf(step)), ui::PointerWaiting(), T("physics.create.hint.back"));
        if (!context.blocked && point && (finish_ || ImGui::IsMouseClicked(ImGuiMouseButton_Left))) {
            steps_.points.push_back(*point);
            if (steps_.points.size() >= steps.size())
                finish();
        }
        return !context.blocked;
    }

    if (pressing_) {
        const f32 dx = io.MousePos.x - pressAt_.x, dy = io.MousePos.y - pressAt_.y;
        if (!steps_.points.empty() && std::sqrt(dx * dx + dy * dy) > ui::kMarqueeThreshold)
            dragging_ = true;
        const std::optional<Vector3f> point = OnPlane(context);
        if (dragging_ && point) {
            ghost(guessed(*point));
            ui::DrawPointerHint(dl, T("physics.create.hint.drag"), ui::PointerWaiting(), T("physics.create.hint.back"));
        }
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            if (!dragging_ && !steps_.points.empty()) {
                // A click: the first point, the rest clicked in turn.
                pressing_ = false;
            } else if (dragging_ && point) {
                steps_.points.push_back(*point);
                pressing_ = dragging_ = false;
                if (steps_.points.size() >= steps.size())
                    finish();
            } else {
                pressing_ = dragging_ = false;
                steps_.points.clear();
            }
        }
        return true;
    }

    // Hovering: the first step, on the bone under the pointer, or on the model
    // when there is none.
    const u32 bone = BoneAt(context);
    const std::string kindWord = T(edit::ColliderShapeKey(collider_));
    const std::string boneWord = bone < model.nodes.size() ? NodeName(model.nodes, bone) : T("physics.collider.root");
    char text[256];
    std::snprintf(text, sizeof text, T(StepHintKey(kind, steps.front(), true)), kindWord.c_str(), boneWord.c_str());
    ui::DrawPointerHint(dl, text, ui::PointerWaiting(), T("physics.create.hint.back"));
    if (context.blocked || !ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        return !context.blocked;
    pressing_ = true;
    dragging_ = false;
    pressAt_ = io.MousePos;
    bone_ = bone;
    steps_.points.clear();
    planeOrigin_ = bone < context.frames.size() ? fit::Origin(context.frames[bone]) : Vector3f{0, 0, 0};
    steps_.normal = AxisVector(edit::FacingPlane(planeOrigin_, context.forward).axis);
    if (const std::optional<Vector3f> first = OnPlane(context))
        steps_.points.push_back(*first);
    return true;
}

bool PhysicsCreateTool::RunJoin(const Context& context) {
    edit::EditSession& session = context.session;
    wem::Document& document = session.Document();
    const u32 m = session.ModelIndex();
    const wem::Model& model = document.models[m];
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    std::optional<edit::PhysicsPick> target = context.under;
    if (target && target->kind != Kind::Body && target->kind != Kind::Bone)
        target.reset();
    if (!target && context.skinBone < model.nodes.size())
        target = edit::PhysicsPick{Kind::Bone, context.skinBone};

    if (!holder_) {
        // Drawing by hand, a bone joins only through the body drawn on it.
        const bool bare = target && !form_.fitBare && target->kind == Kind::Bone &&
                          model.physics.firstBodyOn(target->id) == nullptr;
        ui::DrawPointerHint(dl, T(bare ? "physics.refused.draw_first" : "physics.create.hint.join_first"),
                            bare ? ui::kPointerRefused : ui::PointerWaiting(), T("physics.create.hint.back"));
        if (!context.blocked && target && !bare && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            holder_ = target;
        return !context.blocked;
    }
    // The rubber band from what holds to the pointer, as Nodes' Link draws it.
    const std::optional<Vector3f> from = PointOf(model, context.frames, *holder_);
    ImVec2 a;
    const bool second = target && Held(model, *target);
    if (from && tools::WorldToScreen(context.camera, transform_point(*from, context.toRender), &a))
        dl->AddLine(a, ImGui::GetIO().MousePos, second ? kSecondHolder : kBand, 1.5f);
    const u32 holderNode = holder_->kind == Kind::Bone ? holder_->id
                           : model.physics.body(holder_->id) ? model.physics.body(holder_->id)->node
                                                              : wem::kInvalidNode;
    char text[256];
    std::snprintf(text, sizeof text, T("physics.create.hint.join_next"), NodeName(model.nodes, holderNode).c_str());
    const char* refusal = target ? edit::CanJoin(document, m, *holder_, *target, form_.fitBare) : nullptr;
    ui::DrawPointerHint(dl, refusal ? T(refusal) : text, refusal ? ui::kPointerRefused : ui::PointerWaiting(),
                        second ? T("physics.create.hint.join_held") : T("physics.create.hint.join_end"));
    if (context.blocked || !target || refusal || !ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        return !context.blocked;
    std::vector<u32> made;
    edit::PhysicsEdit edit = edit::JoinBodies(document, m, *holder_, *target, form_, &made);
    const bool changed = !edit.empty();
    Commit(session, std::move(edit), made, Kind::Joint);
    // The held body holds the next: hip, thigh, shin, foot in four clicks.
    if (changed) {
        const wem::PhysicsBody* held = target->kind == Kind::Body ? model.physics.body(target->id)
                                                                  : model.physics.firstBodyOn(target->id);
        holder_ = held ? std::optional<edit::PhysicsPick>(edit::PhysicsPick{Kind::Body, held->id}) : std::nullopt;
    }
    return true;
}

/// The vertices the Mesh workspace has picked, at its level, model space at
/// rest: *From mesh selection*'s points (§7.2). The Mesh level picks meshes,
/// not points, so it reads the Vertex level's. None before its views are built.
std::vector<Vector3f> MeshPickPoints(edit::EditSession& session) {
    std::vector<Vector3f> points;
    const edit::ElementViews* views = session.ElementCache().Get<edit::ElementViews>();
    if (views == nullptr)
        return points;
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const edit::MeshLevel level = session.Level() == edit::MeshLevel::Mesh ? edit::MeshLevel::Vertex : session.Level();
    for (u32 m = 0; m < model.meshes.size(); ++m) {
        const edit::PreparedMesh* view = views->Of(m);
        const edit::ElementSelection* picks = session.ElementPicks().Find(m);
        if (view == nullptr || picks == nullptr || picks->At(level).Empty())
            continue;
        const wem::Mesh& mesh = view->View(model, m);
        edit::ElementSelection vertices = *picks;
        if (level != edit::MeshLevel::Vertex)
            edit::ConvertElementSelection(vertices, level, edit::MeshLevel::Vertex, false, mesh, view->points);
        const auto positions = mesh.attributes.get<const Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex);
        for (const u32 v : vertices.vertices.Items())
            if (v < positions.size())
                points.push_back(positions[v]);
    }
    return points;
}

const std::vector<edit::PhysicsProblem>& PhysicsProblemsOf(const edit::EditSession& session,
                                                           const ::whiteout::models::wem::BakeRun* recording) {
    // Never per frame (R§15): the checks walk every body, joint and clip.
    struct Cache {
        u64 session = 0;
        u32 generation = ~0u;
        const ::whiteout::models::wem::BakeRun* recording = nullptr;
        std::vector<edit::PhysicsProblem> rows;
    };
    static Cache cache;
    if (cache.session != session.Serial() || cache.generation != session.Generation() ||
        cache.recording != recording) {
        cache.session = session.Serial();
        cache.generation = session.Generation();
        cache.recording = recording;
        cache.rows = edit::FindProblems(session.Document(), session.ModelIndex(), recording);
    }
    return cache.rows;
}

} // namespace whiteout::flakes

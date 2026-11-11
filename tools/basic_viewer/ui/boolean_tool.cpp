#include "ui/boolean_tool.h"

#include "app/viewer_app.h"
#include "documents/playback_controller.h"
#include "edit/edit_session.h"
#include "edit/edit_space.h"
#include "edit/element_selection.h"
#include "edit/mesh_pick.h"
#include "edit/select_combine.h"
#include "edit/transform_options.h"
#include "imgui_gizmo.h"
#include "imgui_theme.h"
#include "localization.h"
#include "renderer/model/model_instance.h"
#include "ui/ui_context.h"
#include "ui/ui_metrics.h"
#include "ui/wheel_popup.h"

#include <algorithm>
#include <chrono>
#include <cstdio>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
namespace model = renderer::model;
namespace geom = ::whiteout::models::wem::geom;

const char* T(const char* key) {
    return i18n::tr(key);
}

/// What cuts, drawn as wire so the result it made stays visible through it.
constexpr ImU32 kOperand = IM_COL32(120, 190, 255, 190);
constexpr ImU32 kOperandHover = IM_COL32(190, 225, 255, 230);
/// Where it cuts.
constexpr ImU32 kCut = IM_COL32(255, 210, 90, 235);
constexpr std::size_t kMostEdges = 4000;

geom::BooleanOp OpOf(u32 value) {
    return value == 0 ? geom::BooleanOp::Union
                      : (value == 1 ? geom::BooleanOp::Intersect : geom::BooleanOp::Subtract);
}

edit::BooleanFaces FacesOf(u32 value) {
    return value == 1 ? edit::BooleanFaces::Join : (value == 2 ? edit::BooleanFaces::Own : edit::BooleanFaces::Auto);
}

/// The caddy's settings into @p setup; the meshes and the move are its own.
void Sync(edit::BooleanSetup& setup, const edit::ElementTools& tools) {
    setup.op = OpOf(tools.booleanOp);
    setup.faces = FacesOf(tools.booleanFaces);
    setup.closeCut = tools.booleanCloseCut;
    setup.keepOperands = tools.booleanKeepOperands;
    setup.creaseAngle = tools.creaseAngle * 0.01745329252f;
}

bool SameSettings(const edit::BooleanSetup& a, const edit::BooleanSetup& b) {
    return a.op == b.op && a.faces == b.faces && a.closeCut == b.closeCut && a.creaseAngle == b.creaseAngle;
}

/// @p items into @p set by the editor's one rule (`CombineOf`), the Fracture's.
void Combine(std::vector<u32>& set, edit::SelectCombine combine, const std::vector<u32>& items) {
    const auto has = [&](u32 x) { return std::find(set.begin(), set.end(), x) != set.end(); };
    switch (combine) {
    case edit::SelectCombine::Replace:
        set = items;
        break;
    case edit::SelectCombine::Add:
        for (const u32 x : items)
            if (!has(x))
                set.push_back(x);
        break;
    case edit::SelectCombine::Toggle: {
        const bool all = std::all_of(items.begin(), items.end(), has);
        for (const u32 x : items) {
            if (all)
                set.erase(std::remove(set.begin(), set.end(), x), set.end());
            else if (!has(x))
                set.push_back(x);
        }
        break;
    }
    case edit::SelectCombine::Remove:
        for (const u32 x : items)
            set.erase(std::remove(set.begin(), set.end(), x), set.end());
        break;
    }
}

std::string NameOf(const wem::Model& model, u32 mesh) {
    if (mesh < model.meshes.size() && !model.meshes[mesh].name.empty())
        return model.meshes[mesh].name;
    char text[48];
    std::snprintf(text, sizeof(text), "#%u", mesh);
    return text;
}

} // namespace

const char* BooleanTool::Start(edit::EditSession& session) {
    if (open_)
        Cancel(session);
    const edit::MeshSelection& picks = session.MeshPicks();
    if (picks.Empty())
        return "edit.mesh.refused.boolean_no_target";
    setup_ = {};
    Sync(setup_, session.ElementToolState());
    const u32 primary = picks.Contains(picks.Primary()) ? picks.Primary() : picks.Items().front();
    setup_.targets = {primary};
    for (const u32 m : picks.Items())
        if (m != primary)
            setup_.operands.push_back(m);
    open_ = true;
    placeCaddy_ = true;
    Reopen(session);
    return nullptr;
}

void BooleanTool::Reopen(edit::EditSession& session) {
    // Whatever is shown is put back, then the lists as they now stand are
    // captured again: a mesh that joined the lists has its own `before`.
    if (state_ && state_->open) {
        session.EndHostGesture(state_.get());
        edit::CancelBoolean(session, *state_);
    }
    state_.reset();
    if (setup_.operands.empty() || setup_.targets.empty())
        return; // picking the operands
    auto state = std::make_shared<edit::BooleanGesture>();
    if (edit::OpenBoolean(session, setup_, *state) != edit::BooleanBlock::None)
        return;
    // The session holds it: Settle applies it, Undo cancels it.
    edit::EditSession::HostGesture gesture;
    gesture.apply = [state](edit::EditSession& s) {
        if (!edit::ApplyBoolean(s, *state))
            edit::CancelBoolean(s, *state);
    };
    gesture.cancel = [state](edit::EditSession& s) { edit::CancelBoolean(s, *state); };
    gesture.token = state.get();
    session.BeginHostGesture(std::move(gesture));
    state_ = state;
}

void BooleanTool::Close(edit::EditSession* session) {
    (void)session;
    if (dragging_)
        tools::ResetGizmo(tools::GizmoOwner::Elements);
    dragging_ = false;
    open_ = false;
    state_.reset();
    setup_ = {};
    caddy_.Close();
    region_.Cancel();
    hovered_ = ~0u;
}

void BooleanTool::Apply(edit::EditSession& session) {
    if (!state_ || !edit::CanApply(*state_))
        return;
    session.EndHostGesture(state_.get());
    edit::ApplyBoolean(session, *state_);
    Close(&session);
}

void BooleanTool::Cancel(edit::EditSession& session) {
    if (state_ && state_->open) {
        session.EndHostGesture(state_.get());
        edit::CancelBoolean(session, *state_);
    }
    Close(&session);
}

void BooleanTool::StandDown(edit::EditSession* session) {
    if (!open_)
        return;
    // Leaving the level settles it, as it settles any open gesture.
    if (session && state_ && edit::CanApply(*state_))
        Apply(*session);
    else if (session)
        Cancel(*session);
    else
        Close(nullptr);
}

bool BooleanTool::Build(edit::EditSession& session, const tools::CameraProjection& camera,
                        std::span<const u8> pickable, bool blocked) {
    if (!open_)
        return false;
    camera_ = camera;
    // Settle applied it, or Undo cancelled it, without us.
    if (state_ && (!state_->open || session.HostToken() != state_.get())) {
        Close(&session);
        return false;
    }
    // The worker: land what it finished, start what is wanted.
    if (runningValid_ && running_.valid() &&
        running_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        geom::BooleanResult result = running_.get();
        runningValid_ = false;
        if (state_ && runningFor_ == state_.get())
            edit::ShowBoolean(session, *state_, std::move(result), runningSerial_);
    }
    if (state_ && state_->shownSerial != state_->serial && !runningValid_ && !dragging_) {
        const edit::BooleanJob job = edit::JobOf(session, *state_);
        runningSerial_ = job.serial;
        runningFor_ = state_.get();
        running_ = std::async(std::launch::async, [job]() { return edit::SolveBoolean(job); });
        runningValid_ = true;
    }

    Resync(session);
    const model::Actor* actor = ctx_.app.Playback().FocusActor();
    if (!actor)
        return false;
    const Matrix44f toRender =
        edit::DocumentToRender(actor->worldTransform, actor->worldScale, session.Document().space);
    if (!dragging_ && !region_.Pressing() && !blocked && WheelPopup::QuickRightClick()) {
        Cancel(session);
        return true;
    }
    const bool held = RunGizmo(session, toRender, blocked);
    if (!held)
        Pick(session, toRender, pickable, blocked);
    Draw(session, toRender);
    if (setup_.operands.empty() && !blocked && ImGui::IsMousePosValid()) {
        const ImVec2 at = ImGui::GetIO().MousePos;
        ImGui::GetForegroundDrawList()->AddText(ImVec2(at.x + 18.0f, at.y + 18.0f), IM_COL32(255, 255, 255, 230),
                                                T("edit.mesh.step.boolean_operands"));
    }
    if (open_)
        RunCaddy(session);
    return true;
}

void BooleanTool::Resync(edit::EditSession& session) {
    // The settings are the caddy's, the panel's and the ribbon's: a change to
    // what the result is worked out from asks for it again.
    edit::BooleanSetup next = setup_;
    Sync(next, session.ElementToolState());
    const bool resolve = !SameSettings(next, setup_);
    setup_.op = next.op;
    setup_.faces = next.faces;
    setup_.closeCut = next.closeCut;
    setup_.keepOperands = next.keepOperands;
    setup_.creaseAngle = next.creaseAngle;
    if (!state_)
        return;
    state_->setup.op = setup_.op;
    state_->setup.faces = setup_.faces;
    state_->setup.closeCut = setup_.closeCut;
    state_->setup.keepOperands = setup_.keepOperands;
    state_->setup.creaseAngle = setup_.creaseAngle;
    if (resolve)
        ++state_->serial;
}

void BooleanTool::Pick(edit::EditSession& session, const Matrix44f& toRender, std::span<const u8> pickable,
                       bool blocked) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    std::vector<u8> can(model.meshes.size(), 0);
    for (u32 m = 0; m < can.size() && m < pickable.size(); ++m)
        can[m] = pickable[m];
    // A target is not its own operand.
    for (const u32 t : setup_.targets)
        if (t < can.size())
            can[t] = 0;
    ImGuiIO& io = ImGui::GetIO();
    hovered_ = ~0u;
    if (!blocked && ImGui::IsMousePosValid()) {
        Vector3f origin;
        Vector3f direction;
        tools::ScreenToRay(camera_, io.MousePos, &origin, &direction);
        const edit::MeshHit hit = edit::PickMesh(model, toRender, origin, direction, can);
        if (hit.Hit())
            hovered_ = hit.mesh;
    }
    if (!region_.Pressing() && !blocked && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        region_.Press(io.MousePos);
    if (!region_.Pressing())
        return;
    const ui::DragSelect::Step step = region_.Track(io.MousePos, ImGui::IsMouseDown(ImGuiMouseButton_Left),
                                                    session.ElementToolState().lasso, ImGui::GetBackgroundDrawList());
    if (step != ui::DragSelect::Step::Click && step != ui::DragSelect::Step::Drag)
        return;
    std::vector<u32> caught;
    edit::SelectGesture gesture = edit::SelectGesture::Click;
    if (step == ui::DragSelect::Step::Drag) {
        // A crossing marquee that takes what is behind (the Fracture's pick).
        gesture = edit::SelectGesture::Drag;
        const std::vector<Vector2f> outline = ui::PixelsToNdc(
            region_.Polygon(), ImVec2(camera_.origin.x, camera_.origin.y), ImVec2(camera_.size.x, camera_.size.y));
        caught = edit::PickMeshesInPolygon(model, toRender, camera_.viewProj, outline, can);
    } else if (hovered_ != ~0u) {
        caught = {hovered_};
    } else {
        return; // a click on nothing keeps the operands
    }
    std::vector<u32> operands = setup_.operands;
    Combine(operands, edit::CombineOf(io.KeyCtrl, io.KeyShift, gesture), caught);
    if (operands != setup_.operands) {
        setup_.operands = std::move(operands);
        Reopen(session);
    }
}

bool BooleanTool::RunGizmo(edit::EditSession& session, const Matrix44f& toRender, bool blocked) {
    if (setup_.operands.empty())
        return false;
    // The operands' box, as they stand moved.
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    Vector3f low{0, 0, 0};
    Vector3f high{0, 0, 0};
    bool any = false;
    for (std::size_t i = 0; i < setup_.operands.size(); ++i) {
        const wem::Mesh* mesh = nullptr;
        if (state_) {
            for (std::size_t c = 0; c < state_->captured.size(); ++c)
                if (state_->captured[c].mesh == setup_.operands[i])
                    mesh = state_->inputs[c].get();
        } else if (setup_.operands[i] < model.meshes.size()) {
            mesh = &model.meshes[setup_.operands[i]];
        }
        if (!mesh)
            continue;
        for (const Vector3f& p : mesh->attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex)) {
            const Vector3f q = ::whiteout::transform_point(p, setup_.move);
            low = any ? Vector3f{std::min(low.x, q.x), std::min(low.y, q.y), std::min(low.z, q.z)} : q;
            high = any ? Vector3f{std::max(high.x, q.x), std::max(high.y, q.y), std::max(high.z, q.z)} : q;
            any = true;
        }
    }
    if (!any)
        return false;
    tools::GizmoFrame frame;
    frame.origin = ::whiteout::transform_point((low + high) * 0.5f, toRender);
    tools::GizmoOptions options;
    options.owner = tools::GizmoOwner::Elements;
    const edit::TransformTool tool = session.Gizmo().tool;
    options.mode = tool == edit::TransformTool::Rotate  ? tools::GizmoMode::Rotate
                   : tool == edit::TransformTool::Scale ? tools::GizmoMode::Scale
                                                        : tools::GizmoMode::Move;
    options.pixelRadius = ui::kGizmoRadius * 0.75f;
    options.dpiScale = ImGuiDpiScale();
    options.inputEnabled = !blocked && !region_.Pressing();
    const tools::GizmoResult result = tools::DrawGizmo(ImGui::GetBackgroundDrawList(), camera_, frame, options);
    if (result.began) {
        moveAtGrab_ = setup_.move;
        dragging_ = true;
    }
    if (result.changed || result.began) {
        // The total since the grab, in render space: into the document's and
        // after the move it was grabbed at.
        const Matrix44f toDocument = Matrix44f::inverse(toRender);
        setup_.move = moveAtGrab_ * (toRender * result.delta * toDocument);
        if (state_)
            state_->setup.move = setup_.move;
    }
    if (result.ended || (dragging_ && !result.dragging)) {
        dragging_ = false;
        if (state_)
            ++state_->serial; // worked out again on the release, never mid-drag
    }
    return result.hovered || result.dragging;
}

void BooleanTool::Draw(edit::EditSession& session, const Matrix44f& toRender) {
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const f32 dpi = ImGuiDpiScale();
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    std::size_t drawn = 0;
    const auto wire = [&](const wem::Mesh& mesh, const Matrix44f& move, ImU32 colour) {
        const geom::FaceSet& faces = mesh.faceSet();
        const auto positions = mesh.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        u32 base = 0;
        for (u32 f = 0; f < faces.faceCount() && drawn < kMostEdges; ++f) {
            const u32 n = faces.faceValence[f];
            for (u32 k = 0; k < n; ++k) {
                const u32 a = faces.cornerVertex[base + k];
                const u32 b = faces.cornerVertex[base + (k + 1) % n];
                if (a >= positions.size() || b >= positions.size() || a > b)
                    continue;
                ImVec2 p;
                ImVec2 q;
                if (tools::WorldToScreen(camera_, ::whiteout::transform_point(::whiteout::transform_point(positions[a], move), toRender), &p) &&
                    tools::WorldToScreen(camera_, ::whiteout::transform_point(::whiteout::transform_point(positions[b], move), toRender), &q)) {
                    dl->AddLine(p, q, colour, 1.0f * dpi);
                    ++drawn;
                }
            }
            base += n;
        }
    };
    // What cuts, where it now stands.
    for (const u32 o : setup_.operands) {
        const wem::Mesh* mesh = nullptr;
        if (state_) {
            for (std::size_t c = 0; c < state_->captured.size(); ++c)
                if (state_->captured[c].mesh == o)
                    mesh = state_->inputs[c].get();
        } else if (o < model.meshes.size()) {
            mesh = &model.meshes[o];
        }
        if (mesh)
            wire(*mesh, setup_.move, kOperand);
    }
    if (hovered_ != ~0u && hovered_ < model.meshes.size())
        wire(model.meshes[hovered_], Matrix44f::identity(), kOperandHover);
    // Where it cuts.
    if (state_ && state_->shown && state_->shown->ok()) {
        const std::vector<Vector3f>& lines = state_->shown->cutLines;
        for (std::size_t i = 0; i + 1 < lines.size() && drawn < kMostEdges * 2; i += 2) {
            ImVec2 p;
            ImVec2 q;
            if (tools::WorldToScreen(camera_, ::whiteout::transform_point(lines[i], toRender), &p) &&
                tools::WorldToScreen(camera_, ::whiteout::transform_point(lines[i + 1], toRender), &q)) {
                dl->AddLine(p, q, kCut, 2.0f * dpi);
                ++drawn;
            }
        }
    }
}

void BooleanTool::RunCaddy(edit::EditSession& session) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    if (placeCaddy_ || !caddy_.IsOpen()) {
        const ImVec2 at = ImGui::IsMousePosValid() ? ImGui::GetIO().MousePos : ImVec2(200.0f, 200.0f);
        caddy_.Open(edit::ToolId::Boolean, at, 60.0f);
        placeCaddy_ = false;
    }
    // What the lists' buttons asked, done once the box is drawn.
    enum class Act : u8 { None, RemoveTarget, RemoveOperand, ToOperands, ToTargets };
    Act act = Act::None;
    u32 actOn = 0;
    const auto rows = [&]() {
        ImGui::Spacing();
        const auto list = [&](const char* titleKey, const std::vector<u32>& meshes, bool targets) {
            ImGui::TextDisabled("%s", T(titleKey));
            if (meshes.empty()) {
                ImGui::TextDisabled("  %s", T("edit.mesh.tool.boolean.none"));
                return;
            }
            for (const u32 m : meshes) {
                ImGui::PushID(static_cast<int>(m) * 2 + (targets ? 1 : 0));
                ImGui::TextUnformatted(NameOf(model, m).c_str());
                ImGui::SameLine();
                // A target is never taken out down to none.
                const bool canRemove = !targets || meshes.size() > 1;
                ImGui::BeginDisabled(!canRemove);
                if (ImGui::SmallButton("x")) {
                    act = targets ? Act::RemoveTarget : Act::RemoveOperand;
                    actOn = m;
                }
                ImGui::EndDisabled();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("%s", T("edit.mesh.tool.boolean.remove.tip"));
                ImGui::SameLine();
                ImGui::BeginDisabled(targets && meshes.size() <= 1);
                if (ImGui::SmallButton(targets ? "v" : "^")) {
                    act = targets ? Act::ToOperands : Act::ToTargets;
                    actOn = m;
                }
                ImGui::EndDisabled();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("%s", T(targets ? "edit.mesh.tool.boolean.to_operands.tip"
                                                      : "edit.mesh.tool.boolean.to_targets.tip"));
                ImGui::PopID();
            }
        };
        list("edit.mesh.tool.boolean.targets", setup_.targets, true);
        list("edit.mesh.tool.boolean.operands", setup_.operands, false);
    };
    // The refusal, else what the result did.
    const char* refusal = state_ ? edit::BooleanRefusalKey(*state_) : nullptr;
    if (!refusal && setup_.operands.empty())
        refusal = "edit.mesh.step.boolean_operands";
    char note[256] = {};
    if (state_ && state_->shownSerial != state_->serial) {
        std::snprintf(note, sizeof(note), "%s", T("edit.mesh.tool.boolean.working"));
    } else if (state_ && state_->block == edit::BooleanBlock::Vertices) {
        std::snprintf(note, sizeof(note), T("edit.mesh.tool.boolean.vertices_count"),
                      static_cast<int>(state_->blockCount));
    } else if (state_ && state_->shown && state_->shown->ok()) {
        const geom::BooleanResult& r = *state_->shown;
        if (!r.met && state_->setup.op == geom::BooleanOp::Union)
            std::snprintf(note, sizeof(note), "%s", T("edit.mesh.tool.boolean.apart"));
        else if (r.nearOpening != 0)
            std::snprintf(note, sizeof(note), T("edit.mesh.tool.boolean.near_opening"),
                          static_cast<int>(r.cutFaces), static_cast<int>(r.nearOpening));
        else
            std::snprintf(note, sizeof(note), T("edit.mesh.tool.boolean.counts"), static_cast<int>(r.cutFaces),
                          static_cast<int>(r.patches));
    }
    edit::ElementTools& tools = session.ElementToolState();
    const ToolCaddy::Outcome outcome =
        caddy_.Build(edit::MeshLevel::Mesh, tools, {}, refusal, note[0] != 0 ? note : nullptr, rows);
    if (outcome.edit.Changed())
        Resync(session);
    if (act != Act::None) {
        const auto drop = [&](std::vector<u32>& from) { from.erase(std::remove(from.begin(), from.end(), actOn), from.end()); };
        switch (act) {
        case Act::RemoveTarget:
            drop(setup_.targets);
            break;
        case Act::RemoveOperand:
            drop(setup_.operands);
            break;
        case Act::ToOperands:
            drop(setup_.targets);
            setup_.operands.push_back(actOn);
            break;
        case Act::ToTargets:
            drop(setup_.operands);
            setup_.targets.push_back(actOn);
            break;
        case Act::None:
            break;
        }
        Reopen(session);
    }
    if (outcome.apply || outcome.repeat)
        Apply(session);
    else if (outcome.cancel)
        Cancel(session);
}

} // namespace whiteout::flakes

// The overlay's half of the shaping tools (edit/shape_tools.h,
// EDIT_MODE_MODELLING_DESIGN.md §5.9): what they ask of the view beyond a
// tool's usual steps. Their previews, handles and caddies are every amount
// tool's, in element_overlay.cpp.

#include "ui/services/element_overlay.h"

#include "app/viewer_app.h"
#include "documents/playback_controller.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/edit_space.h"
#include "edit/mesh_pick.h"
#include "edit/mesh_steps.h"
#include "edit/shape_tools.h"
#include "localization.h"
#include "renderer/model/model_instance.h"
#include "ui/services/mesh_wire.h"
#include "ui/ui_context.h"

#include <algorithm>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

std::string ConformOnto(const edit::EditSession& session, u32 mesh) {
    const auto& meshes = session.Document().models[session.ModelIndex()].meshes;
    if (mesh >= meshes.size())
        return {};
    const std::string name = meshes[mesh].name.empty() ? "#" + std::to_string(mesh) : meshes[mesh].name;
    return i18n::Formatted("app.label_value", i18n::tr("edit.mesh.conform.onto"), name.c_str());
}

void ElementOverlay::DissolveLoop() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    session->Settle();
    PutDownTool();
    refusal_ = nullptr;
    Show(edit::RunDissolveLoop(Scope(*session)));
}

u32* ElementOverlay::PassesOf(edit::EditSession& session, const edit::LiveGesture* open) const {
    edit::ShapeTools& shape = session.ElementToolState().shape;
    if (!open)
        return nullptr;
    return open->tool == edit::LiveTool::Relax     ? &shape.relaxPasses
           : open->tool == edit::LiveTool::SetFlow ? &shape.flowPasses
                                                   : nullptr;
}

void ElementOverlay::StepBack(edit::EditSession& session) {
    (void)session;
    // The tool goes by the draft, which a cancelled preview leaves standing.
    const edit::ToolId tool = draft_.tool;
    CancelGesture();
    if (StepsAskAgain(tool) && edit::Back(draft_) == edit::MeshBack::Step)
        stepping_ = true;
}

// ---- Conform's mesh --------------------------------------------------------------

std::vector<u8> ElementOverlay::ConformMeshes(edit::EditSession& session) {
    // Every mesh in sight, the Mesh level's picks or not: they narrow what is
    // worked on, and this one is not.
    std::vector<u8> can = PickableAt(session);
    for (const u32 m : edit::SelectedMeshes(Scope(session), session.Level()))
        if (m < can.size())
            can[m] = 0;
    const auto& meshes = session.Document().models[session.ModelIndex()].meshes;
    for (u32 m = 0; m < can.size() && m < meshes.size(); ++m)
        if (meshes[m].faceSet().faceCount() == 0)
            can[m] = 0;
    return can;
}

bool ElementOverlay::AnswerConformMesh(edit::EditSession& session) {
    if (draft_.tool != edit::ToolId::Conform || edit::Done(draft_) ||
        edit::StepAt(draft_) != edit::MeshStep::Second)
        return true;
    const std::vector<u8> can = ConformMeshes(session);
    const auto first = std::find_if(can.begin(), can.end(), [](u8 c) { return c != 0; });
    if (first == can.end()) {
        StopSteps();
        Show({.viewer = edit::ViewerRefusal::NeedsSurface});
        return false;
    }
    if (std::find_if(first + 1, can.end(), [](u8 c) { return c != 0; }) == can.end()) {
        session.ElementToolState().shape.conformTarget = static_cast<u32>(first - can.begin());
        edit::Advance(draft_);
    }
    return true;
}

bool ElementOverlay::RunMeshPick(ImDrawList* dl, edit::EditSession& session, bool blocked) {
    hovered_ = {};
    measureReadout_.clear();
    const renderer::model::Actor* actor = ctx_.app.Playback().FocusActor();
    if (blocked || !actor || !ImGui::IsMousePosValid())
        return true;
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const Matrix44f toRender =
        edit::DocumentToRender(actor->worldTransform, actor->worldScale, session.Document().space);
    Vector3f origin{0, 0, 0};
    Vector3f direction{0, 0, 1};
    tools::ScreenToRay(camera_, ImGui::GetIO().MousePos, &origin, &direction);
    const edit::MeshHit hit = edit::PickMesh(model, toRender, origin, direction, ConformMeshes(session));
    if (!hit.Hit())
        return true;
    usize drawn = 0;
    DrawMeshWire(dl, camera_, model.meshes[hit.mesh], toRender, kWireHover, drawn);
    measureReadout_ = ConformOnto(session, hit.mesh);
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        session.ElementToolState().shape.conformTarget = hit.mesh;
        CloseStep(session);
    }
    return true;
}

} // namespace whiteout::flakes

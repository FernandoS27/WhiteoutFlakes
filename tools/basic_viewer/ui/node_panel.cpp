#include "ui/node_panel.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "ui/ui_context.h"
#include "ui/ui_metrics.h"

#include <imgui.h>

namespace whiteout::flakes {

NodeInspector::NodeInspector(UiContext& ctx) : ctx_(ctx) {}

void NodeInspector::Build() {
    ViewerApp& app = ctx_.app;
    const DocumentState& state = app.Documents().ActiveState();
    if (state.mode != ViewerMode::Edit || state.workspace != Workspace::Nodes)
        return;
    edit::EditSession* session = app.Edit().Session();
    if (!session)
        return;

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const f32 tabStripH = ImGui::GetFrameHeight() + ui::kStripPadding;
    const f32 top = ui::RibbonMetrics().topH + (app.Documents().Count() > 0 ? tabStripH : 0.0f);
    const ImVec2 pos(vp->WorkPos.x + vp->WorkSize.x - ui::kNodePanelWidth, vp->WorkPos.y + top);
    const ImVec2 size(ui::kNodePanelWidth, vp->WorkSize.y - top);

    ImGui::SetNextWindowPos(pos);
    ImGui::SetNextWindowSize(size);
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                                        ImGuiWindowFlags_NoCollapse |
                                        ImGuiWindowFlags_NoSavedSettings |
                                        ImGuiWindowFlags_NoBringToFrontOnFocus;
    if (ImGui::Begin(i18n::tr("edit.panel.title"), nullptr, kFlags))
        BuildBody(*session);
    ImGui::End();
}

// The forms land here (§16, P6). Left blank by instruction, with the session
// already in hand: the eventual per-kind fields read and write the document
// directly and journal through `EditSession::Commit`, so an edit typed into a
// field is indistinguishable from one dragged out of a gizmo.
void NodeInspector::BuildBody(edit::EditSession& session) {
    (void)session;
}

} // namespace whiteout::flakes

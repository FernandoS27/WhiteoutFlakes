#include "ui/skin_panel.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/skin_view.h"
#include "localization.h"
#include "renderer/core/weight_colour.h"
#include "ui/skin_overlay.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"

#include "imgui_ribbon.h"

#include <imgui.h>

#include <whiteout/models/wem/model.h>

#include <cstring>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;
namespace core = renderer::core;

namespace {

const char* T(const char* key) {
    return i18n::tr(key);
}

/// `WeightColour`'s packed r | g<<8 | b<<16 as ImGui reads a colour.
ImU32 SwatchOf(i32 node) {
    const u32 packed = core::WeightColour(node);
    return IM_COL32(packed & 0xFFu, (packed >> 8) & 0xFFu, (packed >> 16) & 0xFFu, 255);
}

/// A row is shown when it can take weight: a Bone, or a node some vertex
/// already names (§5.2).
bool TakesWeight(const wem::Model& model, u32 node, std::span<const u32> pointsPerBone) {
    if (node < model.nodes.nodes.size() && model.nodes.nodes[node].kind == wem::NodeKind::Bone)
        return true;
    return node < pointsPerBone.size() && pointsPerBone[node] != 0;
}

} // namespace

void SkinPanel::SelectForShot(u32 mesh, std::vector<u32> vertices) {
    overlay_.SelectVertices(mesh, vertices);
}

void SkinPanel::Build() {
    ViewerApp& app = ctx_.app;
    const DocumentState& state = app.Documents().ActiveState();
    edit::EditSession* session = app.Edit().Session();
    if (state.mode != ViewerMode::Edit || state.workspace != Workspace::Skin || !session)
        return;

    // The Nodes inspector's frame, exactly: no two panels are ever up together.
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const f32 top = ui::ChromeTop(app);
    ImGui::SetNextWindowPos(
        ImVec2(vp->WorkPos.x + vp->WorkSize.x - ui::kNodePanelWidth, vp->WorkPos.y + top));
    ImGui::SetNextWindowSize(ImVec2(ui::kNodePanelWidth, vp->WorkSize.y - top));
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                                        ImGuiWindowFlags_NoCollapse |
                                        ImGuiWindowFlags_NoSavedSettings |
                                        ImGuiWindowFlags_NoBringToFrontOnFocus;
    if (ImGui::Begin(T("ribbon.mode.skin"), nullptr, kFlags)) {
        BuildBones();
        BuildWeights();
        BuildStatus();
        BuildProblems();
    }
    ImGui::End();
}

// ---- The bone list (§5.2) ------------------------------------------------------

void SkinPanel::BuildBones() {
    ViewerApp& app = ctx_.app;
    edit::EditSession* session = app.Edit().Session();
    const wem::Model& model = session->Document().models[session->ModelIndex()];
    const std::span<const u32> counts = overlay_.Frame().pointsPerBone;

    ImGui::SeparatorText(T("skin.panel.bones"));
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("##bonefilter", T("skin.panel.filter"), filter_, sizeof(filter_));

    // The shots have no pointer: the row they name becomes the primary here.
    if (shotBone_ != ~0u) {
        session->SetPrimaryBone(shotBone_);
        shotBone_ = ~0u;
    }

    u32 shown = 0;
    const f32 rowHeight = ImGui::GetTextLineHeightWithSpacing();
    if (ImGui::BeginChild("##bones", ImVec2(0.0f, rowHeight * 9.0f), ImGuiChildFlags_Borders)) {
        for (u32 n = 0; n < model.nodes.nodes.size(); ++n) {
            if (!TakesWeight(model, n, counts))
                continue;
            const std::string& name = model.nodes.nodes[n].name;
            if (filter_[0] != '\0' && name.find(filter_) == std::string::npos)
                continue;
            ++shown;
            ImGui::PushID(static_cast<i32>(n));
            // The swatch is `WeightColour`'s, the same function the overlay's
            // slot table is filled from, so the view and the list agree (§4.2).
            const ImVec2 at = ImGui::GetCursorScreenPos();
            const f32 side = ImGui::GetTextLineHeight() * 0.72f;
            const f32 pad = (ImGui::GetTextLineHeight() - side) * 0.5f;
            ImGui::GetWindowDrawList()->AddRectFilled(
                ImVec2(at.x, at.y + pad), ImVec2(at.x + side, at.y + pad + side),
                SwatchOf(static_cast<i32>(n)), 2.0f);
            ImGui::Dummy(ImVec2(side + ImGui::GetStyle().ItemInnerSpacing.x, 0.0f));
            ImGui::SameLine();
            const bool primary = session->PrimaryBone() == n;
            if (ImGui::Selectable(name.empty() ? "##unnamed" : name.c_str(), primary,
                                  ImGuiSelectableFlags_AllowOverlap))
                session->SetPrimaryBone(n);
            // The count on the right: how many points it moves, and before it
            // the lock (§5.2). A locked bone's weight never moves, whatever a
            // command asks of it, so it is on the row the command names.
            const u32 points = n < counts.size() ? counts[n] : 0;
            char right[32];
            std::snprintf(right, sizeof(right), "%u", points);
            const f32 width = ImGui::CalcTextSize(right).x;
            const bool locked = model.nodes.nodes[n].skin.locked;
            const char* lock = T(locked ? "skin.panel.locked" : "skin.panel.unlocked");
            const f32 lockWidth = ImGui::CalcTextSize(lock).x + ImGui::GetStyle().FramePadding.x * 2.0f;
            ImGui::SameLine(ImGui::GetContentRegionAvail().x - width - lockWidth -
                            ImGui::GetStyle().ItemSpacing.x);
            if (ImGui::SmallButton(lock))
                overlay_.ToggleBoneLock(n);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", T("skin.panel.lock.tip"));
            ImGui::SameLine(ImGui::GetContentRegionAvail().x - width);
            if (points == 0)
                ImGui::TextDisabled("%s", right);
            else
                ImGui::TextUnformatted(right);
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
    if (shown == 0)
        ImGui::TextDisabled("%s", T("skin.panel.empty"));
}

// ---- The weight table (§5.3) ---------------------------------------------------

void SkinPanel::BuildWeights() {
    ViewerApp& app = ctx_.app;
    edit::EditSession* session = app.Edit().Session();
    const wem::Model& model = session->Document().models[session->ModelIndex()];
    const edit::SkinSelection& picks = session->SkinPicks();

    ImGui::SeparatorText(T("skin.panel.weights"));
    if (picks.Empty()) {
        // With nothing selected the table is one sentence (§5.3).
        ImGui::TextDisabled("%s", T("skin.panel.noselection"));
        return;
    }
    const std::span<const wem::skinning::PointTable> points = session->AllPoints();
    ImGui::TextDisabled(T("skin.panel.selected"),
                        static_cast<u32>(edit::SelectedPointCount(picks, points)),
                        picks.MeshCount());

    // The scope half of every row's check, asked once (§6.2).
    edit::SkinOpRequest scope;
    scope.op = edit::SkinOp::Set;
    const u32 writable = edit::WritableSkinPoints(model, picks, points, scope);

    const std::vector<edit::SkinWeightRow> rows =
        edit::SkinWeightRows(model, picks, overlay_.Frame().written, points);
    if (rows.empty()) {
        ImGui::TextDisabled("%s", T("skin.panel.noweights"));
        return;
    }
    for (const edit::SkinWeightRow& row : rows) {
        ImGui::PushID(static_cast<i32>(row.node));
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const f32 side = ImGui::GetTextLineHeight() * 0.72f;
        const f32 pad = (ImGui::GetTextLineHeight() - side) * 0.5f;
        ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(at.x, at.y + pad),
                                                  ImVec2(at.x + side, at.y + pad + side),
                                                  SwatchOf(static_cast<i32>(row.node)), 2.0f);
        ImGui::Dummy(ImVec2(side + ImGui::GetStyle().ItemInnerSpacing.x, 0.0f));
        ImGui::SameLine();
        const char* name = row.node < model.nodes.nodes.size()
                               ? model.nodes.nodes[row.node].name.c_str()
                               : "";
        ImGui::TextUnformatted(name);
        ImGui::SameLine(ImGui::GetContentRegionAvail().x * 0.45f);
        // The value, or "mixed" where the selected points disagree, with the
        // range in the tooltip rather than as a second bar (§5.3).
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.55f);
        char label[64];
        if (row.mixed)
            std::snprintf(label, sizeof(label), "%s", T("skin.panel.mixed"));
        else if (row.differs)
            std::snprintf(label, sizeof(label), T("skin.panel.changed"),
                          static_cast<double>(row.value), static_cast<double>(row.written));
        else
            std::snprintf(label, sizeof(label), "%.2f", static_cast<double>(row.value));
        f32 value = row.value;

        // Editable, as Node's forms are: the drag writes the document every
        // frame and shows it through the live skin, and the release commits one
        // entry (§5.3, §13.1). A bone the algebra may not write is read-only
        // rather than a slider that moves and does nothing.
        edit::SkinOpRequest probe;
        probe.op = edit::SkinOp::Set;
        probe.bone = row.node;
        probe.value = value;
        // The BONE half only: the scope half is the same answer for every row
        // and walks every selected vertex of every mesh, so asking it once per
        // row per frame would cost twenty walks a frame for nothing.
        const edit::SkinRefusal refusal = overlay_.CanRunOnBone(probe);
        const bool ok = refusal == edit::SkinRefusal::None && writable > 0;
        ImGui::BeginDisabled(!ok);
        const bool moved = ImGui::SliderFloat("##weight", &value, 0.0f, 1.0f, label);
        if (ImGui::IsItemActivated())
            overlay_.BeginWeightGesture();
        if (moved && ok)
            overlay_.WriteWeight(row.node, value);
        if (ImGui::IsItemDeactivated())
            overlay_.EndWeightGesture();
        ImGui::EndDisabled();
        if (!ok && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip("%s", T(edit::SkinRefusalKey(
                                       refusal != edit::SkinRefusal::None
                                           ? refusal
                                           : edit::SkinRefusal::AllLocked)));
        }
        if (ImGui::IsItemHovered()) {
            if (row.mixed)
                ImGui::SetTooltip(T("skin.panel.range"), static_cast<double>(row.low),
                                  static_cast<double>(row.high), row.points);
            else if (row.differs)
                ImGui::SetTooltip(T("skin.panel.written"), static_cast<double>(row.written));
        }
        ImGui::PopID();
    }
}

void SkinPanel::BuildStatus() {
    const wem::skinning::SkinResult& result = overlay_.LastResult();
    if (result.changed == 0 && result.locked == 0 && result.refused == 0)
        return;
    // What the last command did, in the panel rather than in a toast: a count
    // of refused points is the one way §6.1's last case is ever seen.
    ImGui::TextDisabled(T("skin.status"), result.changed, result.locked, result.refused);
}

// ---- Problems (§5.4) -----------------------------------------------------------

void SkinPanel::BuildProblems() {
    const edit::SkinProblems& problems = overlay_.Frame().problems;
    ImGui::SeparatorText(T("skin.panel.problems"));
    if (!problems.Any()) {
        ImGui::TextDisabled("%s", T("skin.panel.noproblems"));
        return;
    }
    // One button per kind, each selecting its points: the count IS the button
    // (§4.2). The order is the enum's, which is §4.2's.
    static constexpr const char* kKinds[edit::kSkinProblemKinds] = {
        "skin.problem.unskinned",      "skin.problem.unnormalised",
        "skin.problem.overlimit",      "skin.problem.nonbone",
        "skin.problem.writtendiffers", "skin.problem.disagrees",
    };
    for (u32 k = 0; k < edit::kSkinProblemKinds; ++k) {
        if (problems.points[k] == 0)
            continue;
        char label[96];
        std::snprintf(label, sizeof(label), T(kKinds[k]), problems.points[k]);
        if (ImGui::Button(label))
            overlay_.SelectProblem(edit::SkinProblemBit(k));
    }
}

} // namespace whiteout::flakes

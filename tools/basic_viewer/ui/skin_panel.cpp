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

#include <string>

#include <cstdio>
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
        BuildStress();
        BuildClassic();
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

    // A row per BONE: a whole-model selection names every bone of the rig, and
    // an unbounded list would push Problems, the stress rows and the Classic
    // section off the panel where nothing can reach them (§5.1). The table gets
    // a third of what is left and scrolls inside it.
    const f32 tableHeight = std::max(ImGui::GetContentRegionAvail().y * 0.34f,
                                     ImGui::GetTextLineHeightWithSpacing() * 4.0f);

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
    ImGui::BeginChild("##skin.weights", ImVec2(0.0f, tableHeight), ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoSavedSettings);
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
    ImGui::EndChild();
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
        "skin.problem.classicmerged",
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

// ---- The stress test's findings (§11.3) -----------------------------------------

void SkinPanel::BuildStress() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const edit::StressState& stress = session->PoseStrip().stress;
    if (!stress.running && stress.rows.empty())
        return;
    const wem::Model& mdl = session->Document().models[session->ModelIndex()];
    ImGui::SeparatorText(T("skin.panel.stress"));
    if (stress.running) {
        ImGui::Text(T("skin.panel.stress.running"), static_cast<int>(stress.at + 1),
                    static_cast<int>(stress.bones.size()));
    }
    if (stress.rows.empty()) {
        if (!stress.running)
            ImGui::TextDisabled("%s", T("skin.panel.stress.clean"));
        return;
    }
    // Worst first, and a click is the point of the row: it puts the bone back
    // where it tore and selects what tore.
    for (usize row = 0; row < stress.rows.size(); ++row) {
        const edit::StressRow& found = stress.rows[row];
        const char* name = found.bone < mdl.nodes.size() ? mdl.nodes.nodes[found.bone].name.c_str()
                                                         : "?";
        char label[160];
        std::snprintf(label, sizeof(label), T("skin.panel.stress.row"), name,
                      static_cast<double>(found.stretch * 100.0f));
        ImGui::PushID(static_cast<i32>(row));
        if (ImGui::Selectable(label))
            overlay_.RecallStressRow(row);
        // The classic column, while that file is shown (§11.3, §12.6).
        if (found.classic > 0.0f) {
            ImGui::SameLine();
            ImGui::TextDisabled(T("skin.panel.stress.classic"),
                                static_cast<double>(found.classic));
        }
        ImGui::PopID();
    }
}

// ---- The classic file (§12.6) ----------------------------------------------------

void SkinPanel::BuildClassic() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || !overlay_.ClassicOffered())
        return;
    const wem::Model& mdl = session->Document().models[session->ModelIndex()];
    const edit::ClassicSummary summary = edit::SummariseClassic(mdl, overlay_.Frame().Classic());
    ImGui::SeparatorText(T("skin.panel.classic"));
    if (!summary.Any()) {
        ImGui::TextDisabled("%s", T("skin.panel.classic.none"));
        return;
    }

    // Groups: the fullest geosets, against the 256 a `GNDX` byte holds.
    std::string groups;
    for (usize g = 0; g < summary.groups.size() && g < 4; ++g) {
        if (!groups.empty())
            groups += ", ";
        groups += std::to_string(summary.groups[g]);
    }
    ImGui::Text(T("skin.panel.classic.groups"), groups.c_str());
    if (summary.overflowing != 0)
        ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.35f, 1.0f), T("skin.panel.classic.overflow"),
                           summary.overflowing);
    ImGui::Text(T("skin.panel.classic.snapped"), summary.snapped);

    const auto row = [&](const char* key, u32 count, SkinOverlay::ClassicSet which) {
        char label[96];
        std::snprintf(label, sizeof(label), T(key), count);
        ImGui::BeginDisabled(count == 0);
        if (ImGui::Button(label))
            overlay_.SelectClassic(which, tolerance_);
        ImGui::EndDisabled();
    };
    row("skin.panel.classic.merged", summary.merged, SkinOverlay::ClassicSet::Merged);
    row("skin.panel.classic.pinned", summary.pinned, SkinOverlay::ClassicSet::Pinned);

    // The tolerance measures POSITION, not weights: a 0.8/0.2 point snapped to
    // rigid is invisible where its two bones never move apart (§12.6).
    if (tolerance_ <= 0.0f)
        tolerance_ = edit::DefaultClassicTolerance(mdl);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
    ImGui::DragFloat(T("skin.panel.classic.tolerance"), &tolerance_, 0.001f, 0.0f, 0.0f, "%.4f");
    const bool posed = !session->PoseStrip().AtRest();
    ImGui::BeginDisabled(!posed);
    if (ImGui::Button(T("skin.panel.classic.measure")))
        overlay_.SelectClassic(SkinOverlay::ClassicSet::Tolerance, tolerance_);
    ImGui::EndDisabled();
    if (!posed)
        ImGui::TextDisabled("%s", T("skin.panel.classic.atrest"));

    // The pin, and Quantize (§12.6).
    ImGui::Separator();
    const bool any = !session->SkinPicks().Empty();
    ImGui::BeginDisabled(!any);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 10.0f);
    if (ImGui::BeginCombo(T("skin.panel.classic.pin"), T("skin.panel.classic.pin.automatic"))) {
        // Automatic, then 1..4: four is the tools' limit (§6.3). Each entry
        // previews the group it would give the primary point.
        if (ImGui::Selectable(T("skin.panel.classic.pin.automatic")))
            overlay_.SetClassicPin(0);
        for (u16 k = 1; k <= 4; ++k) {
            const std::string preview = overlay_.ClassicPinPreview(k);
            char label[160];
            std::snprintf(label, sizeof(label), "%u: %s", static_cast<unsigned>(k),
                          preview.c_str());
            if (ImGui::Selectable(label))
                overlay_.SetClassicPin(k);
        }
        ImGui::EndCombo();
    }
    if (ImGui::Button(T("skin.panel.classic.quantize")))
        overlay_.Quantize();
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        // In a document that also carries Reforged, Quantize flattens THOSE
        // weights too: it writes the document, not a second file (§12.6).
        ImGui::SetTooltip("%s", T(session->Document().carries(wem::ProfileId::Wc3Reforged)
                                      ? "skin.panel.classic.quantize.both"
                                      : "skin.panel.classic.quantize.tip"));
    }
}

} // namespace whiteout::flakes

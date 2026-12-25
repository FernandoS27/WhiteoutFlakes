// The Mesh panel's Topology, Retopology and Level of Detail sections.

#include "ui/workspaces/mesh/mesh_panel.h"

#include "app/viewer_app.h"
#include "edit/drawn_file.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/live_symmetry.h"
#include "edit/profile_edits.h"
#include "export/lod_simplify.h"
#include "export/retopo_quantize.h"
#include "io/wem/wem_profiles.h"
#include "localization.h"
#include "number_fields.h"
#include "ui/form_kit.h"
#include "ui/hotkeys.h"
#include "ui/pick_lists.h"
#include "ui/services/curve_editor.h"
#include "ui/services/element_overlay.h"
#include "ui/services/mesh_overlay.h"
#include "ui/shown.h"
#include "ui/text_layout.h"
#include "ui/tool_caddy.h"
#include "ui/widgets.h"
#include "ui/workspaces/mesh/mesh_panel_shared.h"

#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

using form_kit::T;
using mesh_ui::Tip;
using mesh_ui::Triangles;

} // namespace

void MeshPanel::BuildTopologySection(edit::EditSession& session) {
    if (!ui::Section("edit.mesh.section.topology", ui::Icon::TriMesh))
        return;
    edit::ElementTools& tools = session.ElementToolState();
    const edit::LiveGesture* live = session.Live();
    const bool joining = live && live->tool == edit::LiveTool::ToQuads;
    const bool polygon = session.Level() == edit::MeshLevel::Polygon;
    ImGui::BeginDisabled(ctx_.app.Edit().LodPreviewing());
    ImGui::PushID("topology");
    // To Quads: the counts line re-plans on a copy while a slider moves, and
    // an open join re-plans when one is let go (§5.4).
    ImGui::TextUnformatted(T("edit.mesh.tool.to_quads"));
    const ToolFieldEdit joinEdit =
        BuildToolFields(edit::FieldsOf(edit::ToolId::ToQuads, session.Level(), tools), tools, AmountRange{});
    const bool released = joinEdit.released;
    // A hand on the angle is asking WHICH edges join, so light them (UX §7.5).
    if (joinEdit.hovered)
        elements_.AskDissolvePreview(edit::ToolId::ToQuads);
    const auto countsLine = [](const char* key, const ElementOverlay::ShownCount& counts) {
        char line[128];
        if (counts)
            i18n::Format(line, sizeof(line), key, static_cast<int>(counts->joined), static_cast<int>(counts->of));
        const ui::StaleDim dim(counts && counts.late);
        ImGui::TextDisabled("%s", counts ? line : ui::Awaited(counts.late));
    };
    if (!joining) {
        countsLine("edit.mesh.tool.joined", elements_.JoinCounts());
        if (ImGui::Button(T("edit.mesh.tool.to_quads")))
            elements_.ToQuads();
        Tip("edit.mesh.tool.to_quads.tip", MeshToolHotkey(edit::ToolId::ToQuads, edit::MeshLevel::Mesh));
    } else {
        if (released)
            elements_.ToQuads();
        if (ImGui::Button(T("edit.mesh.tool.apply")))
            elements_.ApplyGesture();
        Tip(nullptr, hotkeys::Hotkey::Apply);
        ImGui::SameLine();
        if (ImGui::Button(T("edit.mesh.tool.cancel")))
            elements_.CancelGesture();
        Tip(nullptr, hotkeys::Hotkey::Cancel);
    }
    ImGui::Separator();
    // To Polygons, Retriangulate and Triangulate: presses. Its own id, since
    // both tools have a Flagged edges of their own.
    ImGui::PushID("dissolve");
    ImGui::TextUnformatted(T("edit.mesh.tool.to_polygons"));
    if (BuildToolFields(edit::FieldsOf(edit::ToolId::ToPolygons, session.Level(), tools), tools,
                        AmountRange{})
            .hovered)
        elements_.AskDissolvePreview(edit::ToolId::ToPolygons);
    ImGui::BeginDisabled(joining);
    countsLine("edit.mesh.tool.dissolved", elements_.DissolveCounts());
    if (ImGui::Button(T("edit.mesh.tool.to_polygons")))
        elements_.ToPolygons();
    Tip("edit.mesh.tool.to_polygons.tip", hotkeys::Hotkey::ToPolygons);
    if (ImGui::Button(T("edit.mesh.tool.retriangulate")))
        elements_.Retriangulate();
    Tip("edit.mesh.tool.retriangulate.tip", hotkeys::Hotkey::Retriangulate);
    if (polygon) {
        ImGui::SameLine();
        if (ImGui::Button(T("edit.mesh.tool.triangulate")))
            elements_.Triangulate();
        Tip("edit.mesh.tool.triangulate.tip", hotkeys::Hotkey::Triangulate);
    }
    ImGui::EndDisabled();
    ImGui::PopID();
    ImGui::Separator();
    BuildRetopology(tools, joining);
    if (const std::string refusal = elements_.Refusal();
        !refusal.empty() && session.Level() == edit::MeshLevel::Mesh)
        ui::WrappedText(refusal.c_str());
    ImGui::PopID();
    ImGui::EndDisabled();
}

void MeshPanel::BuildRetopology(edit::ElementTools& tools, bool joining) {
    // Retopologize (EDIT_MODE_RETOPOLOGY_DESIGN.md §3): a run on a task, so the
    // fields are read when it starts and the line says how the last one went.
    ImGui::PushID("retopo");
    ImGui::TextUnformatted(T("edit.mesh.tool.retopologize"));
    const char* methods[] = {T("edit.mesh.retopo.method.field"), T("edit.mesh.retopo.method.layout")};
    int method = tools.retopoLayout ? 1 : 0;
    if (ImGui::Combo(T("edit.mesh.retopo.method"), &method, methods, 2))
        tools.retopoLayout = method == 1;
    Tip("edit.mesh.retopo.method.tip");
    const u32 triangles = elements_.RetopoTriangles();
    int target = static_cast<int>(edit::RetopoTarget(tools, triangles));
    if (ui::DragInt(T("edit.mesh.retopo.target"), &target, 4.0f, 1, 1000000, "%d", ImGuiSliderFlags_AlwaysClamp))
        tools.retopoQuads = static_cast<u32>(std::max(1, target));
    Tip("edit.mesh.retopo.target.tip");
    char line[192];
    std::snprintf(line, sizeof(line), T("edit.mesh.retopo.source"), static_cast<int>(triangles));
    ImGui::TextDisabled("%s", line);
    const struct {
        const char* key;
        u32 quads;
    } presets[] = {{"edit.mesh.retopo.half", triangles / 2}, {"edit.mesh.retopo.same", triangles},
                   {"edit.mesh.retopo.double", triangles * 2}};
    for (const auto& preset : presets) {
        if (&preset != presets)
            ImGui::SameLine();
        if (ImGui::SmallButton(T(preset.key)))
            tools.retopoQuads = std::max<u32>(1, preset.quads);
    }
    // The adaptive size and the collapse are the layout's alone.
    ImGui::BeginDisabled(!tools.retopoLayout);
    ui::SliderFloat(T("edit.mesh.retopo.adaptive"), &tools.retopoAdaptivity, 0.0f, 1.0f, "%.2f");
    Tip(tools.retopoLayout ? "edit.mesh.retopo.adaptive.tip" : "edit.mesh.retopo.layout_only");
    ImGui::EndDisabled();
    ImGui::Checkbox(T("edit.mesh.retopo.sharp"), &tools.retopoSharp);
    Tip("edit.mesh.retopo.sharp.tip");
    ImGui::Checkbox(T("edit.mesh.retopo.seams"), &tools.retopoSeams);
    Tip("edit.mesh.retopo.seams.tip");
    ImGui::BeginDisabled(!tools.retopoLayout);
    ImGui::Checkbox(T("edit.mesh.retopo.collapse"), &tools.retopoCollapse);
    Tip(tools.retopoLayout ? "edit.mesh.retopo.collapse.tip" : "edit.mesh.retopo.layout_only");
    ImGui::EndDisabled();
    ImGui::BeginDisabled(joining || elements_.Retopologizing() || triangles == 0);
    if (ImGui::Button(T("edit.mesh.tool.retopologize")))
        elements_.Retopologize();
    Tip("edit.mesh.tool.retopologize.tip", hotkeys::Hotkey::Retopologize);
    ImGui::EndDisabled();
    if (!RetopoQuantizerAvailable())
        ImGui::TextDisabled("%s", T("edit.mesh.retopo.coarse"));

    using Outcome = ElementOverlay::RetopoStatus::Outcome;
    const ElementOverlay::RetopoStatus& status = elements_.LastRetopo();
    const edit::RetopoSummary& summary = status.summary;
    switch (status.outcome) {
    case Outcome::Written:
        i18n::Format(line, sizeof(line), "edit.mesh.retopo.done", static_cast<int>(summary.quads),
                     static_cast<int>(summary.otherFaces), static_cast<int>(summary.irregular),
                     status.seconds);
        ui::WrappedText(line);
        // Too small for a quad apart from those no try could rebuild whole.
        if (summary.piecesKept > summary.piecesBroken) {
            std::snprintf(line, sizeof(line), T("edit.mesh.retopo.kept"),
                          static_cast<int>(summary.piecesKept - summary.piecesBroken));
            ui::WrappedText(line);
        }
        if (summary.piecesBroken > 0) {
            std::snprintf(line, sizeof(line), T("edit.mesh.retopo.kept_broken"), static_cast<int>(summary.piecesBroken));
            ui::WrappedText(line);
        }
        if (summary.fellBack > 0) {
            std::snprintf(line, sizeof(line), T("edit.mesh.retopo.fell_back"), static_cast<int>(summary.fellBack));
            ui::WrappedText(line);
        }
        // Well over what was asked: the layout's own floor is why.
        if (summary.quads + summary.otherFaces > edit::RetopoTarget(tools, triangles) * 5 / 4 &&
            summary.floor > edit::RetopoTarget(tools, triangles)) {
            std::snprintf(line, sizeof(line), T("edit.mesh.retopo.floor"), static_cast<int>(summary.floor));
            ui::WrappedText(line);
        }
        if (summary.failed > 0) {
            std::snprintf(line, sizeof(line), T("edit.mesh.retopo.some_failed"), static_cast<int>(summary.failed));
            ui::WrappedText(line);
        }
        break;
    case Outcome::Cancelled:
        ui::WrappedText(T("edit.mesh.retopo.cancelled"));
        break;
    case Outcome::Stale:
        ui::WrappedText(T("edit.mesh.retopo.stale"));
        break;
    case Outcome::Failed:
        ui::WrappedText(T(summary.failure == edit::retopo::RetopoReport::Failure::NotManifold
                              ? "edit.mesh.retopo.failed.manifold"
                              : "edit.mesh.retopo.failed"));
        break;
    case Outcome::None:
        break;
    }
    ImGui::PopID();
}

// ---- Levels of detail (EDIT_MODE_MODELLING_DESIGN.md §5.5, §8.2) --------------------

void MeshPanel::BuildLodSection(edit::EditSession& session) {
    // An `.m3` export writes no ladder (EDIT_MODE_SC2_PROFILE_PLAN.md S3.5).
    if (!edit::WritesLevelLadder(session.DrawnProfile()))
        return;
    if (lodsShot_)
        ImGui::SetNextItemOpen(true);
    if (!ui::Section("edit.mesh.section.lods", ui::Icon::Lods, false))
        return;
    wem::Document& document = session.Document();
    const u32 m = session.ModelIndex();
    if (m >= document.models.size())
        return;
    wem::LodExport& held = document.models[m].lodExport;
    const bool classic = io::MdxVersionForWemProfile(session.DrawnProfile()) <= 800;
    const bool simplifier = LodSimplifierAvailable();

    ImGui::BeginDisabled(classic || !simplifier);
    wem::LodExport next = held;
    if (ImGui::Checkbox(T("edit.mesh.lods.generate"), &next.generate))
        session.Commit(edit::SetLodExport(document, m, next));
    Tip("edit.mesh.lods.generate.tip");
    ImGui::BeginDisabled(!held.generate);
    for (u32 level = 1; level <= 3; ++level) {
        char label[96];
        std::snprintf(label, sizeof(label), T("edit.mesh.lods.ratio"), static_cast<int>(level));
        f32 percent = held.ratios[level - 1] * 100.0f;
        ImGui::PushID(static_cast<int>(level));
        // A drag writes live and is one entry when it ends (§6.5).
        const bool moved = ui::SliderFloat(label, &percent, 1.0f, 100.0f, "%.0f%%",
                                           ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::IsItemActivated())
            lodBefore_ = held;
        if (moved) {
            held.ratios[level - 1] = percent / 100.0f;
            session.MarkWritten();
        }
        if (ImGui::IsItemDeactivated() && lodBefore_) {
            edit::LodExportEdit entry;
            entry.before = *lodBefore_;
            entry.after = held;
            session.Commit(std::move(entry));
            lodBefore_.reset();
        }
        Tip("edit.mesh.lods.ratio.tip");
        ImGui::PopID();
    }
    next = held;
    if (ImGui::Checkbox(T("edit.mesh.lods.lock_border"), &next.lockBorders))
        session.Commit(edit::SetLodExport(document, m, next));
    Tip("edit.mesh.lods.lock_border.tip");
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    if (!simplifier)
        ui::WrappedText(T("edit.mesh.lods.nomeshopt"));
    else if (classic)
        ui::WrappedText(T("edit.mesh.lods.classic"));
    else if (held.sourceHadLevels && !held.generate)
        ui::WrappedText(T("edit.mesh.lods.source_had"));

    // Preview level (§8.3): the actor rebuilt from a copy with the ladder
    // made, pinned to one level; never the viewport's saved override (C17).
    // The viewport bar's LOD row is the same pick.
    ImGui::BeginDisabled(ctx_.app.Edit().LodPreviewBlocked() != nullptr);
    const u32 previewing = ctx_.app.Edit().LodPreview();
    static constexpr const char* kLevels[] = {"-", "1", "2", "3"};
    if (ImGui::BeginCombo(T("edit.mesh.lods.preview"), kLevels[std::min<u32>(previewing, 3)])) {
        for (u32 level = 0; level <= 3; ++level)
            if (ImGui::Selectable(kLevels[level], level == previewing))
                ctx_.app.Edit().SetLodPreview(level);
        ImGui::EndCombo();
    }
    Tip("edit.mesh.lods.preview.tip");
    ImGui::EndDisabled();

    // The triangles the export will write, per selected mesh and level.
    const edit::MeshSelection& picks = session.MeshPicks();
    if (picks.Empty() || classic || !simplifier || !held.generate)
        return;
    const bool fresh = lodCountsSession_ == &session && lodCountsFor_ == picks.Items() &&
                       lodCountsGeneration_ == session.Generation() &&
                       edit::SameLodExport(lodCountsSetting_, held);
    if (!fresh) {
        lodCounts_.clear();
        const bool count = ImGui::Button(T("edit.mesh.lods.count")) || lodsShot_;
        lodsShot_ = false;
        if (count) {
            const io::LodSimplifier simplify = MakeLodSimplifier();
            const wem::Model& model = document.models[m];
            for (const u32 mesh : picks.Items()) {
                if (mesh >= model.meshes.size())
                    continue;
                LodCount count;
                count.mesh = mesh;
                const u32 triangles = Triangles(model.meshes[mesh]);
                count.triangles.fill(triangles);
                // An every-level mesh is neither reduced nor copied; the
                // policy's own rules otherwise (`io::GenerateLodLadder`).
                if (model.meshes[mesh].lodLevel == 0 && triangles >= 8) {
                    for (u32 level = 1; level <= 3; ++level) {
                        const u32 target = static_cast<u32>(
                            std::lround(static_cast<f64>(triangles) * held.ratios[level - 1]));
                        if (target >= triangles)
                            continue;
                        wem::Mesh out;
                        io::LodReport report;
                        count.triangles[level] =
                            simplify(model.meshes[mesh], std::max<u32>(target, 1u), held.lockBorders,
                                     out, report)
                                ? report.triangles
                                : 0u;
                    }
                }
                lodCounts_.push_back(count);
            }
            lodCountsSession_ = &session;
            lodCountsFor_ = picks.Items();
            lodCountsGeneration_ = session.Generation();
            lodCountsSetting_ = held;
        }
        Tip("edit.mesh.lods.count.tip");
        return;
    }
    const wem::Model& model = document.models[m];
    for (const LodCount& count : lodCounts_) {
        if (count.mesh >= model.meshes.size())
            continue;
        char line[256];
        i18n::Format(line, sizeof(line), "edit.mesh.lods.written",
                     model.meshes[count.mesh].name.c_str(), static_cast<int>(count.triangles[0]),
                     static_cast<int>(count.triangles[1]), static_cast<int>(count.triangles[2]),
                     static_cast<int>(count.triangles[3]));
        ImGui::TextUnformatted(line);
    }
    if (lodsScroll_)
        ImGui::SetScrollHereY(1.0f);
}

} // namespace whiteout::flakes

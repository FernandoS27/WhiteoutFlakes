#include "icon.h"
#include "ui/text_layout.h"
#include "ui/widgets.h"
#include "ui/workspaces/workshop/playing_clip.h"
#include "ui/workspaces/workshop/reduce_keys/key_reduce_editor.h"
#include "ui/workspaces/workshop/tool_foot.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "documents/workshop_state.h"
#include "edit/drawn_file.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/key_reduce_tool.h"
#include "edit/skin_view.h"
#include "io/load_task.h"
#include "io/progress.h"
#include "localization.h"
#include "number_fields.h"
#include "renderer/core/mesh_overlay.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_service.h"
#include "ui/form_kit.h"
#include "ui/ui_context.h"
#include "ui/workspaces/workshop/tool_scope_form.h"

#include <whiteout/models/wem/converters.h>

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
namespace model = renderer::model;

using form_kit::T;
using form_kit::Note;
using form_kit::Tip;

/// What one run takes to its thread and brings back.
struct Job {
    wem::Document document;
    u32 model = 0;
    wem::KeyReduceOptions options;
    edit::KeyReduceRun run;
};

} // namespace

KeyReduceEditor::KeyReduceEditor(UiContext& ctx) : ctx_(ctx), run_(ctx) {}

void KeyReduceEditor::Build(edit::EditSession& session, ToolFoot& foot) {
    WorkshopState& ws = ctx_.app.Edit().Workshop();
    edit::KeyReduceState& state = ws.reduce;
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    foot.message = &state.status;
    foot.main = {"keyreduce.apply", ui::Icon::Prune, "keyreduce.apply.tip", nullptr, false,
                 [this] { ctx_.app.Edit().ApplyKeyReduce(); }};
    if (edit::KeyReduceClips(state, document, model).empty() && state.allClips) {
        foot.main.refusal = "keyreduce.none";
        return;
    }
    ImGui::BeginGroup();
    BuildOptions(session);
    ImGui::EndGroup();
    held_ = ImGui::IsItemActive();
    BuildToolScope(ctx_, session, state, clipList_, false, "", "keyreduce.scope.nodes.tip");
    BuildResult(session, foot);
    MarkVertices(session);
}

void KeyReduceEditor::BuildOptions(edit::EditSession& session) {
    WorkshopState& ws = ctx_.app.Edit().Workshop();
    edit::KeyReduceState& state = ws.reduce;
    edit::KeyReduceSettings& settings = session.KeyReduce();
    const wem::Document& document = session.Document();
    const f32 height = wem::ModelHeight(document.models[session.ModelIndex()]);
    bool changed = false;

    ImGui::SeparatorText(T("keyreduce.tolerance"));
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
    changed |= ui::SliderFloat("##tolerance", &settings.percent, 0.01f, 2.0f, "%.3f%%",
                               ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
    Tip("keyreduce.tolerance.tip");
    ImGui::SameLine();
    char units[96];
    std::snprintf(units, sizeof(units), T("keyreduce.units"), settings.percent * 0.01f * height);
    ImGui::TextUnformatted(units);

    const char* searches[] = {T("keyreduce.search.balanced"), T("keyreduce.search.maximum")};
    int search = static_cast<int>(std::min<u32>(settings.search, 1));
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
    if (ImGui::Combo(T("keyreduce.search"), &search, searches, 2)) {
        settings.search = static_cast<u32>(search);
        changed = true;
    }
    Tip("keyreduce.search.tip");
    const char* measures[] = {T("keyreduce.measure.skeleton"), T("keyreduce.measure.mesh")};
    int measure = static_cast<int>(std::min<u32>(settings.measure, 1));
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
    if (ImGui::Combo(T("keyreduce.measure"), &measure, measures, 2)) {
        settings.measure = static_cast<u32>(measure);
        changed = true;
    }
    Tip("keyreduce.measure.tip");
    changed |= ImGui::Checkbox(T("keyreduce.align"), &settings.align);
    Tip("keyreduce.align.tip");
    changed |= ImGui::Checkbox(T("keyreduce.refit"), &settings.refit);
    Tip("keyreduce.refit.tip");
    if (changed)
        ++state.serial;
}

void KeyReduceEditor::BuildResult(edit::EditSession& session, ToolFoot& foot) {
    WorkshopState& ws = ctx_.app.Edit().Workshop();
    edit::KeyReduceState& state = ws.reduce;
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();

    if (const char* empty = EmptyScopeKey(state, edit::KeyReduceClips(state, document, model).size())) {
        // Nothing ticked is nothing to measure, not everything.
        run_.Stop();
        if (state.result.reduced) {
            state.result = {};
            ctx_.app.Edit().TouchWorkshop();
        }
        foot.main.refusal = empty;
        return;
    }
    const edit::RunKey now{session.Serial(), session.Revision(), state.serial};
    const bool current = edit::CurrentRun(state.result, now.session, now.revision, now.serial);
    if (run_.Wants(now, current, state.rest, held_))
        StartRun(session);
    const bool shown = edit::ShownRun(state.result, now.session, now.revision);
    foot.main.refusal = run_.Refusal(now, current, state.rest);
    foot.main.refusalSaid = foot.main.refusal != nullptr;
    foot.rows = [this, &state, now, current, shown] {
        if (run_.Row(now, current, state.rest))
            state.status.Note(T("tool.run.stopped"));
        if (shown)
            BuildShown(current);
    };
    if (!shown)
        return;
    // The last result stays, dimmed, while the next is worked out.
    ImGui::BeginDisabled(!current);
    const wem::KeyReduceReport& report = state.result.report;
    if (current && report.keysAfter >= report.keysBefore)
        foot.main.refusal = "keyreduce.refused.nothing";
    const f32 height = std::max(state.result.height, 1e-6f);
    char line[256];
    i18n::Format(line, sizeof(line), "keyreduce.error", report.maxError,
                 100.0f * report.maxError / height, report.rmsError);
    ImGui::TextUnformatted(line);
    if (!report.repaired.empty()) {
        std::snprintf(line, sizeof(line), T("keyreduce.repaired"), static_cast<unsigned>(report.repaired.size()));
        ui::WrappedText(line);
    }
    if (!report.kept.empty()) {
        std::snprintf(line, sizeof(line), T("keyreduce.kept"), static_cast<unsigned>(report.kept.size()));
        ui::WrappedText(line);
    }

    const auto table = [&](const char* id, const std::vector<wem::KeyErrorRow>& rows, bool nodes) {
        const u32 playing = PlayingClip(ctx_.app);
        std::vector<const wem::KeyErrorRow*> sorted;
        for (const wem::KeyErrorRow& row : rows)
            sorted.push_back(&row);
        std::stable_sort(sorted.begin(), sorted.end(),
                         [](const wem::KeyErrorRow* a, const wem::KeyErrorRow* b) { return a->maxError > b->maxError; });
        constexpr ImGuiTableFlags kFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
                                           ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;
        const f32 rowsShown = std::min<f32>(10.0f, static_cast<f32>(sorted.size()) + 1.0f);
        if (!ImGui::BeginTable(id, 4, kFlags, ImVec2(0, ImGui::GetTextLineHeightWithSpacing() * rowsShown + 6.0f)))
            return;
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn(T("keyreduce.col.name"), ImGuiTableColumnFlags_WidthStretch, 3.0f);
        ImGui::TableSetupColumn(T("keyreduce.col.keys"), ImGuiTableColumnFlags_WidthStretch, 2.0f);
        ImGui::TableSetupColumn(T("keyreduce.col.max"), ImGuiTableColumnFlags_WidthStretch, 1.5f);
        ImGui::TableSetupColumn(T("keyreduce.col.rms"), ImGuiTableColumnFlags_WidthStretch, 1.5f);
        ImGui::TableHeadersRow();
        if (nodes)
            nodeRows_.Begin(session);
        for (const wem::KeyErrorRow* row : sorted) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            const std::string* name = nullptr;
            if (nodes && row->index < document.models[model].nodes.size())
                name = &document.models[model].nodes.nodes[row->index].name;
            else if (!nodes && row->index < document.clips.size())
                name = &document.clips[row->index].name;
            ImGui::PushID(static_cast<int>(row->index));
            const char* const shownName = name ? name->c_str() : "?";
            if (nodes)
                nodeRows_.Row(session, shownName, row->index, ImGuiSelectableFlags_SpanAllColumns);
            else if (ui::PickRow(shownName, row->index == playing, ImGuiSelectableFlags_SpanAllColumns))
                PlayClip(ctx_.app, row->index);
            ImGui::PopID();
            ImGui::TableNextColumn();
            ImGui::Text("%llu > %llu", static_cast<unsigned long long>(row->keysBefore),
                        static_cast<unsigned long long>(row->keysAfter));
            ImGui::TableNextColumn();
            ImGui::Text("%.3f%%", 100.0f * row->maxError / height);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip(T("keyreduce.units.exact"), row->maxError);
            ImGui::TableNextColumn();
            ImGui::Text("%.3f%%", 100.0f * row->rmsError / height);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip(T("keyreduce.units.exact"), row->rmsError);
        }
        if (nodes)
            nodeRows_.End(session);
        ImGui::EndTable();
    };
    if (ui::Section("keyreduce.clips", ui::Icon::Sequences, false))
        table("##clipErrors", report.clips, false);
    if (ui::Section("keyreduce.bones", ui::Icon::Nodes))
        table("##nodeErrors", report.nodes, true);
    ImGui::EndDisabled();
}

void KeyReduceEditor::BuildShown(bool current) {
    edit::KeyReduceState& state = ctx_.app.Edit().Workshop().reduce;
    const wem::KeyReduceReport& report = state.result.report;
    // The last result stays, dimmed, while the next is worked out.
    ImGui::BeginDisabled(!current);
    char line[256];
    const f64 fewer = report.keysBefore > 0
                          ? 100.0 * static_cast<f64>(report.keysBefore - std::min(report.keysAfter, report.keysBefore)) /
                                static_cast<f64>(report.keysBefore)
                          : 0.0;
    i18n::Format(line, sizeof(line), "keyreduce.keys",
                 static_cast<unsigned long long>(report.keysBefore),
                 static_cast<unsigned long long>(report.keysAfter), fewer);
    ImGui::TextUnformatted(line);
    ImGui::TextUnformatted(T("keyreduce.show"));
    ImGui::SameLine();
    if (ImGui::RadioButton(T("keyreduce.show.reduced"), state.showReduced) && !state.showReduced) {
        state.showReduced = true;
        ctx_.app.Edit().TouchWorkshop();
    }
    ImGui::SameLine();
    if (ImGui::RadioButton(T("keyreduce.show.original"), !state.showReduced) && state.showReduced) {
        state.showReduced = false;
        ctx_.app.Edit().TouchWorkshop();
    }
    ImGui::EndDisabled();
}

void KeyReduceEditor::StartRun(edit::EditSession& session) {
    WorkshopState& ws = ctx_.app.Edit().Workshop();
    edit::KeyReduceState& state = ws.reduce;
    auto job = std::make_shared<Job>();
    job->document = session.Document();
    job->model = session.ModelIndex();
    job->options = edit::KeyReduceOptionsOf(session.KeyReduce(), state, job->document, job->model,
                                            state.nodes);
    job->run.clips = job->options.clips;
    job->run.height = wem::ModelHeight(job->document.models[job->model]);
    job->run.session = session.Serial();
    job->run.revision = session.Revision();
    job->run.serial = state.serial;
    state.status.Clear();
    const std::string title = T("keyreduce.running");
    run_.Start(
        {job->run.session, job->run.revision, job->run.serial}, "keyreduce.running",
        [job, title](io::ProgressMonitor& monitor, const std::function<bool()>& stopped) {
            monitor.Begin(title, job->run.clips.size());
            job->options.cancelled = stopped;
            job->options.progress = [&monitor](u32 done, u32 total) {
                monitor.SetProgress(static_cast<f64>(done), static_cast<f64>(total));
            };
            job->run.report = wem::ReduceKeys(job->document, job->model, job->options);
            job->options.cancelled = nullptr;
            job->options.progress = nullptr;
        },
        [this, job](bool finished) {
            edit::EditSession* session = ctx_.app.Edit().Session();
            if (!session || session->Serial() != job->run.session)
                return;
            WorkshopState& ws = ctx_.app.Edit().Workshop();
            if (!finished) {
                ws.reduce.rest = {job->run.session, job->run.revision, job->run.serial};
                return;
            }
            job->run.reduced = std::make_shared<const wem::Document>(std::move(job->document));
            ws.reduce.result = std::move(job->run);
            std::printf("[viewer] Workshop: keys reduced %llu -> %llu, largest move %.4f\n",
                        static_cast<unsigned long long>(ws.reduce.result.report.keysBefore),
                        static_cast<unsigned long long>(ws.reduce.result.report.keysAfter),
                        ws.reduce.result.report.maxError);
            ctx_.app.Edit().TouchWorkshop();
        });
}

void KeyReduceEditor::MarkVertices(edit::EditSession& session) {
    WorkshopState& ws = ctx_.app.Edit().Workshop();
    const edit::KeyReduceState& state = ws.reduce;
    if (!state.showReduced || !edit::ShownRun(state.result, session.Serial(), session.Revision()) ||
        ws.builtPreview == 0)
        return;
    MarkVertexErrors(ctx_, session, state.result.report.vertexError, 0.5f * state.result.report.tolerance,
                     (static_cast<u64>(state.result.revision) << 16) ^ state.result.serial, markedKey_);
}

void MarkVertexErrors(UiContext& ctx, const edit::EditSession& session,
                      const std::vector<std::vector<f32>>& errors, f32 half, u64 run, u64& marked) {
    namespace core = renderer::core;
    model::Actor* actor = ctx.app.Playback().FocusActor();
    if (!actor)
        return;
    const u64 key = (static_cast<u64>(actor->handle) << 32) ^ run;
    if (key == marked)
        return;
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::Model& mdl = document.models[model];
    const DocumentState& docState = ctx.app.Documents().ActiveState();

    std::vector<u32> counts;
    for (const wem::Mesh& mesh : mdl.meshes)
        counts.push_back(mesh.vertexCount());
    const edit::SkinElementMap map =
        edit::BuildSkinElementMap(docState.drawn->Parts(), docState.drawn->Vertices(mdl), counts);
    renderer::RenderService& service = ctx.app.Service();
    service.ClearMeshElementFlags(actor->handle, core::kMeshElementFlagged);
    std::vector<core::GeosetElementDisplay> display;
    bool landed = true;
    for (u32 m = 0; m < mdl.meshes.size() && m < errors.size(); ++m) {
        std::vector<u32> over;
        for (u32 v = 0; v < errors[m].size(); ++v) {
            if (errors[m][v] > half)
                over.push_back(v);
        }
        if (over.empty())
            continue;
        for (const edit::GeosetElements& g : edit::ElementsOf(map, m, over)) {
            landed &= service.SetMeshElementFlags(actor->handle, g.geoset, core::MeshElementKind::Vertex,
                                                  g.elements, core::kMeshElementFlagged,
                                                  core::kMeshElementFlagged);
            core::GeosetElementDisplay shown;
            shown.geosetId = g.geoset;
            shown.dots = true;
            shown.markedEdges = true;
            display.push_back(shown);
        }
    }
    service.SetGeosetElementDisplay(actor->handle, display);
    marked = landed ? key : ~0ull;
}

} // namespace whiteout::flakes

#include "ui/key_reduce_editor.h"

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
#include "renderer/core/mesh_overlay.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_service.h"
#include "ui/ui_context.h"

#include <whiteout/models/wem/converters.h>

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
namespace model = renderer::model;

const char* T(const char* key) {
    return i18n::tr(key);
}

void Tip(const char* key) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", T(key));
}

void Note(const char* key) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", T(key));
    ImGui::PopStyleColor();
}

std::vector<u32> SelectedNodes(const edit::EditSession& session) {
    std::vector<u32> out;
    const u32 count = session.Document().models[session.ModelIndex()].nodes.size();
    for (u32 n = 0; n < count; ++n) {
        if (session.Selection().Contains(n))
            out.push_back(n);
    }
    return out;
}

/// What one run takes to its thread and brings back.
struct Job {
    wem::Document document;
    u32 model = 0;
    wem::KeyReduceOptions options;
    edit::KeyReduceRun run;
};

} // namespace

KeyReduceEditor::KeyReduceEditor(UiContext& ctx) : ctx_(ctx) {}

void KeyReduceEditor::Build(edit::EditSession& session) {
    WorkshopState& ws = ctx_.app.Edit().Workshop();
    edit::KeyReduceState& state = ws.reduce;
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    Note("keyreduce.intro");
    if (edit::KeyReduceClips(state, document, model).empty() && state.allClips) {
        Note("keyreduce.none");
        return;
    }
    // The scope follows the selection while it is the selection's.
    if (state.selectedNodes && state.selectionSerial != session.SelectionSerial()) {
        state.selectionSerial = session.SelectionSerial();
        ++state.serial;
    }
    BuildOptions(session);
    BuildScope(session);
    if (!running_ && !edit::CurrentRun(state.result, session.Serial(), session.Revision(), state.serial))
        StartRun(session);
    BuildResult(session);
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
    changed |= ImGui::SliderFloat("##tolerance", &settings.percent, 0.01f, 2.0f, "%.3f%%",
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

void KeyReduceEditor::BuildScope(edit::EditSession& session) {
    WorkshopState& ws = ctx_.app.Edit().Workshop();
    edit::KeyReduceState& state = ws.reduce;
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    bool changed = false;

    ImGui::SeparatorText(T("keyreduce.scope"));
    if (ImGui::RadioButton(T("keyreduce.scope.all"), state.allClips)) {
        changed = !state.allClips;
        state.allClips = true;
    }
    ImGui::SameLine();
    if (ImGui::RadioButton(T("keyreduce.scope.picked"), !state.allClips)) {
        changed = state.allClips;
        state.allClips = false;
    }
    if (!state.allClips) {
        const f32 rows = std::min<f32>(8.0f, static_cast<f32>(document.clips.size()));
        if (ImGui::BeginChild("##clips", ImVec2(0, ImGui::GetFrameHeightWithSpacing() * rows + 4.0f),
                              ImGuiChildFlags_Borders)) {
            for (u32 c = 0; c < document.clips.size(); ++c) {
                if (document.clips[c].model != model)
                    continue;
                const auto at = std::find(state.picked.begin(), state.picked.end(), c);
                bool on = at != state.picked.end();
                ImGui::PushID(static_cast<int>(c));
                if (ImGui::Checkbox(document.clips[c].name.c_str(), &on)) {
                    if (on)
                        state.picked.push_back(c);
                    else
                        state.picked.erase(at);
                    changed = true;
                }
                ImGui::PopID();
            }
        }
        ImGui::EndChild();
    }
    char label[128];
    std::snprintf(label, sizeof(label), T("keyreduce.scope.nodes"),
                  static_cast<unsigned>(SelectedNodes(session).size()));
    if (ImGui::Checkbox(label, &state.selectedNodes)) {
        state.selectionSerial = session.SelectionSerial();
        changed = true;
    }
    Tip("keyreduce.scope.nodes.tip");
    if (changed)
        ++state.serial;
}

void KeyReduceEditor::BuildResult(edit::EditSession& session) {
    WorkshopState& ws = ctx_.app.Edit().Workshop();
    edit::KeyReduceState& state = ws.reduce;
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const bool current = edit::CurrentRun(state.result, session.Serial(), session.Revision(), state.serial);

    ImGui::SeparatorText(T("keyreduce.result"));
    if (!current) {
        Note(running_ ? "keyreduce.running" : "keyreduce.stale");
        if (!state.status.empty())
            ImGui::TextWrapped("%s", state.status.c_str());
        return;
    }
    const wem::KeyReduceReport& report = state.result.report;
    const f32 height = std::max(state.result.height, 1e-6f);
    char line[256];
    const f64 fewer = report.keysBefore > 0
                          ? 100.0 * static_cast<f64>(report.keysBefore - std::min(report.keysAfter, report.keysBefore)) /
                                static_cast<f64>(report.keysBefore)
                          : 0.0;
    std::snprintf(line, sizeof(line), T("keyreduce.keys"), static_cast<unsigned long long>(report.keysBefore),
                  static_cast<unsigned long long>(report.keysAfter), fewer);
    ImGui::TextUnformatted(line);
    std::snprintf(line, sizeof(line), T("keyreduce.error"), report.maxError, 100.0f * report.maxError / height,
                  report.rmsError);
    ImGui::TextUnformatted(line);
    if (!report.repaired.empty()) {
        std::snprintf(line, sizeof(line), T("keyreduce.repaired"), static_cast<unsigned>(report.repaired.size()));
        ImGui::TextWrapped("%s", line);
    }
    if (!report.kept.empty()) {
        std::snprintf(line, sizeof(line), T("keyreduce.kept"), static_cast<unsigned>(report.kept.size()));
        ImGui::TextWrapped("%s", line);
    }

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
    ImGui::BeginDisabled(report.keysAfter >= report.keysBefore);
    if (ImGui::Button(T("keyreduce.apply")))
        ctx_.app.Edit().ApplyKeyReduce();
    ImGui::EndDisabled();
    Tip("keyreduce.apply.tip");
    if (!state.status.empty())
        ImGui::TextWrapped("%s", state.status.c_str());

    const auto table = [&](const char* id, const std::vector<wem::KeyErrorRow>& rows, bool nodes) {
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
        for (const wem::KeyErrorRow* row : sorted) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            const std::string* name = nullptr;
            if (nodes && row->index < document.models[model].nodes.size())
                name = &document.models[model].nodes.nodes[row->index].name;
            else if (!nodes && row->index < document.clips.size())
                name = &document.clips[row->index].name;
            ImGui::PushID(static_cast<int>(row->index));
            const bool picked = nodes && session.Selection().Contains(row->index);
            if (ImGui::Selectable(name ? name->c_str() : "?", picked, ImGuiSelectableFlags_SpanAllColumns) && nodes)
                session.Selection().Set(row->index);
            ImGui::PopID();
            ImGui::TableNextColumn();
            ImGui::Text("%llu > %llu", static_cast<unsigned long long>(row->keysBefore),
                        static_cast<unsigned long long>(row->keysAfter));
            ImGui::TableNextColumn();
            ImGui::Text("%.4f", row->maxError);
            ImGui::TableNextColumn();
            ImGui::Text("%.4f", row->rmsError);
        }
        ImGui::EndTable();
    };
    if (ImGui::CollapsingHeader(T("keyreduce.clips")))
        table("##clipErrors", report.clips, false);
    if (ImGui::CollapsingHeader(T("keyreduce.bones"), ImGuiTreeNodeFlags_DefaultOpen))
        table("##nodeErrors", report.nodes, true);
}

void KeyReduceEditor::StartRun(edit::EditSession& session) {
    WorkshopState& ws = ctx_.app.Edit().Workshop();
    edit::KeyReduceState& state = ws.reduce;
    auto job = std::make_shared<Job>();
    job->document = session.Document();
    job->model = session.ModelIndex();
    job->options = edit::KeyReduceOptionsOf(session.KeyReduce(), state, job->document, job->model,
                                            SelectedNodes(session));
    job->run.clips = job->options.clips;
    job->run.height = wem::ModelHeight(job->document.models[job->model]);
    job->run.session = session.Serial();
    job->run.revision = session.Revision();
    job->run.serial = state.serial;
    running_ = true;
    state.status.clear();
    const std::string title = T("keyreduce.running");
    ctx_.app.Tasks().Run(
        title,
        [job, title](io::ProgressMonitor& monitor) {
            monitor.Begin(title, job->run.clips.size());
            job->options.cancelled = [&monitor] { return monitor.Cancelled(); };
            job->options.progress = [&monitor](u32 done, u32 total) {
                monitor.SetProgress(static_cast<f64>(done), static_cast<f64>(total));
            };
            job->run.report = wem::ReduceKeys(job->document, job->model, job->options);
            job->options.cancelled = nullptr;
            job->options.progress = nullptr;
            return io::TaskResult::Ok();
        },
        [this, job](const io::TaskOutcome& outcome) {
            running_ = false;
            edit::EditSession* session = ctx_.app.Edit().Session();
            if (!outcome.ok || outcome.cancelled || !session || session->Serial() != job->run.session)
                return;
            job->run.reduced = std::make_shared<const wem::Document>(std::move(job->document));
            WorkshopState& ws = ctx_.app.Edit().Workshop();
            ws.reduce.result = std::move(job->run);
            std::printf("[viewer] Workshop: keys reduced %llu -> %llu, largest move %.4f\n",
                        static_cast<unsigned long long>(ws.reduce.result.report.keysBefore),
                        static_cast<unsigned long long>(ws.reduce.result.report.keysAfter),
                        ws.reduce.result.report.maxError);
            ctx_.app.Edit().TouchWorkshop();
        },
        /*cancellable=*/true, /*modal=*/false);
}

void KeyReduceEditor::MarkVertices(edit::EditSession& session) {
    namespace core = renderer::core;
    WorkshopState& ws = ctx_.app.Edit().Workshop();
    const edit::KeyReduceState& state = ws.reduce;
    model::Actor* actor = ctx_.app.Playback().FocusActor();
    if (!actor || !state.showReduced ||
        !edit::CurrentRun(state.result, session.Serial(), session.Revision(), state.serial) ||
        ws.builtPreview == 0)
        return;
    const u64 key = (static_cast<u64>(actor->handle) << 32) ^ (static_cast<u64>(state.result.revision) << 16) ^
                    state.result.serial;
    if (key == markedKey_)
        return;
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::Model& mdl = document.models[model];
    const DocumentState& docState = ctx_.app.Documents().ActiveState();
    const f32 half = 0.5f * state.result.report.tolerance;

    std::vector<u32> counts;
    for (const wem::Mesh& mesh : mdl.meshes)
        counts.push_back(mesh.vertexCount());
    const edit::SkinElementMap map = edit::BuildSkinElementMap(
        docState.drawn->Parts(), docState.drawn->VerticesOf(document, model, session.DrawnProfile()), counts);
    renderer::RenderService& service = ctx_.app.Service();
    service.ClearMeshElementFlags(actor->handle, core::kMeshElementFlagged);
    std::vector<core::GeosetElementDisplay> display;
    bool landed = true;
    const std::vector<std::vector<f32>>& errors = state.result.report.vertexError;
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
            display.push_back(shown);
        }
    }
    service.SetGeosetElementDisplay(actor->handle, display);
    markedKey_ = landed ? key : ~0ull;
}

} // namespace whiteout::flakes

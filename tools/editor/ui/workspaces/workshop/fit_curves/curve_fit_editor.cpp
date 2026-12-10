#include "ui/workspaces/workshop/fit_curves/curve_fit_editor.h"

#include "app/viewer_app.h"
#include "documents/workshop_state.h"
#include "edit/curve_fit_tool.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "io/load_task.h"
#include "io/progress.h"
#include "localization.h"
#include "ui/form_kit.h"
#include "ui/ui_context.h"
#include "ui/workspaces/workshop/reduce_keys/key_reduce_editor.h"

#include <whiteout/models/wem/converters.h>

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

using form_kit::Note;
using form_kit::T;
using form_kit::Tip;

/// What one run takes to its thread and brings back.
struct Job {
    wem::Document document;
    u32 model = 0;
    wem::CurveFitOptions options;
    edit::CurveFitRun run;
};

u64 Saved(const wem::CurveFitRow& row) {
    return row.keysBefore - std::min(row.keysAfter, row.keysBefore);
}

} // namespace

CurveFitEditor::CurveFitEditor(UiContext& ctx) : ctx_(ctx) {}

void CurveFitEditor::Build(edit::EditSession& session) {
    edit::CurveFitState& state = ctx_.app.Edit().Workshop().fit;
    Note("curvefit.intro");
    if (state.allClips && edit::CurveFitClips(state, session.Document(), session.ModelIndex()).empty()) {
        Note("curvefit.none");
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
    const WorkshopState& ws = ctx_.app.Edit().Workshop();
    if (state.showFitted && ws.builtPreview != 0 &&
        edit::CurrentRun(state.result, session.Serial(), session.Revision(), state.serial))
        MarkVertexErrors(ctx_, session, state.result.report.vertexError, 0.5f * state.result.report.tolerance,
                         (static_cast<u64>(state.result.revision) << 16) ^ state.result.serial, markedKey_);
}

void CurveFitEditor::BuildOptions(edit::EditSession& session) {
    edit::CurveFitState& state = ctx_.app.Edit().Workshop().fit;
    edit::CurveFitSettings& settings = session.State<edit::CurveFitSettings>();
    const f32 height = wem::ModelHeight(session.Document().models[session.ModelIndex()]);
    bool changed = false;

    ImGui::SeparatorText(T("curvefit.tolerance"));
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
    changed |= ImGui::SliderFloat("##tolerance", &settings.percent, 0.05f, 5.0f, "%.2f%%",
                                  ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
    Tip("curvefit.tolerance.tip");
    ImGui::SameLine();
    char units[96];
    std::snprintf(units, sizeof(units), T("keyreduce.units"), settings.percent * 0.01f * height);
    ImGui::TextUnformatted(units);

    const char* curves[] = {T("curvefit.curves.hermite"), T("curvefit.curves.bezier")};
    int curve = settings.bezier ? 1 : 0;
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
    if (ImGui::Combo(T("curvefit.curves"), &curve, curves, 2)) {
        settings.bezier = curve == 1;
        changed = true;
    }
    Tip("curvefit.curves.tip");
    changed |= ImGui::Checkbox(T("curvefit.pays"), &settings.onlyWherePays);
    Tip("curvefit.pays.tip");
    if (ImGui::TreeNode(T("curvefit.more"))) {
        ImGui::BeginDisabled(!settings.onlyWherePays);
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
        changed |= ImGui::SliderFloat(T("curvefit.worth"), &settings.worthPercent, 10.0f, 150.0f, "%.0f%%",
                                      ImGuiSliderFlags_AlwaysClamp);
        Tip("curvefit.worth.tip");
        ImGui::EndDisabled();
        changed |= ImGui::Checkbox(T("curvefit.refine"), &settings.refine);
        Tip("curvefit.refine.tip");
        ImGui::TreePop();
    }
    if (changed)
        ++state.serial;
}

void CurveFitEditor::BuildScope(edit::EditSession& session) {
    edit::CurveFitState& state = ctx_.app.Edit().Workshop().fit;
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    bool changed = false;

    ImGui::SeparatorText(T("keyreduce.scope"));
    const bool every = edit::LiftsEveryClip(document, model);
    ImGui::BeginDisabled(every);
    if (ImGui::RadioButton(T("keyreduce.scope.all"), state.allClips || every)) {
        changed = !state.allClips;
        state.allClips = true;
    }
    ImGui::SameLine();
    if (ImGui::RadioButton(T("keyreduce.scope.picked"), !state.allClips && !every)) {
        changed = state.allClips;
        state.allClips = false;
    }
    ImGui::EndDisabled();
    if (every)
        ImGui::SetItemTooltip("%s", T("curvefit.scope.every.tip"));
    if (!state.allClips && !every) {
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
                  static_cast<unsigned>(session.Selection().Count()));
    if (ImGui::Checkbox(label, &state.selectedNodes)) {
        state.selectionSerial = session.SelectionSerial();
        changed = true;
    }
    Tip("curvefit.scope.nodes.tip");
    if (changed)
        ++state.serial;
}

void CurveFitEditor::BuildResult(edit::EditSession& session) {
    edit::CurveFitState& state = ctx_.app.Edit().Workshop().fit;
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const bool current = edit::CurrentRun(state.result, session.Serial(), session.Revision(), state.serial);

    ImGui::SeparatorText(T("keyreduce.result"));
    if (!current) {
        Note(running_ ? "curvefit.running" : "curvefit.stale");
        if (!state.status.empty())
            ImGui::TextWrapped("%s", state.status.c_str());
        return;
    }
    const wem::CurveFitReport& report = state.result.report;
    const f32 height = std::max(state.result.height, 1e-6f);
    char line[256];
    const f64 fewer =
        report.keysBefore > 0
            ? 100.0 * static_cast<f64>(report.keysBefore - std::min(report.keysAfter, report.keysBefore)) /
                  static_cast<f64>(report.keysBefore)
            : 0.0;
    std::snprintf(line, sizeof(line), T("keyreduce.keys"), static_cast<unsigned long long>(report.keysBefore),
                  static_cast<unsigned long long>(report.keysAfter), fewer);
    ImGui::TextUnformatted(line);
    std::snprintf(line, sizeof(line), T("curvefit.tracks"), static_cast<unsigned>(report.tracksLifted),
                  static_cast<unsigned>(report.tracksLeft), static_cast<unsigned long long>(report.splitKeys));
    ImGui::TextWrapped("%s", line);
    std::snprintf(line, sizeof(line), T("keyreduce.error"), report.maxError, 100.0f * report.maxError / height,
                  report.rmsError);
    ImGui::TextUnformatted(line);
    if (!report.repaired.empty()) {
        std::snprintf(line, sizeof(line), T("keyreduce.repaired"), static_cast<unsigned>(report.repaired.size()));
        ImGui::TextWrapped("%s", line);
    }
    if (!report.kept.empty()) {
        std::snprintf(line, sizeof(line), T("curvefit.kept"), static_cast<unsigned>(report.kept.size()));
        ImGui::TextWrapped("%s", line);
    }
    // §6.1: advice, never a decision.
    if (state.result.thinned) {
        std::snprintf(line, sizeof(line), T("curvefit.thinned"), *state.result.thinned,
                      100.0f * *state.result.thinned / height);
        ImGui::TextWrapped("%s", line);
    }

    ImGui::TextUnformatted(T("keyreduce.show"));
    ImGui::SameLine();
    if (ImGui::RadioButton(T("curvefit.show.fitted"), state.showFitted) && !state.showFitted) {
        state.showFitted = true;
        ctx_.app.Edit().TouchWorkshop();
    }
    ImGui::SameLine();
    if (ImGui::RadioButton(T("keyreduce.show.original"), !state.showFitted) && state.showFitted) {
        state.showFitted = false;
        ctx_.app.Edit().TouchWorkshop();
    }
    ImGui::BeginDisabled(report.tracksLifted == 0);
    if (ImGui::Button(T("keyreduce.apply")))
        ctx_.app.Edit().ApplyCurveFit();
    ImGui::EndDisabled();
    Tip("curvefit.apply.tip");
    ImGui::SameLine();
    if (ImGui::Button(T("curvefit.bake")))
        ctx_.app.Edit().BakeCurvesToLinear();
    Tip("curvefit.bake.tip");
    if (!state.status.empty())
        ImGui::TextWrapped("%s", state.status.c_str());

    const auto table = [&](const char* id, const std::vector<wem::CurveFitRow>& rows, bool nodes) {
        std::vector<const wem::CurveFitRow*> sorted;
        for (const wem::CurveFitRow& row : rows)
            sorted.push_back(&row);
        std::stable_sort(sorted.begin(), sorted.end(),
                         [](const wem::CurveFitRow* a, const wem::CurveFitRow* b) { return Saved(*a) > Saved(*b); });
        constexpr ImGuiTableFlags kFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
                                           ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;
        const f32 rowsShown = std::min<f32>(10.0f, static_cast<f32>(sorted.size()) + 1.0f);
        if (!ImGui::BeginTable(id, 4, kFlags, ImVec2(0, ImGui::GetTextLineHeightWithSpacing() * rowsShown + 6.0f)))
            return;
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn(T("keyreduce.col.name"), ImGuiTableColumnFlags_WidthStretch, 3.0f);
        ImGui::TableSetupColumn(T("keyreduce.col.keys"), ImGuiTableColumnFlags_WidthStretch, 2.0f);
        ImGui::TableSetupColumn(T("curvefit.col.lifted"), ImGuiTableColumnFlags_WidthStretch, 1.5f);
        ImGui::TableSetupColumn(T("keyreduce.col.max"), ImGuiTableColumnFlags_WidthStretch, 1.5f);
        ImGui::TableHeadersRow();
        for (const wem::CurveFitRow* row : sorted) {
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
            ImGui::Text("%u / %u", row->tracksLifted, row->tracksLifted + row->tracksLeft);
            ImGui::TableNextColumn();
            ImGui::Text("%.4f", row->maxError);
        }
        ImGui::EndTable();
    };
    if (ImGui::CollapsingHeader(T("keyreduce.clips")))
        table("##clipFits", report.clips, false);
    if (ImGui::CollapsingHeader(T("curvefit.nodes"), ImGuiTreeNodeFlags_DefaultOpen))
        table("##nodeFits", report.nodes, true);
}

void CurveFitEditor::StartRun(edit::EditSession& session) {
    edit::CurveFitState& state = ctx_.app.Edit().Workshop().fit;
    auto job = std::make_shared<Job>();
    job->document = session.Document();
    job->model = session.ModelIndex();
    job->options = edit::CurveFitOptionsOf(session.State<edit::CurveFitSettings>(), state, job->document,
                                           job->model, session.Selection().Nodes());
    job->run.clips = job->options.clips;
    job->run.height = wem::ModelHeight(job->document.models[job->model]);
    job->run.session = session.Serial();
    job->run.revision = session.Revision();
    job->run.serial = state.serial;
    running_ = true;
    state.status.clear();
    const std::string title = T("curvefit.running");
    ctx_.app.Tasks().Run(
        title,
        [job, title](io::ProgressMonitor& monitor) {
            monitor.Begin(title, job->run.clips.size());
            job->run.thinned = wem::ThinnedAt(job->document, job->model, job->options);
            job->options.cancelled = [&monitor] { return monitor.Cancelled(); };
            job->options.progress = [&monitor](u32 done, u32 total) {
                monitor.SetProgress(static_cast<f64>(done), static_cast<f64>(total));
            };
            job->run.report = wem::FitCurves(job->document, job->model, job->options);
            job->options.cancelled = nullptr;
            job->options.progress = nullptr;
            return io::TaskResult::Ok();
        },
        [this, job](const io::TaskOutcome& outcome) {
            running_ = false;
            edit::EditSession* session = ctx_.app.Edit().Session();
            if (!outcome.ok || outcome.cancelled || !session || session->Serial() != job->run.session)
                return;
            job->run.fitted = std::make_shared<const wem::Document>(std::move(job->document));
            WorkshopState& ws = ctx_.app.Edit().Workshop();
            ws.fit.result = std::move(job->run);
            const wem::CurveFitReport& report = ws.fit.result.report;
            std::printf("[viewer] Workshop: curves fitted to %u tracks, keys %llu -> %llu, largest move %.4f\n",
                        report.tracksLifted, static_cast<unsigned long long>(report.keysBefore),
                        static_cast<unsigned long long>(report.keysAfter), report.maxError);
            ctx_.app.Edit().TouchWorkshop();
        },
        /*cancellable=*/true, /*modal=*/false);
}

} // namespace whiteout::flakes

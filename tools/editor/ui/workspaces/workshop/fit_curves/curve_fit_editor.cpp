#include "icon.h"
#include "ui/text_layout.h"
#include "ui/widgets.h"
#include "ui/workspaces/workshop/fit_curves/curve_fit_editor.h"
#include "ui/workspaces/workshop/playing_clip.h"
#include "ui/workspaces/workshop/tool_foot.h"

#include "app/viewer_app.h"
#include "documents/workshop_state.h"
#include "edit/curve_fit_tool.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "io/load_task.h"
#include "io/progress.h"
#include "localization.h"
#include "number_fields.h"
#include "ui/button_grid.h"
#include "ui/form_kit.h"
#include "ui/ui_context.h"
#include "ui/workspaces/workshop/reduce_keys/key_reduce_editor.h"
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

CurveFitEditor::CurveFitEditor(UiContext& ctx) : ctx_(ctx), run_(ctx) {}

void CurveFitEditor::Build(edit::EditSession& session, ToolFoot& foot) {
    edit::CurveFitState& state = ctx_.app.Edit().Workshop().fit;
    foot.message = &state.status;
    foot.main = {"keyreduce.apply", ui::Icon::TangentSmooth, "curvefit.apply.tip", nullptr, false,
                 [this] { ctx_.app.Edit().ApplyCurveFit(); }};
    if (state.allClips && edit::CurveFitClips(state, session.Document(), session.ModelIndex()).empty()) {
        foot.main.refusal = "curvefit.none";
        return;
    }
    ImGui::BeginGroup();
    BuildOptions(session);
    ImGui::EndGroup();
    held_ = ImGui::IsItemActive();
    BuildToolScope(ctx_, session, state, clipList_, edit::LiftsEveryClip(session.Document(), session.ModelIndex()),
                   "curvefit.scope.every.tip", "curvefit.scope.nodes.tip");
    BuildResult(session, foot);
    const WorkshopState& ws = ctx_.app.Edit().Workshop();
    if (state.showFitted && ws.builtPreview != 0 &&
        edit::ShownRun(state.result, session.Serial(), session.Revision()))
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
    changed |= ui::SliderFloat("##tolerance", &settings.percent, 0.05f, 5.0f, "%.2f%%",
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
        changed |= ui::SliderFloat(T("curvefit.worth"), &settings.worthPercent, 10.0f, 150.0f, "%.0f%%",
                                   ImGuiSliderFlags_AlwaysClamp);
        Tip("curvefit.worth.tip");
        ImGui::EndDisabled();
        changed |= ImGui::Checkbox(T("curvefit.refine"), &settings.refine);
        Tip("curvefit.refine.tip");
        if (ui::KeyButton("curvefit.bake", ui::Icon::TangentLinear))
            ctx_.app.Edit().BakeCurvesToLinear();
        Tip("curvefit.bake.tip");
        ImGui::TreePop();
    }
    if (changed)
        ++state.serial;
}

void CurveFitEditor::BuildResult(edit::EditSession& session, ToolFoot& foot) {
    edit::CurveFitState& state = ctx_.app.Edit().Workshop().fit;
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();

    if (const char* empty = EmptyScopeKey(state, edit::CurveFitClips(state, document, model).size())) {
        // Nothing ticked is nothing to measure, not everything.
        run_.Stop();
        if (state.result.fitted) {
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
    const wem::CurveFitReport& report = state.result.report;
    if (current && report.tracksLifted == 0)
        foot.main.refusal = "curvefit.refused.nothing";
    const f32 height = std::max(state.result.height, 1e-6f);
    char line[256];
    i18n::Format(line, sizeof(line), "curvefit.tracks", static_cast<unsigned>(report.tracksLifted),
                 static_cast<unsigned>(report.tracksLeft),
                 static_cast<unsigned long long>(report.splitKeys));
    ui::WrappedText(line);
    i18n::Format(line, sizeof(line), "keyreduce.error", report.maxError,
                 100.0f * report.maxError / height, report.rmsError);
    ImGui::TextUnformatted(line);
    if (!report.repaired.empty()) {
        std::snprintf(line, sizeof(line), T("keyreduce.repaired"), static_cast<unsigned>(report.repaired.size()));
        ui::WrappedText(line);
    }
    if (!report.kept.empty()) {
        std::snprintf(line, sizeof(line), T("curvefit.kept"), static_cast<unsigned>(report.kept.size()));
        ui::WrappedText(line);
    }
    // §6.1: advice, never a decision.
    if (state.result.thinned) {
        i18n::Format(line, sizeof(line), "curvefit.thinned", *state.result.thinned,
                     100.0f * *state.result.thinned / height);
        ui::WrappedText(line);
    }

    const auto table = [&](const char* id, const std::vector<wem::CurveFitRow>& rows, bool nodes) {
        const u32 playing = PlayingClip(ctx_.app);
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
        if (nodes)
            nodeRows_.Begin(session);
        for (const wem::CurveFitRow* row : sorted) {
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
            ImGui::Text("%u / %u", row->tracksLifted, row->tracksLifted + row->tracksLeft);
            ImGui::TableNextColumn();
            ImGui::Text("%.3f%%", 100.0f * row->maxError / height);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip(T("keyreduce.units.exact"), row->maxError);
        }
        if (nodes)
            nodeRows_.End(session);
        ImGui::EndTable();
    };
    if (ui::Section("keyreduce.clips", ui::Icon::Sequences, false))
        table("##clipFits", report.clips, false);
    if (ui::Section("curvefit.nodes", ui::Icon::Nodes))
        table("##nodeFits", report.nodes, true);
    ImGui::EndDisabled();
}

void CurveFitEditor::BuildShown(bool current) {
    edit::CurveFitState& state = ctx_.app.Edit().Workshop().fit;
    const wem::CurveFitReport& report = state.result.report;
    // The last result stays, dimmed, while the next is worked out.
    ImGui::BeginDisabled(!current);
    char line[256];
    const f64 fewer =
        report.keysBefore > 0
            ? 100.0 * static_cast<f64>(report.keysBefore - std::min(report.keysAfter, report.keysBefore)) /
                  static_cast<f64>(report.keysBefore)
            : 0.0;
    i18n::Format(line, sizeof(line), "keyreduce.keys",
                 static_cast<unsigned long long>(report.keysBefore),
                 static_cast<unsigned long long>(report.keysAfter), fewer);
    ImGui::TextUnformatted(line);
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
    ImGui::EndDisabled();
}

void CurveFitEditor::StartRun(edit::EditSession& session) {
    edit::CurveFitState& state = ctx_.app.Edit().Workshop().fit;
    auto job = std::make_shared<Job>();
    job->document = session.Document();
    job->model = session.ModelIndex();
    job->options = edit::CurveFitOptionsOf(session.State<edit::CurveFitSettings>(), state, job->document,
                                           job->model, state.nodes);
    job->run.clips = job->options.clips;
    job->run.height = wem::ModelHeight(job->document.models[job->model]);
    job->run.session = session.Serial();
    job->run.revision = session.Revision();
    job->run.serial = state.serial;
    state.status.Clear();
    const std::string title = T("curvefit.running");
    run_.Start(
        {job->run.session, job->run.revision, job->run.serial}, "curvefit.running",
        [job, title](io::ProgressMonitor& monitor, const std::function<bool()>& stopped) {
            monitor.Begin(title, job->run.clips.size());
            job->run.thinned = wem::ThinnedAt(job->document, job->model, job->options);
            job->options.cancelled = stopped;
            job->options.progress = [&monitor](u32 done, u32 total) {
                monitor.SetProgress(static_cast<f64>(done), static_cast<f64>(total));
            };
            job->run.report = wem::FitCurves(job->document, job->model, job->options);
            job->options.cancelled = nullptr;
            job->options.progress = nullptr;
        },
        [this, job](bool finished) {
            edit::EditSession* session = ctx_.app.Edit().Session();
            if (!session || session->Serial() != job->run.session)
                return;
            WorkshopState& ws = ctx_.app.Edit().Workshop();
            if (!finished) {
                ws.fit.rest = {job->run.session, job->run.revision, job->run.serial};
                return;
            }
            job->run.fitted = std::make_shared<const wem::Document>(std::move(job->document));
            ws.fit.result = std::move(job->run);
            const wem::CurveFitReport& report = ws.fit.result.report;
            std::printf("[viewer] Workshop: curves fitted to %u tracks, keys %llu -> %llu, largest move %.4f\n",
                        report.tracksLifted, static_cast<unsigned long long>(report.keysBefore),
                        static_cast<unsigned long long>(report.keysAfter), report.maxError);
            ctx_.app.Edit().TouchWorkshop();
        });
}

} // namespace whiteout::flakes

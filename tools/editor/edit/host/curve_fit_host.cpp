// EditService's Fit Curves (SC2_CURVE_LIFT_DESIGN.md §8.1): the apply, the way
// back to lines, the staged preview, and the run an entry starts (§8.3).

#include "edit/host/curve_fit_host.h"

#include "documents/document_manager.h"
#include "documents/workshop_state.h"
#include "edit/anim_entries.h"
#include "edit/curve_fit_tool.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "io/load_task.h"
#include "localization.h"
#include "settings_ini.h"

#include <whiteout/models/wem/profile.h>

#include <cstdio>
#include <memory>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

u32 WantedCurveFitPreview(const WorkshopState& ws, const edit::EditSession& session) {
    const edit::CurveFitState& fit = ws.fit;
    return fit.showFitted && edit::ShownRun(fit.result, session.Serial(), session.Revision()) ? ws.serial : 0;
}

void StageCurveFitPreview(const WorkshopState& ws, wem::Document& staged) {
    // The same revision, so the same clips; the drawn file bakes them (§3.5).
    const edit::CurveFitRun& run = ws.fit.result;
    for (const u32 c : run.clips) {
        if (c < staged.clips.size() && c < run.fitted->clips.size())
            staged.clips[c].containers = run.fitted->clips[c].containers;
    }
}

bool EditService::ApplyCurveFit() {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return false;
    edit::EditSession& session = *doc->state.edit;
    edit::CurveFitState& fit = doc->state.workshop->fit;
    session.Settle();
    if (!edit::CurrentRun(fit.result, session.Serial(), session.Revision(), fit.serial)) {
        fit.status.Refuse(i18n::tr("curvefit.refused.stale"));
        return false;
    }
    const wem::CurveFitReport& report = fit.result.report;
    if (report.tracksLifted == 0) {
        fit.status.Refuse(i18n::tr("curvefit.refused.nothing"));
        return false;
    }
    session.Commit(edit::ApplyCurveFit(session.Document(), session.ModelIndex(), fit.result));
    char line[256];
    i18n::Format(line, sizeof(line), "curvefit.applied", static_cast<unsigned>(report.tracksLifted),
                 static_cast<unsigned long long>(report.keysBefore),
                 static_cast<unsigned long long>(report.keysAfter), report.maxError);
    fit.status.Done(line);
    fit.rest = {session.Serial(), session.Revision(), fit.serial};
    std::printf("[viewer] Workshop: %s\n", fit.status.text().c_str());
    TouchWorkshop();
    return true;
}

void EditService::FitCurvesAfterEntry(Document& doc, wem::ProfileId profile) {
    if (!Sc2Entry().fitCurves || !wem::IsStarCraft(profile) || !doc.state.edit)
        return;
    edit::EditSession& session = *doc.state.edit;
    struct Job {
        wem::Document document;
        u32 model = 0;
        wem::CurveFitOptions options;
        edit::CurveFitRun run;
    };
    auto job = std::make_shared<Job>();
    job->document = session.Document();
    job->model = session.ModelIndex();
    // Every animation, at the tool's saved settings.
    job->options = edit::CurveFitOptionsOf(session.State<edit::CurveFitSettings>(), edit::CurveFitState{},
                                           job->document, job->model, {});
    job->run.clips = job->options.clips;
    job->run.height = wem::ModelHeight(job->document.models[job->model]);
    job->run.session = session.Serial();
    job->run.revision = session.Revision();
    const std::string title = i18n::tr("curvefit.running");
    tasks_.Run(
        title,
        [job, title](io::ProgressMonitor& monitor) {
            monitor.Begin(title, job->run.clips.size());
            job->options.cancelled = [&monitor] { return monitor.Cancelled(); };
            job->options.progress = [&monitor](u32 done, u32 total) {
                monitor.SetProgress(static_cast<f64>(done), static_cast<f64>(total));
            };
            job->run.report = wem::FitCurves(job->document, job->model, job->options);
            job->options.cancelled = nullptr;
            job->options.progress = nullptr;
            return io::TaskResult::Ok();
        },
        // A cancel, or a fit that lifts nothing, leaves the model as entered.
        [this, job](const io::TaskOutcome& outcome) {
            Document* owner = nullptr;
            for (i32 i = 0; i < documents_.Count() && !owner; ++i) {
                Document* at = documents_.At(i);
                if (at && at->state.edit && at->state.edit->Serial() == job->run.session)
                    owner = at;
            }
            if (!outcome.ok || outcome.cancelled || !owner || job->run.report.tracksLifted == 0)
                return;
            edit::EditSession& session = *owner->state.edit;
            session.Settle();
            if (session.Revision() != job->run.revision) {
                SetStatus(i18n::tr("curvefit.refused.stale"));
                return;
            }
            job->run.fitted = std::make_shared<const wem::Document>(std::move(job->document));
            session.Commit(edit::ApplyCurveFit(session.Document(), job->model, job->run));
            const wem::CurveFitReport& report = job->run.report;
            char line[256];
            i18n::Format(line, sizeof(line), "edit.sc2_fitted",
                         static_cast<unsigned>(report.tracksLifted),
                         static_cast<unsigned long long>(report.keysBefore),
                         static_cast<unsigned long long>(report.keysAfter));
            SetStatus(line);
            std::printf("[viewer] Edit Mode: %s\n", line);
            TouchWorkshop();
        },
        /*cancellable=*/true, /*modal=*/false);
}

bool EditService::BakeCurvesToLinear() {
    Document* doc = documents_.Active();
    if (!doc || !doc->state.edit)
        return false;
    edit::EditSession& session = *doc->state.edit;
    edit::CurveFitState& fit = doc->state.workshop->fit;
    session.Settle();
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const std::vector<u32> clips = edit::CurveFitClips(fit, document, model);
    const std::vector<u32> channels =
        fit.selectedNodes ? edit::NodeChannels(document, model, fit.nodes) : std::vector<u32>{};
    std::pair<u64, u64> keys;
    edit::AnimEdit step = edit::BakeToLinear(document, model, clips, channels, &keys);
    if (step.empty()) {
        fit.status.Refuse(i18n::tr("curvefit.bake.nothing"));
        return false;
    }
    session.Commit(std::move(step));
    char line[256];
    i18n::Format(line, sizeof(line), "curvefit.baked", static_cast<unsigned long long>(keys.first),
                 static_cast<unsigned long long>(keys.second));
    fit.status.Done(line);
    fit.rest = {session.Serial(), session.Revision(), fit.serial};
    std::printf("[viewer] Workshop: %s\n", fit.status.text().c_str());
    TouchWorkshop();
    return true;
}

} // namespace whiteout::flakes

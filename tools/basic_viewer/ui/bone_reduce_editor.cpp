#include "ui/bone_reduce_editor.h"

#include "app/viewer_app.h"
#include "edit/bone_reduce_tool.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "io/load_task.h"
#include "io/progress.h"
#include "localization.h"
#include "ui/ui_context.h"

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <memory>
#include <string>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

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

/// What one finding takes to its thread and brings back.
struct Job {
    wem::Document document;
    u32 model = 0;
    wem::skinning::BoneReduceOptions options;
    edit::BoneReduceRun run;
    wem::skinning::BoneReducePlan plan;
};

} // namespace

BoneReduceEditor::BoneReduceEditor(UiContext& ctx) : ctx_(ctx) {}

void BoneReduceEditor::Build(edit::EditSession& session) {
    edit::BoneReduceState& state = ctx_.app.Edit().BoneReduce();
    Note("bonereduce.intro");

    const char* tiers[] = {T("bonereduce.quality.low"), T("bonereduce.quality.medium"), T("bonereduce.quality.high"),
                           T("bonereduce.quality.ultra")};
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9.0f);
    if (ImGui::Combo(T("bonereduce.quality"), &state.quality, tiers, IM_ARRAYSIZE(tiers)))
        ++state.serial;
    Tip("bonereduce.quality.tip");
    if (ImGui::Checkbox(T("bonereduce.cap"), &state.capped))
        ++state.serial;
    Tip("bonereduce.cap.tip");
    ImGui::SameLine();
    ImGui::BeginDisabled(!state.capped);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
    if (ImGui::InputInt(T("bonereduce.cap.bones"), &state.keep)) {
        state.keep = std::clamp(state.keep, 1, 4096);
        ++state.serial;
    }
    ImGui::EndDisabled();

    const bool current = edit::CurrentRun(state.result, session.Serial(), session.Revision(), state.serial);
    if (!running_ && !current)
        StartRun(session);
    ImGui::Separator();
    if (!current) {
        Note("bonereduce.running");
        return;
    }
    const wem::skinning::BoneReducePlan& plan = *state.result.plan;
    if (plan.dropped.empty()) {
        Note("bonereduce.none");
    } else {
        char line[256];
        std::snprintf(line, sizeof(line), T("bonereduce.found"), static_cast<unsigned>(plan.dropped.size()),
                      static_cast<unsigned>(plan.bonesBefore), static_cast<double>(plan.rms),
                      static_cast<double>(plan.worst));
        ImGui::TextWrapped("%s", line);
    }
    ImGui::BeginDisabled(plan.dropped.empty());
    if (ImGui::Button(T("bonereduce.apply")))
        ctx_.app.Edit().ApplyBoneReduce();
    ImGui::EndDisabled();
    Tip("bonereduce.apply.tip");
    if (!state.status.empty())
        ImGui::TextWrapped("%s", state.status.c_str());
}

void BoneReduceEditor::StartRun(edit::EditSession& session) {
    edit::BoneReduceState& state = ctx_.app.Edit().BoneReduce();
    auto job = std::make_shared<Job>();
    job->document = session.Document();
    job->model = session.ModelIndex();
    job->options = edit::BoneReduceOptionsOf(state.quality, state.capped ? static_cast<u32>(state.keep) : 0u);
    job->run.session = session.Serial();
    job->run.revision = session.Revision();
    job->run.serial = state.serial;
    running_ = true;
    state.status.clear();
    const std::string title = T("bonereduce.running");
    ctx_.app.Tasks().Run(
        title,
        [job, title](io::ProgressMonitor& monitor) {
            monitor.Begin(title, 0);
            job->options.cancelled = [&monitor] { return monitor.Cancelled(); };
            job->plan = wem::skinning::PlanBoneReduction(job->document, job->model, job->options);
            job->options.cancelled = nullptr;
            return io::TaskResult::Ok();
        },
        [this, job](const io::TaskOutcome& outcome) {
            running_ = false;
            edit::EditSession* session = ctx_.app.Edit().Session();
            if (!outcome.ok || outcome.cancelled || job->plan.cancelled || !session ||
                session->Serial() != job->run.session)
                return;
            job->run.plan = std::make_shared<const wem::skinning::BoneReducePlan>(std::move(job->plan));
            edit::BoneReduceState& found = ctx_.app.Edit().BoneReduce();
            found.result = std::move(job->run);
            std::printf("[viewer] Workshop: %u of %u bones can go, %.4f RMS, %.4f at most\n",
                        static_cast<unsigned>(found.result.plan->dropped.size()),
                        static_cast<unsigned>(found.result.plan->bonesBefore),
                        static_cast<double>(found.result.plan->rms), static_cast<double>(found.result.plan->worst));
            ctx_.app.Edit().TouchWorkshop();
        },
        /*cancellable=*/true, /*modal=*/false);
}

} // namespace whiteout::flakes

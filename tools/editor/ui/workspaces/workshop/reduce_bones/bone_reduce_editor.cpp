#include "edit/key_reduce_tool.h"
#include "icon.h"
#include "imgui_palette.h"
#include "ui/text_layout.h"
#include "ui/widgets.h"
#include "ui/workspaces/workshop/reduce_bones/bone_reduce_editor.h"
#include "ui/workspaces/workshop/tool_foot.h"

#include "app/viewer_app.h"
#include "edit/bone_reduce_tool.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "features/face_files.h"
#include "io/load_task.h"
#include "io/progress.h"
#include "localization.h"
#include "number_fields.h"
#include "ui/form_kit.h"
#include "ui/ui_context.h"

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

using form_kit::T;
using form_kit::Tip;

/// What one finding takes to its thread and brings back.
struct Job {
    wem::Document document;
    u32 model = 0;
    wem::skinning::BoneReduceOptions options;
    edit::BoneReduceRun run;
    wem::skinning::BoneReducePlan plan;
};

} // namespace

BoneReduceEditor::BoneReduceEditor(UiContext& ctx) : ctx_(ctx), run_(ctx) {}

void BoneReduceEditor::Build(edit::EditSession& session, ToolFoot& foot) {
    edit::BoneReduceState& state = ctx_.app.Edit().BoneReduce();
    edit::BoneReduceSettings& settings = session.State<edit::BoneReduceSettings>();
    foot.message = &state.status;
    foot.main = {"bonereduce.apply", ui::Icon::RemoveBone, "bonereduce.apply.tip", nullptr, false,
                 [this] { ctx_.app.Edit().ApplyBoneReduce(); }};

    const char* tiers[] = {T("bonereduce.quality.low"), T("bonereduce.quality.medium"), T("bonereduce.quality.high"),
                           T("bonereduce.quality.ultra")};
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9.0f);
    if (ImGui::Combo(T("bonereduce.quality"), &settings.quality, tiers, IM_ARRAYSIZE(tiers)))
        ++state.serial;
    Tip("bonereduce.quality.tip");
    if (ImGui::Checkbox(T("bonereduce.cap"), &settings.capped))
        ++state.serial;
    Tip("bonereduce.cap.tip");
    ImGui::SameLine();
    ImGui::BeginDisabled(!settings.capped);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
    if (ui::InputInt(T("bonereduce.cap.bones"), &settings.keep)) {
        settings.keep = std::clamp(settings.keep, 1, 4096);
        ++state.serial;
    }
    // A number being typed is not one yet.
    const bool held = ImGui::IsItemActive();
    ImGui::EndDisabled();

    const edit::RunKey now{session.Serial(), session.Revision(), state.serial};
    const bool current = edit::CurrentRun(state.result, now.session, now.revision, now.serial);
    if (run_.Wants(now, current, state.rest, held))
        StartRun(session);
    foot.main.refusal = run_.Refusal(now, current, state.rest);
    foot.main.refusalSaid = foot.main.refusal != nullptr;
    foot.rows = [this, &state, now, current] {
        if (run_.Row(now, current, state.rest))
            state.status.Note(T("tool.run.stopped"));
    };
    if (!state.result.plan || state.result.session != now.session || state.result.revision != now.revision)
        return;
    const wem::skinning::BoneReducePlan& plan = *state.result.plan;
    if (plan.dropped.empty()) {
        if (current)
            foot.main.refusal = "bonereduce.none";
        return;
    }
    // The last finding stays, dimmed, while the next is worked out.
    ImGui::SeparatorText(T("keyreduce.result"));
    ImGui::BeginDisabled(!current);
    char line[256];
    i18n::Format(line, sizeof(line), "bonereduce.found", static_cast<unsigned>(plan.dropped.size()),
                 static_cast<unsigned>(plan.bonesBefore), static_cast<double>(plan.rms),
                 static_cast<double>(plan.worst));
    ui::WrappedText(line);
    BuildDropped(session, plan);
    ImGui::EndDisabled();
}

void BoneReduceEditor::BuildDropped(edit::EditSession& session, const wem::skinning::BoneReducePlan& plan) {
    if (!ui::Section("bonereduce.dropped", ui::Icon::Nodes))
        return;
    const wem::NodeTree& tree = session.Document().models[session.ModelIndex()].nodes;
    ui::InkDash(ui::ChromeInk(edit::KeyErrorRgba(1.0f)));
    ImGui::SameLine();
    ImGui::TextDisabled("%s", T("bonereduce.marked"));
    // By the tree's order, which is how the model lists its bones.
    std::vector<u32> dropped = plan.dropped;
    std::sort(dropped.begin(), dropped.end());
    if (ImGui::BeginChild("##dropped", ImVec2(0.0f, std::max(ImGui::GetContentRegionAvail().y,
                                                            ImGui::GetTextLineHeightWithSpacing() * 8.0f)),
                          ImGuiChildFlags_Borders)) {
        nodeRows_.Begin(session);
        for (const u32 node : dropped) {
            if (node >= tree.size())
                continue;
            ImGui::PushID(static_cast<int>(node));
            nodeRows_.Row(session, tree.nodes[node].name.c_str(), node);
            ImGui::PopID();
        }
        nodeRows_.End(session);
    }
    ImGui::EndChild();
}

void BoneReduceEditor::StartRun(edit::EditSession& session) {
    edit::BoneReduceState& state = ctx_.app.Edit().BoneReduce();
    auto job = std::make_shared<Job>();
    job->document = session.Document();
    job->model = session.ModelIndex();
    const edit::BoneReduceSettings& settings = session.State<edit::BoneReduceSettings>();
    job->options =
        edit::BoneReduceOptionsOf(settings.quality, settings.capped ? static_cast<u32>(settings.keep) : 0u,
                                  job->document.models[job->model].nodes, ActiveFaceBones(ctx_.app));
    job->run.session = session.Serial();
    job->run.revision = session.Revision();
    job->run.serial = state.serial;
    state.status.Clear();
    const std::string title = T("bonereduce.running");
    run_.Start(
        {job->run.session, job->run.revision, job->run.serial}, "bonereduce.running",
        [job, title](io::ProgressMonitor& monitor, const std::function<bool()>& stopped) {
            monitor.Begin(title, 0);
            job->options.cancelled = stopped;
            job->plan = wem::skinning::PlanBoneReduction(job->document, job->model, job->options);
            job->options.cancelled = nullptr;
        },
        [this, job](bool finished) {
            edit::EditSession* session = ctx_.app.Edit().Session();
            if (!session || session->Serial() != job->run.session)
                return;
            edit::BoneReduceState& found = ctx_.app.Edit().BoneReduce();
            if (!finished || job->plan.cancelled) {
                found.rest = {job->run.session, job->run.revision, job->run.serial};
                return;
            }
            job->run.plan = std::make_shared<const wem::skinning::BoneReducePlan>(std::move(job->plan));
            found.result = std::move(job->run);
            std::printf("[viewer] Workshop: %u of %u bones can go, %.4f RMS, %.4f at most\n",
                        static_cast<unsigned>(found.result.plan->dropped.size()),
                        static_cast<unsigned>(found.result.plan->bonesBefore),
                        static_cast<double>(found.result.plan->rms), static_cast<double>(found.result.plan->worst));
            ctx_.app.Edit().TouchWorkshop();
        });
}

} // namespace whiteout::flakes

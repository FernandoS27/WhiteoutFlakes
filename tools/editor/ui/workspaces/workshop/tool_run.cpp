#include "ui/workspaces/workshop/tool_run.h"

#include "app/viewer_app.h"
#include "io/progress.h"
#include "localization.h"
#include "ui/form_kit.h"
#include "ui/ui_context.h"

#include <imgui.h>

#include <utility>

namespace whiteout::flakes {

using form_kit::T;
using form_kit::Tip;

bool ToolRun::Wants(const edit::RunKey& now, bool current, const edit::RunKey& rest, bool held) {
    if (stop_ && !(key_ == now))
        Stop();
    return !stop_ && !current && !held && !(rest == now);
}

void ToolRun::Stop() {
    if (stop_)
        stop_->store(true);
    stop_.reset();
}

void ToolRun::Start(const edit::RunKey& key, const char* titleKey, Body body, std::function<void(bool)> done) {
    Stop();
    key_ = key;
    titleKey_ = titleKey;
    const auto stop = std::make_shared<std::atomic<bool>>(false);
    stop_ = stop;
    task_ = ctx_.app.Tasks().Run(
        T(titleKey),
        [body = std::move(body), stop](io::ProgressMonitor& monitor) {
            const std::function<bool()> stopped = [&monitor, stop] { return stop->load() || monitor.Cancelled(); };
            if (!stopped())
                body(monitor, stopped);
            return io::TaskResult::Ok();
        },
        [this, done = std::move(done), stop](const io::TaskOutcome& outcome) {
            if (stop->load())
                return;
            if (stop_ == stop)
                stop_.reset();
            done(outcome.ok && !outcome.cancelled);
        },
        /*cancellable=*/true, /*modal=*/false);
}

bool ToolRun::Row(const edit::RunKey& now, bool current, edit::RunKey& rest) {
    const auto width = [](const char* key) {
        return ImGui::CalcTextSize(T(key)).x + ImGui::GetStyle().FramePadding.x * 2.0f;
    };
    if (stop_) {
        const io::ProgressSnapshot at = ctx_.app.Tasks().Poll();
        const bool own = at.active && at.title == T(titleKey_);
        const f32 share = own && !at.indeterminate ? at.fraction : -1.0f * static_cast<f32>(ImGui::GetTime());
        const f32 button = width("app.cancel");
        ImGui::ProgressBar(share, ImVec2(-(button + ImGui::GetStyle().ItemSpacing.x), ImGui::GetFrameHeight()),
                           T(titleKey_));
        ImGui::SameLine();
        const bool pressed = ImGui::Button(T("app.cancel"), ImVec2(button, 0.0f));
        Tip("tool.run.cancel.tip");
        if (!pressed)
            return false;
        rest = now;
        Stop();
        return true;
    }
    if (current) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", T("tool.run.current"));
        return false;
    }
    if (rest == now) {
        if (ImGui::Button(T("tool.run.again")))
            rest = {};
        Tip("tool.run.again.tip");
        return false;
    }
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", T("tool.run.held"));
    return false;
}

} // namespace whiteout::flakes

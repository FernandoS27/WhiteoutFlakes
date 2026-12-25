#include "ui/workspaces/workshop/tool_scope_form.h"

#include "edit/edit_session.h"
#include "edit/tool_scope.h"
#include "localization.h"
#include "ui/button_grid.h"
#include "ui/form_kit.h"
#include "ui/pick_lists.h"
#include "ui/ui_context.h"
#include "ui/workspaces/workshop/playing_clip.h"

#include <whiteout/models/wem/document.h>

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <vector>

namespace whiteout::flakes {

using form_kit::Id;
using form_kit::T;
using form_kit::Tip;

void BuildToolScope(UiContext& ctx, const edit::EditSession& session, edit::ToolScope& scope,
                    ui::AnimationChecklist& clips, bool every, const char* everyTip, const char* nodesTip) {
    const ::whiteout::models::wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    bool changed = false;

    ImGui::SeparatorText(T("keyreduce.scope"));
    ImGui::BeginDisabled(every);
    if (ImGui::RadioButton(T("keyreduce.scope.all"), scope.allClips || every)) {
        changed = !scope.allClips;
        scope.allClips = true;
    }
    ImGui::SameLine();
    if (ImGui::RadioButton(T("keyreduce.scope.picked"), !scope.allClips && !every)) {
        changed = scope.allClips;
        scope.allClips = false;
    }
    ImGui::EndDisabled();
    if (every)
        Tip(everyTip);
    if (!scope.allClips && !every) {
        std::vector<ui::AnimationRow> rows;
        for (u32 c = 0; c < document.clips.size(); ++c)
            if (document.clips[c].model == model)
                rows.push_back({c, document.clips[c].name, document.clips[c].duration});
        const f32 height = ImGui::GetFrameHeightWithSpacing() * std::min<f32>(8.0f, static_cast<f32>(rows.size())) +
                           ImGui::GetStyle().WindowPadding.y * 2.0f;
        const ui::AnimationChecklist::Result did =
            clips.Build("##scope", rows, scope.picked, nullptr, PlayingClip(ctx.app), height, "tool.scope.clip.tip");
        changed = changed || did.changed;
        if (did.clicked)
            PlayClip(ctx.app, *did.clicked);
    }

    std::vector<u32> selected = session.Selection().Nodes();
    std::sort(selected.begin(), selected.end());
    char label[128];
    std::snprintf(label, sizeof(label), T("keyreduce.scope.nodes"),
                  static_cast<unsigned>(scope.selectedNodes ? scope.nodes.size() : selected.size()));
    if (ImGui::Checkbox(label, &scope.selectedNodes)) {
        scope.nodes = selected;
        changed = true;
    }
    Tip(nodesTip);
    if (scope.selectedNodes) {
        ImGui::BeginDisabled(selected.empty() || selected == scope.nodes);
        if (ui::KeyButton("tool.scope.take", ui::Icon::Pointer)) {
            scope.nodes = selected;
            changed = true;
        }
        ImGui::EndDisabled();
        Tip("tool.scope.take.tip");
    }
    if (changed)
        ++scope.serial;
}

const char* EmptyScopeKey(const edit::ToolScope& scope, usize clips) {
    if (clips == 0)
        return "tool.scope.no_clips";
    return scope.selectedNodes && scope.nodes.empty() ? "tool.scope.no_nodes" : nullptr;
}

} // namespace whiteout::flakes

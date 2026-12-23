// A node's visibility guide (node_fields.h).

#include "ui/services/node_fields.h"

#include "edit/anim_clip_read.h"
#include "edit/corn_guide.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/facefx_edit.h"
#include "edit/sc2_effect_fields.h"
#include "ui/form_kit.h"
#include "ui/pick_lists.h"
#include "ui/sc2_forces_form.h"
#include "ui/services/node_overlay.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <cstdio>
#include <string>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

namespace {

using form_kit::T;

} // namespace

void NodeInspector::Fields::VisibilityGuide(std::string& guide) {
    ImGui::PushID("guide");
    ImGui::SeparatorText(T("edit.guide.title"));
    // One text, so it is set whole: which part of it differs is not said.
    if (spread_.Mixed(&guide, sizeof(guide)))
        ui::WrappedTextDisabled(T("edit.guide.mixed"));
    const edit::CornGuide decoded = edit::DecodeCornGuide(guide);
    const auto write = [&](const edit::CornGuide& next) {
        Discrete("##guide", guide, [&](std::string& v) {
            v = edit::EncodeCornGuide(next);
            return true;
        });
    };

    bool always = decoded.alwaysOn;
    if (ImGui::Checkbox(T("edit.guide.default"), &always)) {
        edit::CornGuide next = decoded;
        next.alwaysOn = always;
        write(next);
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("%s", T("edit.guide.default.tip"));

    // The model's animations, which is what an exception is matched against.
    std::vector<std::string> animations;
    const wem::Document& document = session_.Document();
    for (u32 c = 0; c < document.clips.size(); ++c)
        if (edit::IsModelClip(document, session_.ModelIndex(), c) && !edit::IsGlobalLoop(document.clips[c]))
            animations.push_back(document.clips[c].name);

    ImGui::TextDisabled("%s", T(decoded.alwaysOn ? "edit.guide.hidden_in" : "edit.guide.shown_in"));
    if (decoded.exceptions.empty())
        ImGui::TextDisabled("  %s", T("edit.guide.none"));
    for (u32 i = 0; i < decoded.exceptions.size(); ++i) {
        const std::string& name = decoded.exceptions[i];
        ImGui::PushID(static_cast<i32>(i));
        if (ImGui::SmallButton("x")) {
            edit::CornGuide next = decoded;
            next.exceptions.erase(next.exceptions.begin() + i);
            write(next);
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", T("edit.guide.remove"));
        ImGui::SameLine();
        // A name reaches every animation containing it, so say which.
        std::string matched;
        i32 count = 0;
        for (const std::string& animation : animations) {
            if (!edit::CornGuideMatches(name, animation))
                continue;
            matched += (count++ != 0 ? "\n" : "") + animation;
        }
        char line[256];
        std::snprintf(line, sizeof(line), T("edit.guide.matches"), count);
        ImGui::Text("%s  (%s)", name.c_str(), line);
        if (!matched.empty() && ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", matched.c_str());
        ImGui::PopID();
    }

    // Add: one of the model's animations, or any name or part of one.
    const auto listed = [&](const std::string& name) {
        for (const std::string& e : decoded.exceptions)
            if (e.size() == name.size() && edit::CornGuideMatches(e, name))
                return true;
        return false;
    };
    if (ui::SearchCombo combo(T("edit.guide.add"), T("edit.guide.add.preview"), animations.size()); combo) {
        for (u32 i = 0; i < animations.size(); ++i) {
            if (listed(animations[i]))
                continue;
            ImGui::PushID(static_cast<i32>(i));
            if (combo.Row(animations[i].c_str(), false)) {
                edit::CornGuide next = decoded;
                next.exceptions.push_back(animations[i]);
                write(next);
            }
            ImGui::PopID();
        }
    }
    ImGui::InputTextWithHint("##name", T("edit.guide.name_hint"), &panel_.guideName_);
    // A comma or an equals sign would split the name when the game reads it.
    const bool typed = !panel_.guideName_.empty() &&
                       panel_.guideName_.find_first_of(",=") == std::string::npos && !listed(panel_.guideName_);
    ImGui::BeginDisabled(!typed);
    if (ImGui::Button(T("edit.guide.add_name"))) {
        edit::CornGuide next = decoded;
        next.exceptions.push_back(panel_.guideName_);
        panel_.guideName_.clear();
        write(next);
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", T("edit.guide.add_name.tip"));

    // The string itself, as the file keeps it.
    if (ImGui::TreeNode(T("edit.guide.text"))) {
        Text("edit.field.visibility_guide", guide);
        ImGui::TreePop();
    }
    ImGui::PopID();
}

} // namespace whiteout::flakes

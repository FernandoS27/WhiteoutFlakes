#include "ui/workspaces/skin/bone_picker.h"

#include "edit/skin_bone_tree.h"
#include "localization.h"
#include "ui/workspaces/skin/skin_overlay.h"

#include <imgui.h>

#include <algorithm>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

namespace {

ImU32 SwatchOf(u32 packed) {
    return IM_COL32(packed & 0xFFu, (packed >> 8) & 0xFFu, (packed >> 16) & 0xFFu, 255);
}

} // namespace

u32 BonePicker::Build(const edit::EditSession& session, u32 exclude) {
    const wem::NodeTree& tree = session.Document().models[session.ModelIndex()].nodes;
    if (ImGui::IsWindowAppearing()) {
        filter_[0] = '\0';
        ImGui::SetKeyboardFocusHere();
    }
    const f32 width = ImGui::GetFontSize() * 15.0f;
    ImGui::SetNextItemWidth(width);
    const bool entered = ImGui::InputTextWithHint("##bonepicker.filter", i18n::tr("skin.panel.filter"), filter_,
                                                  sizeof(filter_), ImGuiInputTextFlags_EnterReturnsTrue);
    const auto choosable = [&](u32 node) {
        return node < tree.size() && node != exclude && tree.nodes[node].kind == wem::NodeKind::Bone;
    };

    u32 chosen = wem::kInvalidNode;
    // One row: its depth, its swatch, its name. A path row and a bone that
    // cannot be chosen are shown, faint, because the tree needs them.
    const auto row = [&](u32 node, u8 depth, bool path) {
        ImGui::PushID(static_cast<i32>(node));
        const f32 indent = ImGui::GetFontSize() * 0.8f * static_cast<f32>(depth);
        if (indent > 0.0f) {
            ImGui::Dummy(ImVec2(indent, 0.0f));
            ImGui::SameLine(0.0f, 0.0f);
        }
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const f32 side = ImGui::GetTextLineHeight() * 0.62f;
        const f32 pad = (ImGui::GetTextLineHeight() - side) * 0.5f;
        if (!path)
            ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(at.x, at.y + pad), ImVec2(at.x + side, at.y + pad + side),
                                                      SwatchOf(overlay_.WeightColourOf(node)), 2.0f);
        ImGui::Dummy(ImVec2(side + ImGui::GetStyle().ItemInnerSpacing.x, 0.0f));
        ImGui::SameLine();
        const bool pick = !path && choosable(node);
        ImGui::BeginDisabled(!pick);
        const std::string& name = tree.nodes[node].name;
        if (ImGui::Selectable(name.empty() ? "##unnamed" : name.c_str(), false) && pick)
            chosen = node;
        ImGui::EndDisabled();
        ImGui::PopID();
    };

    // The recent bones first: the two bones either side of a joint are the ones
    // chosen over and over, and they are here before any typing.
    if (filter_[0] == '\0' && !session.RecentBones().empty()) {
        ImGui::TextDisabled("%s", i18n::tr("skin.picker.recent"));
        ImGui::PushID("recent");
        for (const u32 bone : session.RecentBones())
            if (bone < tree.size())
                row(bone, 0, false);
        ImGui::PopID();
        ImGui::Separator();
    }

    edit::BoneTreeOptions options;
    options.filter = filter_;
    const std::vector<u8> absent = session.AbsentNodes();
    options.absent = absent;
    const std::vector<edit::BoneRow> rows = edit::BuildBoneRows(tree, overlay_.Frame().pointsPerBone, options);
    if (entered) {
        const auto first = std::find_if(rows.begin(), rows.end(),
                                        [&](const edit::BoneRow& r) { return !r.path && choosable(r.node); });
        if (first != rows.end())
            chosen = first->node;
    }
    const f32 rowHeight = ImGui::GetTextLineHeightWithSpacing();
    const f32 height = rowHeight * static_cast<f32>(std::clamp<usize>(rows.size(), 1, 14)) +
                       ImGui::GetStyle().WindowPadding.y * 2.0f;
    if (ImGui::BeginChild("##bonepicker.tree", ImVec2(width, height), ImGuiChildFlags_Borders)) {
        if (rows.empty())
            ImGui::TextDisabled("%s", i18n::tr("skin.panel.empty"));
        for (const edit::BoneRow& r : rows)
            row(r.node, r.depth, r.path);
    }
    ImGui::EndChild();
    return chosen;
}

} // namespace whiteout::flakes

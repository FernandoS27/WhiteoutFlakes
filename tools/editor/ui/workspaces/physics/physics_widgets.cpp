#include "ui/hotkeys.h"
#include "ui/text_layout.h"
#include "ui/workspaces/physics/physics_widgets.h"

#include "edit/physics_create.h"
#include "edit/physics_tune.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "ui/force_channels.h"

#include <imgui_internal.h> // ImGuiItemFlags_MixedValue

#include <algorithm>
#include <cctype>
#include <cmath>
#include <string>
#include <vector>

namespace whiteout::flakes::physics_ui {

namespace wem = ::whiteout::models::wem;

static_assert(std::size(kRangeKeys) == static_cast<usize>(edit::RangePreset::Count));
static_assert(std::size(kPivotKeys) == static_cast<usize>(edit::JoinPivot::Count));

const char* StartKey(wem::RigStart start) {
    switch (start) {
    case wem::RigStart::OnDeath:
        return "physics.start.on_death";
    case wem::RigStart::Always:
        return "physics.start.always";
    case wem::RigStart::Never:
        return "physics.start.never";
    default:
        return "physics.start.animated";
    }
}

std::string NodeName(const wem::NodeTree& tree, u32 node) {
    return node < tree.size() ? tree.nodes[node].name : std::string(T("physics.root"));
}

bool Contains(const std::vector<u32>& ids, u32 id) {
    return std::find(ids.begin(), ids.end(), id) != ids.end();
}

const char* CageKindKey(wem::ClothCageKind kind) {
    switch (kind) {
    case wem::ClothCageKind::Auto:
        return "physics.cloth.cage.auto";
    case wem::ClothCageKind::AsModelled:
        return "physics.cloth.cage.as_modelled";
    case wem::ClothCageKind::Grid:
        return "physics.cloth.cage.grid";
    case wem::ClothCageKind::Strip:
        return "physics.cloth.cage.strip";
    case wem::ClothCageKind::Reduced:
        return "physics.cloth.cage.reduced";
    case wem::ClothCageKind::FromFaces:
        return "physics.cloth.cage.from_faces";
    case wem::ClothCageKind::Count:
        break;
    }
    return "physics.cloth.cage.auto";
}

const char* BakeIntoKey(wem::ClothBakeInto into) {
    return into == wem::ClothBakeInto::FullDetail ? "physics.cloth.bake_into.full" : "physics.cloth.bake_into.bones";
}

/// @p bones' names, comma-separated, or @p none's text.
std::string BoneNames(const wem::NodeTree& tree, const std::vector<u32>& bones, const char* none) {
    std::string names;
    for (const u32 bone : bones) {
        if (bone >= tree.size())
            continue;
        names += names.empty() ? "" : ", ";
        names += tree.nodes[bone].name;
    }
    return names.empty() ? std::string(T(none)) : names;
}

/// The cloth bones as a line of names and a ▾ that ticks bones in and out,
/// filtered as typed (Blizzard's *Add Skin Bones*, *Remove Skin Bones*).
/// True when @p bones changed.
bool BoneChecklist(const char* key, const wem::NodeTree& tree, std::vector<u32>& bones, const char* none) {
    bool changed = false;
    // One popup is open at a time, so one buffer serves every list; emptied
    // at each opening, so a filter never carries to another list or document.
    static char filter[64] = "";
    ImGui::PushID(key);
    ui::WrappedText(BoneNames(tree, bones, none).c_str());
    if (ImGui::Button(Id(key).c_str())) {
        ImGui::OpenPopup("##bones");
        filter[0] = 0;
    }
    if (ImGui::IsItemHovered())
        ui::Tooltip(T((std::string(key) + ".tip").c_str()));
    if (ImGui::BeginPopup("##bones")) {
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14.0f);
        ImGui::InputTextWithHint("##filter", T("physics.cloth.bones.filter"), filter, sizeof filter);
        ImGui::BeginChild("##list", ImVec2(ImGui::GetFontSize() * 16.0f, ImGui::GetFontSize() * 18.0f));
        for (u32 n = 0; n < tree.size(); ++n) {
            const wem::Node& node = tree.nodes[n];
            if (node.removed || node.kind != wem::NodeKind::Bone)
                continue;
            if (filter[0] != 0) {
                std::string a = node.name, b = filter;
                for (char& c : a)
                    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                for (char& c : b)
                    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                if (a.find(b) == std::string::npos)
                    continue;
            }
            bool in = Contains(bones, n);
            ImGui::PushID(static_cast<int>(n));
            if (ImGui::Checkbox(node.name.c_str(), &in)) {
                if (in)
                    bones.insert(std::upper_bound(bones.begin(), bones.end(), n), n);
                else
                    std::erase(bones, n);
                changed = true;
            }
            ImGui::PopID();
        }
        ImGui::EndChild();
        ImGui::EndPopup();
    }
    ImGui::PopID();
    return changed;
}

/// A lit button with @p icon before its word.
bool GlyphButton(const char* label, ui::Icon icon, bool lit, ImVec2 size) {
    const ImGuiStyle& style = ImGui::GetStyle();
    const f32 glyph = ui::IconSmall();
    ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,
                        ImVec2(style.FramePadding.x * 2.0f + glyph, style.FramePadding.y));
    const bool pressed = ui::SoftButton(label, size, lit);
    ImGui::PopStyleVar(2);
    const ImVec2 lo = ImGui::GetItemRectMin();
    const ImVec2 hi = ImGui::GetItemRectMax();
    // In the middle of a button too narrow for a word.
    const f32 x = std::min(lo.x + style.FramePadding.x + glyph * 0.5f, (lo.x + hi.x) * 0.5f);
    ui::DrawIcon(ImGui::GetWindowDrawList(), icon, ImVec2(x, (lo.y + hi.y) * 0.5f), glyph, ui::SoftButtonPaint(lit));
    return pressed;
}

std::vector<f32> RowWidths(std::span<const char* const> keys, bool icons) {
    const ImGuiStyle& style = ImGui::GetStyle();
    const f32 around = icons ? style.FramePadding.x * 3.0f + ui::IconSmall() : style.FramePadding.x * 2.0f;
    std::vector<f32> widths;
    f32 left = ImGui::GetContentRegionAvail().x - style.ItemSpacing.x * static_cast<f32>(keys.size() - 1);
    for (const char* key : keys) {
        widths.push_back(std::ceil(ImGui::CalcTextSize(T(key)).x + around));
        left -= widths.back();
    }
    const f32 share = std::floor(std::max(left, 0.0f) / static_cast<f32>(keys.size()));
    for (f32& width : widths)
        width += share;
    return widths;
}

/// The tooltip of the item just drawn: @p refusal when it cannot run, else @p tip.
void TipOrRefusal(const char* tip, const char* refusal) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ui::Tooltip(T(refusal != nullptr ? refusal : tip));
}

void KeyTip(const char* key) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ui::Tooltip(hotkeys::Expand(T((std::string(key) + ".tip").c_str())).c_str());
}

const char* JointKey(wem::JointKind kind) {
    switch (kind) {
    case wem::JointKind::Spherical:
        return "physics.joint.spherical";
    case wem::JointKind::Revolute:
        return "physics.joint.revolute";
    case wem::JointKind::ConeTwist:
        return "physics.joint.cone_twist";
    case wem::JointKind::Weld:
        return "physics.joint.weld";
    case wem::JointKind::Prismatic:
        return "physics.joint.prismatic";
    default:
        return "physics.joint.distance";
    }
}

const char* ReframeTip(edit::JointFrameOp op) {
    switch (op) {
    case edit::JointFrameOp::PivotOnChild:
        return "physics.pivot.child.tip";
    case edit::JointFrameOp::PivotOnParent:
        return "physics.pivot.parent.tip";
    case edit::JointFrameOp::PivotAtContact:
        return "physics.pivot.contact.tip";
    case edit::JointFrameOp::AxisAlongBone:
        return "physics.axis.along.tip";
    case edit::JointFrameOp::AxisAcrossBend:
        return "physics.axis.across.tip";
    case edit::JointFrameOp::AxisOfHolder:
        return "physics.axis.holder.tip";
    case edit::JointFrameOp::AxisOfHeld:
        return "physics.axis.held.tip";
    case edit::JointFrameOp::TurnAboutBone:
        return "physics.axis.turn_bone.tip";
    case edit::JointFrameOp::TurnAboutUp:
        return "physics.axis.turn_up.tip";
    case edit::JointFrameOp::Flip:
        return "physics.axis.flip.tip";
    default:
        return "physics.axis.reset.tip";
    }
}

i32 ChannelGridOf(u32 mask, u32 mixed) {
    ui::ChannelGridLook look;
    look.mixed = mixed;
    return ui::ChannelGrid(mask, look);
}

} // namespace whiteout::flakes::physics_ui

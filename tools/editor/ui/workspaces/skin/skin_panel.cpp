#include "ui/workspaces/skin/skin_panel.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/live_symmetry.h"
#include "edit/skin_pose.h"
#include "edit/skin_view.h"
#include "imgui_palette.h"
#include "imgui_ribbon.h"
#include "imgui_saved_sizes.h"
#include "localization.h"
#include "renderer/core/weight_colour.h"
#include "ui/form_kit.h"
#include "ui/hotkeys.h"
#include "ui/text_layout.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"
#include "ui/widgets.h"
#include "ui/workspace_layout.h"
#include "ui/workspaces/skin/skin_overlay.h"

#include <imgui.h>

#include <whiteout/models/wem/model.h>
#include <whiteout/models/wem/skinning/generate.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;
namespace core = renderer::core;
namespace skinning = ::whiteout::models::wem::skinning;

namespace {

using form_kit::T;

/// A packed `WeightColour`, r | g<<8 | b<<16, as ImGui reads a colour. The
/// colour is the overlay's (`SkinOverlay::WeightColourOf`): the views colour a
/// bone by the RENDERER's numbering, which is not the document's.
ImU32 SwatchOf(u32 packed) {
    return IM_COL32(packed & 0xFFu, (packed >> 8) & 0xFFu, (packed >> 16) & 0xFFu, 255);
}

/// A swatch square on the current line, then the cursor after it.
void Swatch(u32 packed) {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const f32 side = ImGui::GetTextLineHeight() * 0.72f;
    const f32 pad = (ImGui::GetTextLineHeight() - side) * 0.5f;
    ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(at.x, at.y + pad), ImVec2(at.x + side, at.y + pad + side),
                                              SwatchOf(packed), 2.0f);
    ImGui::Dummy(ImVec2(side + ImGui::GetStyle().ItemInnerSpacing.x, 0.0f));
    ImGui::SameLine();
}

/// A glyph button a text line tall, for a row's padlock and its x: drawn only
/// while @p shown, so a list of unlocked bones is not a column of noise, and
/// clickable whether drawn or not.
bool RowGlyph(const char* id, ui::Icon icon, bool shown, bool enabled, ImU32 colour) {
    const f32 side = ImGui::GetTextLineHeight();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::BeginDisabled(!enabled);
    const bool clicked = ImGui::InvisibleButton(id, ImVec2(side, side));
    ImGui::EndDisabled();
    const bool hovered = ImGui::IsItemHovered();
    if (shown || hovered)
        ui::DrawIcon(ImGui::GetWindowDrawList(), icon, ImVec2(at.x + side * 0.5f, at.y + side * 0.5f), ui::IconSmall(),
                     hovered ? ImGui::GetColorU32(ImGuiCol_Text) : colour);
    return clicked && enabled;
}

/// Every Bone of the model: what Lock all and Unlock all act on.
std::vector<u32> AllBones(const wem::NodeTree& tree) {
    std::vector<u32> bones;
    for (u32 n = 0; n < tree.size(); ++n)
        if (tree.nodes[n].kind == wem::NodeKind::Bone)
            bones.push_back(n);
    return bones;
}

} // namespace

void SkinPanel::Build() {
    ViewerApp& app = ctx_.app;
    const DocumentState& state = app.Documents().ActiveState();
    edit::EditSession* session = app.Edit().Session();
    if (state.mode != ViewerMode::Edit || state.workspace != Workspace::Skin || !session)
        return;

    // The Nodes inspector's frame: no two panels are ever up together.
    if (ui::BeginSidePanel(app, Workspace::Skin, T("ribbon.mode.skin"))) {
        // UX §7's order: what the view shows, the bones, the tool's own
        // section under the bone it works with, the selection's weights, and
        // then what is wrong. Mirror and Transfer are ribbon menus now.
        BuildViewStrip();
        if (edit::AnySymmetry(*session))
            form_kit::Note("edit.mesh.symmetry.note");
        BuildBones();
        BuildBrush();
        BuildEnvelope();
        BuildPoseTool();
        BuildWeights();
        BuildStatus();
        BuildProblems();
        BuildStress();
        BuildClassic();
    }
    ImGui::End();
}

// ---- The view strip (UX §7) ------------------------------------------------------

void SkinPanel::BuildViewStrip() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    edit::SkinViewOptions& view = session->SkinView();
    // §4.2's five views and Off, the renderer's own enum values, so the strip,
    // the viewport menu and the overlay cannot drift apart.
    struct View {
        u32 mode;
        ui::Icon icon;
        const char* id;
        const char* key;
    };
    static constexpr View kViews[] = {
        {1, ui::Icon::ViewBone, "##view.bone", "viewport.weights.bone"},
        {2, ui::Icon::ViewInfluences, "##view.influences", "viewport.weights.influences"},
        {3, ui::Icon::ViewCount, "##view.count", "viewport.weights.count"},
        {4, ui::Icon::ViewProblems, "##view.problems", "viewport.weights.problems"},
        {5, ui::Icon::ViewStretch, "##view.stretch", "viewport.weights.stretch"},
        {0, ui::Icon::Hidden, "##view.off", "viewport.weights.off"},
    };
    for (usize i = 0; i < std::size(kViews); ++i) {
        if (i != 0)
            ImGui::SameLine(0.0f, ui::RibbonIconGap());
        if (ui::RibbonIconButton(kViews[i].id, kViews[i].icon, T(kViews[i].key), true,
                                 view.view == kViews[i].mode) == ui::RibbonPress::Main)
            view.view = kViews[i].mode;
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::SliderFloat("##skin.opacity", &view.opacity, 0.0f, 1.0f, T("skin.panel.opacity"));
}

// ---- The bone tree (UX §6.1, §6.2) ----------------------------------------------

const std::vector<skinning::BoneMirror>& SkinPanel::Mirrors(const edit::EditSession& session) {
    // Keyed on the session too: every session's generation starts at zero, so
    // another document's map would otherwise be read with this one's nodes.
    const u8 axis = session.SkinTools().mirrorAxis;
    if (mirrorsFor_ != session.Generation() || mirrorsAxis_ != axis || mirrorsSession_ != session.Serial()) {
        mirrors_ = overlay_.BoneMirrors();
        mirrorsFor_ = session.Generation();
        mirrorsAxis_ = axis;
        mirrorsSession_ = session.Serial();
    }
    return mirrors_;
}

void SkinPanel::BuildBones() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    const wem::Model& model = session->Document().models[session->ModelIndex()];
    const wem::NodeTree& tree = model.nodes;

    // The shots have no pointer: the row they name becomes the primary here.
    if (shotBone_ != ~0u) {
        session->SetPrimaryBone(shotBone_);
        shotBone_ = ~0u;
    }
    if (!ui::Section("skin.panel.bones", ui::Icon::Nodes))
        return;
    // The folds follow the document: a removal renumbers the nodes, and
    // another tab has other ones.
    if (foldedFor_ != session->Numbering() || foldedSession_ != session->Serial() || folded_.size() != tree.size()) {
        folded_.assign(tree.size(), 0);
        foldedFor_ = session->Numbering();
        foldedSession_ = session->Serial();
        revealed_ = ~0u;
    }

    // The filter, then Used, the order, and the two locks at the head.
    const f32 fh = ImGui::GetFrameHeight();
    const f32 gap = ui::RibbonIconGap();
    const f32 glyphs = fh * 4.5f + gap * 4.0f;
    ImGui::SetNextItemWidth(std::max(fh * 3.0f, ImGui::GetContentRegionAvail().x - glyphs -
                                                    ImGui::GetStyle().ItemSpacing.x));
    ImGui::InputTextWithHint("##bonefilter", T("skin.panel.filter"), filter_, sizeof(filter_));
    ImGui::SameLine();
    if (ui::RibbonIconButton("##bones.used", ui::Icon::ByBone, T("skin.panel.used.tip"), true, usedOnly_) ==
        ui::RibbonPress::Main)
        usedOnly_ = !usedOnly_;
    ImGui::SameLine(0.0f, gap);
    const ui::RibbonPress order =
        ui::RibbonIconButton("##bones.order", ui::Icon::List, T("skin.panel.order.tip"), true, false, true);
    const ui::PopupAnchor orderAnchor = ui::RibbonIconAnchor();
    // The glyph steps through the three orders; its arrow names them.
    if (order == ui::RibbonPress::Main)
        order_ = static_cast<edit::BoneOrder>((static_cast<u8>(order_) + 1) % 3);
    if (order == ui::RibbonPress::Menu)
        ImGui::OpenPopup("##bones.ordermenu");
    ui::SetNextPopupUnder(orderAnchor);
    if (ImGui::BeginPopup("##bones.ordermenu")) {
        static constexpr const char* kOrders[3] = {"skin.panel.order.tree", "skin.panel.order.name",
                                                   "skin.panel.order.points"};
        for (u8 o = 0; o < 3; ++o)
            if (ImGui::MenuItem(T(kOrders[o]), nullptr, static_cast<u8>(order_) == o))
                order_ = static_cast<edit::BoneOrder>(o);
        ImGui::EndPopup();
    }
    ImGui::SameLine(0.0f, gap);
    if (ui::RibbonIconButton("##bones.lockall", ui::Icon::Frozen, T("skin.panel.lockall.tip")) ==
        ui::RibbonPress::Main)
        overlay_.SetBonesLocked(AllBones(tree), true);
    ImGui::SameLine(0.0f, gap);
    if (ui::RibbonIconButton("##bones.unlockall", ui::Icon::Unlocked, T("skin.panel.unlockall.tip")) ==
        ui::RibbonPress::Main)
        overlay_.SetBonesLocked(AllBones(tree), false);

    // Mirror ▾'s "show them": the bones with no twin, until turned off.
    std::vector<u32> unpaired;
    if (overlay_.ShowingUnpairedBones()) {
        const std::vector<skinning::BoneMirror>& mirrors = Mirrors(*session);
        for (u32 n = 0; n < tree.size() && n < mirrors.size(); ++n)
            if (tree.nodes[n].kind == wem::NodeKind::Bone && mirrors[n].node == wem::kInvalidNode)
                unpaired.push_back(n);
        if (unpaired.empty()) {
            overlay_.ShowUnpairedBones(false);
        } else {
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(ui::ChromeInk(ImVec4(1.0f, 0.75f, 0.35f, 1.0f)), T("skin.panel.unpaired"),
                               static_cast<unsigned>(unpaired.size()));
            ImGui::SameLine();
            if (ImGui::SmallButton(T("skin.panel.showall")))
                overlay_.ShowUnpairedBones(false);
        }
    }

    edit::BoneTreeOptions options;
    options.filter = filter_;
    options.usedOnly = usedOnly_;
    options.order = order_;
    options.only = unpaired;
    options.folded = folded_;
    const std::vector<u8> absent = session->AbsentNodes();
    options.absent = absent;
    // A primary bone chosen anywhere but here — the wheel, I, the arrows, X —
    // is unfolded to and scrolled into view.
    const u32 primary = session->PrimaryBone();
    const bool reveal = primary != revealed_;
    if (reveal) {
        edit::RevealBone(tree, primary, folded_);
        options.folded = folded_;
        revealed_ = primary;
    }
    const std::vector<edit::BoneRow> rows = edit::BuildBoneRows(tree, overlay_.Frame().pointsPerBone, options);

    // Fourteen rows until its lower edge is dragged.
    const f32 rowHeight = ImGui::GetTextLineHeightWithSpacing();
    const f32 fewest = rowHeight * 4.0f;
    const f32 most = rowHeight * 40.0f;
    const f32 listHeight = ui::SavedLength("skin.bones", rowHeight * 14.0f, fewest, most);
    if (ImGui::BeginChild("##bones", ImVec2(0.0f, listHeight), ImGuiChildFlags_Borders)) {
        if (rows.empty())
            ImGui::TextDisabled("%s", T("skin.panel.empty"));
        for (const edit::BoneRow& row : rows)
            BuildBoneRow(*session, row, reveal);
    }
    ImGui::EndChild();
    // The list's lower edge drags its height (UX §6.1): it is the panel's
    // busiest part, and how much of it is wanted depends on the rig.
    ImGui::InvisibleButton("##bones.split", ImVec2(-1.0f, std::max(4.0f, ImGui::GetStyle().ItemSpacing.y * 1.5f)));
    const bool dragging = ImGui::IsItemActive();
    if (dragging || ImGui::IsItemHovered()) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
        const ImVec2 lo = ImGui::GetItemRectMin();
        const ImVec2 hi = ImGui::GetItemRectMax();
        ImGui::GetWindowDrawList()->AddLine(ImVec2(lo.x, (lo.y + hi.y) * 0.5f), ImVec2(hi.x, (lo.y + hi.y) * 0.5f),
                                            ImGui::GetColorU32(ImGuiCol_SeparatorHovered), 2.0f);
    }
    if (dragging)
        ui::SetSavedLength("skin.bones", std::clamp(listHeight + ImGui::GetIO().MouseDelta.y, fewest, most));
}

void SkinPanel::BuildBoneRow(edit::EditSession& session, const edit::BoneRow& row, bool reveal) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const wem::Node& node = model.nodes.nodes[row.node];
    const std::span<const u32> counts = overlay_.Frame().pointsPerBone;
    ImGui::PushID(static_cast<i32>(row.node));

    const f32 line = ImGui::GetTextLineHeight();
    const f32 rowLeft = ImGui::GetCursorPosX();
    const f32 rowRight = rowLeft + ImGui::GetContentRegionAvail().x;
    // The fold, in its own column at the row's depth.
    const f32 indent = ImGui::GetFontSize() * 0.5f * static_cast<f32>(row.depth);
    ImGui::SetCursorPosX(rowLeft + indent);
    const bool foldable = row.branch && order_ == edit::BoneOrder::Tree && filter_[0] == '\0';
    if (foldable) {
        const ImVec2 at = ImGui::GetCursorScreenPos();
        if (ImGui::InvisibleButton("##fold", ImVec2(line, line)) && row.node < folded_.size())
            folded_[row.node] ^= 1u;
        const bool open = row.node >= folded_.size() || folded_[row.node] == 0;
        const ImVec2 c(at.x + line * 0.5f, at.y + line * 0.5f);
        const f32 h = line * 0.22f;
        const ImU32 ink = ImGui::GetColorU32(ImGui::IsItemHovered() ? ImGuiCol_Text : ImGuiCol_TextDisabled);
        if (open)
            ImGui::GetWindowDrawList()->AddTriangleFilled(ImVec2(c.x - h, c.y - h * 0.5f),
                                                          ImVec2(c.x + h, c.y - h * 0.5f), ImVec2(c.x, c.y + h * 0.7f),
                                                          ink);
        else
            ImGui::GetWindowDrawList()->AddTriangleFilled(ImVec2(c.x - h * 0.5f, c.y - h),
                                                          ImVec2(c.x - h * 0.5f, c.y + h), ImVec2(c.x + h * 0.7f, c.y),
                                                          ink);
        ImGui::SameLine(0.0f, 0.0f);
    } else {
        ImGui::Dummy(ImVec2(line, line));
        ImGui::SameLine(0.0f, 0.0f);
    }

    // A path row is the tree's, not the user's: faint, and nothing to click.
    if (row.path) {
        ImGui::TextDisabled("%s", node.name.c_str());
        ImGui::PopID();
        return;
    }
    Swatch(overlay_.WeightColourOf(row.node));
    const bool primary = session.PrimaryBone() == row.node;
    const u32 points = row.node < counts.size() ? counts[row.node] : 0;
    char right[32];
    std::snprintf(right, sizeof(right), "%u", points);
    const f32 countWidth = ImGui::CalcTextSize(right).x;
    const f32 spacing = ImGui::GetStyle().ItemSpacing.x;
    // The name spans to the padlock, so a click anywhere on the row picks it.
    const f32 nameWidth = std::max(line, rowRight - ImGui::GetCursorPosX() - countWidth - line - spacing * 2.0f);
    const bool clicked =
        ui::PickRow(node.name.empty() ? "##unnamed" : node.name.c_str(), primary,
                    ImGuiSelectableFlags_AllowOverlap | ImGuiSelectableFlags_AllowDoubleClick, ImVec2(nameWidth, 0.0f));
    const bool hovered = ImGui::IsItemHovered();
    if (clicked) {
        session.SetPrimaryBone(row.node);
        revealed_ = row.node;
        // Double-click: its points, by the one selection rule (UX §5.1).
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
            overlay_.SelectByBone();
    }
    if (primary && reveal)
        ImGui::SetScrollHereY(0.5f);
    if (ImGui::BeginPopupContextItem("##bonemenu")) {
        BuildBoneMenu(session, row.node);
        ImGui::EndPopup();
    }
    if (hovered) {
        // The Bone view previews the row the pointer rests on (UX §6.2), and
        // the tooltip names its mirror twin and how it was found.
        overlay_.PreviewBone(row.node);
        const std::vector<skinning::BoneMirror>& mirrors = Mirrors(session);
        if (row.node < mirrors.size() && mirrors[row.node].node < model.nodes.size() &&
            mirrors[row.node].source != skinning::MirrorSource::Self) {
            const char* source = "skin.mirror.source.none";
            switch (mirrors[row.node].source) {
            case skinning::MirrorSource::Override:
                source = "skin.mirror.source.override";
                break;
            case skinning::MirrorSource::Name:
                source = "skin.mirror.source.name";
                break;
            case skinning::MirrorSource::Position:
                source = "skin.mirror.source.position";
                break;
            default:
                break;
            }
            const std::string text =
                i18n::Formatted("skin.panel.twin",
                                model.nodes.nodes[mirrors[row.node].node].name.c_str(), T(source));
            ImGui::SetTooltip("%s", text.c_str());
        } else if (row.node < mirrors.size() && mirrors[row.node].source == skinning::MirrorSource::Self) {
            ImGui::SetTooltip("%s", T("skin.panel.twin.self"));
        } else {
            ImGui::SetTooltip("%s", T("skin.panel.twin.none"));
        }
    }

    // The padlock: drawn when locked, or under the pointer (UX §6.2). A
    // locked bone's weight never moves, whatever a command asks of it.
    ImGui::SameLine(rowRight - countWidth - line - spacing);
    const bool locked = node.skin.locked;
    if (RowGlyph("##lock", locked ? ui::Icon::Frozen : ui::Icon::Unlocked, locked || hovered, true,
                 ImGui::GetColorU32(ImGuiCol_TextDisabled)))
        overlay_.ToggleBoneLock(row.node);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("skin.panel.lock.tip"));
    ImGui::SameLine(rowRight - countWidth);
    if (points == 0)
        ImGui::TextDisabled("%s", right);
    else
        ImGui::TextUnformatted(right);
    ImGui::PopID();
}

void SkinPanel::BuildBoneMenu(edit::EditSession& session, u32 node) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    if (node >= model.nodes.size())
        return;
    const bool bone = model.nodes.nodes[node].kind == wem::NodeKind::Bone;
    if (ImGui::MenuItem(T("skin.bone.primary")))
        session.SetPrimaryBone(node);
    if (ImGui::MenuItem(T("skin.bone.select"))) {
        session.SetPrimaryBone(node);
        overlay_.SelectByBone();
    }
    edit::SkinOpRequest rigid;
    rigid.op = edit::SkinOp::Rigid;
    rigid.bone = node;
    if (ImGui::MenuItem(T("skin.bone.rigid"), nullptr, false, overlay_.CanRun(rigid).ok()))
        overlay_.RunCommand(rigid);
    bool close = false;
    if (ImGui::BeginMenu(T("skin.bone.replace"), !session.SkinPicks().Empty())) {
        const u32 to = picker_.Build(session, node);
        if (to != wem::kInvalidNode) {
            edit::SkinOpRequest replace;
            replace.op = edit::SkinOp::Replace;
            replace.bone = node;
            replace.target = to;
            overlay_.RunCommand(replace);
            close = true;
        }
        ImGui::EndMenu();
    }
    ImGui::Separator();
    const bool locked = model.nodes.nodes[node].skin.locked;
    if (ImGui::MenuItem(T(locked ? "skin.bone.unlock" : "skin.bone.lock")))
        overlay_.ToggleBoneLock(node);
    if (ImGui::MenuItem(T("skin.bone.lockothers"))) {
        std::vector<u32> others = AllBones(model.nodes);
        std::erase(others, node);
        overlay_.SetBonesLocked(others, true);
    }
    if (ImGui::MenuItem(T("skin.bone.unlockall")))
        overlay_.SetBonesLocked(AllBones(model.nodes), false);
    ImGui::Separator();
    // The mirror twin's override (§7.5), on the bone it belongs to rather than
    // in a list of combos that was always open (UX §6.5).
    if (ImGui::BeginMenu(T("skin.bone.twin"), bone)) {
        if (ImGui::MenuItem(T("skin.mirror.override.clear"))) {
            overlay_.SetMirrorOverride(node, wem::kInvalidNode);
            close = true;
        }
        ImGui::Separator();
        const u32 to = picker_.Build(session, node);
        if (to != wem::kInvalidNode) {
            overlay_.SetMirrorOverride(node, to);
            close = true;
        }
        ImGui::EndMenu();
    }
    if (close)
        ImGui::CloseCurrentPopup();
}

// ---- The weight table (§5.3, UX §6.3) --------------------------------------------

void SkinPanel::BuildWeights() {
    ViewerApp& app = ctx_.app;
    edit::EditSession* session = app.Edit().Session();
    const wem::Model& model = session->Document().models[session->ModelIndex()];
    const edit::SkinSelection& picks = session->SkinPicks();

    if (!ui::Section("skin.panel.weights", ui::Icon::SetWeight))
        return;
    if (picks.Empty()) {
        // With nothing selected the table is one sentence (§5.3).
        ImGui::TextDisabled("%s", T("skin.panel.noselection"));
        return;
    }
    const std::span<const wem::skinning::PointTable> points = session->AllPoints();
    const std::string text = i18n::Formatted(
        "skin.panel.selected", static_cast<u32>(edit::SelectedPointCount(picks, points)),
        picks.MeshCount());
    ImGui::TextDisabled("%s", text.c_str());

    // A row per BONE, in a third of what is left, scrolling inside it (§5.1).
    const f32 tableHeight =
        std::max(ImGui::GetContentRegionAvail().y * 0.34f, ImGui::GetTextLineHeightWithSpacing() * 4.0f);

    // The scope half of every row's check, asked once (§6.2).
    edit::SkinOpRequest scope;
    scope.op = edit::SkinOp::Set;
    const u32 writable = edit::WritableSkinPoints(model, picks, points, scope);

    std::vector<edit::SkinWeightRow> rows = edit::SkinWeightRows(model, picks, overlay_.Frame().written, points);
    const auto listed = [&rows](u32 node) {
        return std::any_of(rows.begin(), rows.end(), [node](const edit::SkinWeightRow& row) { return row.node == node; });
    };
    // The bone an open drag holds keeps its row even at 0: the drag empties it,
    // and a row that vanished under the pointer would never report its release.
    const u32 dragged = overlay_.WeightGestureBone();
    if (dragged != wem::kInvalidNode && !listed(dragged)) {
        edit::SkinWeightRow row;
        row.node = dragged;
        rows.push_back(row);
    }
    // And the primary bone always has one, at 0 when the selection does not
    // carry it: Add bone is "make it primary", and its slider or a preset does
    // the rest (UX §6.3).
    const u32 primary = session->PrimaryBone();
    if (primary < model.nodes.size() && model.nodes.nodes[primary].kind == wem::NodeKind::Bone && !listed(primary)) {
        edit::SkinWeightRow row;
        row.node = primary;
        rows.push_back(row);
    }
    if (rows.empty()) {
        ImGui::TextDisabled("%s", T("skin.panel.noweights"));
    } else {
        ImGui::BeginChild("##skin.weights", ImVec2(0.0f, tableHeight), ImGuiChildFlags_None,
                          ImGuiWindowFlags_NoSavedSettings);
        const f32 line = ImGui::GetTextLineHeight();
        const f32 spacing = ImGui::GetStyle().ItemSpacing.x;
        for (const edit::SkinWeightRow& row : rows) {
            ImGui::PushID(static_cast<i32>(row.node));
            const f32 rowLeft = ImGui::GetCursorPosX();
            const f32 rowRight = rowLeft + ImGui::GetContentRegionAvail().x;
            Swatch(overlay_.WeightColourOf(row.node));
            const bool isPrimary = row.node == primary;
            const char* name = row.node < model.nodes.nodes.size() ? model.nodes.nodes[row.node].name.c_str() : "";
            // The name picks the bone: the row the user is looking at is the
            // one the presets, Remove and the heat are about.
            const f32 nameWidth = (rowRight - ImGui::GetCursorPosX()) * 0.42f;
            if (ui::PickRow(name[0] != '\0' ? name : "##unnamed", isPrimary, ImGuiSelectableFlags_AllowOverlap,
                            ImVec2(nameWidth, 0.0f)))
                session->SetPrimaryBone(row.node);
            if (ImGui::IsItemHovered())
                overlay_.PreviewBone(row.node);
            ImGui::SameLine();
            // The value, or "mixed" where the selected points disagree, with the
            // range in the tooltip rather than as a second bar (§5.3).
            ImGui::SetNextItemWidth(std::max(line, rowRight - ImGui::GetCursorPosX() - (line + spacing) * 2.0f));
            char label[64];
            if (row.mixed)
                std::snprintf(label, sizeof(label), "%s", T("skin.panel.mixed"));
            else if (row.differs)
                i18n::Format(label, sizeof(label), "skin.panel.changed",
                             static_cast<double>(row.value), static_cast<double>(row.written));
            else
                std::snprintf(label, sizeof(label), "%.2f", static_cast<double>(row.value));
            f32 value = row.value;
            // Editable, as Node's forms are: the drag writes the document every
            // frame and shows it through the live skin, and the release commits
            // one entry (§5.3, §13.1). A bone the algebra may not write is
            // read-only rather than a slider that moves and does nothing.
            edit::SkinOpRequest probe;
            probe.op = edit::SkinOp::Set;
            probe.bone = row.node;
            probe.value = value;
            // The BONE half only: the scope half is the same answer for every
            // row and walks every selected vertex of every mesh.
            const edit::SkinRefusal refusal = overlay_.CanRunOnBone(probe);
            const bool ok = refusal == edit::SkinRefusal::None && writable > 0;
            ImGui::BeginDisabled(!ok);
            const bool moved = ImGui::SliderFloat("##weight", &value, 0.0f, 1.0f, label);
            if (ImGui::IsItemActivated())
                overlay_.BeginWeightGesture();
            if (moved && ok)
                overlay_.WriteWeight(row.node, value);
            if (ImGui::IsItemDeactivated())
                overlay_.EndWeightGesture();
            ImGui::EndDisabled();
            if (!ok && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                ImGui::SetTooltip("%s", T(edit::SkinRefusalKey(refusal != edit::SkinRefusal::None
                                                                   ? refusal
                                                                   : edit::SkinRefusal::AllLocked)));
            } else if (ImGui::IsItemHovered()) {
                if (row.mixed)
                    ImGui::SetTooltip(
                        "%s", i18n::Formatted("skin.panel.range", static_cast<double>(row.low),
                                              static_cast<double>(row.high), row.points)
                                  .c_str());
                else if (row.differs)
                    ImGui::SetTooltip(T("skin.panel.written"), static_cast<double>(row.written));
            }
            // The bone's lock and its x (D§5.3, never built until now).
            ImGui::SameLine();
            const bool locked = row.node < model.nodes.size() && model.nodes.nodes[row.node].skin.locked;
            if (RowGlyph("##lock", locked ? ui::Icon::Frozen : ui::Icon::Unlocked, true, true,
                         ImGui::GetColorU32(locked ? ImGuiCol_Text : ImGuiCol_TextDisabled)))
                overlay_.ToggleBoneLock(row.node);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", T("skin.panel.lock.tip"));
            ImGui::SameLine();
            edit::SkinOpRequest remove;
            remove.op = edit::SkinOp::Remove;
            remove.bone = row.node;
            const bool removable = overlay_.CanRunOnBone(remove) == edit::SkinRefusal::None && writable > 0;
            if (RowGlyph("##remove", ui::Icon::Cross, true, removable, ImGui::GetColorU32(ImGuiCol_TextDisabled)))
                overlay_.RunCommand(remove);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s", T("skin.panel.remove.tip"));
            ImGui::PopID();
        }
        ImGui::EndChild();
    }

    // The presets on the primary bone: 3ds Max's Skin weight buttons, the
    // fastest way to write a known value (UX §6.3).
    edit::SkinOpRequest set;
    set.op = edit::SkinOp::Set;
    set.bone = primary;
    const edit::SkinCommandCheck settable = overlay_.CanRun(set);
    if (primary < model.nodes.size()) {
        ui::GoToButton(ctx_, "##gotobone", UiContext::GoToRequest::Kind::Node, primary);
        ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled(T("skin.panel.setprimary"), model.nodes.nodes[primary].name.c_str());
    }
    ImGui::BeginDisabled(!settable.ok());
    struct Preset {
        const char* label;
        edit::SkinOp op;
        f32 value;
    };
    static constexpr Preset kPresets[] = {
        {"0", edit::SkinOp::Set, 0.0f},    {".1", edit::SkinOp::Set, 0.1f},  {".25", edit::SkinOp::Set, 0.25f},
        {".5", edit::SkinOp::Set, 0.5f},   {".75", edit::SkinOp::Set, 0.75f}, {"1", edit::SkinOp::Set, 1.0f},
        {"-", edit::SkinOp::Add, -0.1f},   {"+", edit::SkinOp::Add, 0.1f},
    };
    for (usize i = 0; i < std::size(kPresets); ++i) {
        if (i != 0)
            ImGui::SameLine(0.0f, i == 6 ? ImGui::GetStyle().ItemSpacing.x * 2.0f : ui::RibbonIconGap());
        ImGui::PushID(static_cast<i32>(i));
        if (ImGui::Button(kPresets[i].label, ImVec2(ImGui::GetFrameHeight() * 1.25f, 0.0f))) {
            edit::SkinOpRequest request = set;
            request.op = kPresets[i].op;
            request.value = kPresets[i].value;
            overlay_.RunCommand(request);
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", T(!settable.ok() ? edit::SkinRefusalKey(settable.refusal)
                                      : kPresets[i].op == edit::SkinOp::Add ? "skin.panel.step.tip"
                                                                            : "skin.panel.preset.tip"));
        ImGui::PopID();
    }
    ImGui::EndDisabled();

    // Add bone, and Normalize repeated where the numbers are (D§5.3).
    if (ImGui::Button(T("skin.panel.addbone")))
        ImGui::OpenPopup("##skin.addbone");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("skin.panel.addbone.tip"));
    if (ImGui::BeginPopup("##skin.addbone")) {
        const u32 chosen = picker_.Build(*session, wem::kInvalidNode);
        if (chosen != wem::kInvalidNode) {
            session->SetPrimaryBone(chosen);
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    const edit::SkinOpRequest normalize =
        edit::SkinRequest(edit::SkinOp::Normalize, primary, session->SkinTools().amounts);
    const edit::SkinCommandCheck canNormalize = overlay_.CanRun(normalize);
    ImGui::BeginDisabled(!canNormalize.ok());
    if (ImGui::Button(T("skin.assign.normalize")))
        overlay_.RunCommand(normalize);
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ui::Tooltip(hotkeys::WithKeys(
                        T(canNormalize.ok() ? "skin.tip.normalize" : edit::SkinRefusalKey(canNormalize.refusal)),
                        hotkeys::Hotkey::SkinNormalize)
                        .c_str());
    // The vertex locks: the selected points, not a bone, so they sit with the
    // selection's table rather than in the ribbon (§6.2).
    const auto lockGlyph = [&](const char* id, ui::Icon icon, edit::SkinOp op, const char* tip) {
        ImGui::SameLine(0.0f, ui::RibbonIconGap());
        edit::SkinOpRequest request;
        request.op = op;
        const edit::SkinCommandCheck check = overlay_.CanRun(request);
        if (ui::RibbonIconButton(id, icon, nullptr, check.ok()) == ui::RibbonPress::Main)
            overlay_.RunCommand(request);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", T(check.ok() ? tip : edit::SkinRefusalKey(check.refusal)));
    };
    ImGui::SameLine();
    lockGlyph("##skin.lockpoints", ui::Icon::LockPoints, edit::SkinOp::Lock, "skin.tip.lockpoints");
    lockGlyph("##skin.unlockpoints", ui::Icon::UnlockPoints, edit::SkinOp::Unlock, "skin.tip.unlockpoints");
    BuildAmounts(*session);
}

// The weight commands that take an amount, each beside it: what the ribbon,
// the keys and the wheel run them with too, kept between sessions.
void SkinPanel::BuildAmounts(edit::EditSession& session) {
    edit::SkinAmounts& amounts = session.SkinTools().amounts;
    const f32 gap = ImGui::GetStyle().ItemSpacing.x;
    const f32 width = std::floor((ImGui::GetContentRegionAvail().x - gap) * 0.5f);
    using Hotkey = hotkeys::Hotkey;
    // The button, dim with its reason where it would do nothing; the amount
    // beside it is live either way.
    const auto button = [&](const char* key, ui::Icon icon, const char* tip, const char* refused, Hotkey hotkey) {
        ImGui::BeginDisabled(refused != nullptr);
        bool cut = false;
        const bool pressed = ui::IconButton(key, icon, T(key), width, false, &cut);
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            const std::string words =
                (cut ? std::string(T(key)) + "\n" : std::string()) + T(refused ? refused : tip);
            ui::Tooltip(hotkey == Hotkey::Count ? words.c_str() : hotkeys::WithKeys(words.c_str(), hotkey).c_str());
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
        return pressed;
    };
    const auto command = [&](edit::SkinOp op, const char* key, ui::Icon icon, const char* tip, Hotkey hotkey) {
        const edit::SkinOpRequest request = edit::SkinRequest(op, session.PrimaryBone(), amounts);
        const edit::SkinCommandCheck check = overlay_.CanRun(request);
        if (button(key, icon, tip, check.ok() ? nullptr : edit::SkinRefusalKey(check.refusal), hotkey))
            overlay_.RunCommand(request);
    };
    constexpr ImGuiSliderFlags kClamp = ImGuiSliderFlags_AlwaysClamp;

    ImGui::Spacing();
    command(edit::SkinOp::Smooth, "skin.assign.smooth", ui::Icon::Smooth, "skin.tip.smooth", Hotkey::SkinSmooth);
    // Two amounts: how far a pass goes, and how many passes.
    ImGui::SetNextItemWidth(std::floor((ImGui::GetContentRegionAvail().x - gap) * 0.6f));
    ImGui::SliderFloat("##amount.smooth", &amounts.smooth, 0.05f, 1.0f, "%.2f", kClamp);
    form_kit::Tip("skin.amount.smooth.tip");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
    i32 passes = static_cast<i32>(amounts.smoothPasses);
    if (ImGui::SliderInt("##amount.passes", &passes, 1, static_cast<i32>(edit::kMaxSmoothPasses), "%d\xC3\x97", kClamp))
        amounts.smoothPasses = static_cast<u32>(passes);
    form_kit::Tip("skin.amount.passes.tip");

    // Soften finds the bone across the band itself, and is refused without one.
    if (button("skin.assign.soften", ui::Icon::Soften, "skin.amount.soften.run",
               overlay_.SoftenPartner() != wem::kInvalidNode ? nullptr : "skin.assign.soften.none", Hotkey::SkinSoften))
        overlay_.SoftenJoint();
    f32 percent = amounts.soften * 100.0f;
    if (ImGui::SliderFloat("##amount.soften", &percent, 0.0f, 100.0f, "%.0f%%", kClamp))
        amounts.soften = percent / 100.0f;
    form_kit::Tip("skin.amount.soften.tip");

    command(edit::SkinOp::Prune, "skin.assign.prune", ui::Icon::Prune, "skin.tip.prune", Hotkey::SkinPrune);
    ImGui::SliderFloat("##amount.prune", &amounts.prune, 0.001f, 0.5f, "%.3f",
                       kClamp | ImGuiSliderFlags_Logarithmic);
    form_kit::Tip("skin.amount.prune.tip");

    command(edit::SkinOp::Limit, "skin.assign.limit", ui::Icon::Limit, "skin.tip.limit", Hotkey::Count);
    i32 limit = static_cast<i32>(amounts.limit);
    if (ImGui::SliderInt("##amount.limit", &limit, 1, static_cast<i32>(skinning::kToolInfluenceLimit), "%d", kClamp))
        amounts.limit = static_cast<u32>(limit);
    form_kit::Tip("skin.amount.limit.tip");

    command(edit::SkinOp::Scale, "skin.assign.scale", ui::Icon::Scale, "skin.tip.scale", Hotkey::Count);
    ImGui::SliderFloat("##amount.scale", &amounts.scale, 0.0f, 2.0f, "\xC3\x97 %.2f", kClamp);
    form_kit::Tip("skin.amount.scale.tip");
}

void SkinPanel::BuildStatus() {
    // How the last Heat or Geodesic run ended (§8.1): a cancelled or refused
    // run wrote nothing, and this line is the only place that says so.
    using Outcome = SkinOverlay::GenerateStatus::Outcome;
    const SkinOverlay::GenerateStatus& run = overlay_.LastGenerate();
    const char* method = T(run.method == edit::SkinGenerator::Heat ? "skin.generate.heat"
                                                                   : "skin.generate.geodesic");
    switch (run.outcome) {
    case Outcome::Written:
        ImGui::TextDisabled(
            "%s",
            i18n::Formatted("skin.generate.done", method, run.seconds, run.unreached).c_str());
        break;
    case Outcome::Cancelled:
        ImGui::TextDisabled(T("skin.generate.cancelled"), method);
        break;
    case Outcome::Stale:
        ImGui::TextDisabled(T("skin.generate.stale"), method);
        break;
    case Outcome::Failed:
        ImGui::TextDisabled(T("skin.generate.failed"), method);
        break;
    case Outcome::None:
        break;
    }

    const wem::skinning::SkinResult& result = overlay_.LastResult();
    if (result.changed == 0 && result.locked == 0 && result.refused == 0)
        return;
    // What the last command did, in the panel rather than in a toast: a count
    // of refused points is the one way §6.1's last case is ever seen.
    ImGui::TextDisabled(
        "%s",
        i18n::Formatted("skin.status", result.changed, result.locked, result.refused).c_str());
}

// ---- The brush (§7.1, UX §7) -----------------------------------------------------

void SkinPanel::BuildBrush() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || session->SkinTools().tool != edit::SkinTool::Paint)
        return;
    edit::BrushState& brush = session->SkinTools().brush;
    if (!ui::Section("skin.brush", ui::Icon::Paint))
        return;

    if (session->PrimaryBone() == wem::kInvalidNode) {
        ImGui::PushStyleColor(ImGuiCol_Text, ui::ChromeInk(ImVec4(1.0f, 0.75f, 0.35f, 1.0f)));
        ui::WrappedText(T("skin.brush.nobone"));
        ImGui::PopStyleColor();
    }
    const f32 gap = ui::RibbonIconGap();
    using Press = ui::RibbonPress;
    // The mode, one click each. Paint paints weights: selecting with a brush
    // is the Select tool's Brush shape now (UX §5.2).
    struct Mode {
        ui::Icon icon;
        const char* id;
        const char* key;
        edit::BrushMode mode;
    };
    static constexpr Mode kModes[] = {
        {ui::Icon::BrushAdd, "##brush.add", "skin.brush.mode.add", edit::BrushMode::Add},
        {ui::Icon::BrushSubtract, "##brush.subtract", "skin.brush.mode.subtract", edit::BrushMode::Subtract},
        {ui::Icon::BrushSet, "##brush.set", "skin.brush.mode.set", edit::BrushMode::Set},
        {ui::Icon::BrushSmooth, "##brush.smooth", "skin.brush.mode.smooth", edit::BrushMode::Smooth},
        {ui::Icon::BrushSharpen, "##brush.sharpen", "skin.brush.mode.sharpen", edit::BrushMode::Sharpen},
    };
    for (usize i = 0; i < std::size(kModes); ++i) {
        if (i != 0)
            ImGui::SameLine(0.0f, gap);
        if (ui::RibbonIconButton(kModes[i].id, kModes[i].icon, T(kModes[i].key), true, brush.mode == kModes[i].mode) ==
            Press::Main)
            brush.mode = kModes[i].mode;
    }

    // Radius and strength side by side, their names in the bars ([ ] and
    // Shift+[ ] move them from the keyboard).
    const f32 half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
    ImGui::SetNextItemWidth(half);
    ImGui::DragFloat("##brush.radius", &brush.radiusPixels, 0.5f, 2.0f, 400.0f, T("skin.brush.radius.fmt"));
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("skin.brush.radius.tip"));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(half);
    ImGui::SliderFloat("##brush.strength", &brush.strength, 0.0f, 1.0f, T("skin.brush.strength.fmt"));
    if (brush.mode == edit::BrushMode::Set) {
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::SliderFloat("##brush.target", &brush.target, 0.0f, 1.0f, T("skin.brush.target.fmt"));
    }

    // The falloff as three profiles, then the four switches, lit when on.
    struct Falloff {
        ui::Icon icon;
        const char* id;
        const char* key;
        edit::BrushFalloff falloff;
    };
    static constexpr Falloff kFalloffs[] = {
        {ui::Icon::FalloffSmooth, "##brush.smoothfall", "skin.brush.falloff.smooth", edit::BrushFalloff::Smooth},
        {ui::Icon::FalloffLinear, "##brush.linear", "skin.brush.falloff.linear", edit::BrushFalloff::Linear},
        {ui::Icon::FalloffConstant, "##brush.constant", "skin.brush.falloff.constant", edit::BrushFalloff::Constant},
    };
    for (usize i = 0; i < std::size(kFalloffs); ++i) {
        if (i != 0)
            ImGui::SameLine(0.0f, gap);
        if (ui::RibbonIconButton(kFalloffs[i].id, kFalloffs[i].icon, T(kFalloffs[i].key), true,
                                 brush.falloff == kFalloffs[i].falloff) == Press::Main)
            brush.falloff = kFalloffs[i].falloff;
    }
    ImGui::SameLine(0.0f, gap * 4.0f);
    if (ui::RibbonIconButton("##brush.symmetry", ui::Icon::Symmetry, T("skin.brush.symmetry.tip"), true,
                             brush.symmetry) == Press::Main)
        brush.symmetry = !brush.symmetry;
    ImGui::SameLine(0.0f, gap);
    if (ui::RibbonIconButton("##brush.front", ui::Icon::FrontFaces, T("skin.brush.frontfaces"), true,
                             brush.frontFacesOnly) == Press::Main)
        brush.frontFacesOnly = !brush.frontFacesOnly;
    ImGui::SameLine(0.0f, gap);
    const bool through = brush.footprint == edit::BrushFootprint::Through;
    if (ui::RibbonIconButton("##brush.through", ui::Icon::Through, T("skin.brush.footprint.tip"), true, through) ==
        Press::Main)
        brush.footprint = through ? edit::BrushFootprint::Connected : edit::BrushFootprint::Through;
    ImGui::SameLine(0.0f, gap);
    if (ui::RibbonIconButton("##brush.limit", ui::Icon::Limit, T("skin.brush.limit.tip"), true, brush.limit) ==
        Press::Main)
        brush.limit = !brush.limit;
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ui::WrappedText(hotkeys::Expand(T("skin.brush.keys")).c_str());
    ImGui::PopStyleColor();
}

// ---- The Pose tool (UX §7) --------------------------------------------------------

void SkinPanel::BuildPoseTool() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || session->SkinTools().tool != edit::SkinTool::Pose)
        return;
    if (!ui::Section("skin.tool.pose", ui::Icon::Pose))
        return;
    edit::SkinToolState& tools = session->SkinTools();
    using Press = ui::RibbonPress;
    // Move and Rotate were keys alone; Reset was off the strip's edge at 1280
    // (UX §1.4).
    if (ui::RibbonIconButton("##pose.move", ui::Icon::Move,
                             hotkeys::WithKeys(T("skin.tip.pose.move"), hotkeys::Hotkey::Move).c_str(), true,
                             tools.move) == Press::Main)
        tools.move = true;
    ImGui::SameLine(0.0f, ui::RibbonIconGap());
    if (ui::RibbonIconButton("##pose.rotate", ui::Icon::Rotate,
                             hotkeys::WithKeys(T("skin.tip.pose.rotate"), hotkeys::Hotkey::Rotate).c_str(), true,
                             !tools.move) == Press::Main)
        tools.move = false;
    ImGui::SameLine(0.0f, ui::RibbonIconGap() * 4.0f);
    if (ui::RibbonIconButton("##pose.reset", ui::Icon::Restart,
                             session->PoseStrip().deltas.empty() ? nullptr : T("skin.pose.reset.tip"),
                             !session->PoseStrip().deltas.empty()) == Press::Main)
        overlay_.ResetPose();
    if (session->PoseStrip().deltas.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ui::Tooltip(T("skin.pose.reset.none"));
}

// ---- The envelope (§8.2) ---------------------------------------------------------

void SkinPanel::BuildEnvelope() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || session->SkinTools().tool != edit::SkinTool::Envelopes)
        return;
    if (!ui::Section("skin.envelope", ui::Icon::Envelope))
        return;
    const u32 bone = session->PrimaryBone();
    if (bone == wem::kInvalidNode) {
        ImGui::TextDisabled("%s", T("skin.envelope.nobone"));
        return;
    }
    const wem::Model& mdl = session->Document().models[session->ModelIndex()];
    if (bone >= mdl.nodes.size())
        return;
    if (mdl.nodes.nodes[bone].kind != wem::NodeKind::Bone) {
        // An envelope is a capsule around a bone's SEGMENT (§8.2), and only a
        // Bone has one. A helper that carries weight -- which Warcraft III
        // models do have -- has no segment to wrap, so the section says so
        // instead of showing four zeros no drag could move.
        ImGui::TextDisabled("%s", T("skin.envelope.notabone"));
        return;
    }
    wem::Envelope envelope = overlay_.PrimaryEnvelope();
    const bool saved = mdl.nodes.nodes[bone].skin.envelope.has_value();
    if (saved) {
        ImGui::TextDisabled("%s", T("skin.envelope.saved"));
    } else if (!(envelope.outerStart > 0.0f) && !(envelope.outerEnd > 0.0f)) {
        // A measured envelope of no radius is not a bug and not nothing to
        // say: no point of the model is nearer to this bone than to any
        // other, so there was nothing to measure. A leaf at the origin -- a
        // Warcraft III root often is one -- is the common case. The fields
        // stay live, because typing a radius is exactly what is left to do.
        ImGui::PushStyleColor(ImGuiCol_Text, ui::ChromeInk(ImVec4(1.0f, 0.75f, 0.35f, 1.0f)));
        ui::WrappedText(T("skin.envelope.nothing"));
        ImGui::PopStyleColor();
    }

    const f32 field = ImGui::GetFontSize() * 6.0f;
    bool began = false;
    bool moved = false;
    bool ended = false;
    // The label is translated and the id is not: two rows of Inner and Outer
    // would otherwise be one widget each.
    const auto radius = [&](const char* key, const char* id, f32& value) {
        char label[96];
        std::snprintf(label, sizeof(label), "%s##%s", T(key), id);
        ImGui::SetNextItemWidth(field);
        if (ImGui::DragFloat(label, &value, 0.01f, 0.0f, 0.0f, "%.3f"))
            moved = true;
        began = began || ImGui::IsItemActivated();
        ended = ended || ImGui::IsItemDeactivated();
    };
    ImGui::TextUnformatted(T("skin.envelope.start"));
    radius("skin.envelope.inner", "is", envelope.innerStart);
    ImGui::SameLine();
    radius("skin.envelope.outer", "os", envelope.outerStart);
    ImGui::TextUnformatted(T("skin.envelope.end"));
    radius("skin.envelope.inner", "ie", envelope.innerEnd);
    ImGui::SameLine();
    radius("skin.envelope.outer", "oe", envelope.outerEnd);

    const char* falloffs[] = {T("skin.envelope.falloff.hard"), T("skin.envelope.falloff.linear"),
                              T("skin.envelope.falloff.smooth"),
                              T("skin.envelope.falloff.gaussian")};
    i32 falloff = static_cast<i32>(envelope.falloff);
    ImGui::SetNextItemWidth(field * 1.6f);
    // A field held is one entry, exactly as a handle's release is (§8.2):
    // written live while it is dragged or typed in, committed when let go.
    if (began)
        overlay_.BeginEnvelopeEdit();
    if (moved)
        overlay_.WriteEnvelope(envelope);
    if (ended)
        overlay_.EndEnvelopeEdit();
    if (ImGui::Combo(T("skin.envelope.falloff"), &falloff, falloffs, IM_ARRAYSIZE(falloffs))) {
        envelope.falloff = static_cast<wem::EnvelopeFalloff>(falloff);
        overlay_.SetEnvelope(envelope);
    }

    ImGui::TextUnformatted(T("skin.envelope.preset"));
    struct Preset {
        const char* key;
        skinning::EnvelopePreset value;
    };
    static constexpr Preset kPresets[3] = {
        {"skin.envelope.preset.mechanical", skinning::EnvelopePreset::Mechanical},
        {"skin.envelope.preset.organic", skinning::EnvelopePreset::Organic},
        {"skin.envelope.preset.hybrid", skinning::EnvelopePreset::Hybrid}};
    for (const Preset& preset : kPresets) {
        if (ImGui::Button(T(preset.key)))
            overlay_.ApplyEnvelopePreset(preset.value);
        ImGui::SameLine();
    }
    ImGui::NewLine();

    if (ImGui::Button(T("skin.envelope.apply")))
        overlay_.ApplyEnvelopeWeights();
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("skin.envelope.apply.tip"));
    ImGui::SameLine();
    ImGui::BeginDisabled(!overlay_.EnvelopePreviewing());
    if (ImGui::Button(T("skin.envelope.cancel")))
        overlay_.CancelEnvelopePreview();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ui::Tooltip(overlay_.EnvelopePreviewing() ? hotkeys::KeysLine(hotkeys::Hotkey::Cancel).c_str()
                                                  : T("skin.envelope.cancel.none"));
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!saved);
    if (ImGui::Button(T("skin.envelope.clear")))
        overlay_.ClearEnvelope();
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", T(saved ? "skin.envelope.clear.tip" : "skin.envelope.clear.none"));
    if (overlay_.EnvelopePreviewing()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ui::WrappedText(hotkeys::Expand(T("skin.envelope.preview")).c_str());
        ImGui::PopStyleColor();
    }
}

// ---- Problems (§5.4, UX §7) ------------------------------------------------------

void SkinPanel::BuildProblems() {
    const edit::SkinProblems& problems = overlay_.Frame().problems;
    u32 total = 0;
    for (u32 k = 0; k < edit::kSkinProblemKinds; ++k)
        total += problems.points[k];
    // The header carries the count, so a closed section still says whether
    // anything is wrong.
    char title[96];
    if (total != 0)
        std::snprintf(title, sizeof(title), T("skin.panel.problems.count"), total);
    if (!ui::Section("skin.panel.problems", ui::Icon::ViewProblems, true, total != 0 ? title : nullptr))
        return;
    if (!problems.Any()) {
        ImGui::TextDisabled("%s", T("skin.panel.noproblems"));
        return;
    }
    // One line per kind: the count selects its points, by the one selection
    // rule (UX §5.1), and a kind a command cures has that command beside it.
    // The order is the enum's, which is §4.2's.
    static constexpr const char* kKinds[edit::kSkinProblemKinds] = {
        "skin.problem.unskinned",      "skin.problem.unnormalised",
        "skin.problem.overlimit",      "skin.problem.nonbone",
        "skin.problem.writtendiffers", "skin.problem.disagrees",
        "skin.problem.classicmerged",
    };
    for (u32 k = 0; k < edit::kSkinProblemKinds; ++k) {
        if (problems.points[k] == 0)
            continue;
        ImGui::PushID(static_cast<i32>(k));
        char label[96];
        std::snprintf(label, sizeof(label), T(kKinds[k]), problems.points[k]);
        if (ImGui::Button(label))
            overlay_.SelectProblem(edit::SkinProblemBit(k));
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", T("skin.problem.select.tip"));
        if (SkinOverlay::ProblemFixable(edit::SkinProblemBit(k))) {
            ImGui::SameLine();
            if (ImGui::Button(T("skin.problem.fix")))
                overlay_.FixProblem(edit::SkinProblemBit(k));
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", T("skin.problem.fix.tip"));
        }
        ImGui::PopID();
    }
}

// ---- The stress test's findings (§11.3) -----------------------------------------

void SkinPanel::BuildStress() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const edit::StressState& stress = session->PoseStrip().stress;
    if (!stress.running && stress.rows.empty())
        return;
    const wem::Model& mdl = session->Document().models[session->ModelIndex()];
    if (!ui::Section("skin.panel.stress", ui::Icon::Stress))
        return;
    if (stress.running) {
        ImGui::TextUnformatted(i18n::Formatted("skin.panel.stress.running",
                                               static_cast<int>(stress.at + 1),
                                               static_cast<int>(stress.bones.size()))
                                   .c_str());
    }
    if (stress.rows.empty()) {
        if (!stress.running)
            ImGui::TextDisabled("%s", T("skin.panel.stress.clean"));
        return;
    }
    // Worst first, and a click is the point of the row: it puts the bone back
    // where it tore and selects what tore.
    for (usize row = 0; row < stress.rows.size(); ++row) {
        const edit::StressRow& found = stress.rows[row];
        const char* name = found.bone < mdl.nodes.size() ? mdl.nodes.nodes[found.bone].name.c_str()
                                                         : "?";
        char label[160];
        i18n::Format(label, sizeof(label), "skin.panel.stress.row", name,
                     static_cast<double>(found.stretch * 100.0f));
        ImGui::PushID(static_cast<i32>(row));
        if (ImGui::Selectable(label))
            overlay_.RecallStressRow(row);
        // The classic column, while that file is shown (§11.3, §12.6).
        if (found.classic > 0.0f) {
            ImGui::SameLine();
            ImGui::TextDisabled(T("skin.panel.stress.classic"),
                                static_cast<double>(found.classic));
        }
        ImGui::PopID();
    }
}

// ---- The classic file (§12.6) ----------------------------------------------------

void SkinPanel::BuildClassic() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || !overlay_.ClassicOffered())
        return;
    const wem::Model& mdl = session->Document().models[session->ModelIndex()];
    const edit::ClassicSummary summary = edit::SummariseClassic(mdl, overlay_.Frame().Classic());
    // Closed by default: it is about the other file, and most of a session is
    // not spent on it.
    if (!ui::Section("skin.panel.classic", ui::Icon::File, false))
        return;
    if (!summary.Any()) {
        ImGui::TextDisabled("%s", T("skin.panel.classic.none"));
        return;
    }

    // Groups: the fullest geosets, against the 256 a `GNDX` byte holds.
    std::string groups;
    for (usize g = 0; g < summary.groups.size() && g < 4; ++g) {
        if (!groups.empty())
            groups += ", ";
        groups += std::to_string(summary.groups[g]);
    }
    ImGui::Text(T("skin.panel.classic.groups"), groups.c_str());
    if (summary.overflowing != 0)
        ImGui::TextColored(ui::ChromeInk(ImVec4(1.0f, 0.45f, 0.35f, 1.0f)), T("skin.panel.classic.overflow"),
                           summary.overflowing);
    ImGui::Text(T("skin.panel.classic.snapped"), summary.snapped);

    const auto row = [&](const char* key, u32 count, SkinOverlay::ClassicSet which) {
        char label[96];
        std::snprintf(label, sizeof(label), T(key), count);
        ImGui::BeginDisabled(count == 0);
        if (ImGui::Button(label))
            overlay_.SelectClassic(which, tolerance_);
        ImGui::EndDisabled();
    };
    row("skin.panel.classic.merged", summary.merged, SkinOverlay::ClassicSet::Merged);
    row("skin.panel.classic.pinned", summary.pinned, SkinOverlay::ClassicSet::Pinned);

    // The tolerance measures POSITION, not weights: a 0.8/0.2 point snapped to
    // rigid is invisible where its two bones never move apart (§12.6).
    if (tolerance_ <= 0.0f)
        tolerance_ = edit::DefaultClassicTolerance(mdl);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
    ImGui::DragFloat(T("skin.panel.classic.tolerance"), &tolerance_, 0.001f, 0.0f, 0.0f, "%.4f");
    const bool posed = !session->PoseStrip().AtRest();
    ImGui::BeginDisabled(!posed);
    if (ImGui::Button(T("skin.panel.classic.measure")))
        overlay_.SelectClassic(SkinOverlay::ClassicSet::Tolerance, tolerance_);
    ImGui::EndDisabled();
    if (!posed)
        ImGui::TextDisabled("%s", T("skin.panel.classic.atrest"));

    // The pin, and Quantize (§12.6).
    ImGui::Separator();
    const bool any = !session->SkinPicks().Empty();
    ImGui::BeginDisabled(!any);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 10.0f);
    if (ImGui::BeginCombo(T("skin.panel.classic.pin"), T("skin.panel.classic.pin.automatic"))) {
        // Automatic, then 1..4: four is the tools' limit (§6.3). Each entry
        // previews the group it would give the primary point.
        if (ImGui::Selectable(T("skin.panel.classic.pin.automatic")))
            overlay_.SetClassicPin(0);
        for (u16 k = 1; k <= 4; ++k) {
            const std::string preview = overlay_.ClassicPinPreview(k);
            char label[160];
            std::snprintf(label, sizeof(label), "%u: %s", static_cast<unsigned>(k),
                          preview.c_str());
            if (ImGui::Selectable(label))
                overlay_.SetClassicPin(k);
        }
        ImGui::EndCombo();
    }
    if (!any)
        form_kit::Tip("skin.refuse.selection");
    if (ImGui::Button(T("skin.panel.classic.quantize")))
        overlay_.Quantize();
    ImGui::EndDisabled();
    if (!any) {
        form_kit::Tip("skin.refuse.selection");
    } else if (ImGui::IsItemHovered()) {
        // In a document that also carries an HD profile, Quantize flattens
        // THOSE weights too: it writes the document, not a second file (§12.6).
        const std::vector<wem::ProfileId>& carried = session->Document().profiles;
        ImGui::SetTooltip("%s", T(std::any_of(carried.begin(), carried.end(), wem::IsWc3Hd)
                                      ? "skin.panel.classic.quantize.both"
                                      : "skin.panel.classic.quantize.tip"));
    }
}

} // namespace whiteout::flakes

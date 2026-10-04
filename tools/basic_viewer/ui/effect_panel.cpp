#include "ui/effect_panel.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/effect_stage_doc.h"
#include "edit/node_edits.h"
#include "localization.h"
#include "ui/effect_stage.h"
#include "ui/node_glyphs.h"
#include "ui/node_panel.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cctype>
#include <optional>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

const char* T(const char* key) {
    return i18n::tr(key);
}

bool Matches(const std::string& name, const std::string& filter) {
    if (filter.empty())
        return true;
    std::string a = name;
    std::string b = filter;
    std::transform(a.begin(), a.end(), a.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    std::transform(b.begin(), b.end(), b.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return a.find(b) != std::string::npos;
}

} // namespace

EffectPanel::EffectPanel(UiContext& ctx, EffectStage& stage, NodeInspector& inspector)
    : ctx_(ctx), stage_(stage), inspector_(inspector), aids_(ctx, stage) {}

void EffectPanel::BeginRename() {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    const u32 effect = stage_.Effect();
    if (!session || !session->Nodes() || effect >= session->Nodes()->size())
        return;
    renaming_ = effect;
    renameBuffer_ = session->Nodes()->nodes[effect].name;
    focusRename_ = true;
}

void EffectPanel::SelectAdjacent(i32 step) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const std::vector<u32> effects =
        edit::EffectNodes(session->Document(), session->ModelIndex(), session->DrawnProfile());
    if (effects.empty())
        return;
    const auto at = std::find(effects.begin(), effects.end(), stage_.Effect());
    i32 index = at == effects.end() ? 0 : static_cast<i32>(at - effects.begin()) + step;
    index = std::clamp(index, 0, static_cast<i32>(effects.size()) - 1);
    session->Selection().Set(effects[static_cast<usize>(index)]);
}

void EffectPanel::BuildList(const std::vector<u32>& effects) {
    edit::EditSession& session = *ctx_.app.Edit().Session();
    wem::NodeTree& tree = *session.Nodes();
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();

    // Which effects emit in the stage's animation: the host sampler's answer,
    // made again only when the document or the animation moved.
    const i32 sequence = stage_.Sequence();
    if (emitsSession_ != session.Serial() || emitsGeneration_ != session.Generation() || emitsSequence_ != sequence ||
        emitsOf_ != effects) {
        emitsSession_ = session.Serial();
        emitsGeneration_ = session.Generation();
        emitsSequence_ = sequence;
        emitsOf_ = effects;
        emitting_.assign(effects.size(), 0);
        const u32 clip = edit::ClipOfSequence(document, model, sequence);
        for (usize i = 0; i < effects.size(); ++i) {
            const std::vector<u8> emits = edit::EmitsIn(document, model, effects[i]);
            emitting_[i] = clip < emits.size() ? emits[clip] : 0;
        }
    }

    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("##effects.filter", T("effects.list.filter"), &filter_);
    const f32 rowHeight = ImGui::GetFrameHeight();
    const f32 listHeight = std::min(rowHeight * 8.0f, rowHeight * static_cast<f32>(effects.size()) + 4.0f);
    if (!ImGui::BeginChild("##effects.list", ImVec2(0.0f, listHeight), ImGuiChildFlags_Borders))
        return ImGui::EndChild();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const u32 shown = stage_.Effect();
    std::optional<u32> remove;
    for (usize i = 0; i < effects.size(); ++i) {
        const u32 n = effects[i];
        const wem::Node& node = tree.nodes[n];
        if (!Matches(node.name, filter_))
            continue;
        ImGui::PushID(static_cast<int>(n));
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const f32 icon = rowHeight;
        ImGui::Dummy(ImVec2(icon, rowHeight));
        ui::DrawNodeIcon(dl, node.kind, ImVec2(at.x + icon * 0.5f, at.y + rowHeight * 0.5f), icon * 0.7f,
                     ImGui::GetColorU32(ImGuiCol_Text));
        ImGui::SameLine();
        if (renaming_ == n) {
            if (focusRename_) {
                ImGui::SetKeyboardFocusHere();
                focusRename_ = false;
            }
            ImGui::SetNextItemWidth(-1.0f);
            const bool enter = ImGui::InputText("##rename", &renameBuffer_, ImGuiInputTextFlags_EnterReturnsTrue);
            if (enter && !renameBuffer_.empty()) {
                edit::NodeProps props = edit::CaptureNodeProps(tree, n);
                props.name = renameBuffer_;
                edit::NodePropsEdit rename = edit::SetNodeProps(tree, n, std::move(props));
                if (!rename.empty())
                    session.Commit(std::move(rename));
            }
            if (enter || (!ImGui::IsItemActive() && !ImGui::IsItemFocused()) || ImGui::IsKeyPressed(ImGuiKey_Escape))
                renaming_ = ~0u;
        } else {
            std::string label = node.name.empty() ? T(NodeKindKey(node.kind)) : node.name;
            if (node.parent != wem::kInvalidNode && node.parent < tree.size())
                label += std::string("   ") + T("effects.list.on") + " " + tree.nodes[node.parent].name;
            const bool hidden = node.removed;
            if (hidden)
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            if (ImGui::Selectable(label.c_str(), n == shown, ImGuiSelectableFlags_AllowDoubleClick,
                                  ImVec2(ImGui::GetContentRegionAvail().x - rowHeight, rowHeight))) {
                session.Selection().Set(n);
                if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                    renaming_ = n;
                    renameBuffer_ = node.name;
                    focusRename_ = true;
                }
            }
            if (hidden)
                ImGui::PopStyleColor();
            if (ImGui::BeginPopupContextItem("##effect.menu")) {
                session.Selection().Set(n);
                if (ImGui::MenuItem(T("effects.rename"))) {
                    renaming_ = n;
                    renameBuffer_ = node.name;
                    focusRename_ = true;
                }
                if (ImGui::MenuItem(T("effects.duplicate")))
                    session.CopySelected(std::nullopt);
                if (ImGui::MenuItem(T("effects.delete")))
                    remove = n;
                if (ImGui::MenuItem(T("effects.show_in_nodes")))
                    ctx_.app.Edit().SetWorkspace(Workspace::Nodes);
                ImGui::EndPopup();
            }
            // The emit dot: this effect emits in the stage's animation.
            ImGui::SameLine();
            const ImVec2 dot = ImGui::GetCursorScreenPos();
            ImGui::Dummy(ImVec2(rowHeight, rowHeight));
            if (i < emitting_.size() && emitting_[i])
                dl->AddCircleFilled(ImVec2(dot.x + rowHeight * 0.5f, dot.y + rowHeight * 0.5f), rowHeight * 0.18f,
                                    IM_COL32(120, 210, 120, 255));
        }
        ImGui::PopID();
    }
    ImGui::EndChild();
    if (remove) {
        session.Selection().Set(*remove);
        session.RemoveSelected();
    }
}

void EffectPanel::Build() {
    ViewerApp& app = ctx_.app;
    const DocumentState& state = app.Documents().ActiveState();
    if (state.mode != ViewerMode::Edit || state.workspace != Workspace::Effects)
        return;
    edit::EditSession* session = app.Edit().Session();
    if (!session)
        return;

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const f32 top = ui::ChromeTop(app);
    const ImVec2 pos(vp->WorkPos.x + vp->WorkSize.x - ui::kNodePanelWidth, vp->WorkPos.y + top);
    const ImVec2 size(ui::kNodePanelWidth, vp->WorkSize.y - top);
    ImGui::SetNextWindowPos(pos);
    ImGui::SetNextWindowSize(size);
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                                        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                                        ImGuiWindowFlags_NoBringToFrontOnFocus;
    if (ImGui::Begin(T("effects.panel.title"), nullptr, kFlags)) {
        if (!session->Nodes()) {
            ImGui::TextUnformatted(T("edit.refused.no_model"));
        } else {
            const std::vector<u32> effects =
                edit::EffectNodes(session->Document(), session->ModelIndex(), session->DrawnProfile());
            if (effects.empty()) {
                ImGui::PushTextWrapPos(0.0f);
                ImGui::TextDisabled("%s", T("effects.empty"));
                ImGui::PopTextWrapPos();
            } else {
                BuildList(effects);
                const u32 effect = stage_.Effect();
                if (effect < session->Nodes()->size()) {
                    ImGui::Spacing();
                    const wem::NodeKind kind = session->Nodes()->nodes[effect].kind;
                    ImGui::SeparatorText(T(NodeKindKey(kind)));
                    // The aids, then the form they are a second face of (§7).
                    if (kind == wem::NodeKind::Wc3ParticleEmitter2)
                        aids_.BuildPre2(*session, effect);
                    else if (kind == wem::NodeKind::Wc3RibbonEmitter)
                        aids_.BuildRibbon(*session, effect);
                    else if (kind == wem::NodeKind::Wc3CornEmitter)
                        aids_.BuildCorn(*session, effect);
                    inspector_.BuildEmbeddedForm(effect);
                }
            }
        }
    }
    ImGui::End();
}

} // namespace whiteout::flakes

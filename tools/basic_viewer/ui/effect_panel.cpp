#include "ui/effect_panel.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/effect_edits.h"
#include "edit/effect_stage_doc.h"
#include "edit/node_edits.h"
#include "edit/ribbon_forecast_view.h"
#include "imgui_palette.h"
#include "localization.h"
#include "renderer/effect_inspect.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "ui/effect_stage.h"
#include "ui/node_glyphs.h"
#include "ui/node_panel.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"
#include "ui/workspace_layout.h"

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

EffectPanel::EffectPanel(UiContext& ctx, EffectStage& stage, NodeInspector& inspector, const edit::TrailReport& report)
    : ctx_(ctx), stage_(stage), inspector_(inspector), report_(report), aids_(ctx, stage) {}

void EffectPanel::WaveClock(u32 effect, wem::NodeKind kind) {
    const bool particles = kind == wem::NodeKind::Sc2ParticleEmitter;
    if (!particles && kind != wem::NodeKind::Sc2RibbonEmitter)
        return;
    inspector_.SetWaveClock([this, effect, kind, particles](f32& now, std::vector<f32>& reads) {
        const i32 id = stage_.RuntimeId(effect);
        const renderer::SceneId scene = stage_.ViewScene();
        if (id < 0 || !scene)
            return false;
        renderer::RenderService& service = ctx_.app.Service();
        const Matrix44f view = service.SceneAt(scene).Camera().GetViewMatrix();
        renderer::EffectInspect inspect;
        const u32 what = particles ? renderer::kInspectParticles : renderer::kInspectEdges;
        bool found = service.InspectEmitter(scene, stage_.Actor(), EffectStage::InspectKind(kind), id, view, what, inspect);
        if (!found && particles)
            found = service.InspectEmitter(scene, stage_.Actor(), renderer::EffectKind::ModelParticle, id, view, what,
                                           inspect);
        if (!found)
            return false;
        now = inspect.waveClock;
        // A particle read its waves at its birth; a trail node at its own.
        if (particles)
            for (const renderer::EffectInspect::Particle& p : inspect.particles)
                reads.push_back(inspect.waveClock - p.age);
        else
            for (const renderer::EffectInspect::RibbonNode& n : inspect.ribbonNodes)
                reads.push_back(n.birthU);
        return true;
    });
}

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
    // An emission point is a row under its source, where the source is listed.
    const auto underSource = [&](u32 n) {
        const auto* p = std::get_if<wem::Sc2ParticleEmitterPayload>(&tree.nodes[n].payload);
        return p && p->isCopy() && std::find(effects.begin(), effects.end(), p->copyOf) != effects.end();
    };
    usize rows = 0;
    for (const u32 n : effects)
        rows += (underSource(n) ? 0 : 1) + FamilyRows(n, effects);
    // Each row is a frame tall with the spacing under it.
    const f32 rowPitch = ImGui::GetFrameHeightWithSpacing();
    const f32 listHeight = std::min(rowPitch * 8.0f, rowPitch * static_cast<f32>(rows) + 4.0f);
    if (!ImGui::BeginChild("##effects.list", ImVec2(0.0f, listHeight), ImGuiChildFlags_Borders))
        return ImGui::EndChild();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const u32 shown = stage_.Effect();
    std::optional<u32> remove;
    for (usize i = 0; i < effects.size(); ++i) {
        const u32 n = effects[i];
        const wem::Node& node = tree.nodes[n];
        if (!Matches(node.name, filter_) || underSource(n))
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
                                    ui::ChromeInk(IM_COL32(120, 210, 120, 255)));
        }
        BuildFamily(n, effects);
        ImGui::PopID();
    }
    ImGui::EndChild();
    if (remove) {
        session.Selection().Set(*remove);
        session.RemoveSelected();
    }
}

usize EffectPanel::FamilyRows(u32 node, const std::vector<u32>& effects) const {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    const wem::NodeTree& tree = *session->Nodes();
    const auto* p = std::get_if<wem::Sc2ParticleEmitterPayload>(&tree.nodes[node].payload);
    if (!p || p->isCopy())
        return 0;
    usize rows = (p->trailLink < tree.size() || (p->flags & edit::kSc2SpawnTrailing)) ? 1 : 0;
    rows += p->collisionSpawn < tree.size() ? 1 : 0;
    for (const u32 e : effects)
        if (const auto* c = std::get_if<wem::Sc2ParticleEmitterPayload>(&tree.nodes[e].payload); c && c->copyOf == node)
            ++rows;
    return rows;
}

void EffectPanel::BuildFamily(u32 node, const std::vector<u32>& effects) {
    edit::EditSession& session = *ctx_.app.Edit().Session();
    wem::NodeTree& tree = *session.Nodes();
    const auto* found = std::get_if<wem::Sc2ParticleEmitterPayload>(&tree.nodes[node].payload);
    if (!found || found->isCopy())
        return;
    const wem::Sc2ParticleEmitterPayload p = *found;
    struct Row {
        const char* kind;
        u32 target;
        std::string detail;
        u8 problems;
        std::optional<edit::Sc2Link> link;
    };
    std::vector<Row> rows;
    char detail[160];
    if (p.trailLink < tree.size() || (p.flags & edit::kSc2SpawnTrailing)) {
        std::snprintf(detail, sizeof(detail), "%.0f %% · %.3g/s", static_cast<double>(p.trailChance * 100.0f),
                      static_cast<double>(p.trailEmissionRate.initValue));
        rows.push_back({"effects.family.trail", p.trailLink, detail,
                        edit::Sc2LinkProblems(tree, node, edit::Sc2Link::Trail), edit::Sc2Link::Trail});
    }
    if (p.collisionSpawn < tree.size()) {
        std::snprintf(detail, sizeof(detail), "%.0f %% · %u-%u · %s %.0f %%",
                      static_cast<double>(p.collisionSpawnChance * 100.0f), p.collisionSpawnMin, p.collisionSpawnMax,
                      T("effects.family.energy"), static_cast<double>(p.collisionSpawnEnergy * 100.0f));
        rows.push_back({"effects.family.on_hit", p.collisionSpawn, detail,
                        edit::Sc2LinkProblems(tree, node, edit::Sc2Link::Collision), edit::Sc2Link::Collision});
    }
    for (const u32 e : effects)
        if (const auto* c = std::get_if<wem::Sc2ParticleEmitterPayload>(&tree.nodes[e].payload); c && c->copyOf == node) {
            const u32 bone = tree.nodes[e].parent;
            const std::string on = bone < tree.size() ? std::string(T("effects.list.on")) + " " + tree.nodes[bone].name
                                                      : std::string();
            rows.push_back({"effects.family.point", e, on, 0, std::nullopt});
        }
    // One entry: the payload with the link set, the trail's flag with it.
    const auto commit = [&](edit::Sc2Link link, u32 child, bool withFlag) {
        edit::NodeProps props = edit::CaptureNodeProps(tree, node);
        if (!edit::ApplySc2Link(tree, node, std::get<wem::Sc2ParticleEmitterPayload>(props.payload), link, child,
                                withFlag))
            return;
        if (edit::NodePropsEdit e = edit::SetNodeProps(tree, node, std::move(props)); !e.empty())
            session.Commit(std::move(e));
    };
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const f32 rowHeight = ImGui::GetFrameHeight();
    const ImU32 rule = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    const ImVec4 warn(0.95f, 0.65f, 0.35f, 1.0f);
    for (usize r = 0; r < rows.size(); ++r) {
        const Row& row = rows[r];
        ImGui::PushID(static_cast<int>(r) + 1000);
        // The tree's rule: down from the system, across to the row.
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const f32 x = at.x + rowHeight * 0.5f, mid = at.y + rowHeight * 0.5f;
        dl->AddLine(ImVec2(x, at.y), ImVec2(x, r + 1 < rows.size() ? at.y + rowHeight : mid), rule);
        dl->AddLine(ImVec2(x, mid), ImVec2(x + rowHeight * 0.6f, mid), rule);
        ImGui::Dummy(ImVec2(rowHeight, rowHeight));
        ImGui::SameLine();
        const bool target = row.target < tree.size();
        std::string label = T(row.kind);
        label += "  ";
        label += target ? (tree.nodes[row.target].name.empty() ? T(NodeKindKey(tree.nodes[row.target].kind))
                                                               : tree.nodes[row.target].name)
                        : T("effects.family.none");
        if (ImGui::Selectable(label.c_str(), false, 0, ImVec2(ImGui::CalcTextSize(label.c_str()).x, rowHeight)) && target)
            session.Selection().Set(row.target);
        if (ImGui::BeginPopupContextItem("##family.menu")) {
            if (row.link) {
                if (ImGui::BeginMenu(T("effects.family.change"))) {
                    for (const u32 e : effects)
                        if (edit::Sc2LinkTarget(tree, node, e) &&
                            ImGui::MenuItem(tree.nodes[e].name.empty() ? T(NodeKindKey(tree.nodes[e].kind))
                                                                       : tree.nodes[e].name.c_str(),
                                            nullptr, e == row.target))
                            commit(*row.link, e, true);
                    ImGui::EndMenu();
                }
                if ((row.problems & edit::kSc2LinkNoFlag) && ImGui::MenuItem(T("effects.family.flag_on")))
                    commit(*row.link, row.target, true);
                if (ImGui::MenuItem(T("effects.family.remove")))
                    commit(*row.link, wem::kInvalidNode, true);
            }
            if (target && ImGui::MenuItem(T("effects.show_in_nodes"))) {
                session.Selection().Set(row.target);
                ctx_.app.Edit().SetWorkspace(Workspace::Nodes);
            }
            ImGui::EndPopup();
        }
        if (!row.detail.empty()) {
            ImGui::SameLine();
            ImGui::TextDisabled("%s", row.detail.c_str());
        }
        // What keeps it from firing, said where it is.
        if (row.problems) {
            ImGui::SameLine();
            ImGui::TextColored(ui::ChromeInk(warn), "%s", T("effects.family.warn"));
            if (ImGui::IsItemHovered()) {
                std::string why;
                for (const auto& [bit, key] : {std::pair{edit::kSc2LinkNoFlag, "effects.family.warn.no_flag"},
                                               std::pair{edit::kSc2LinkFlagOnly, "effects.family.warn.flag_only"},
                                               std::pair{edit::kSc2LinkChildLocal, "effects.family.warn.child_local"},
                                               std::pair{edit::kSc2LinkNoCollision, "effects.family.warn.no_collision"}})
                    if (row.problems & bit)
                        why += (why.empty() ? "" : "\n") + std::string(T(key));
                ImGui::SetTooltip("%s", why.c_str());
            }
        }
        ImGui::PopID();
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

    if (ui::BeginSidePanel(app, Workspace::Effects, T("effects.panel.title"))) {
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
                    else if (kind == wem::NodeKind::Sc2RibbonEmitter) {
                        if (const std::vector<edit::TrailFinding>* findings = report_.Of(effect))
                            aids_.BuildSc2Trail(*session, effect, *findings);
                    } else if (kind == wem::NodeKind::Sc2ParticleEmitter) {
                        aids_.BuildSc2Shape(*session, effect);
                        aids_.BuildSc2Direction(*session, effect);
                        aids_.BuildSc2Flipbook(*session, effect);
                        aids_.BuildSc2Life(*session, effect);
                        aids_.BuildSc2Models(*session, effect);
                        aids_.BuildSc2Fields(*session, effect);
                        if (aids_.TakeShowInPhysics())
                            ctx_.app.Edit().SetWorkspace(Workspace::Physics);
                    }
                    WaveClock(effect, kind);
                    inspector_.BuildEmbeddedForm(effect);
                    inspector_.ClearWaveClock();
                }
            }
        }
    }
    ImGui::End();
}

} // namespace whiteout::flakes

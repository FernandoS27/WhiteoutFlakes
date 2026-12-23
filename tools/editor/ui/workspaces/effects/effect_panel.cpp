#include "ui/pick_lists.h"
#include "ui/text_layout.h"
#include "ui/widgets.h"
#include "ui/workspaces/effects/effect_panel.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/effect_edits.h"
#include "edit/effect_stage_doc.h"
#include "edit/node_edits.h"
#include "edit/node_spread.h"
#include "edit/ribbon_forecast_view.h"
#include "imgui_palette.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "renderer/effect_inspect.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "ui/form_kit.h"
#include "ui/node_glyphs.h"
#include "ui/services/node_panel.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"
#include "ui/workspace_layout.h"
#include "ui/workspaces/effects/effect_stage.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cctype>
#include <optional>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

using form_kit::T;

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
    : ctx_(ctx), stage_(stage), inspector_(inspector), report_(report), aids_(ctx, stage, inspector.Curves()) {}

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
    names_.Rename(effect, session->Nodes()->nodes[effect].name);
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
    // The one on the stage is always among the picked: Nodes' selection may
    // hold no effect at all. An effect picked since the stage last drew, by a
    // key, is left: the stage follows it this frame.
    const u32 shown = stage_.Effect();
    const bool picked = std::find(effects.begin(), effects.end(), session.Selection().Primary()) != effects.end();
    if (shown < tree.size() && !picked && !session.Selection().Contains(shown))
        session.Selection().Set(shown);
    bool remove = false;
    rows_.Begin(session);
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
        if (names_.Renaming(n)) {
            if (const std::optional<std::string> name = names_.Field()) {
                edit::NodeProps props = edit::CaptureNodeProps(tree, n);
                props.name = *name;
                edit::NodePropsEdit rename = edit::SetNodeProps(tree, n, std::move(props));
                if (!rename.empty())
                    session.Commit(std::move(rename));
            }
        } else {
            std::string label = node.name.empty() ? T(NodeKindKey(node.kind)) : node.name;
            if (node.parent != wem::kInvalidNode && node.parent < tree.size())
                label += std::string("   ") + T("effects.list.on") + " " + tree.nodes[node.parent].name;
            const bool hidden = node.removed;
            if (hidden)
                ImGui::PushStyleColor(ImGuiCol_Text, ui::RowQuietInk(session.Selection().Contains(n)));
            if (rows_.Row(session, label.c_str(), n, ImGuiSelectableFlags_AllowDoubleClick,
                          ImGui::GetContentRegionAvail().x - rowHeight, rowHeight) &&
                ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                names_.Rename(n, node.name);
            if (hidden)
                ImGui::PopStyleColor();
            if (const ui::RowNames::Asked asked = names_.Menu("effects.delete"); asked.open) {
                ui::NodeRows::Menu(session, n);
                if (asked.rename)
                    names_.Rename(n, node.name);
                remove = remove || asked.remove;
                if (ImGui::MenuItem(T("effects.duplicate")))
                    Duplicate();
                if (ImGui::MenuItem(T("effects.show_in_nodes")))
                    ctx_.app.Edit().SetWorkspace(Workspace::Nodes);
                ui::RowNames::EndMenu();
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
    rows_.End(session);
    ImGui::EndChild();
    // Over several of its kind the form is every one's, and its title counts them.
    if (const u32 of = stage_.Effect(); of < tree.size() && edit::NodesLike(session, of).empty())
        ui::SeveralPicked(Picked().size(), tree.nodes[of].name.c_str());
    if (remove)
        Delete();
}

std::vector<u32> EffectPanel::Picked() const {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || !session->Nodes())
        return {};
    std::vector<u32> effects =
        edit::EffectNodes(session->Document(), session->ModelIndex(), session->DrawnProfile());
    const u32 shown = stage_.Effect();
    std::erase_if(effects, [&](u32 n) { return n != shown && !session->Selection().Contains(n); });
    return effects;
}

void EffectPanel::Duplicate() {
    const std::vector<u32> picked = Picked();
    if (picked.empty())
        return;
    edit::EditSession& session = *ctx_.app.Edit().Session();
    session.Selection().SetAll(picked);
    session.CopySelected(std::nullopt);
}

bool EffectPanel::Delete() {
    const std::vector<u32> picked = Picked();
    if (picked.empty())
        return false;
    edit::EditSession& session = *ctx_.app.Edit().Session();
    session.Selection().SetAll(picked);
    session.RemoveSelected();
    return true;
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
                ui::WrappedTextDisabled(T("effects.empty"));
            } else {
                BuildList(effects);
                const u32 effect = stage_.Effect();
                if (effect < session->Nodes()->size()) {
                    ImGui::Spacing();
                    const wem::NodeKind kind = session->Nodes()->nodes[effect].kind;
                    // The form edits every picked effect of the kind; the
                    // aids, one's pictures, stay the shown one's.
                    const usize several = edit::NodesLike(*session, effect).size() + 1;
                    ImGui::SeparatorText(
                        several > 1 ? i18n::Formatted("edit.panel.counted", T(NodeKindKey(kind)), static_cast<i32>(several))
                                          .c_str()
                                    : T(NodeKindKey(kind)));
                    if (several > 1 && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                        ui::Tooltip(T("edit.panel.several.tip"));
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
                    }
                    if (const EffectAids::Shown shown = aids_.TakeShown(); shown.field)
                        inspector_.Reveal(shown.section, shown.field);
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

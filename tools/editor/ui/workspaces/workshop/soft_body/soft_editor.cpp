#include "ui/text_layout.h"
#include "ui/workspaces/workshop/soft_body/soft_editor.h"
#include "ui/workspaces/workshop/tool_foot.h"

#include "app/viewer_app.h"
#include "documents/workshop_state.h"
#include "edit/anim_clip_read.h"
#include "edit/anim_sample.h"
#include "edit/bake_status.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/element_selection.h"
#include "edit/physics_problems.h"
#include "edit/physics_simulate.h"
#include "edit/pose_stage_edits.h"
#include "edit/soft_edits.h"
#include "edit/soft_state.h"
#include "imgui_palette.h"
#include "imgui_ribbon.h"
#include "ui/form_kit.h"
#include "ui/hotkeys.h"
#include "ui/select_glyphs.h"
#include "ui/ui_context.h"
#include "ui/widgets.h"
#include "ui/workspaces/workshop/soft_body/soft_overlay.h"
#include "ui/workspaces/workshop/soft_body/soft_widgets.h"

#include <imgui.h>
#include <imgui_stdlib.h>
#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/physics/soft_lumps.h>
#include <whiteout/models/wem/physics/soft_step.h>

#include <algorithm>
#include <cstdio>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
namespace geom = ::whiteout::models::wem::geom;

using form_kit::T;
using form_kit::Id;
using form_kit::NoteText;
using form_kit::Tip;
using soft_ui::KeyTip;
using soft_ui::StepTip;
using soft_ui::Toggle;

/// A row of buttons, the one that is @p value lit: a switch between @p keys.
/// Each has the tip `<key>.tip`, its keys as bound now.
bool Switch(std::span<const char* const> keys, int& value) {
    bool changed = false;
    for (int i = 0; i < static_cast<int>(keys.size()); ++i) {
        if (i > 0)
            ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
        const bool lit = value == i;
        if (lit)
            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        if (ImGui::Button(Id(keys[i]).c_str()) && !lit) {
            value = i;
            changed = true;
        }
        if (lit)
            ImGui::PopStyleColor();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ui::Tooltip(hotkeys::Expand(T((std::string(keys[i]) + ".tip").c_str())).c_str());
    }
    return changed;
}

/// The next button on this row when it fits, else on the next.
void Flow(const char* label) {
    const ImGuiStyle& style = ImGui::GetStyle();
    const f32 width = ImGui::CalcTextSize(label, nullptr, true).x + style.FramePadding.x * 2.0f;
    const f32 right = ImGui::GetWindowPos().x + ImGui::GetContentRegionMax().x;
    if (ImGui::GetItemRectMax().x + style.ItemSpacing.x + width <= right)
        ImGui::SameLine();
}

const char* NameOf(const wem::Mesh& mesh, u32 index, std::string& scratch) {
    if (!mesh.name.empty())
        return mesh.name.c_str();
    scratch = "#" + std::to_string(index);
    return scratch.c_str();
}

/// @p index's name in @p model, with its number where another mesh has the same.
std::string TellingName(const wem::Model& model, u32 index) {
    std::string scratch;
    std::string name = NameOf(model.meshes[index], index, scratch);
    for (u32 m = 0; m < model.meshes.size(); ++m)
        if (m != index && !model.meshes[m].name.empty() && model.meshes[m].name == name)
            return name + "  #" + std::to_string(index);
    return name;
}

/// The saved selections any mesh of @p model holds, each once.
std::vector<std::string> SavedSelections(const wem::Model& model) {
    std::vector<std::string> sets;
    for (const wem::Mesh& mesh : model.meshes)
        for (const geom::AttrLayer& layer : mesh.attributes.layers()) {
            const std::string set = geom::selectionSetOf(layer.name);
            if (!set.empty() && std::find(sets.begin(), sets.end(), set) == sets.end())
                sets.push_back(set);
        }
    std::sort(sets.begin(), sets.end());
    return sets;
}

/// Whether another of @p all than @p id, bodies or a body's effects, is @p name.
template <class T_>
bool NameTaken(const std::vector<T_>& all, u32 id, const std::string& name) {
    return std::any_of(all.begin(), all.end(), [&](const T_& other) { return other.id != id && other.name == name; });
}

u64 KeyOf(const edit::EditSession& session, u32 salt) {
    return (session.Serial() << 40) ^ (static_cast<u64>(session.Generation()) << 12) ^ salt;
}

/// The kinds, in the order *Add* lists them.
constexpr wem::SoftEffectKind kAddable[] = {wem::SoftEffectKind::Inflate, wem::SoftEffectKind::Bulge,
                                            wem::SoftEffectKind::Jiggle,  wem::SoftEffectKind::Wobble,
                                            wem::SoftEffectKind::Blobify, wem::SoftEffectKind::Drip,
                                            wem::SoftEffectKind::SquashStretch,
                                            wem::SoftEffectKind::Melt,    wem::SoftEffectKind::Ripple};

} // namespace

SoftEditor::SoftEditor(UiContext& ctx, SoftOverlay& overlay) : ctx_(ctx), overlay_(overlay) {}

SoftEditor::~SoftEditor() = default;

void SoftEditor::Build(edit::EditSession& session, ToolFoot& foot) {
    ViewerApp& app = ctx_.app;
    WorkshopState::Soft& soft = app.Edit().Workshop().soft;
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    if (soft.body != 0 && model.physics.softBody(soft.body) == nullptr)
        soft.PickBody(0);
    if (!soft.looked) {
        soft.looked = true;
        if (soft.body == 0 && !soft.choosing && !model.physics.soft.empty())
            soft.PickBody(model.physics.soft.front().id);
    }
    // *Make the lumps real bones*: confirmed, then once its bake has landed.
    if (soft.toBones) {
        soft.toBones = false;
        StartBones(session);
        return;
    }
    if (bonesFor_ == session.Serial() && !app.Edit().BakingIn(session.Serial())) {
        bonesFor_ = 0;
        if (MakeBones(session))
            return;
    }
    foot.message = &soft.status;
    BuildPicker(session);
    // A step that commits stops the panel there for the frame: what it was
    // drawing from is the document as it was. The rest is kept as tall as it
    // last stood, so a scrolled panel does not jump to its end and back.
    const u64 stood = (session.Serial() << 32) ^ session.Generation();
    const f32 top = ImGui::GetCursorPosY();
    if (soft.body == 0)
        BuildChoosing(session, foot);
    else
        BuildBody(session);
    const f32 drawn = ImGui::GetCursorPosY() - top;
    if (((session.Serial() << 32) ^ session.Generation()) != stood && drawn < height_)
        ImGui::Dummy(ImVec2(0.0f, height_ - drawn));
    else
        height_ = drawn;
    BuildFold(session);
}

void SoftEditor::Play(edit::EditSession& session) {
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    if (!edit::IsModelClip(session.Document(), session.ModelIndex(), soft.clip) || soft.playing)
        return;
    soft.TogglePlay(edit::ClipMs(session.Document().clips[soft.clip]));
}

void SoftEditor::StartBones(edit::EditSession& session) {
    const u32 modelIndex = session.ModelIndex();
    session.Settle();
    overlay_.EndStroke(session, false);
    edit::CancelSoftEffect(session.Document(), modelIndex, session.State<edit::SoftState>().hold);
    // What needs the bake gets it first: a lump's motion is in a baked
    // animation's keys alone, and the bodies are gone after.
    toBake_ = edit::SoftClipsToBake(session.Document(), modelIndex);
    if (toBake_.empty()) {
        MakeBones(session);
        return;
    }
    bonesFor_ = session.Serial();
    ctx_.app.Edit().StartBake(toBake_);
}

bool SoftEditor::MakeBones(edit::EditSession& session) {
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    const u32 modelIndex = session.ModelIndex();
    // A bake stopped or refused wrote nothing, and the bodies stay: made
    // bones now, those animations would lose their effects.
    if (!edit::SoftClipsToBake(session.Document(), modelIndex).empty()) {
        soft.status.Refuse(T("soft.to_bones.stopped"));
        return false;
    }
    edit::SoftBonesReport report;
    if (!session.Commit(edit::SoftToBones(session.Document(), modelIndex, session.Profile(), &report)))
        return false;
    char line[256];
    i18n::Format(line, sizeof line, "soft.to_bones.done", report.bones, report.keys);
    soft.status.Done(line);
    soft.PickBody(0);
    return true;
}

void SoftEditor::SayUnbaked(u32 unbaked) {
    if (unbaked == 0)
        return;
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    char line[160];
    std::snprintf(line, sizeof line, T("soft.remade.unbaked"), unbaked);
    soft.status.Add(line);
}

void SoftEditor::BuildPicker(edit::EditSession& session) {
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    // With none made there is nothing to pick among: the panel is on the choice.
    if (model.physics.soft.empty())
        return;
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(T("soft.bodies"));
    Tip("soft.body.tip");
    ImGui::SameLine();
    // Lit while the panel is on a body not made yet.
    if (Toggle("soft.body.new", soft.body == 0) && soft.body != 0) {
        soft.PickBody(0);
        soft.choosing = true;
    }
    Tip("soft.body.new.tip");
    bodyNames_.Begin();
    std::optional<u32> removed;
    std::optional<std::string> renamed;
    u32 renamedId = 0;
    for (const wem::SoftBody& each : model.physics.soft) {
        if (bodyNames_.Renaming(each.id)) {
            ImGui::PushID(static_cast<int>(each.id));
            renamed = bodyNames_.Field(0.0f, [&](const std::string& name) {
                return NameTaken(model.physics.soft, each.id, name) ? "field.name.taken" : nullptr;
            });
            renamedId = each.id;
            ImGui::PopID();
            if (renamed)
                break;
            continue;
        }
        // Its meshes, its Drip's strands aside: what the row lights in the view.
        std::vector<u32> meshes = each.meshes;
        std::erase(meshes, each.drips);
        char summary[96];
        i18n::Format(summary, sizeof summary, "soft.body.row", static_cast<unsigned>(meshes.size()),
                     static_cast<unsigned>(each.effects.size()));
        ImGui::PushID(static_cast<int>(each.id));
        const f32 right = ImGui::GetContentRegionAvail().x;
        const bool shown = each.id == soft.body;
        const auto pick = [&] {
            if (shown)
                return;
            soft.PickBody(each.id);
            soft.choosing = false;
        };
        if (ui::PickRow(each.name.c_str(), shown, 0,
                        ImVec2(std::max(right - ImGui::CalcTextSize(summary).x - ImGui::GetStyle().ItemSpacing.x,
                                        ImGui::GetFontSize() * 4.0f),
                               0.0f))) {
            bodyNames_.Pick();
            pick();
        }
        if (ImGui::IsItemHovered()) {
            overlay_.LightFromList(meshes);
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                bodyNames_.Rename(each.id, each.name);
        }
        if (const ui::RowNames::Asked asked = bodyNames_.Menu("soft.remove"); asked.open) {
            pick();
            if (asked.rename)
                bodyNames_.Rename(each.id, each.name);
            if (asked.remove)
                removed = each.id;
            ui::RowNames::EndMenu();
        }
        ImGui::SameLine();
        ui::RowQuiet(shown, summary);
        ImGui::PopID();
    }
    if (renamed)
        RenameBody(session, renamedId, *renamed);
    if (removed)
        RemoveBody(session, *removed);
    ImGui::Spacing();
}

void SoftEditor::RenameBody(edit::EditSession& session, u32 id, const std::string& name) {
    const wem::SoftBody* body = session.Document().models[session.ModelIndex()].physics.softBody(id);
    if (body == nullptr)
        return;
    wem::SoftBody renamed = *body;
    renamed.name = name;
    session.Settle();
    session.Commit(edit::SetSoft(session.Document(), session.ModelIndex(), renamed));
}

void SoftEditor::RemoveBody(edit::EditSession& session, u32 id) {
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    const u32 modelIndex = session.ModelIndex();
    session.Settle();
    overlay_.EndStroke(session, false);
    edit::CancelSoftEffect(session.Document(), modelIndex, session.State<edit::SoftState>().hold);
    const wem::SoftBody* body = session.Document().models[modelIndex].physics.softBody(id);
    if (body == nullptr)
        return;
    const std::string name = body->name;
    // A Drip's strands are bones and a mesh: they go first, in the one step.
    session.BeginGroup(T("soft.remove"));
    if (const wem::SoftEffect* drip = edit::SoftDripOf(*body))
        session.Commit(edit::RemoveSoftDrip(session.Document(), modelIndex, session.Profile(), id, drip->id));
    session.Commit(edit::RemoveSoft(session.Document(), modelIndex, id));
    session.EndGroup();
    // Gone with its strands where its own mesh was deleted and it held theirs alone.
    if (session.Document().models[modelIndex].physics.softBody(id) != nullptr)
        return;
    char line[256];
    std::snprintf(line, sizeof line, T("soft.removed"), name.c_str());
    soft.status.Done(line);
    bodyNames_.Stop();
    if (soft.body == id)
        soft.PickBody(0);
}

bool SoftEditor::Erase(edit::EditSession& session) {
    const WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    const wem::SoftBody* body = session.Document().models[session.ModelIndex()].physics.softBody(soft.body);
    if (body == nullptr)
        return false;
    if (effectNames_.Held() && soft.effect != 0) {
        RemoveEffects(session, PickedEffects(*body));
        return true;
    }
    if (!bodyNames_.Held())
        return false;
    RemoveBody(session, soft.body);
    return true;
}

void SoftEditor::BeginRename(edit::EditSession& session) {
    const WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    const wem::SoftBody* body = session.Document().models[session.ModelIndex()].physics.softBody(soft.body);
    if (body == nullptr)
        return;
    if (const wem::SoftEffect* effect = body->effect(soft.effect); effect != nullptr && !bodyNames_.Held())
        effectNames_.Rename(effect->id, effect->name);
    else
        bodyNames_.Rename(body->id, body->name);
}

bool SoftEditor::BuildMeshes(edit::EditSession& session) {
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    const u32 modelIndex = session.ModelIndex();
    const wem::Model& model = session.Document().models[modelIndex];
    const wem::SoftBody* body = soft.body != 0 ? model.physics.softBody(soft.body) : nullptr;
    const RowsKey key{session.Serial(), session.Generation(), session.SelectionSerial(), soft.body};
    if (!(rowsFor_ == key)) {
        rowsFor_ = key;
        rows_ = edit::SoftMeshRows(session.Document(), modelIndex, soft.body);
        rowOffered_.assign(model.meshes.size(), 1);
        rowWhole_.assign(model.meshes.size(), 0);
        rowChosen_.assign(model.meshes.size(), 0);
        rowNames_.clear();
        for (u32 m = 0; m < model.meshes.size(); ++m)
            rowNames_.push_back(TellingName(model, m));
        meshesWhy_ = nullptr;
        if (body == nullptr) {
            // The choice is the Mesh workspace's selection, picked among the
            // meshes the view shows: whole where every point of a mesh is in it.
            const std::vector<u8> pickable = overlay_.Pickable(session);
            for (usize m = 0; m < pickable.size() && m < rowOffered_.size(); ++m)
                rowOffered_[m] = pickable[m];
            for (const wem::SoftMeshPoints& part : overlay_.Chosen(session))
                if (part.mesh < rowChosen_.size())
                    rowChosen_[part.mesh] = static_cast<u32>(part.vertices.size());
            for (const edit::SoftMeshRow& row : rows_)
                if (row.mesh < rowWhole_.size())
                    rowWhole_[row.mesh] = row.points > 0 && rowChosen_[row.mesh] >= row.points ? 1 : 0;
        }
    }
    if (rows_.empty())
        return false;
    ImGui::TextUnformatted(T("soft.meshes"));
    Tip("soft.meshes.tip");
    // Past eight rows the list scrolls: a building has dozens of meshes.
    const usize shown = std::min<usize>(rows_.size(), 8);
    const f32 height = static_cast<f32>(shown) * ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().CellPadding.y;
    std::optional<ui::TickList::Change> change;
    if (ImGui::BeginTable("##softmeshes", 2,
                          ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg |
                              (rows_.size() > shown ? ImGuiTableFlags_ScrollY : 0),
                          ImVec2(0.0f, rows_.size() > shown ? height : 0.0f))) {
        meshTicks_.Begin();
        for (const edit::SoftMeshRow& row : rows_) {
            if (row.mesh >= model.meshes.size())
                continue;
            const u32 m = row.mesh;
            // What the row is: the body's or chosen, and whether a tick can change that.
            const bool whole = body != nullptr ? row.held == row.points : rowWhole_[m] != 0;
            const u32 has = body != nullptr ? row.held : rowChosen_[m];
            const bool ticked = body != nullptr ? row.held > 0 : whole;
            const char* why = nullptr;
            if (!ticked && row.refusal != nullptr)
                why = row.refusal;
            else if (!ticked && row.free == 0 && row.rides == 0)
                why = "soft.refused.taken";
            const bool offered = rowOffered_[m] != 0 && why == nullptr;
            ImGui::PushID(static_cast<int>(m));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            meshTicks_.Tick(rowNames_[m].c_str(), m, ticked, false, offered);
            bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled);
            if (hovered && why != nullptr)
                ImGui::SetTooltip("%s", T(why));
            ImGui::TableNextColumn();
            char line[160];
            const wem::SoftBody* other = row.other != 0 ? model.physics.softBody(row.other) : nullptr;
            if (has > 0 && !whole)
                i18n::Format(line, sizeof line, "soft.meshes.part", has, row.points);
            else if (has == 0 && row.rides > 0)
                std::snprintf(line, sizeof line, "%s", T("soft.riders"));
            else if (has == 0 && other != nullptr)
                std::snprintf(line, sizeof line, T("soft.meshes.other"), other->name.c_str());
            else
                std::snprintf(line, sizeof line, T("soft.meshes.points"), row.points);
            ImGui::TextDisabled("%s", line);
            hovered = hovered || ImGui::IsItemHovered();
            // The mesh lit in the view: one that lies under another is found by its row.
            if (hovered) {
                const u32 one[] = {m};
                overlay_.LightFromList(one);
            }
            ImGui::PopID();
        }
        change = meshTicks_.End();
        ImGui::EndTable();
    }
    ui::RefusedUnder(meshesWhy_);
    if (!change)
        return false;
    meshesWhy_ = nullptr;
    const bool tick = change->on;
    if (body == nullptr) {
        // Taken whole or let go, and the view armed so the choice shows.
        if (tick)
            overlay_.ChooseMeshes(session, change->rows, true);
        else
            overlay_.LetMeshesGo(session, change->rows);
        soft.choosing = true;
        return false;
    }
    // In or out of the body, its effects and where they act kept. Another
    // body's points of the mesh are not this one's to take.
    const u32 id = body->id;
    std::vector<wem::SoftMeshPoints> parts;
    for (const u32 m : change->rows) {
        const auto row = std::find_if(rows_.begin(), rows_.end(), [&](const auto& r) { return r.mesh == m; });
        if (row == rows_.end() || (row->held > 0) == tick)
            continue;
        wem::SoftMeshPoints part = wem::SoftPointsOfMesh(model, m);
        const std::span<const u32> bodyOf =
            model.meshes[m].attributes.get<u32>(geom::names::kSoftBody, geom::Domain::Vertex);
        std::erase_if(part.vertices,
                      [&](u32 v) { return tick && v < bodyOf.size() && bodyOf[v] != 0 && bodyOf[v] != id; });
        parts.push_back(std::move(part));
    }
    if (parts.empty())
        return false;
    const std::span<const wem::SoftMeshPoints> named = parts;
    const std::span<const wem::SoftMeshPoints> none;
    // Its last mesh does not leave it, and the panel says what does instead.
    if (const char* refusal = edit::CanChangeSoftRegion(session.Document(), modelIndex, id, tick ? named : none,
                                                        tick ? none : named)) {
        meshesWhy_ = refusal;
        return false;
    }
    const wem::SoftEffect* drip = edit::SoftDripOf(*body);
    const bool strands = drip != nullptr && !drip->drip->strandNodes.empty();
    edit::SoftState& st = session.State<edit::SoftState>();
    session.Settle();
    overlay_.EndStroke(session, false);
    edit::CancelSoftEffect(session.Document(), modelIndex, st.hold);
    session.BeginGroup(T("soft.meshes"));
    wem::SoftMakeReport report;
    u32 unbaked = 0;
    const bool done = session.Commit(
        edit::ChangeSoftRegion(session.Document(), modelIndex, session.Profile(), id, tick ? named : none,
                               tick ? none : named, &report, &unbaked));
    // A Drip's strands hang from the body as it was: built again, in the one step.
    if (done && strands) {
        edit::SoftDripReport built;
        session.Commit(edit::RemakeSoftDrip(session.Document(), modelIndex, session.Profile(), id, &built));
        unbaked = std::max(unbaked, built.unbaked);
    }
    session.EndGroup();
    if (done) {
        char line[256];
        i18n::Format(line, sizeof line, "soft.remade", report.asTheyAre, report.copies,
                     report.surface.made);
        soft.status.Done(line);
        SayUnbaked(unbaked);
        soft.lump = ~0u;
    }
    return done;
}

void SoftEditor::BuildCount(const edit::SoftReadout& read) {
    char line[256];
    i18n::Format(line, sizeof line, "soft.region.count", read.count.points, read.modelPoints,
                 static_cast<unsigned>(read.count.shells.size()),
                 static_cast<unsigned>(read.count.bones.size()));
    ui::WrappedText(line);
    Tip("soft.region.count.tip");
    i18n::Format(line, sizeof line, "soft.region.by_bones",
                 static_cast<double>(read.count.byBones[0] * 100.0f),
                 static_cast<double>(read.count.byBones[1] * 100.0f),
                 static_cast<double>((read.count.byBones[2] + read.count.byBones[3]) * 100.0f));
    NoteText(line);
    Tip("soft.region.by_bones.tip");
}

void SoftEditor::BuildLumpLines(const edit::SoftReadout& read, bool made) {
    char line[256];
    i18n::Format(line, sizeof line, "soft.lumps.bones", read.asTheyAre, read.copies);
    ui::WrappedText(line);
    Tip("soft.lumps.bones.tip");
    if (read.copies > 0 && read.ridden + read.below + read.staged > 0) {
        i18n::Format(line, sizeof line, "soft.lumps.why", read.ridden, read.below, read.staged);
        NoteText(line);
    }
    const u32 spread = read.surface - read.claimed;
    if (spread > 0) {
        i18n::Format(line, sizeof line, "soft.lumps.reach", spread, read.surfaceBones,
                     static_cast<double>(read.reach * 100.0f));
        NoteText(line);
    }
    if (made && read.claimed > 0) {
        std::snprintf(line, sizeof line, T("soft.lumps.claimed"), read.claimed);
        NoteText(line);
    }
    if (made && read.riders > 0) {
        i18n::Format(line, sizeof line, "soft.lumps.riders", read.riders, read.riderPoints);
        NoteText(line);
    }
    std::snprintf(line, sizeof line, T("soft.lumps.added"), read.added());
    NoteText(line);
    Tip("soft.lumps.added.tip");
}

void SoftEditor::BuildChoosing(edit::EditSession& session, ToolFoot& foot) {
    ViewerApp& app = ctx_.app;
    WorkshopState::Soft& soft = app.Edit().Workshop().soft;
    edit::SoftState& st = session.State<edit::SoftState>();
    if (!st.formSeeded) {
        st.form.copyAll = edit::SoftCopiesEveryBone(session.Profile());
        st.formSeeded = true;
    }
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    NoteText(T("soft.intro"));

    ImGui::SeparatorText(T("soft.region"));
    // The ways to choose (§5.1): each writes the Mesh workspace's own selection.
    if (Toggle("soft.choose", soft.choosing))
        soft.choosing = !soft.choosing;
    KeyTip("soft.choose.tip", hotkeys::Hotkey::SoftChoose);
    // What a click in the view takes while it is armed, as the Fracture's.
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(T("soft.pick"));
    ImGui::SameLine();
    static constexpr const char* kPicks[] = {"soft.pick.meshes", "soft.pick.faces"};
    int pick = soft.pickMeshes ? 0 : 1;
    if (Switch(kPicks, pick)) {
        soft.pickMeshes = pick == 0;
        soft.choosing = true;
    }
    // And how a drag picks, the glyphs every Selection group has; whole meshes
    // are always taken through.
    ImGui::SameLine();
    edit::ElementTools& tools = session.ElementToolState();
    ui::DragGlyphs(true, tools.lasso, soft.pickMeshes ? nullptr : &tools.through);
    const bool add = ImGui::GetIO().KeyShift;
    // The selection's own glyphs in the tool's words (select_glyphs.h); no key
    // runs them here.
    using V = ui::SelectVerb;
    constexpr hotkeys::Hotkey kNoKeys = hotkeys::Hotkey::Count;
    if (ui::SelectButton(V::All, {.label = T("soft.choose.model"), .tipKey = "soft.choose.model.tip", .keys = kNoKeys})) {
        overlay_.ChooseModel(session);
        soft.choosing = true;
    }
    Flow(T("soft.choose.material"));
    if (ImGui::Button(Id("soft.choose.material").c_str()))
        ImGui::OpenPopup("##softmaterials");
    Tip("soft.choose.material.tip");
    if (ImGui::BeginPopup("##softmaterials")) {
        const RowsKey key{session.Serial(), session.Generation(), session.SelectionSerial(), soft.body};
        if (!(materialsFor_ == key)) {
            materialsFor_ = key;
            materials_ = overlay_.MaterialsChosen(session);
        }
        // Boxes, so several are taken before it closes.
        materialTicks_.Begin();
        for (u32 s = 0; s < model.materialSlots.size() && s < materials_.size(); ++s) {
            const std::string label =
                (model.materialSlots[s].empty() ? "#" + std::to_string(s) : model.materialSlots[s]) + "##" +
                std::to_string(s);
            materialTicks_.Tick(label.c_str(), s, materials_[s] == 2, materials_[s] == 1);
        }
        if (const auto change = materialTicks_.End()) {
            overlay_.ChooseMaterials(session, change->rows, change->on);
            soft.choosing = true;
        }
        ImGui::EndPopup();
    }
    Flow(T("soft.choose.bone"));
    const std::vector<u32>& bones = session.Selection().Items();
    ImGui::BeginDisabled(bones.empty());
    if (ImGui::Button(Id("soft.choose.bone").c_str())) {
        overlay_.ChooseBones(session, bones, add);
        soft.choosing = true;
    }
    ImGui::EndDisabled();
    Tip(bones.empty() ? "soft.choose.bone.none" : "soft.choose.bone.tip");
    if (const std::vector<std::string> sets = SavedSelections(model); !sets.empty()) {
        Flow(T("soft.choose.saved"));
        if (ImGui::Button(Id("soft.choose.saved").c_str()))
            ImGui::OpenPopup("##softsets");
        Tip("soft.choose.saved.tip");
        if (ImGui::BeginPopup("##softsets")) {
            for (const std::string& set : sets)
                if (ImGui::Selectable(set.c_str())) {
                    overlay_.ChooseSaved(session, set, add);
                    soft.choosing = true;
                }
            ImGui::EndPopup();
        }
    }
    // What the selection's own commands do to the choice.
    struct Command {
        V verb;
        const char* key;
        edit::ElementCommand command;
    };
    static constexpr Command kCommands[] = {
        {V::Grow, "soft.choose.grow", edit::ElementCommand::Grow},
        {V::Shrink, "soft.choose.shrink", edit::ElementCommand::Shrink},
        {V::Linked, "soft.choose.linked", edit::ElementCommand::Linked},
        {V::None, "soft.choose.none", edit::ElementCommand::None},
    };
    for (usize i = 0; i < std::size(kCommands); ++i) {
        if (i != 0)
            ImGui::SameLine();
        if (ui::SelectButton(kCommands[i].verb, {.label = T(kCommands[i].key), .keys = kNoKeys, .compact = true}))
            overlay_.Command(session, kCommands[i].command);
    }
    // The brush paints faces: whole meshes have none.
    if (!soft.pickMeshes) {
        ImGui::SameLine();
        ImGui::Checkbox(Id("soft.choose.brush").c_str(), &session.PhysicsView().faceBrush);
        Tip("soft.choose.brush.tip");
    }
    BuildMeshes(session);

    const std::vector<wem::SoftMeshPoints>& region = overlay_.Chosen(session);
    foot.main = {"soft.make", "soft.make.tip", nullptr, false, [this, &session] { Make(session); }};
    if (region.empty()) {
        foot.main.refusal = "soft.region.none";
        return;
    }
    // Counted, and proposed (§6.2), once a choice.
    const auto key = [&] {
        return KeyOf(session, session.SelectionSerial()) ^ (static_cast<u64>(st.form.detail) << 32) ^
               (st.form.copyAll ? 1ull << 39 : 0ull) ^ (st.form.chainsAsTheyAre ? 1ull << 38 : 0ull);
    };
    if (st.chosenFor != key()) {
        if (!st.detailByHand)
            st.form.detail = edit::ProposedSoftDetail(
                wem::CountSoftRegion(model, region, edit::SoftTargetOf(session.Profile()).cap));
        st.chosen = edit::ReadSoftRegion(session.Document(), session.ModelIndex(), session.Profile(), region, st.form);
        st.chosenFor = key();
    }
    BuildCount(st.chosen);
    f32 blend = st.form.blend * 100.0f;
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
    if (ImGui::SliderFloat(Id("soft.blend").c_str(), &blend, 0.0f, 50.0f, "%.0f %%"))
        st.form.blend = std::clamp(blend / 100.0f, 0.0f, 0.5f);
    Tip("soft.blend.tip");

    if (ui::Section("soft.lumps", ui::Icon::SoftBody)) {
        BuildLumpLines(st.chosen, false);
        ImGui::Checkbox(Id("soft.copy_all").c_str(), &st.form.copyAll);
        Tip("soft.copy_all.tip");
        ImGui::SameLine();
        // Copy every bone copies a chain's bones too: the box says nothing there.
        ImGui::BeginDisabled(st.form.copyAll);
        ImGui::Checkbox(Id("soft.chains").c_str(), &st.form.chainsAsTheyAre);
        ImGui::EndDisabled();
        Tip(st.form.copyAll ? "soft.chains.copied.tip" : "soft.chains.tip");
        int detail = static_cast<int>(st.form.detail);
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
        if (ImGui::SliderInt(Id("soft.detail").c_str(), &detail, 0, 96)) {
            st.form.detail = static_cast<u32>(std::clamp(detail, 0, 96));
            st.detailByHand = true;
        }
        Tip("soft.detail.tip");
    }

    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.6f);
    ImGui::InputTextWithHint(Id("soft.name").c_str(), edit::kSoftDefaultName, &st.form.name);
    Tip("soft.name.tip");
    if (refusalFor_ != key()) {
        refusalFor_ = key();
        refusal_ = edit::CanMakeSoft(session.Document(), session.ModelIndex(), region);
    }
    foot.main.refusal = refusal_;
}

void SoftEditor::Make(edit::EditSession& session) {
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    edit::SoftState& st = session.State<edit::SoftState>();
    const std::vector<wem::SoftMeshPoints>& region = overlay_.Chosen(session);
    if (region.empty())
        return;
    session.Settle();
    edit::SoftMakeOptions options = st.form;
    options.insideFound = true;
    u32 made = 0;
    wem::SoftMakeReport report;
    if (session.Commit(edit::MakeSoft(session.Document(), session.ModelIndex(), session.Profile(), region,
                                      options, &made, &report))) {
        // The points the Region line counts, not the welded ones the lanes were solved over.
        const u32 points =
            edit::ReadSoftBody(session.Document(), session.ModelIndex(), session.Profile(), made).count.points;
        char line[256];
        i18n::Format(line, sizeof line, "soft.made", points, report.asTheyAre, report.copies,
                     report.surface.made);
        soft.status.Done(line);
        soft.PickBody(made);
        soft.choosing = false;
        st.form.name.clear();
        st.detailByHand = false;
        // The points are the body's now: the selection that chose them is let go.
        overlay_.Command(session, edit::ElementCommand::None);
    }
}

void SoftEditor::Remake(edit::EditSession& session) {
    const WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    const wem::SoftBody* body = session.Document().models[session.ModelIndex()].physics.softBody(soft.body);
    if (body == nullptr)
        return;
    wem::SoftBody settings = *body;
    settings.blend = blend_;
    settings.detail = static_cast<u32>(std::clamp(detail_, 0, 96));
    RemakeAs(session, settings);
}

void SoftEditor::RemakeAs(edit::EditSession& session, const wem::SoftBody& settings) {
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    session.Settle();
    wem::SoftMakeReport report;
    u32 unbaked = 0;
    if (session.Commit(edit::RemakeSoft(session.Document(), session.ModelIndex(), session.Profile(), settings,
                                        &report, &unbaked))) {
        char line[256];
        i18n::Format(line, sizeof line, "soft.remade", report.asTheyAre, report.copies,
                     report.surface.made);
        soft.status.Done(line);
        // The lumps are numbered again, so their baked tracks went (§11.4).
        SayUnbaked(unbaked);
        soft.lump = ~0u;
    }
}

void SoftEditor::BuildBody(edit::EditSession& session) {
    ViewerApp& app = ctx_.app;
    WorkshopState::Soft& soft = app.Edit().Workshop().soft;
    edit::SoftState& st = session.State<edit::SoftState>();
    const u32 modelIndex = session.ModelIndex();
    const wem::Model& model = session.Document().models[modelIndex];
    const wem::SoftBody& body = *model.physics.softBody(soft.body);
    // The fields follow the document while none is held.
    if (editingFor_ != body.id)
        nameWhy_ = nullptr;
    if (!held_ || editingFor_ != body.id) {
        editingFor_ = body.id;
        name_ = body.name;
        blend_ = body.blend;
        detail_ = static_cast<int>(body.detail);
        held_ = false;
    }
    const u64 key = KeyOf(session, body.id);
    if (st.readFor != key) {
        st.readFor = key;
        st.readout = edit::ReadSoftBody(session.Document(), modelIndex, session.Profile(), body.id);
    }
    const edit::SoftReadout& read = st.readout;

    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.6f);
    ImGui::InputText(Id("soft.name").c_str(), &name_);
    if (ImGui::IsItemActive())
        held_ = true;
    if (ImGui::IsItemActivated())
        nameWhy_ = nullptr;
    if (ImGui::IsItemDeactivated()) {
        held_ = false;
        const bool taken = NameTaken(model.physics.soft, body.id, name_);
        nameWhy_ = name_.empty() ? "field.name.empty" : taken ? "field.name.taken" : nullptr;
        if (!name_.empty() && !taken && name_ != body.name) {
            RenameBody(session, body.id, name_);
            return;
        }
    }
    Tip("soft.name.tip");
    ui::RefusedUnder(nameWhy_);

    if (ui::Section("soft.region", ui::Icon::PickFace)) {
        BuildCount(read);
        if (read.allOrNone > 0) {
            char line[200];
            std::snprintf(line, sizeof line, T("soft.region.all_or_none"), read.allOrNone);
            NoteText(line);
        }
        if (ImGui::SmallButton(Id("soft.fold").c_str()))
            soft.folding = true;
        Tip("soft.fold.tip");
        if (BuildMeshes(session))
            return;
        BuildInside(session);
        if (BuildMeets(session))
            return;
        f32 blend = blend_ * 100.0f;
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
        if (ImGui::SliderFloat(Id("soft.blend").c_str(), &blend, 0.0f, 50.0f, "%.0f %%"))
            blend_ = std::clamp(blend / 100.0f, 0.0f, 0.5f);
        held_ = held_ || ImGui::IsItemActive();
        if (ImGui::IsItemDeactivated()) {
            held_ = false;
            if (ImGui::IsItemDeactivatedAfterEdit()) {
                Remake(session);
                return;
            }
        }
        Tip("soft.blend.tip");
        if (Toggle("soft.paint", soft.painting))
            soft.TogglePaint();
        KeyTip("soft.paint.tip", hotkeys::Hotkey::SoftPaint);
        if (soft.painting)
            BuildBrush(session);
    }

    if (ui::Section("soft.lumps", ui::Icon::SoftBody)) {
        BuildLumpLines(read, true);
        bool copyAll = body.copyAll;
        bool chains = body.chainsAsTheyAre;
        const bool copyChanged = ImGui::Checkbox(Id("soft.copy_all").c_str(), &copyAll);
        Tip("soft.copy_all.tip");
        ImGui::SameLine();
        ImGui::BeginDisabled(body.copyAll);
        const bool chainsChanged = ImGui::Checkbox(Id("soft.chains").c_str(), &chains);
        ImGui::EndDisabled();
        Tip(body.copyAll ? "soft.chains.copied.tip" : "soft.chains.tip");
        if (copyChanged || chainsChanged) {
            wem::SoftBody settings = body;
            settings.copyAll = copyAll;
            settings.chainsAsTheyAre = chains;
            RemakeAs(session, settings);
            return;
        }
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
        ImGui::SliderInt(Id("soft.detail").c_str(), &detail_, 0, 96);
        held_ = held_ || ImGui::IsItemActive();
        if (ImGui::IsItemDeactivated()) {
            held_ = false;
            if (ImGui::IsItemDeactivatedAfterEdit()) {
                Remake(session);
                return;
            }
        }
        Tip("soft.detail.tip");
        if (!read.lanesForProfile) {
            ImGui::TextColored(ui::ChromeInk(ImVec4(0.95f, 0.7f, 0.35f, 1.0f)), "%s", T("soft.lanes.other"));
            ImGui::SameLine();
            if (ImGui::SmallButton(Id("soft.remake").c_str())) {
                Remake(session);
                return;
            }
            Tip("soft.remake.tip");
        }
        BuildFollows(session);
    }

    effectActive_ = false;
    if (BuildEffects(session))
        return;
    // A setting let go is one edit: the value the view was shown.
    if (st.hold.held() && !effectActive_ && !overlay_.Dragging()) {
        session.Settle();
        // Where a Drip's strands hang and how thick they are is in its bones
        // and its mesh: they are built again with the setting, in the one step.
        const u32 held = st.hold.body;
        const wem::SoftBody* tried = session.Document().models[modelIndex].physics.softBody(held);
        const wem::SoftEffect* shown = tried ? tried->effect(st.hold.before.id) : nullptr;
        const bool strands = shown != nullptr && edit::SoftDripNeedsStrands(st.hold.before, *shown);
        if (strands)
            session.BeginGroup(T("soft.kind.drip"));
        u32 unbaked = 0;
        if (session.Commit(edit::FinishSoftEffect(session.Document(), modelIndex, st.hold, &unbaked)) && unbaked > 0) {
            soft.status.Clear();
            SayUnbaked(unbaked);
        }
        if (strands) {
            edit::SoftDripReport built;
            if (session.Commit(edit::RemakeSoftDrip(session.Document(), modelIndex, session.Profile(), held, &built)) &&
                built.unbaked > unbaked) {
                soft.status.Clear();
                SayUnbaked(built.unbaked);
            }
            session.EndGroup();
        }
        return;
    }
    if (BuildClip(session))
        return;

    if (soft.lump < body.lumps.size()) {
        const wem::SoftLump& lump = body.lumps[soft.lump];
        const u32 family = lump.family();
        char line[256];
        i18n::Format(line, sizeof line,
                     lump.kind == wem::SoftLumpKind::Bone   ? "soft.lump.bone"
                     : lump.kind == wem::SoftLumpKind::Copy ? "soft.lump.copy"
                                                            : "soft.lump.surface",
                     soft.lump + 1,
                     family < model.nodes.size() ? model.nodes.nodes[family].name.c_str()
                                                 : "?");
        NoteText(line);
    }

    BuildProblems(session);

    // *Make the lumps real bones* (D1): one way, so it asks first.
    ImGui::Spacing();
    ImGui::BeginDisabled(app.Edit().Baking());
    if (ImGui::Button(Id("soft.to_bones").c_str())) {
        // Counted as it is asked: the Clip section counts only while it is open.
        toBake_ = edit::SoftClipsToBake(session.Document(), modelIndex);
        ImGui::OpenPopup("##softtobones");
    }
    ImGui::EndDisabled();
    Tip("soft.to_bones.tip");
    if (ImGui::BeginPopup("##softtobones")) {
        char line[256];
        const f32 wrap = ImGui::GetFontSize() * 24.0f;
        ui::WrappedText(T("soft.to_bones.ask"), wrap);
        if (!toBake_.empty()) {
            std::snprintf(line, sizeof line, T("soft.to_bones.ask.bake"), static_cast<unsigned>(toBake_.size()));
            ui::WrappedText(line, wrap);
        }
        const bool go = ImGui::Button(Id("soft.to_bones.go").c_str());
        ImGui::SameLine();
        if (ImGui::Button(Id("soft.fold.cancel").c_str()))
            ImGui::CloseCurrentPopup();
        if (go) {
            ImGui::CloseCurrentPopup();
            soft.toBones = true;
        }
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button(Id("soft.remove").c_str())) {
        RemoveBody(session, soft.body);
        return;
    }
    Tip("soft.remove.tip");
}

bool SoftEditor::Held::operator()(bool wrote) {
    changed = changed || wrote;
    active = active || ImGui::IsItemActive();
    return wrote;
}

void SoftEditor::BuildFollows(edit::EditSession& session) {
    const WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    edit::SoftState& st = session.State<edit::SoftState>();
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::SoftBody* body = document.models[model].physics.softBody(soft.body);
    if (body == nullptr || body->effects.empty())
        return;
    // Until its run over the animation lands, the body is drawn without its swing.
    if (st.preview.Solving())
        NoteText(T("soft.swing.solving"));
    char line[256];
    if (!edit::IsModelClip(document, model, soft.clip)) {
        // At rest there is no animation to measure over: what the view shows.
        const wem::SoftStepResult* shown = st.preview.ResultOf(soft.body);
        if (shown == nullptr || !shown->moved)
            return;
        if (shown->fit.largestMove <= 1e-9f) {
            NoteText(T("soft.follows.exact"));
            return;
        }
        i18n::Format(line, sizeof line, "soft.follows",
                     static_cast<double>(shown->fit.mean() * 100.0f),
                     static_cast<double>(shown->fit.follows() * 100.0f));
        NoteText(line);
        Tip("soft.follows.tip");
        return;
    }
    const u64 current = edit::SoftPreview::KeyOf(session.Serial(), session.Generation());
    const u64 key = current ^ (static_cast<u64>(soft.clip) << 20) ^ (static_cast<u64>(soft.body) << 44);
    if (st.followsFor != key) {
        st.followsFor = key;
        st.follows = -1.0f;
        st.followsNext = 0;
        st.followsWorst = 0.0f;
        st.followsLargest = 0.0f;
        st.followsMissed = 0.0f;
        st.followsAsked = 0;
        st.followsMoved = false;
    }
    if (st.follows < 0.0f && !st.hold.held() && st.preview.Current(current)) {
        // A sample a frame: the measure never holds the view up.
        const f32 duration = document.clips[soft.clip].duration;
        const u32 clip = soft.clip;
        const wem::SoftPoseAt poseAt = [&](f32 seconds, std::vector<Matrix44f>& skin) {
            const u32 ms = edit::Milliseconds(seconds);
            skin = edit::PoseNodes(document, model, edit::PoseTime{clip, ms, static_cast<i32>(ms)}).skin;
        };
        bool moved = false;
        const wem::SoftFitReport fit = st.preview.FitAt(
            document, soft.body, clip, edit::SoftPreview::FollowsTime(st.followsNext, duration), poseAt, &moved);
        st.followsMoved = st.followsMoved || moved;
        st.followsWorst = std::max(st.followsWorst, fit.worstMiss);
        st.followsLargest = std::max(st.followsLargest, fit.largestMove);
        if (fit.largestMove > 0.0f) {
            st.followsMissed += fit.meanMiss;
            ++st.followsAsked;
        }
        if (++st.followsNext >= edit::SoftPreview::FollowsSamples(duration))
            st.follows = st.followsLargest > 1e-9f && st.followsAsked != 0
                             ? st.followsMissed / static_cast<f32>(st.followsAsked) / st.followsLargest
                             : 0.0f;
    }
    if (st.follows < 0.0f) {
        NoteText(T("soft.follows.measuring"));
    } else if (st.followsLargest <= 1e-9f) {
        // Said along the bones, an effect is the lumps' own scale, and a swing
        // is the lumps' own motion: nothing to miss.
        const bool swings = st.preview.RunOf(soft.body) != nullptr;
        NoteText(T(st.followsMoved || swings ? "soft.follows.exact" : "soft.follows.none"));
    } else {
        i18n::Format(line, sizeof line, "soft.follows", static_cast<double>(st.follows * 100.0f),
                     static_cast<double>(st.followsWorst / st.followsLargest * 100.0f));
        NoteText(line);
        Tip("soft.follows.tip");
    }
}

bool SoftEditor::BuildEffects(edit::EditSession& session) {
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    const u32 modelIndex = session.ModelIndex();
    const wem::Document& document = session.Document();
    const wem::SoftBody& body = *document.models[modelIndex].physics.softBody(soft.body);
    if (soft.effect != 0 && body.effect(soft.effect) == nullptr) {
        soft.effect = 0;
        soft.placing = false;
    }
    char title[96];
    std::snprintf(title, sizeof title, T("soft.effects.title"), static_cast<unsigned>(body.effects.size()));
    // The ribbon's *Add effect* opens its menu here: folded, the header opens for it.
    if (soft.adding)
        ImGui::SetNextItemOpen(true);
    if (!ui::Section("soft.effects.title", ui::Icon::Effects, true, title))
        return false;
    const bool clipped = edit::IsModelClip(document, modelIndex, soft.clip);

    if (ImGui::Button(Id("soft.effect.add").c_str()) || soft.adding)
        ImGui::OpenPopup("##softaddeffect");
    soft.adding = false;
    Tip("soft.effect.add.tip");
    // §8.10: one click for a body's effects and where they act.
    ImGui::SameLine();
    if (ImGui::Button(Id("soft.quick").c_str()))
        ImGui::OpenPopup("##softquick");
    Tip("soft.quick.tip");
    edit::SoftQuickStart quick = edit::SoftQuickStart::Count;
    if (ImGui::BeginPopup("##softquick")) {
        for (u8 q = 0; q < static_cast<u8>(edit::SoftQuickStart::Count); ++q)
            if (ImGui::MenuItem(T(edit::SoftQuickStartKey(static_cast<edit::SoftQuickStart>(q)))))
                quick = static_cast<edit::SoftQuickStart>(q);
        ImGui::EndPopup();
    }
    if (quick != edit::SoftQuickStart::Count) {
        session.Settle();
        edit::CancelSoftEffect(session.Document(), modelIndex, session.State<edit::SoftState>().hold);
        edit::SoftQuickReport report;
        if (session.Commit(edit::SoftQuickStartEdit(session.Document(), modelIndex, session.Profile(), soft.body, quick,
                                                    &report))) {
            char line[256];
            i18n::Format(line, sizeof line, "soft.quick.done", T(edit::SoftQuickStartKey(quick)),
                         report.effects, report.clips);
            soft.status.Done(line);
            SayUnbaked(report.unbaked);
            // Where it placed them, played.
            if (const u32 clip = edit::SoftClipToShow(session.Document(), modelIndex, soft.body, soft.clip);
                clip != soft.clip) {
                soft.clip = clip;
                soft.ms = 0;
            }
            Play(session);
        }
        return true;
    }
    wem::SoftEffectKind add = wem::SoftEffectKind::Count;
    if (ImGui::BeginPopup("##softaddeffect")) {
        for (const wem::SoftEffectKind kind : kAddable) {
            // One model for the body: it has one Jiggle. One mesh of strands: one Drip.
            const bool jiggles = kind == wem::SoftEffectKind::Jiggle && edit::SoftJiggleOf(body) != nullptr;
            const bool drips = kind == wem::SoftEffectKind::Drip && edit::SoftDripOf(body) != nullptr;
            if (ImGui::MenuItem(T(edit::SoftEffectKey(kind)), nullptr, false, !jiggles && !drips))
                add = kind;
            if (jiggles || drips)
                Tip(jiggles ? "soft.jiggle.one" : "soft.drip.one");
        }
        ImGui::EndPopup();
    }
    if (add != wem::SoftEffectKind::Count) {
        // Placed over the animation the strip is on, so it shows at once: one
        // undo step with the effect. At rest nothing acts, so the strip goes
        // to an animation first.
        session.Settle();
        if (!clipped)
            soft.clip = edit::SoftClipToShow(document, modelIndex, soft.body, soft.clip);
        const bool placed = edit::IsModelClip(document, modelIndex, soft.clip);
        session.BeginGroup(T("soft.effect.add"));
        u32 made = 0, unbaked = 0;
        edit::SoftDripReport strands;
        // A Drip comes with its strands: bones and a mesh.
        const bool added =
            add == wem::SoftEffectKind::Drip
                ? session.Commit(edit::AddSoftDrip(session.Document(), modelIndex, session.Profile(), soft.body,
                                                   &made, &strands))
                : session.Commit(
                      edit::AddSoftEffect(session.Document(), modelIndex, soft.body, add, &made, {}, &unbaked));
        if (added)
            SayUnbaked(unbaked);
        if (added && add == wem::SoftEffectKind::Drip) {
            char line[160];
            i18n::Format(line, sizeof line, "soft.drip.count", strands.strands, strands.bones);
            soft.status.Done(line);
            SayUnbaked(strands.unbaked);
        }
        // A Jiggle is on in every animation as it is added: it needs no span.
        if (added && placed && add != wem::SoftEffectKind::Jiggle) {
            const wem::SoftSpan whole{0.0f, session.Document().clips[soft.clip].duration, 0.0f, 0.0f};
            session.Commit(edit::SetSoftSpansIn(session.Document(), modelIndex, {soft.clip}, soft.body, made,
                                                {&whole, 1}));
        }
        session.EndGroup();
        if (made != 0)
            soft.effect = made;
        if (added)
            Play(session);
        return true;
    }
    if (body.effects.empty()) {
        NoteText(T("soft.effects.none"));
        return false;
    }

    // The animations that place each: counted when the document moves.
    if (const u64 key = KeyOf(session, body.id); placedFor_ != key || placedIn_.size() != body.effects.size()) {
        placedFor_ = key;
        placedIn_.assign(body.effects.size(), 0);
        const std::vector<u32> clips = edit::SoftClips(document, modelIndex);
        for (usize e = 0; e < body.effects.size(); ++e)
            for (const u32 clip : clips)
                if (!wem::SoftSpansOf(document, modelIndex, clip, body.id, body.effects[e].id).empty())
                    ++placedIn_[e];
    }
    const auto placeOf = [&](u32 id) {
        const auto at = std::find_if(body.effects.begin(), body.effects.end(),
                                     [id](const wem::SoftEffect& effect) { return effect.id == id; });
        return at == body.effects.end() ? wem::kInvalidIndex : static_cast<u32>(at - body.effects.begin());
    };
    effectPicks_.Follow(placeOf(soft.effect), body.effects.size(), (session.Serial() << 32) | body.id);
    const auto follow = [&] {
        const u32 primary = effectPicks_.Primary();
        soft.effect = primary < body.effects.size() ? body.effects[primary].id : 0;
        soft.placing = false;
    };
    std::vector<u32> removed;
    std::optional<std::string> renamed;
    u32 renamedId = 0;
    // The row moved in the order, and the place it takes.
    std::optional<std::pair<u32, u32>> moved;
    effectTicks_.Begin();
    effectNames_.Begin();
    for (u32 e = 0; e < body.effects.size(); ++e) {
        const wem::SoftEffect& effect = body.effects[e];
        ImGui::PushID(static_cast<int>(effect.id));
        effectTicks_.Tick("##on", effect.id, effect.enabled);
        Tip("soft.effect.on.tip");
        ImGui::SameLine();
        if (effectNames_.Renaming(effect.id)) {
            if (std::optional<std::string> name = effectNames_.Field(0.0f, [&](const std::string& typed) {
                    return NameTaken(body.effects, effect.id, typed) ? "field.name.taken" : nullptr;
                })) {
                renamed = std::move(name);
                renamedId = effect.id;
            }
            ImGui::PopID();
            continue;
        }
        // Its name, then where it acts.
        char where[96];
        if (placedIn_[e] > 0)
            std::snprintf(where, sizeof where, T("soft.effect.where.count"), placedIn_[e]);
        else
            std::snprintf(where, sizeof where, "%s",
                          T(effect.everywhere ? "soft.effect.where.every" : "soft.effect.where.none"));
        const f32 right = ImGui::GetContentRegionAvail().x;
        const bool shown = effectPicks_.Has(e);
        if (ui::PickRow(effect.name.c_str(), shown, 0,
                        ImVec2(std::max(right - ImGui::CalcTextSize(where).x - ImGui::GetStyle().ItemSpacing.x,
                                        ImGui::GetFontSize() * 4.0f),
                               0.0f))) {
            effectNames_.Pick();
            const ImGuiIO& io = ImGui::GetIO();
            // The one the panel is on, clicked again, is let go.
            if (shown && effectPicks_.Count() == 1 && !io.KeyShift) {
                soft.effect = 0;
                soft.placing = false;
            } else {
                effectPicks_.Click(e, io.KeyCtrl, io.KeyShift);
                follow();
            }
        }
        if (const ui::RowNames::Asked asked = effectNames_.Menu("soft.effect.remove"); asked.open) {
            if (!shown || soft.effect != effect.id) {
                effectPicks_.Menu(e);
                follow();
            }
            if (asked.rename)
                effectNames_.Rename(effect.id, effect.name);
            if (asked.remove)
                removed = PickedEffects(body);
            ImGui::Separator();
            if (ImGui::MenuItem(T("soft.effect.earlier"), nullptr, false, e > 0))
                moved = std::pair{effect.id, e - 1};
            Tip("soft.effect.earlier.tip");
            if (ImGui::MenuItem(T("soft.effect.later"), nullptr, false, e + 1 < body.effects.size()))
                moved = std::pair{effect.id, e + 2};
            Tip("soft.effect.later.tip");
            ui::RowNames::EndMenu();
        }
        ImGui::SameLine();
        ui::RowQuiet(shown, where);
        ImGui::PopID();
    }
    if (const std::optional<ui::TickList::Change> change = effectTicks_.End()) {
        session.Settle();
        edit::CancelSoftEffect(session.Document(), modelIndex, session.State<edit::SoftState>().hold);
        session.BeginGroup(T("soft.effects.switch"));
        for (const u32 id : change->rows) {
            const wem::SoftBody* now = session.Document().models[modelIndex].physics.softBody(soft.body);
            const wem::SoftEffect* effect = now != nullptr ? now->effect(id) : nullptr;
            if (effect == nullptr || effect->enabled == change->on)
                continue;
            wem::SoftEffect value = *effect;
            value.enabled = change->on;
            session.Commit(edit::SetSoftEffect(session.Document(), modelIndex, soft.body, value));
        }
        session.EndGroup();
        return true;
    }
    if (renamed) {
        RenameEffect(session, renamedId, *renamed);
        return true;
    }
    if (moved) {
        session.Settle();
        edit::CancelSoftEffect(session.Document(), modelIndex, session.State<edit::SoftState>().hold);
        session.Commit(edit::MoveSoftEffect(session.Document(), modelIndex, soft.body, moved->first, moved->second));
        return true;
    }
    if (!removed.empty()) {
        RemoveEffects(session, removed);
        return true;
    }
    const wem::SoftEffect* picked = soft.effect != 0 ? body.effect(soft.effect) : nullptr;
    if (picked == nullptr)
        shownEffect_ = 0;
    else
        ui::SeveralPicked(effectPicks_.Count(), picked->name.c_str());
    return picked != nullptr && BuildEffect(session, body, *picked);
}

std::vector<u32> SoftEditor::PickedEffects(const wem::SoftBody& body) const {
    std::vector<u32> ids;
    for (const u32 place : effectPicks_.Rows())
        if (place < body.effects.size())
            ids.push_back(body.effects[place].id);
    return ids;
}

void SoftEditor::RenameEffect(edit::EditSession& session, u32 id, const std::string& name) {
    const u32 modelIndex = session.ModelIndex();
    const u32 bodyId = ctx_.app.Edit().Workshop().soft.body;
    session.Settle();
    edit::CancelSoftEffect(session.Document(), modelIndex, session.State<edit::SoftState>().hold);
    const wem::SoftBody* body = session.Document().models[modelIndex].physics.softBody(bodyId);
    const wem::SoftEffect* effect = body != nullptr ? body->effect(id) : nullptr;
    if (effect == nullptr)
        return;
    wem::SoftEffect value = *effect;
    value.name = name;
    session.Commit(edit::SetSoftEffect(session.Document(), modelIndex, bodyId, value));
}

void SoftEditor::RemoveEffects(edit::EditSession& session, const std::vector<u32>& ids) {
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    const u32 modelIndex = session.ModelIndex();
    session.Settle();
    edit::CancelSoftEffect(session.Document(), modelIndex, session.State<edit::SoftState>().hold);
    u32 unbaked = 0;
    session.BeginGroup(T("soft.effect.remove"));
    for (const u32 id : ids) {
        const wem::SoftBody* body = session.Document().models[modelIndex].physics.softBody(soft.body);
        const wem::SoftEffect* effect = body != nullptr ? body->effect(id) : nullptr;
        if (effect == nullptr)
            continue;
        // A Drip goes with its strands: their bones and their mesh. An
        // animation is unbaked once, by the first that needs it.
        u32 back = 0;
        if (effect->kind == wem::SoftEffectKind::Drip)
            session.Commit(
                edit::RemoveSoftDrip(session.Document(), modelIndex, session.Profile(), soft.body, id, &back));
        else
            session.Commit(edit::RemoveSoftEffect(session.Document(), modelIndex, soft.body, id, &back));
        unbaked += back;
    }
    session.EndGroup();
    if (unbaked > 0) {
        soft.status.Clear();
        SayUnbaked(unbaked);
    }
    effectNames_.Stop();
    soft.effect = 0;
    soft.placing = false;
}

bool SoftEditor::BuildEffect(edit::EditSession& session, const wem::SoftBody& body, const wem::SoftEffect& effect) {
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    edit::SoftState& st = session.State<edit::SoftState>();
    const u32 modelIndex = session.ModelIndex();
    const wem::Document& document = session.Document();
    wem::SoftEffect value = effect;
    Held held;
    ImGui::PushID(static_cast<int>(effect.id));
    ImGui::SeparatorText(T(edit::SoftEffectKey(effect.kind)));
    // Picked or just added, its section is brought up from under the fold.
    if (shownEffect_ != effect.id) {
        shownEffect_ = effect.id;
        ImGui::SetScrollHereY(0.0f);
    }

    // The name follows the document while its field is not held.
    if (effectNameFor_ != effect.id)
        effectNameWhy_ = nullptr;
    if (effectNameFor_ != effect.id || !effectNameHeld_) {
        effectNameFor_ = effect.id;
        effectName_ = effect.name;
    }
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.6f);
    ImGui::InputText(Id("soft.effect.name").c_str(), &effectName_);
    effectNameHeld_ = ImGui::IsItemActive();
    if (ImGui::IsItemActivated())
        effectNameWhy_ = nullptr;
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        const bool taken = NameTaken(body.effects, effect.id, effectName_);
        effectNameWhy_ = effectName_.empty() ? "field.name.empty" : taken ? "field.name.taken" : nullptr;
        if (!effectName_.empty() && !taken && effectName_ != effect.name) {
            value.name = effectName_;
            held.changed = true;
        }
    }
    ui::RefusedUnder(effectNameWhy_);

    switch (effect.kind) {
    case wem::SoftEffectKind::Inflate:
        if (value.inflate)
            BuildInflate(session, value, held);
        break;
    case wem::SoftEffectKind::Bulge:
        if (value.bulge)
            BuildBulge(session, value, held);
        break;
    case wem::SoftEffectKind::Wobble:
        if (value.wobble)
            BuildWobble(session, value, held);
        break;
    case wem::SoftEffectKind::SquashStretch:
        if (value.squash)
            BuildSquash(session, value, held);
        break;
    case wem::SoftEffectKind::Jiggle:
        if (value.jiggle && BuildJiggle(session, body, value, held)) {
            ImGui::PopID();
            return true;
        }
        break;
    case wem::SoftEffectKind::Blobify:
        if (value.blobify)
            BuildBlobify(session, body, value, held);
        break;
    case wem::SoftEffectKind::Melt:
        if (value.melt)
            BuildMelt(session, value, held);
        break;
    case wem::SoftEffectKind::Ripple:
        if (value.ripple)
            BuildRipple(session, value, held);
        break;
    case wem::SoftEffectKind::Drip:
        if (value.drip && BuildDrip(session, body, value, held)) {
            ImGui::PopID();
            return true;
        }
        break;
    default:
        break;
    }

    // Where it acts with no span placed (§9). One that reads a span as a
    // progress has no everywhere: it is placed.
    if (!edit::SoftReadsProgress(value)) {
        held(ImGui::Checkbox(Id("soft.effect.everywhere").c_str(), &value.everywhere));
        Tip("soft.effect.everywhere.tip");
    }
    const usize index = static_cast<usize>(&effect - body.effects.data());
    if (!value.everywhere && index < placedIn_.size() && placedIn_[index] == 0)
        NoteText(T("soft.effect.unplaced"));

    // Its place in the order the effects run, and Remove.
    const bool first = index == 0;
    const bool last = index + 1 >= body.effects.size();
    ImGui::BeginDisabled(first);
    const bool earlier = ImGui::ArrowButton("##earlier", ImGuiDir_Up);
    ImGui::EndDisabled();
    Tip("soft.effect.earlier.tip");
    ImGui::SameLine();
    ImGui::BeginDisabled(last);
    const bool later = ImGui::ArrowButton("##later", ImGuiDir_Down);
    ImGui::EndDisabled();
    Tip("soft.effect.later.tip");
    ImGui::SameLine();
    const bool remove = ImGui::Button(Id("soft.effect.remove").c_str());
    Tip("soft.effect.remove.tip");
    ImGui::PopID();

    effectActive_ = held.active;
    const u32 id = effect.id;
    if (remove) {
        RemoveEffects(session, PickedEffects(body));
        return true;
    }
    if (earlier || later) {
        session.Settle();
        edit::CancelSoftEffect(session.Document(), modelIndex, st.hold);
        session.Commit(edit::MoveSoftEffect(session.Document(), modelIndex, soft.body, id,
                                            static_cast<u32>(earlier ? index - 1 : index + 2)));
        return true;
    }
    if (held.changed)
        edit::TrySoftEffect(session.Document(), modelIndex, soft.body, value, st.hold);
    return false;
}

bool SoftEditor::BuildMeets(edit::EditSession& session) {
    const WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    const u32 modelIndex = session.ModelIndex();
    const wem::Model& model = session.Document().models[modelIndex];
    const wem::SoftBody& body = *model.physics.softBody(soft.body);
    // A model with no collider has nothing to list: Physics makes them.
    if (model.physics.colliders.empty())
        return false;
    char title[96];
    std::snprintf(title, sizeof title, "%s (%u)###softmeets", T("soft.meets"),
                  static_cast<unsigned>(body.colliders.size()));
    const bool open = ImGui::TreeNodeEx(title, ImGuiTreeNodeFlags_SpanAvailWidth);
    Tip("soft.meets.tip");
    if (!open)
        return false;
    bool committed = false;
    for (const wem::ClothCollider& collider : model.physics.colliders) {
        bool met = std::find(body.colliders.begin(), body.colliders.end(), collider.id) != body.colliders.end();
        const std::string label =
            std::string(collider.node < model.nodes.size() ? model.nodes.nodes[collider.node].name.c_str()
                                                           : T("physics.collider.root")) +
            ", " + T(collider.kind == wem::ClothColliderKind::Plane ? "physics.collider.plane" : "physics.collider.capsule");
        ImGui::PushID(static_cast<int>(collider.id));
        const bool pressed = ImGui::Checkbox(label.c_str(), &met);
        ImGui::PopID();
        if (!pressed)
            continue;
        std::vector<u32> wanted = body.colliders;
        if (met)
            wanted.push_back(collider.id);
        else
            std::erase(wanted, collider.id);
        session.Settle();
        session.Commit(edit::SetSoftColliders(session.Document(), modelIndex, soft.body, std::move(wanted)));
        committed = true;
        break;
    }
    ImGui::TreePop();
    return committed;
}

bool SoftEditor::BuildClip(edit::EditSession& session) {
    ViewerApp& app = ctx_.app;
    const WorkshopState::Soft& soft = app.Edit().Workshop().soft;
    const edit::SoftState& st = session.State<edit::SoftState>();
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::SoftBody& body = *document.models[model].physics.softBody(soft.body);
    if (body.effects.empty())
        return false;
    if (!ui::Section("soft.clip", ui::Icon::Animation))
        return false;
    const bool clipped = edit::IsModelClip(document, model, soft.clip);
    const bool baking = app.Edit().BakingIn(session.Serial());
    if (const u64 key = KeyOf(session, soft.clip); bakeFor_ != key && !st.hold.held() && !baking) {
        bakeFor_ = key;
        clipState_ = clipped ? edit::SoftBakeStateOf(document, model, soft.clip) : edit::SoftBakeState::None;
        toBake_ = edit::SoftClipsToBake(document, model);
    }
    const ImVec4 amber = ui::ChromeInk(ImVec4(0.95f, 0.72f, 0.35f, 1.0f));
    char line[320];
    if (!clipped) {
        NoteText(T("soft.clip.rest"));
    } else {
        const wem::Clip& clip = document.clips[soft.clip];
        const wem::PhysicsBake* record = clip.physics && clip.physics->baked ? &*clip.physics->baked : nullptr;
        if (clipState_ == edit::SoftBakeState::None) {
            NoteText(T("soft.clip.none"));
        } else if (clipState_ == edit::SoftBakeState::Unbaked) {
            ImGui::PushStyleColor(ImGuiCol_Text, amber);
            ui::WrappedText(T("soft.clip.unbaked"));
            ImGui::PopStyleColor();
        } else if (record != nullptr) {
            // This body's line of the bake's record.
            for (std::size_t i = 0; i < record->softIds.size() && i < record->softKeys.size() &&
                                    i < record->softLumps.size() && i < record->softWithin.size() &&
                                    i < record->softFollows.size();
                 ++i)
                if (record->softIds[i] == body.id) {
                    i18n::Format(line, sizeof line, "soft.clip.baked", record->softLumps[i],
                                 record->softKeys[i], static_cast<double>(record->softWithin[i]),
                                 static_cast<double>(record->softFollows[i] * 100.0f));
                    ui::WrappedText(line);
                }
            if (clipState_ == edit::SoftBakeState::OutOfDate) {
                ImGui::PushStyleColor(ImGuiCol_Text, amber);
                ui::WrappedText(T("soft.clip.stale"));
                ImGui::PopStyleColor();
            }
        }
        ImGui::BeginDisabled(baking || clipState_ == edit::SoftBakeState::None);
        if (ImGui::Button(record != nullptr ? Id("soft.clip.rebake").c_str() : Id("soft.bake").c_str()))
            app.Edit().StartBake({soft.clip});
        ImGui::EndDisabled();
        Tip("soft.bake.tip");
        ImGui::SameLine();
        ImGui::BeginDisabled(baking || record == nullptr);
        const bool unbake = ImGui::Button(Id("soft.clip.unbake").c_str());
        ImGui::EndDisabled();
        Tip("soft.clip.unbake.tip");
        if (unbake) {
            session.Settle();
            session.Commit(edit::UnbakeEdit(session.Document(), model, soft.clip));
            return true;
        }
    }
    // Every clip that needs it, at once (§11.4).
    if (!toBake_.empty()) {
        std::snprintf(line, sizeof line, T("soft.clip.bake_all"), static_cast<unsigned>(toBake_.size()));
        ImGui::BeginDisabled(baking);
        if (ImGui::Button((std::string(line) + "###softbakeall").c_str()))
            app.Edit().StartBake(toBake_);
        ImGui::EndDisabled();
        Tip("soft.clip.bake_all.tip");
    }
    if (baking) {
        ImGui::ProgressBar(app.Edit().BakeShareDone(), ImVec2(ImGui::GetContentRegionAvail().x * 0.6f, 0.0f));
        ImGui::SameLine();
        if (ImGui::SmallButton(Id("soft.clip.cancel").c_str()))
            app.Edit().CancelBake();
        KeyTip("soft.clip.cancel.tip", hotkeys::Hotkey::Cancel);
    }
    // What the last bake did, or why it did not.
    const EditService::BakeStatus& last = app.Edit().LastBake();
    if (last.session == session.Serial() && !baking) {
        if (last.refused != nullptr) {
            ImGui::PushStyleColor(ImGuiCol_Text, ui::ChromeInk(ImVec4(0.95f, 0.42f, 0.38f, 1.0f)));
            char said[512];
            std::snprintf(said, sizeof said, "%s %s", T(last.refused), last.error.c_str());
            ui::WrappedText(said);
            ImGui::PopStyleColor();
        } else {
            for (const wem::BakeReport::SoftLine& done : last.soft)
                if (done.body == body.id) {
                    i18n::Format(line, sizeof line, "soft.clip.result", last.clips, done.lumps,
                                 done.keys, static_cast<double>(done.within),
                                 static_cast<double>(done.follows * 100.0f));
                    NoteText(line);
                }
        }
    }
    // Said before a bake does it: a bone used as it is gets keys of its own.
    if (const usize bones = edit::SoftBonesKeyedInPlace(document, model, body.id).size(); bones > 0) {
        std::snprintf(line, sizeof line, T("soft.clip.in_place"), static_cast<unsigned>(bones));
        NoteText(line);
    }
    return false;
}

void SoftEditor::BuildBrush(edit::EditSession& session) {
    edit::SoftState& st = session.State<edit::SoftState>();
    static constexpr struct {
        const char* key;
        edit::SoftBrushMode mode;
    } kModes[] = {{"soft.brush.add", edit::SoftBrushMode::Add},
                  {"soft.brush.subtract", edit::SoftBrushMode::Subtract},
                  {"soft.brush.set", edit::SoftBrushMode::Set},
                  {"soft.brush.smooth", edit::SoftBrushMode::Smooth}};
    for (usize i = 0; i < std::size(kModes); ++i) {
        if (i > 0)
            ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
        if (Toggle(kModes[i].key, st.brushMode == kModes[i].mode))
            st.brushMode = kModes[i].mode;
    }
    Tip("soft.brush.tip");
    const f32 width = ImGui::GetContentRegionAvail().x * 0.5f;
    ImGui::SetNextItemWidth(width);
    ImGui::SliderFloat(Id("soft.brush.radius").c_str(), &st.brushPixels, 4.0f, 200.0f, "%.0f px");
    StepTip("soft.brush.radius.tip", hotkeys::Hotkey::SoftRadiusDown, hotkeys::Hotkey::SoftRadiusUp);
    f32 strength = st.brushStrength * 100.0f;
    ImGui::SetNextItemWidth(width);
    if (ImGui::SliderFloat(Id("soft.brush.strength").c_str(), &strength, 1.0f, 100.0f, "%.0f %%"))
        st.brushStrength = std::clamp(strength / 100.0f, 0.01f, 1.0f);
    StepTip("soft.brush.strength.tip", hotkeys::Hotkey::SoftStrengthDown, hotkeys::Hotkey::SoftStrengthUp);
    if (st.brushMode == edit::SoftBrushMode::Set) {
        f32 value = st.brushValue * 100.0f;
        ImGui::SetNextItemWidth(width);
        if (ImGui::SliderFloat(Id("soft.brush.value").c_str(), &value, 0.0f, 100.0f, "%.0f %%"))
            st.brushValue = std::clamp(value / 100.0f, 0.0f, 1.0f);
        Tip("soft.brush.value.tip");
    }
}

void SoftEditor::BuildInside(edit::EditSession& session) {
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    overlay_.EnsurePoints(session, soft.body);
    const edit::SoftState& st = session.State<edit::SoftState>();
    const u32 modelIndex = session.ModelIndex();
    const wem::Model& model = session.Document().models[modelIndex];
    const wem::SoftBody& body = *model.physics.softBody(soft.body);
    const auto labelOf = [&](const wem::SoftPart& part, u32 points, const std::string& mesh) {
        char label[224];
        if (part.material < model.materialSlots.size())
            i18n::Format(label, sizeof label, "soft.inside.part_material", mesh.c_str(),
                         model.materialSlots[part.material].c_str(), points);
        else
            i18n::Format(label, sizeof label, "soft.inside.part", mesh.c_str(), points);
        return std::string(label);
    };
    // A part's box: its mesh's name cut to leave @p beside pixels of the line,
    // and whole in the tooltip.
    const auto partBox = [&](const wem::SoftPart& part, u32 points, bool* on, f32 beside) {
        const std::string name = TellingName(model, part.mesh);
        const std::string whole = labelOf(part, points, name);
        const f32 room = ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() -
                         ImGui::GetStyle().ItemInnerSpacing.x - beside;
        const f32 over = ImGui::CalcTextSize(whole.c_str()).x - room;
        const std::string label =
            over > 0.0f ? labelOf(part, points, ui::FitName(name, ImGui::CalcTextSize(name.c_str()).x - over)) : whole;
        const bool changed = ImGui::Checkbox((label + "###part").c_str(), on);
        if (over > 0.0f)
            ImGui::SetItemTooltip("%s", whole.c_str());
        return changed;
    };
    const f32 rideWidth = ImGui::CalcTextSize(T("soft.riders.take")).x + ImGui::GetStyle().FramePadding.x * 2.0f +
                          ImGui::GetStyle().ItemSpacing.x;
    if (!st.inside.empty()) {
        ImGui::TextUnformatted(T("soft.inside"));
        Tip("soft.inside.tip");
    }
    for (usize i = 0; i < st.inside.size(); ++i) {
        const wem::SoftInside& found = st.inside[i];
        if (found.part.mesh >= model.meshes.size())
            continue;
        const auto same = [&](const wem::SoftPart& part) {
            return part.mesh == found.part.mesh && part.material == found.part.material;
        };
        bool kept = std::any_of(body.inside.begin(), body.inside.end(), same);
        ImGui::PushID(static_cast<int>(i));
        const bool changed = partBox(found.part, found.points, &kept, rideWidth);
        // A part beside the body may ride it instead (§5.4): it joins the body.
        ImGui::SameLine();
        const bool ride = ImGui::SmallButton(Id("soft.riders.take").c_str());
        Tip("soft.riders.take.tip");
        ImGui::PopID();
        if (rideRefusedAt_ == KeyOf(session, body.id) && same(rideRefused_))
            ui::RefusedUnder("soft.riders.refused");
        if (!changed && !ride)
            continue;
        wem::SoftBody settings = body;
        if (ride)
            settings.riders.push_back(found.part);
        else if (kept)
            settings.inside.push_back(found.part);
        else
            std::erase_if(settings.inside, same);
        session.Settle();
        u32 unbaked = 0;
        const bool done = session.Commit(
            edit::RemakeSoft(session.Document(), modelIndex, session.Profile(), settings, nullptr, &unbaked));
        if (ride) {
            const wem::SoftBody* now = session.Document().models[modelIndex].physics.softBody(soft.body);
            const bool rides = done && now != nullptr && std::any_of(now->riders.begin(), now->riders.end(), same);
            if (rides) {
                soft.status.Done(T("soft.riders.taken"));
            } else {
                rideRefused_ = found.part;
                rideRefusedAt_ = KeyOf(session, soft.body);
            }
            soft.lump = ~0u;
        } else if (done && unbaked > 0) {
            soft.status.Clear();
        }
        if (done)
            SayUnbaked(unbaked);
        return;
    }

    // The body's own parts, and which of them ride it rigidly. One part that
    // does not ride is the body itself: nothing to choose.
    const u64 key = KeyOf(session, body.id);
    if (partsFor_ != key) {
        partsFor_ = key;
        parts_ = edit::SoftPartsOfBody(model, body.id);
    }
    const bool any =
        std::any_of(parts_.begin(), parts_.end(), [](const edit::SoftOwnPart& part) { return part.rides; });
    if (parts_.size() < 2 && !any)
        return;
    // Folded until a part rides: a body's own layers are listed here too, and
    // are seldom what is meant to ride.
    const bool open = any || ImGui::TreeNodeEx(Id("soft.riders").c_str(), ImGuiTreeNodeFlags_SpanAvailWidth);
    if (any)
        ImGui::TextUnformatted(T("soft.riders"));
    Tip("soft.riders.tip");
    if (!open)
        return;
    const struct Pop {
        bool tree;
        ~Pop() {
            if (tree)
                ImGui::TreePop();
        }
    } pop{!any};
    for (usize i = 0; i < parts_.size(); ++i) {
        const edit::SoftOwnPart& own = parts_[i];
        if (own.part.mesh >= model.meshes.size())
            continue;
        bool rides = own.rides;
        ImGui::PushID(static_cast<int>(1000 + i));
        const bool changed = partBox(own.part, own.points, &rides, 0.0f);
        ImGui::PopID();
        if (!changed)
            continue;
        wem::SoftBody settings = body;
        if (rides)
            settings.riders.push_back(own.part);
        else
            std::erase_if(settings.riders, [&](const wem::SoftPart& rider) {
                return rider.mesh == own.part.mesh &&
                       (rider.material == wem::kInvalidIndex || own.part.material == wem::kInvalidIndex ||
                        rider.material == own.part.material);
            });
        session.Settle();
        u32 unbaked = 0;
        if (session.Commit(
                edit::RemakeSoft(session.Document(), modelIndex, session.Profile(), settings, nullptr, &unbaked))) {
            soft.status.Done(T(rides ? "soft.riders.taken" : "soft.riders.let_go"));
            SayUnbaked(unbaked);
            soft.lump = ~0u;
        }
        return;
    }
}

void SoftEditor::BuildProblems(edit::EditSession& session) {
    const WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    // Found when the document moves, and not while a setting is in the hand.
    const u64 key = KeyOf(session, soft.body) ^ (static_cast<u64>(session.Profile()) << 56);
    if (problemsFor_ != key && !session.State<edit::SoftState>().hold.held()) {
        problemsFor_ = key;
        problems_.clear();
        for (edit::PhysicsProblem& row :
             edit::FindSoftProblems(session.Document(), session.ModelIndex(), session.Profile()))
            if (row.soft == soft.body)
                problems_.push_back(std::move(row));
    }
    const std::vector<edit::PhysicsProblem>& rows = problems_;
    if (rows.empty())
        return;
    char title[96];
    std::snprintf(title, sizeof title, T("physics.problems.title"), static_cast<int>(rows.size()));
    if (!ui::Section("physics.problems.title", ui::Icon::ViewProblems, true, title))
        return;
    for (usize i = 0; i < rows.size(); ++i) {
        const edit::PhysicsProblem& row = rows[i];
        char text[512];
        std::snprintf(text, sizeof text, T(row.key.c_str()), row.subject.c_str());
        const ImVec4 ink = row.severity == wem::Severity::Error     ? ui::ChromeInk(ImVec4(0.95f, 0.42f, 0.38f, 1.0f))
                           : row.severity == wem::Severity::Warning ? ui::ChromeInk(ImVec4(0.95f, 0.72f, 0.35f, 1.0f))
                                                                    : ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
        ImGui::PushStyleColor(ImGuiCol_Text, ink);
        ui::WrappedText(text);
        ImGui::PopStyleColor();
        if (row.fix == edit::ProblemFix::None)
            continue;
        ImGui::PushID(static_cast<int>(i));
        char fix[160];
        if (row.fix == edit::ProblemFix::SoftDetail)
            std::snprintf(fix, sizeof fix, T("soft.fix.detail"), row.detail);
        else if (row.fix == edit::ProblemFix::SoftRadius)
            std::snprintf(fix, sizeof fix, "%s", T("soft.fix.radius"));
        else if (row.fix == edit::ProblemFix::SoftCopyAll)
            std::snprintf(fix, sizeof fix, "%s", T("soft.copy_all"));
        else if (row.fix == edit::ProblemFix::SoftLink)
            std::snprintf(fix, sizeof fix, "%s", T("soft.fix.link"));
        else if (row.fix == edit::ProblemFix::SoftSplit)
            std::snprintf(fix, sizeof fix, "%s", T("soft.fix.split"));
        else
            std::snprintf(fix, sizeof fix, "%s", T("soft.remake"));
        const bool pressed = ImGui::SmallButton(fix);
        if (row.fix == edit::ProblemFix::SoftLink)
            Tip("soft.fix.link.tip");
        else if (row.fix == edit::ProblemFix::SoftSplit)
            Tip("soft.fix.split.tip");
        ImGui::PopID();
        if (pressed) {
            const edit::PhysicsProblem taken = row;
            session.Settle();
            if (edit::StageFix(taken.fix)) {
                // The offer of §6.2: Link stages, and what they are until one is turned on.
                const usize before = session.Document().models[session.ModelIndex()].poseStages.size();
                if (session.Commit(edit::FixStageProblem(session.Document(), session.ModelIndex(), taken,
                                                         T("edit.constraints.kind.link")))) {
                    char line[320];
                    std::snprintf(line, sizeof line, T("soft.linked"),
                                  static_cast<unsigned>(
                                      session.Document().models[session.ModelIndex()].poseStages.size() - before));
                    ctx_.app.Edit().Workshop().soft.status.Done(line);
                }
                return;
            }
            // A remake from a row says what the panel's own does: what was
            // made, and how many animations lost their bake to it.
            const wem::SoftBody* body = session.Document().models[session.ModelIndex()].physics.softBody(taken.soft);
            const bool remakes = taken.fix == edit::ProblemFix::SoftDetail || taken.fix == edit::ProblemFix::SoftRemake ||
                                 taken.fix == edit::ProblemFix::SoftCopyAll;
            if (remakes && body != nullptr) {
                wem::SoftBody settings = *body;
                if (taken.fix == edit::ProblemFix::SoftDetail)
                    settings.detail = taken.detail;
                if (taken.fix == edit::ProblemFix::SoftCopyAll)
                    settings.copyAll = true;
                RemakeAs(session, settings);
                return;
            }
            session.Commit(edit::FixProblem(session.Document(), session.ModelIndex(), taken));
            return;
        }
    }
}

void SoftEditor::BuildFold(edit::EditSession& session) {
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    if (!soft.folding)
        return;
    // Opened from inside a header: begun here, under the panel's own id stack.
    if (!ImGui::IsPopupOpen("###softfold"))
        ImGui::OpenPopup("###softfold");
    const std::string title = std::string(T("soft.fold.title")) + "###softfold";
    bool open = true;
    if (!ImGui::BeginPopupModal(title.c_str(), &open, ImGuiWindowFlags_AlwaysAutoResize)) {
        soft.folding = false;
        return;
    }
    edit::SoftState& st = session.State<edit::SoftState>();
    const u32 modelIndex = session.ModelIndex();
    const wem::Model& model = session.Document().models[modelIndex];
    if (soft.body == 0 || model.physics.softBody(soft.body) == nullptr || !open) {
        soft.folding = false;
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    ui::WrappedText(T("soft.fold.intro"), ImGui::GetFontSize() * 26.0f);
    f32 under = st.foldUnder * 100.0f;
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12.0f);
    if (ImGui::SliderFloat(Id("soft.fold.under").c_str(), &under, 1.0f, 40.0f, "%.0f %%"))
        st.foldUnder = std::clamp(under / 100.0f, 0.01f, 0.4f);
    // The cost, before it is taken: counted when the threshold is let go.
    const u64 key = KeyOf(session, soft.body) ^ (static_cast<u64>(st.foldUnder * 1000.0f) << 1);
    if (st.foldFor != key && !ImGui::IsItemActive()) {
        st.foldFor = key;
        st.foldPlan = wem::PlanSoftFold(model, edit::SoftRegionOfBody(model, soft.body), st.foldUnder,
                                        edit::SoftTargetOf(session.Profile()).cap);
        st.foldShift = edit::SoftFoldLargestShift(session.Document(), modelIndex, st.foldPlan);
    }
    const wem::SoftFoldPlan& plan = st.foldPlan;
    char line[256];
    i18n::Format(line, sizeof line, "soft.fold.changes", static_cast<unsigned>(plan.changes.size()),
                 static_cast<double>(st.foldShift));
    ImGui::TextUnformatted(line);
    i18n::Format(line, sizeof line, "soft.fold.before", plan.before[0], plan.before[1],
                 plan.before[2], plan.before[3]);
    NoteText(line);
    i18n::Format(line, sizeof line, "soft.fold.after", plan.after[0], plan.after[1], plan.after[2],
                 plan.after[3]);
    NoteText(line);
    ImGui::BeginDisabled(plan.changes.empty() || st.foldFor != key);
    const bool fold = ImGui::Button(Id("soft.fold.apply").c_str());
    ImGui::EndDisabled();
    ImGui::SameLine();
    const bool cancel = ImGui::Button(Id("soft.fold.cancel").c_str());
    if (fold) {
        session.Settle();
        wem::SoftFoldPlan done;
        u32 unbaked = 0;
        if (session.Commit(edit::FoldSoftWeights(session.Document(), modelIndex, session.Profile(), soft.body,
                                                 st.foldUnder, &done, &unbaked))) {
            std::snprintf(line, sizeof line, T("soft.folded"), static_cast<unsigned>(done.changes.size()));
            soft.status.Done(line);
            SayUnbaked(unbaked);
            soft.lump = ~0u;
        }
    }
    if (fold || cancel) {
        soft.folding = false;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

} // namespace whiteout::flakes

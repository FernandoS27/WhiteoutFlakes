#include "ui/fracture_editor.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/fracture_draft.h"
#include "edit/fracture_edits.h"
#include "edit/mesh_stats.h"
#include "edit/physics_list.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "ui/fracture_overlay.h"
#include "ui/hotkeys.h"
#include "ui/ui_context.h"
#include "ui/widgets.h"

#include <imgui.h>
#include <imgui_stdlib.h>
#include <whiteout/models/wem/geometry/fracture/seeds.h>
#include <whiteout/models/wem/physics/bake.h>
#include <whiteout/models/wem/physics/crossing.h>
#include <whiteout/models/wem/physics/materials.h>
#include <whiteout/models/wem/physics/switches.h>

#include <algorithm>
#include <cstdio>
#include <string>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
namespace fr = ::whiteout::models::wem::geom::fracture;

const char* T(const char* key) {
    return i18n::tr(key);
}

/// @p key's text with the key as its ImGui id: two keys that read the same in
/// some language stay two items.
std::string Id(const char* key) {
    return std::string(T(key)) + "###" + key;
}

void Tip(const char* key) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", T(key));
}

void KeyTip(const char* key, hotkeys::Hotkey hotkey) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ui::Tooltip(hotkeys::WithKeys(T(key), hotkey).c_str());
}

void Note(const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
}

/// A share of 0..1 as a 0-100 % slider.
bool Percent(const char* key, f32& share, f32 most = 1.0f) {
    // A long label (German's) narrows the slider rather than running off the panel.
    const f32 label = ImGui::CalcTextSize(T(key)).x + ImGui::GetStyle().ItemInnerSpacing.x;
    ImGui::SetNextItemWidth(std::max(std::min(ImGui::CalcItemWidth(), ImGui::GetContentRegionAvail().x - label), 1.0f));
    f32 shown = share * 100.0f;
    const bool changed = ImGui::SliderFloat(Id(key).c_str(), &shown, 0.0f, most * 100.0f, "%.0f %%");
    if (changed)
        share = std::clamp(shown / 100.0f, 0.0f, most);
    return changed;
}

const char* RefusalKey(fr::Refusal refusal) {
    switch (refusal) {
    case fr::Refusal::Empty:
        return "fracture.refused.empty";
    case fr::Refusal::Cloth:
        return "fracture.refused.cloth";
    case fr::Refusal::Billboard:
        return "fracture.refused.billboard";
    default:
        return "fracture.refused.missing";
    }
}

} // namespace

FractureEditor::FractureEditor(UiContext& ctx) : ctx_(ctx) {}

void FractureEditor::Build(edit::EditSession& session) {
    ViewerApp& app = ctx_.app;
    WorkshopState::Fracture& f = app.Edit().Workshop().fracture;
    // The fields edit a copy; it follows the draft's settings while no field
    // is held, and is given back once one is let go.
    if (!dirty_)
        editing_ = f.settings;

    // The header: nothing here is in the model until Create.
    ImGui::SeparatorText(T("fracture.title"));
    BuildOpened(session);
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.6f);
    if (ImGui::InputText(Id("fracture.name").c_str(), &editing_.name))
        dirty_ = true;
    Tip("fracture.name.tip");

    BuildMeshes(session);
    BuildBreak(session);
    BuildStays();
    BuildBlast(session);
    BuildSimulate();

    ImGui::Separator();
    if (ImGui::Checkbox(Id("fracture.keep_whole").c_str(), &editing_.keepWhole))
        dirty_ = true;
    Tip("fracture.keep_whole.tip");
    BuildCommit();

    // Given back once no field is held.
    if (dirty_ && !ImGui::IsAnyItemActive()) {
        dirty_ = false;
        app.Edit().SetFractureSettings(editing_);
    }
}

void FractureEditor::BuildOpened(edit::EditSession& session) {
    ViewerApp& app = ctx_.app;
    WorkshopState::Fracture& f = app.Edit().Workshop().fracture;
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    std::string opened;
    bool any = false;
    for (const wem::PhysicsRig& rig : model.physics.rigs) {
        any = any || rig.fracture.has_value();
        if (rig.fracture && rig.id == f.madeRig)
            opened = rig.name;
    }
    char line[256];
    if (opened.empty()) {
        Note(T("fracture.draft.note"));
    } else {
        std::snprintf(line, sizeof(line), T("fracture.made.note"), opened.c_str());
        Note(line);
    }
    if (!any)
        return;
    ImGui::TextDisabled("%s", T("fracture.list"));
    for (u32 r = 0; r < model.physics.rigs.size(); ++r) {
        const wem::PhysicsRig& rig = model.physics.rigs[r];
        if (!rig.fracture)
            continue;
        ImGui::SameLine();
        ImGui::PushID(static_cast<int>(r));
        ImGui::BeginDisabled(rig.id == f.madeRig);
        if (ImGui::SmallButton(rig.name.c_str())) {
            dirty_ = false;
            app.Edit().OpenFracture(r);
        }
        ImGui::EndDisabled();
        ImGui::PopID();
        Tip("fracture.open.tip");
    }
    if (!opened.empty()) {
        ImGui::SameLine();
        if (ImGui::SmallButton(Id("fracture.new").c_str())) {
            // The opened one stays as it is; the settings start a new draft.
            f.madeRig = ~0u;
            f.history.clear();
            editing_.targets.clear();
            dirty_ = true;
        }
        Tip("fracture.new.tip");
    }
}

void FractureEditor::BuildCommit() {
    ViewerApp& app = ctx_.app;
    WorkshopState::Fracture& f = app.Edit().Workshop().fracture;
    if (app.Edit().FractureBaking()) {
        ImGui::ProgressBar(app.Edit().FractureBakeProgress(), ImVec2(ImGui::GetContentRegionAvail().x * 0.6f, 0.0f),
                           T("fracture.baking"));
        ImGui::SameLine();
        if (ImGui::Button(Id("app.cancel").c_str()))
            app.Edit().CancelFractureBake();
        KeyTip("fracture.bake.cancel.tip", hotkeys::Hotkey::Cancel);
        return;
    }
    // Only the draft of these settings, of the model as it stands.
    const bool ready = f.draft && f.draft->result.ok() && f.draft->generation == f.generation && !dirty_;
    const std::string clip = ready && f.draft->made.clip < f.draft->document.clips.size()
                                 ? f.draft->document.clips[f.draft->made.clip].name
                                 : std::string("Death");
    char label[256];
    std::snprintf(label, sizeof(label), T("fracture.bake"), clip.c_str());
    ImGui::Checkbox((std::string(label) + "###fracture.bake").c_str(), &f.bake);
    Tip("fracture.bake.tip");
    if (f.madeRig == ~0u) {
        ImGui::BeginDisabled(!ready);
        if (ImGui::Button(Id("fracture.create").c_str()))
            app.Edit().CommitFracture();
        ImGui::EndDisabled();
        Tip("fracture.create.tip");
    } else {
        ImGui::BeginDisabled(!ready);
        if (ImGui::Button(Id("fracture.update").c_str()))
            ImGui::OpenPopup("##fracture.update");
        ImGui::EndDisabled();
        Tip("fracture.update.tip");
        ImGui::SameLine();
        if (ImGui::Button(Id("fracture.remove").c_str()))
            app.Edit().RemoveFracture();
        Tip("fracture.remove.tip");
        // What Update loses, said before it does (§11.2).
        if (ImGui::BeginPopup("##fracture.update")) {
            ImGui::PushTextWrapPos(ImGui::GetFontSize() * 24.0f);
            ImGui::TextUnformatted(
                T(editing_.keepWhole ? "fracture.update.confirm.kept" : "fracture.update.confirm.rejoined"));
            ImGui::PopTextWrapPos();
            if (ImGui::Button(Id("fracture.update").c_str())) {
                app.Edit().CommitFracture();
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button(Id("app.cancel").c_str()))
                ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
    }
    if (!f.outcome.empty())
        Note(f.outcome.c_str());
}

void FractureEditor::BuildMeshes(edit::EditSession& session) {
    ViewerApp& app = ctx_.app;
    WorkshopState::Fracture& f = app.Edit().Workshop().fracture;
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    if (!ImGui::CollapsingHeader(Id("fracture.meshes").c_str(), ImGuiTreeNodeFlags_DefaultOpen))
        return;
    if (ImGui::Checkbox(Id("fracture.pick_in_view").c_str(), &f.picking))
        app.Edit().TouchWorkshop();
    Tip("fracture.pick_in_view.tip");
    ImGui::SameLine();
    const edit::MeshSelection& picks = session.MeshPicks();
    ImGui::BeginDisabled(picks.Count() == 0);
    if (ImGui::Button(Id("fracture.from_mesh").c_str())) {
        editing_.targets.clear();
        for (const u32 m : picks.Items())
            if (fr::RefuseTarget(model, m) == fr::Refusal::None)
                editing_.targets.push_back({m, 16});
        if (editing_.name.empty() && !editing_.targets.empty())
            editing_.name = model.meshes[editing_.targets.front().mesh].name;
        dirty_ = true;
    }
    ImGui::EndDisabled();
    Tip("fracture.from_mesh.tip");

    if (editing_.targets.empty()) {
        Note(T("fracture.meshes.none"));
        return;
    }
    // Each target's triangles and open share, once a generation.
    if (countedGeneration_ != session.Generation() || countedSession_ != session.Serial()) {
        counts_.clear();
        countedGeneration_ = session.Generation();
        countedSession_ = session.Serial();
    }
    i32 removed = -1;
    if (ImGui::BeginTable("##fracture.targets", 4, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg)) {
        for (u32 i = 0; i < editing_.targets.size(); ++i) {
            edit::FractureTargetRow& row = editing_.targets[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            const bool exists = row.mesh < model.meshes.size();
            ImGui::TextUnformatted(exists ? model.meshes[row.mesh].name.c_str() : "?");
            ImGui::TableNextColumn();
            if (exists) {
                auto found = counts_.find(row.mesh);
                if (found == counts_.end()) {
                    const u32 meshes[1] = {row.mesh};
                    const edit::MeshStats stats = edit::CountMeshes(model, meshes, true);
                    // An inner edge is two faces' sides, an open edge one's.
                    u32 sides = 0;
                    for (const u32 valence : model.meshes[row.mesh].faceSet().faceValence)
                        sides += valence;
                    const u32 edges = (sides + stats.openEdges) / 2;
                    const f32 open =
                        edges > 0 ? static_cast<f32>(stats.openEdges) / static_cast<f32>(edges) : 0.0f;
                    found = counts_.emplace(row.mesh, std::make_pair(stats.triangles, open)).first;
                }
                const fr::Refusal refusal = fr::RefuseTarget(model, row.mesh);
                if (refusal != fr::Refusal::None) {
                    ui::Warn(ui::kWarnAmber, T(RefusalKey(refusal)));
                } else {
                    char line[96];
                    if (found->second.second <= 0.0f)
                        std::snprintf(line, sizeof(line), T("fracture.mesh.closed"), found->second.first);
                    else
                        std::snprintf(line, sizeof(line), T("fracture.mesh.open"), found->second.first,
                                      static_cast<double>(found->second.second * 100.0f));
                    ImGui::TextUnformatted(line);
                }
            }
            ImGui::TableNextColumn();
            int pieces = row.pieces;
            ImGui::SetNextItemWidth(ImGui::CalcTextSize("0000").x + ImGui::GetStyle().FramePadding.x * 4.0f);
            if (ImGui::DragInt("##pieces", &pieces, 0.25f, 1, 250, pieces == 1 ? T("fracture.whole") : "%d")) {
                row.pieces = static_cast<u16>(std::clamp(pieces, 1, 250));
                dirty_ = true;
            }
            Tip("fracture.pieces.tip");
            ImGui::TableNextColumn();
            if (ImGui::SmallButton("x"))
                removed = static_cast<i32>(i);
            Tip("fracture.mesh.remove.tip");
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (removed >= 0) {
        editing_.targets.erase(editing_.targets.begin() + removed);
        dirty_ = true;
    }
}

void FractureEditor::BuildBreak(edit::EditSession& session) {
    ViewerApp& app = ctx_.app;
    WorkshopState::Fracture& f = app.Edit().Workshop().fracture;
    if (!ImGui::CollapsingHeader(Id("fracture.break").c_str(), ImGuiTreeNodeFlags_DefaultOpen))
        return;
    if (Percent("fracture.near_blast", editing_.nearBlast))
        dirty_ = true;
    Tip("fracture.near_blast.tip");
    if (Percent("fracture.even", editing_.even))
        dirty_ = true;
    Tip("fracture.even.tip");
    const char* grains[] = {T("fracture.grain.none"), "X", "Y", "Z"};
    int grain = editing_.grain;
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
    if (ImGui::Combo(Id("fracture.grain").c_str(), &grain, grains, 4)) {
        editing_.grain = static_cast<u8>(grain);
        dirty_ = true;
    }
    Tip("fracture.grain.tip");
    if (editing_.grain != 0) {
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 4.0f);
        if (ImGui::DragFloat(Id("fracture.stretch").c_str(), &editing_.stretch, 0.05f, 1.0f, 8.0f, "%.1f"))
            dirty_ = true;
        Tip("fracture.stretch.tip");
    }
    int seed = static_cast<int>(editing_.seed);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
    if (ImGui::InputInt(Id("fracture.seed").c_str(), &seed, 0)) {
        editing_.seed = static_cast<u32>(std::max(seed, 0));
        dirty_ = true;
    }
    Tip("fracture.seed.tip");
    ImGui::SameLine();
    if (ImGui::Button(Id("fracture.seed.roll").c_str())) {
        editing_.seed = static_cast<u32>(fr::FractureHash(editing_.seed, 0x5EEDu, f.generation) & 0x7FFFFFFFu);
        dirty_ = true;
    }
    Tip("fracture.seed.roll.tip");
    if (Percent("fracture.smallest", editing_.smallest, 0.25f))
        dirty_ = true;
    Tip("fracture.smallest.tip");
    const char* parts[] = {T("fracture.open_parts.solid"), T("fracture.open_parts.thicken")};
    int open = editing_.openParts;
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 11.0f);
    if (ImGui::Combo(Id("fracture.open_parts").c_str(), &open, parts, 2)) {
        editing_.openParts = static_cast<u8>(open);
        dirty_ = true;
    }
    Tip("fracture.open_parts.tip");
    if (editing_.openParts != 0) {
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.0f);
        if (ImGui::DragFloat(Id("fracture.thickness").c_str(), &editing_.thickness, 0.05f, 0.0f, 1e4f,
                             editing_.thickness <= 0.0f ? T("fracture.thickness.auto") : "%.2f"))
            dirty_ = true;
        Tip("fracture.thickness.tip");
    }
    // Inside: the outside's material, or one of the model's.
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const std::string same = T("fracture.inside.same");
    const char* shown = editing_.inside < model.materialSlots.size() ? model.materialSlots[editing_.inside].c_str()
                                                                     : same.c_str();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 11.0f);
    if (ImGui::BeginCombo(Id("fracture.inside").c_str(), shown)) {
        if (ImGui::Selectable(same.c_str(), editing_.inside == wem::kInvalidIndex)) {
            editing_.inside = wem::kInvalidIndex;
            dirty_ = true;
        }
        for (u32 s = 0; s < model.materialSlots.size(); ++s) {
            ImGui::PushID(static_cast<int>(s));
            if (ImGui::Selectable(model.materialSlots[s].c_str(), editing_.inside == s)) {
                editing_.inside = s;
                dirty_ = true;
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    Tip("fracture.inside.tip");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 4.0f);
    if (ImGui::DragFloat(Id("fracture.uv_scale").c_str(), &editing_.uvScale, 0.01f, 0.05f, 20.0f, "%.2f"))
        dirty_ = true;
    Tip("fracture.uv_scale.tip");
    // The exploded view is a view: it moves no setting and makes no draft.
    Percent("fracture.exploded", f.exploded);
    Tip("fracture.exploded.tip");
    if (f.worker && f.worker->Running())
        Note(T("fracture.status.working"));
    else if (!f.status.empty())
        Note(f.status.c_str());
}

void FractureEditor::BuildStays() {
    ViewerApp& app = ctx_.app;
    WorkshopState::Fracture& f = app.Edit().Workshop().fracture;
    const bool ready = f.draft && f.draft->result.ok();
    // The count rides the header, so it reads with the section closed.
    std::string label = T("fracture.stays");
    if (ready) {
        u32 fixed = 0;
        for (const u8 s : f.draft->statics)
            fixed += s != 0 ? 1 : 0;
        char count[128];
        std::snprintf(count, sizeof(count), T("fracture.stays.count"),
                      static_cast<unsigned>(f.draft->statics.size()) - fixed, fixed);
        label = label + "   " + count;
    }
    label += "###fracture.stays";
    ImGui::BeginDisabled(!ready);
    const bool open = ImGui::CollapsingHeader(label.c_str());
    ImGui::EndDisabled();
    if (!open || !ready)
        return;

    ImGui::BeginDisabled(f.pieces.empty());
    if (ImGui::Button(Id("fracture.static").c_str()))
        app.Edit().SetFracturePicksStatic(true);
    KeyTip("fracture.static.tip", hotkeys::Hotkey::FractureStatic);
    ImGui::SameLine();
    if (ImGui::Button(Id("fracture.dynamic").c_str()))
        app.Edit().SetFracturePicksStatic(false);
    KeyTip("fracture.dynamic.tip", hotkeys::Hotkey::FractureDynamic);
    ImGui::EndDisabled();
    ImGui::SameLine();
    char picked[96];
    std::snprintf(picked, sizeof(picked), T("fracture.picked"), f.pieces.size());
    ImGui::TextDisabled("%s", picked);

    // The rules, wrapped to the panel's width.
    ImGui::TextUnformatted(T("fracture.rules"));
    const f32 right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    bool first = true;
    const auto rule = [&](const char* key, const char* tip, edit::StayRule stay, bool lit) {
        const f32 width = ImGui::CalcTextSize(T(key)).x + ImGui::GetStyle().FramePadding.x * 2.0f;
        if (!first && ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + width <= right)
            ImGui::SameLine();
        first = false;
        if (lit)
            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        if (ImGui::Button(Id(key).c_str()))
            app.Edit().ApplyFractureRule(stay);
        if (lit)
            ImGui::PopStyleColor();
        Tip(tip);
    };
    rule("fracture.rule.below", "fracture.rule.below.tip", edit::StayRule::Below, f.heightArmed);
    rule("fracture.rule.outside", "fracture.rule.outside.tip", edit::StayRule::OutsideBlast, false);
    rule("fracture.rule.ground", "fracture.rule.ground.tip", edit::StayRule::Ground, false);
    rule("fracture.rule.all_dynamic", "fracture.rule.all_dynamic.tip", edit::StayRule::AllDynamic, false);
    rule("fracture.rule.invert", "fracture.rule.invert.tip", edit::StayRule::Invert, false);
    if (f.heightArmed) {
        const f32 tall = std::max(f.draft->high.z - f.draft->low.z, 1e-3f);
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
        ImGui::DragFloat(Id("fracture.rule.height").c_str(), &f.height, tall / 200.0f, f.draft->low.z - tall,
                         f.draft->high.z + tall, "%.2f");
        if (ImGui::IsItemDeactivatedAfterEdit())
            app.Edit().SetFractureHeight(f.height);
        Tip("fracture.rule.height.tip");
    }
}

void FractureEditor::BuildBlast(edit::EditSession& session) {
    ViewerApp& app = ctx_.app;
    WorkshopState::Fracture& f = app.Edit().Workshop().fracture;
    const wem::Document& document = session.Document();
    const u32 owner = session.ModelIndex();
    // Open is shown: the view draws the blast while the section is open.
    ImGui::SetNextItemOpen(f.blastShown);
    f.blastShown = ImGui::CollapsingHeader(Id("fracture.blast").c_str());
    if (!f.blastShown)
        return;
    // The key as bound now, not as shipped.
    Note(hotkeys::Expand(T("fracture.blast.note")).c_str());

    // When: the clip, and the time in it.
    u32 death = wem::kInvalidIndex;
    bool decay = false;
    for (u32 c = 0; c < document.clips.size(); ++c) {
        if (document.clips[c].model != owner)
            continue;
        if (death == wem::kInvalidIndex && wem::IsDeathClipName(document.clips[c].name))
            death = c;
        decay = decay || wem::IsDecayClipName(document.clips[c].name);
    }
    const bool chosen = editing_.clip < document.clips.size() && document.clips[editing_.clip].model == owner;
    const std::string automatic = T("fracture.blast.clip.auto");
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9.0f);
    if (ImGui::BeginCombo(Id("fracture.blast.clip").c_str(),
                          chosen ? document.clips[editing_.clip].name.c_str() : automatic.c_str())) {
        if (ImGui::Selectable(automatic.c_str(), !chosen)) {
            editing_.clip = wem::kInvalidIndex;
            dirty_ = true;
        }
        for (u32 c = 0; c < document.clips.size(); ++c) {
            if (document.clips[c].model != owner)
                continue;
            ImGui::PushID(static_cast<int>(c));
            if (ImGui::Selectable(document.clips[c].name.c_str(), editing_.clip == c)) {
                editing_.clip = c;
                dirty_ = true;
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    Tip("fracture.blast.clip.tip");
    const u32 clip = chosen ? editing_.clip : death;
    // Timelines start at 0: the blast is never before the clip.
    const f32 end = clip != wem::kInvalidIndex ? std::max(document.clips[clip].duration, 0.0f) : 3.0f;
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.0f);
    if (ImGui::DragFloat(Id("fracture.blast.at").c_str(), &editing_.at, 0.01f, 0.0f, end, "%.2f s",
                         ImGuiSliderFlags_AlwaysClamp))
        dirty_ = true;
    Tip("fracture.blast.at.tip");
    if (clip == wem::kInvalidIndex)
        Note(T("fracture.blast.clip.added"));
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.0f);
    if (ImGui::DragFloat(Id("fracture.blast.length").c_str(), &editing_.length, 0.005f, 0.01f, 2.0f, "%.2f s",
                         ImGuiSliderFlags_AlwaysClamp))
        dirty_ = true;
    Tip("fracture.blast.length.tip");

    // How hard and how far.
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.0f);
    if (ImGui::DragFloat(Id("fracture.blast.strength").c_str(), &editing_.strength, 0.1f, 0.0f, 1000.0f, "%.1f g",
                         ImGuiSliderFlags_AlwaysClamp))
        dirty_ = true;
    Tip("fracture.blast.strength.tip");
    Vector3f centre{0, 0, 0};
    f32 radius = 0.0f;
    const bool placed = edit::BlastOf(document, owner, editing_, f.draft.get(), centre, radius);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.0f);
    ImGui::BeginDisabled(!placed);
    if (ImGui::DragFloat(Id("fracture.blast.radius").c_str(), &radius, std::max(radius * 0.005f, 0.01f), 0.001f,
                         1e6f, "%.1f", ImGuiSliderFlags_AlwaysClamp)) {
        editing_.blastSet = true;
        editing_.blastCentre = centre;
        editing_.blastRadius = radius;
        dirty_ = true;
    }
    Tip("fracture.blast.radius.tip");
    if (ImGui::Button(Id("fracture.blast.frame").c_str()))
        FractureOverlay::FrameBlast(app);
    Tip("fracture.blast.frame.tip");
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!editing_.blastSet);
    if (ImGui::Button(Id("fracture.blast.reset").c_str())) {
        editing_.blastSet = false;
        dirty_ = true;
    }
    ImGui::EndDisabled();
    Tip("fracture.blast.reset.tip");

    // The pieces' bodies (§9).
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9.0f);
    if (ImGui::BeginCombo(Id("fracture.material").c_str(), T(edit::MaterialKey(editing_.material).c_str()))) {
        for (const wem::PhysicsMaterialPreset& preset : wem::Sc2PhysicsMaterials())
            if (ImGui::Selectable(Id(edit::MaterialKey(preset.id).c_str()).c_str(), editing_.material == preset.id)) {
                editing_.material = preset.id;
                dirty_ = true;
            }
        ImGui::EndCombo();
    }
    Tip("fracture.material.tip");
    int points = static_cast<int>(editing_.hullPoints);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 4.0f);
    if (ImGui::DragInt(Id("fracture.hull_points").c_str(), &points, 0.25f, 4, 64, "%d", ImGuiSliderFlags_AlwaysClamp)) {
        editing_.hullPoints = static_cast<u32>(points);
        dirty_ = true;
    }
    Tip("fracture.hull_points.tip");
    ImGui::SameLine();
    if (ImGui::Checkbox(Id("fracture.split_hollow").c_str(), &editing_.splitHollow))
        dirty_ = true;
    Tip("fracture.split_hollow.tip");
    if (decay) {
        if (ImGui::Checkbox(Id("fracture.decay_follows").c_str(), &editing_.decayFollows))
            dirty_ = true;
        Tip("fracture.decay_follows.tip");
    }
}

void FractureEditor::BuildSimulate() {
    ViewerApp& app = ctx_.app;
    WorkshopState::Fracture& f = app.Edit().Workshop().fracture;
    const bool ready = f.draft && f.draft->result.ok() && f.draft->made.clip < f.draft->document.clips.size();
    // Open is simulating: the view plays the recording while it is.
    ImGui::BeginDisabled(!ready);
    ImGui::SetNextItemOpen(f.simulate && ready);
    const bool open = ImGui::CollapsingHeader(Id("fracture.simulate").c_str());
    ImGui::EndDisabled();
    if (ready && open != f.simulate) {
        f.simulate = open;
        f.playing = open;
    }
    if (open && ready) {
        const f32 end = std::max(f.draft->document.clips[f.draft->made.clip].duration, 0.0f);
        if (ImGui::Button(f.playing ? Id("fracture.sim.pause").c_str() : Id("fracture.sim.play").c_str()))
            f.playing = !f.playing;
        KeyTip("fracture.sim.play.tip", hotkeys::Hotkey::PlayPause);
        ImGui::SameLine();
        if (ImGui::Button(Id("fracture.sim.restart").c_str())) {
            f.playhead = 0.0f;
            f.playing = true;
        }
        KeyTip("fracture.sim.restart.tip", hotkeys::Hotkey::GoToStart);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
        if (ImGui::SliderFloat("##fracture.sim.ruler", &f.playhead, 0.0f, end, "%.2f s"))
            f.playing = false;
        Tip("fracture.sim.ruler.tip");
        // What the recording says (§10).
        char line[256];
        if (app.Edit().FractureRecording()) {
            Note(T("fracture.sim.recording"));
        } else if (f.recording && !f.recording->error.empty()) {
            std::snprintf(line, sizeof(line), T("fracture.sim.failed"), f.recording->error.c_str());
            ui::Warn(ui::kWarnAmber, line);
        } else if (f.recording) {
            const edit::FractureReadout& r = f.readout;
            if (r.settledAt >= 0.0f) {
                std::snprintf(line, sizeof(line), T("fracture.sim.settled"), static_cast<double>(r.settledAt));
                Note(line);
            } else {
                std::snprintf(line, sizeof(line), T("fracture.sim.moving"), r.movingAtEnd);
                ui::Warn(ui::kWarnAmber, line);
                // Half again, as many times as it takes.
                const f32 longer = std::ceil(std::max(r.clipEnd, 0.1f) * 15.0f) / 10.0f;
                std::snprintf(line, sizeof(line), T("fracture.sim.lengthen"), static_cast<double>(longer));
                if (ImGui::Button((std::string(line) + "###fracture.sim.lengthen").c_str())) {
                    editing_.clipSeconds = longer;
                    dirty_ = true;
                }
                Tip("fracture.sim.lengthen.tip");
            }
            if (r.belowFloor > 0) {
                std::snprintf(line, sizeof(line), T("fracture.sim.floor"), r.belowFloor);
                ui::Warn(ui::kWarnAmber, line);
            }
            if (r.flewFar > 0) {
                std::snprintf(line, sizeof(line), T("fracture.sim.far"), r.flewFar);
                Note(line);
            }
        }
        const char* shows[] = {T("fracture.show.colours"), T("fracture.show.textures")};
        int show = f.show;
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.0f);
        if (ImGui::Combo(Id("fracture.show").c_str(), &show, shows, 2)) {
            f.show = static_cast<u8>(show);
            app.Edit().TouchWorkshop();
        }
        Tip("fracture.show.tip");
    }
}

} // namespace whiteout::flakes

#include "ui/pick_lists.h"
#include "ui/text_layout.h"
#include "ui/workspaces/workshop/fracture/fracture_editor.h"
#include "ui/workspaces/workshop/tool_foot.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/workshop_state.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/element_selection.h"
#include "edit/fracture_draft.h"
#include "edit/fracture_edits.h"
#include "edit/list_click.h"
#include "edit/mesh_stats.h"
#include "edit/physics_list.h"
#include "imgui_palette.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "ui/form_kit.h"
#include "ui/hotkeys.h"
#include "ui/select_glyphs.h"
#include "ui/ui_context.h"
#include "ui/widgets.h"
#include "ui/workspaces/workshop/fracture/fracture_overlay.h"

#include <imgui.h>
#include <imgui_stdlib.h>
#include <whiteout/models/wem/geometry/fracture/seeds.h>
#include <whiteout/models/wem/physics/bake.h>
#include <whiteout/models/wem/physics/crossing.h>
#include <whiteout/models/wem/physics/materials.h>
#include <whiteout/models/wem/physics/switches.h>
#include <whiteout/models/wem/profile.h>

#include <algorithm>
#include <cstdio>
#include <numeric>
#include <span>
#include <string>
#include <utility>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
namespace fr = ::whiteout::models::wem::geom::fracture;

using form_kit::T;
using form_kit::Id;
using form_kit::NoteText;
using form_kit::Tip;

void KeyTip(const char* key, hotkeys::Hotkey hotkey) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ui::Tooltip(hotkeys::WithKeys(T(key), hotkey).c_str());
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

/// A row of buttons, the one that is @p value lit: a switch between @p keys.
/// Each has the tip `<key>.tip`, its hotkeys as bound now.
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

/// A texture's name in a list: its file, without the folders.
/// A length's decimals by the size it is of: a StarCraft II unit is a
/// hundredth of a Warcraft III model's.
const char* LengthFormat(f32 size) {
    return size < 10.0f ? "%.3f" : size < 100.0f ? "%.2f" : "%.1f";
}

std::string TextureLabel(const wem::TextureRef& texture) {
    const std::size_t slash = texture.path.find_last_of("/\\");
    return slash == std::string::npos ? texture.path : texture.path.substr(slash + 1);
}

} // namespace

FractureEditor::FractureEditor(UiContext& ctx) : ctx_(ctx) {}

void FractureEditor::Build(edit::EditSession& session, ToolFoot& foot) {
    ViewerApp& app = ctx_.app;
    WorkshopState::Fracture& f = app.Edit().Workshop().fracture;
    // The fields edit a copy; it follows the draft's settings while no field
    // is held, and is given back once one is let go.
    if (!dirty_)
        editing_ = f.settings;

    // The header: nothing here is in the model until Create.
    BuildOpened(session);
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.6f);
    if (std::exchange(focusName_, false))
        ImGui::SetKeyboardFocusHere();
    if (ImGui::InputText(Id("fracture.name").c_str(), &editing_.name))
        dirty_ = true;
    Tip("fracture.name.tip");

    BuildMeshes(session);
    BuildWhen(session);
    BuildBreak(session);
    BuildStays();
    BuildStart(session);
    BuildFilling(session);
    BuildBodies();
    BuildSimulate();

    ImGui::Separator();
    // The whole meshes drawn before the start are kept, whatever this says.
    const bool needed = edit::WholeBefore(session.Document(), session.ModelIndex(), editing_);
    bool keep = editing_.keepWhole || needed;
    ImGui::BeginDisabled(needed);
    if (ImGui::Checkbox(Id("fracture.keep_whole").c_str(), &keep)) {
        editing_.keepWhole = keep;
        dirty_ = true;
    }
    ImGui::EndDisabled();
    Tip(needed ? "fracture.keep_whole.needed" : "fracture.keep_whole.tip");
    BuildCommit(keep, foot);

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
        NoteText(T("fracture.draft.note"));
    } else {
        std::snprintf(line, sizeof(line), T("fracture.made.note"), opened.c_str());
        NoteText(line);
    }
    if (!any)
        return;
    ImGui::TextDisabled("%s", T("fracture.list"));
    for (u32 r = 0; r < model.physics.rigs.size(); ++r) {
        const wem::PhysicsRig& rig = model.physics.rigs[r];
        if (!rig.fracture)
            continue;
        ImGui::PushID(static_cast<int>(r));
        const bool shown = rig.id == f.madeRig;
        if (ui::PickRow(rig.name.c_str(), shown) && !shown) {
            dirty_ = false;
            app.Edit().OpenFracture(r);
        }
        Tip("fracture.open.tip");
        ImGui::PopID();
    }
    ImGui::BeginDisabled(opened.empty());
    if (ImGui::Button(Id("fracture.new").c_str())) {
        // The opened one stays as it is; the settings start a new draft.
        dirty_ = false;
        app.Edit().NewFracture();
        editing_ = f.settings;
    }
    ImGui::EndDisabled();
    Tip(opened.empty() ? "fracture.new.none" : "fracture.new.tip");
    ImGui::Separator();
}

void FractureEditor::BuildCommit(bool keepsWhole, ToolFoot& foot) {
    ViewerApp& app = ctx_.app;
    WorkshopState::Fracture& f = app.Edit().Workshop().fracture;
    foot.message = &f.outcome;
    if (app.Edit().FractureBaking()) {
        foot.message = nullptr;
        foot.rows = [&app] {
            const f32 button =
                ImGui::CalcTextSize(T("app.cancel")).x + ImGui::GetStyle().FramePadding.x * 2.0f;
            ImGui::ProgressBar(app.Edit().FractureBakeProgress(),
                               ImVec2(-(button + ImGui::GetStyle().ItemSpacing.x), ImGui::GetFrameHeight()),
                               T("fracture.baking"));
            ImGui::SameLine();
            if (ImGui::Button(Id("app.cancel").c_str(), ImVec2(button, 0.0f)))
                app.Edit().CancelFractureBake();
            KeyTip("fracture.bake.cancel.tip", hotkeys::Hotkey::Cancel);
        };
        return;
    }
    // Only the draft of these settings, of the model as it stands.
    const bool ready = f.draft && f.draft->result.ok() && f.draft->generation == f.generation && !dirty_;
    const std::string clip = ready && f.draft->made.clip < f.draft->document.clips.size()
                                 ? f.draft->document.clips[f.draft->made.clip].name
                                 : std::string("Death");
    // A game that runs its own physics plays the clip from its source: a
    // bake would only be put back by the export.
    const edit::EditSession* session = app.Edit().Session();
    if (!session || wem::GameOf(session->Document().defaultProfile) != wem::Game::StarCraft) {
        char label[256];
        std::snprintf(label, sizeof(label), T("fracture.bake"), clip.c_str());
        ImGui::Checkbox((std::string(label) + "###fracture.bake").c_str(), &f.bake);
        Tip("fracture.bake.tip");
    }
    // Why there is no draft to make: nothing to break, the worker at it, or
    // what it said of these settings, which the Break section says in full.
    const char* refusal = ready                    ? nullptr
                          : editing_.targets.empty() ? "fracture.refused.no_mesh"
                          : f.draft && !f.draft->result.ok() && f.draft->generation == f.generation && !dirty_
                              ? "fracture.refused.no_pieces"
                              : "fracture.refused.breaking";
    // The draft's line says the last two; with nothing to break there is none.
    const bool said = !editing_.targets.empty();
    if (said)
        foot.rows = [&f] {
            // As tall while it breaks as when it says what came of it.
            const f32 top = ImGui::GetCursorPosY();
            NoteText(f.worker && f.worker->Running() ? T("fracture.status.working") : f.status.c_str());
            const f32 left = ImGui::GetTextLineHeight() * 2.0f + ImGui::GetStyle().ItemSpacing.y -
                             (ImGui::GetCursorPosY() - top);
            if (left > ImGui::GetStyle().ItemSpacing.y)
                ImGui::Dummy(ImVec2(1.0f, left - ImGui::GetStyle().ItemSpacing.y));
        };
    if (f.madeRig == ~0u) {
        foot.main = {"fracture.create", "fracture.create.tip", refusal, said, [&app] { app.Edit().CommitFracture(); }};
        return;
    }
    foot.main = {"fracture.update", "fracture.update.tip", refusal, said,
                 [] { ImGui::OpenPopup("##fracture.update"); }};
    foot.other = {"fracture.remove", "fracture.remove.tip", nullptr, false,
                  [&app] { app.Edit().RemoveFracture(); }};
    // What Update loses, said before it does (§11.2).
    foot.popups = [&app, keepsWhole] {
        if (!ImGui::BeginPopup("##fracture.update"))
            return;
        ui::WrappedText(T(keepsWhole ? "fracture.update.confirm.kept" : "fracture.update.confirm.rejoined"),
                        ImGui::GetFontSize() * 24.0f);
        if (ImGui::Button(Id("fracture.update").c_str())) {
            app.Edit().CommitFracture();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button(Id("app.cancel").c_str()))
            ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    };
}

void FractureEditor::BuildMeshes(edit::EditSession& session) {
    ViewerApp& app = ctx_.app;
    WorkshopState::Fracture& f = app.Edit().Workshop().fracture;
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    if (!ui::Section("fracture.meshes", ui::Icon::Mesh))
        return;
    // What a click in the view picks; only the user moves it.
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(T("fracture.pick"));
    ImGui::SameLine();
    static constexpr const char* kPicks[] = {"fracture.pick.meshes", "fracture.pick.pieces"};
    int pick = f.picking ? 0 : 1;
    if (Switch(kPicks, pick))
        f.picking = pick == 0;
    // And how a drag picks, the glyphs every Selection group has.
    ImGui::SameLine();
    ui::DragGlyphs(true, session.ElementToolState().lasso, nullptr);
    ImGui::SameLine();
    const edit::MeshSelection& picks = session.MeshPicks();
    ImGui::BeginDisabled(picks.Count() == 0);
    if (ImGui::Button(Id("fracture.from_mesh").c_str())) {
        editing_.targets.clear();
        leftOut_.clear();
        for (const u32 m : picks.Items()) {
            const fr::Refusal refusal = fr::RefuseTarget(model, m);
            if (refusal == fr::Refusal::None) {
                editing_.targets.push_back({m});
                continue;
            }
            if (!leftOut_.empty())
                leftOut_ += '\n';
            leftOut_ += i18n::Formatted("fracture.from_mesh.left", ui::MeshLabel(model, m).c_str(), T(RefusalKey(refusal)));
        }
        leftOutFor_ = editing_.targets;
        if (editing_.name.empty() && !editing_.targets.empty())
            editing_.name = ui::MeshLabel(model, editing_.targets.front().mesh);
        dirty_ = true;
    }
    ImGui::EndDisabled();
    Tip("fracture.from_mesh.tip");
    ImGui::SameLine();
    ImGui::BeginDisabled(editing_.targets.empty());
    if (ImGui::Button(Id("fracture.meshes.clear").c_str())) {
        editing_.targets.clear();
        dirty_ = true;
    }
    ImGui::EndDisabled();
    KeyTip("fracture.meshes.clear.tip", hotkeys::Hotkey::Cancel);
    if (!f.notice.empty())
        ui::Warn(ui::kWarnAmber, f.notice.c_str());
    if (!leftOut_.empty() && leftOutFor_ != editing_.targets)
        leftOut_.clear();
    if (!leftOut_.empty())
        ui::Warn(ui::kWarnAmber, leftOut_.c_str());

    if (editing_.targets.empty()) {
        NoteText(T("fracture.meshes.none"));
        NoteText(T("fracture.intro"));
        return;
    }
    // Each target's triangles and open share, once a generation.
    if (countedGeneration_ != session.Generation() || countedSession_ != session.Serial()) {
        counts_.clear();
        countedGeneration_ = session.Generation();
        countedSession_ = session.Serial();
    }
    bool remove = false;
    targets_.Prune(static_cast<u32>(editing_.targets.size()));
    targetRows_.Begin();
    std::vector<u32> rows(editing_.targets.size());
    std::iota(rows.begin(), rows.end(), 0u);
    // What is set in one of the picked rows is every one's.
    const auto each = [&](u32 row, u16 pieces) {
        if (targets_.Contains(row))
            for (const u32 other : targets_.Items())
                editing_.targets[other].pieces = pieces;
        editing_.targets[row].pieces = pieces;
        dirty_ = true;
    };
    // The shares of the draft, while it is of these targets.
    const bool shared = f.draft && f.draft->result.ok() && f.draft->settings.targets == editing_.targets;
    if (ImGui::BeginTable("##fracture.targets", 5, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg)) {
        for (u32 i = 0; i < editing_.targets.size(); ++i) {
            edit::FractureTargetRow& row = editing_.targets[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            const bool exists = row.mesh < model.meshes.size();
            const ImGuiIO& io = ImGui::GetIO();
            ImGui::AlignTextToFramePadding();
            if (ui::PickRow(ui::MeshLabel(model, row.mesh).c_str(), targets_.Contains(i))) {
                if (!io.KeyCtrl && !io.KeyShift && targets_.Count() == 1 && targets_.Contains(i))
                    targets_.Clear(); // the one picked, clicked again, is let go
                else
                    targetAnchor_ = edit::ListClick(targets_, targetAnchor_, i, io.KeyCtrl, io.KeyShift, rows);
                targetRows_.Pick();
            }
            ImGui::SetItemTooltip("%s", hotkeys::Expand(T("fracture.mesh.row.tip")).c_str());
            if (const ui::RowNames::Asked asked = targetRows_.Menu("fracture.mesh.remove", false); asked.open) {
                if (!targets_.Contains(i))
                    targets_.Set(i);
                remove = remove || asked.remove;
                ui::RowNames::EndMenu();
            }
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
                        i18n::Format(line, sizeof(line), "fracture.mesh.open", found->second.first,
                                     static_cast<double>(found->second.second * 100.0f));
                    ImGui::TextUnformatted(line);
                }
            }
            ImGui::TableNextColumn();
            if (editing_.method != 0) {
                // Slices cut every mesh by the same planes, or leave it whole.
                bool whole = row.pieces == 1;
                if (ImGui::Checkbox(Id("fracture.whole").c_str(), &whole))
                    each(i, whole ? 1 : 0);
                Tip("fracture.whole.tip");
                ImGui::TableNextColumn();
            } else {
                // Its own count, or in grey its share of the total.
                const bool pinned = row.pieces != 0;
                int pieces = pinned ? row.pieces : shared && i < f.draft->result.shares.size() ? f.draft->result.shares[i] : 0;
                if (!pinned)
                    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                ImGui::SetNextItemWidth(ImGui::CalcTextSize("0000").x + ImGui::GetStyle().FramePadding.x * 4.0f);
                const bool changed = ImGui::DragInt("##pieces", &pieces, 0.25f, 1, 250,
                                                    pieces == 1 ? T("fracture.whole") : pieces == 0 ? "-" : "%d");
                if (!pinned)
                    ImGui::PopStyleColor();
                if (changed)
                    each(i, static_cast<u16>(std::clamp(pieces, 1, 250)));
                Tip("fracture.pieces.row.tip");
                ImGui::TableNextColumn();
                if (pinned) {
                    if (ImGui::SmallButton(Id("fracture.pieces.auto").c_str()))
                        each(i, 0);
                    Tip("fracture.pieces.auto.tip");
                }
            }
            ImGui::TableNextColumn();
            if (ImGui::SmallButton("x")) {
                if (!targets_.Contains(i))
                    targets_.Set(i);
                remove = true;
            }
            Tip("fracture.mesh.remove.tip");
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (remove)
        RemoveTargets();
}

void FractureEditor::RemoveTargets() {
    const std::vector<u32>& rows = targets_.Items();
    for (auto row = rows.rbegin(); row != rows.rend(); ++row)
        if (*row < editing_.targets.size())
            editing_.targets.erase(editing_.targets.begin() + *row);
    targets_.Clear();
    dirty_ = true;
}

bool FractureEditor::Erase() {
    if (!targetRows_.Held() || targets_.Empty())
        return false;
    RemoveTargets();
    return true;
}

void FractureEditor::BuildBreak(edit::EditSession& session) {
    ViewerApp& app = ctx_.app;
    WorkshopState::Fracture& f = app.Edit().Workshop().fracture;
    if (!ui::Section("fracture.break", ui::Icon::Fracture))
        return;
    // How the meshes break: along drawn cells, or along planes.
    static constexpr const char* kMethods[] = {"fracture.method.fracture", "fracture.method.slices"};
    int method = editing_.method;
    if (Switch(kMethods, method)) {
        editing_.method = static_cast<u8>(method);
        // Slices begin as they always did: three planes up the meshes.
        Vector3f low, high;
        if (editing_.method != 0 && editing_.planes.empty() &&
            edit::TargetBox(session.Document(), session.ModelIndex(), editing_, low, high))
            editing_.planes = edit::SpreadPlanes(low, high, Vector3f{0, 0, 1}, 3, 0.0f, 0.0f, editing_.seed);
        dirty_ = true;
    }
    if (editing_.method != 0) {
        BuildPlanes(session);
    } else {
        // The fracture's total, on a scale that gives the low counts room.
        int total = editing_.total;
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 11.0f);
        if (ImGui::SliderInt(Id("fracture.pieces").c_str(), &total, 2, 250, "%d",
                             ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp)) {
            editing_.total = static_cast<u16>(std::clamp(total, 2, 250));
            dirty_ = true;
        }
        Tip("fracture.pieces.tip");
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
    // A plane placed by hand cuts what it crosses, however little that is.
    if (editing_.method == 0) {
        if (Percent("fracture.smallest", editing_.smallest, 0.25f))
            dirty_ = true;
        Tip("fracture.smallest.tip");
    }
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
        Vector3f low{0, 0, 0};
        Vector3f high{0, 0, 0};
        const f32 size = edit::TargetBox(session.Document(), session.ModelIndex(), editing_, low, high)
                             ? std::max((high - low).length(), 1e-3f)
                             : 100.0f;
        if (ImGui::DragFloat(Id("fracture.thickness").c_str(), &editing_.thickness, size * 5e-4f, 0.0f, 1e4f,
                             editing_.thickness <= 0.0f ? T("fracture.thickness.auto") : LengthFormat(size)))
            dirty_ = true;
        Tip("fracture.thickness.tip");
    }
}

void FractureEditor::BuildPlanes(edit::EditSession& session) {
    WorkshopState::Fracture& f = ctx_.app.Edit().Workshop().fracture;
    // The keys as bound now, not as shipped.
    NoteText(hotkeys::Expand(T("fracture.slices.note")).c_str());
    if (f.plane >= editing_.planes.size())
        f.plane = ~0u;
    f.planes.Follow(f.plane, editing_.planes.size(), f.session);
    // What the gizmo does to the picked plane.
    static constexpr const char* kTools[] = {"fracture.slices.move", "fracture.slices.rotate", "fracture.slices.scale"};
    int tool = std::min<int>(f.planeTool, 2);
    if (Switch(kTools, tool))
        f.planeTool = static_cast<u8>(tool);
    Vector3f low{0, 0, 0};
    Vector3f high{0, 0, 0};
    const bool boxed = edit::TargetBox(session.Document(), session.ModelIndex(), editing_, low, high);
    const f32 size = boxed ? std::max((high - low).length(), 1e-3f) : 1.0f;

    // The draft of these planes says which of them parted something.
    const bool drafted = f.draft && f.draft->result.ok() && f.draft->settings.planes == editing_.planes;
    bool remove = false;
    if (editing_.planes.empty()) {
        NoteText(T("fracture.slices.none"));
    } else if (ImGui::BeginTable("##fracture.slices", 4, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg)) {
        ImGui::TableSetupColumn("##pick", ImGuiTableColumnFlags_WidthStretch, 1.4f);
        ImGui::TableSetupColumn(T("fracture.slices.width"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn(T("fracture.slices.height"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn("##remove", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableHeadersRow();
        for (u32 i = 0; i < editing_.planes.size(); ++i) {
            edit::FracturePlane& plane = editing_.planes[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextRow();
            // The plane the view's gizmo holds.
            ImGui::TableNextColumn();
            char name[64];
            std::snprintf(name, sizeof(name), T("fracture.slices.name"), i + 1);
            // One that parts nothing reads in amber, and its tip says why.
            const bool idle = drafted && i < f.draft->result.planeParts.size() && f.draft->result.planeParts[i] == 0;
            if (idle)
                ImGui::PushStyleColor(ImGuiCol_Text, ui::ChromeInk(ui::kWarnAmber));
            const ImGuiIO& io = ImGui::GetIO();
            ImGui::AlignTextToFramePadding();
            if (ui::PickRow(name, f.planes.Has(i))) {
                if (!io.KeyCtrl && !io.KeyShift && f.plane == i && f.planes.Count() == 1) {
                    f.plane = ~0u; // the one picked, clicked again, is let go
                } else {
                    f.planes.Click(i, io.KeyCtrl, io.KeyShift);
                    f.plane = f.planes.Primary();
                }
            }
            if (idle)
                ImGui::PopStyleColor();
            Tip(idle ? "fracture.slices.idle.tip" : "fracture.slices.pick.tip");
            if (ImGui::BeginPopupContextItem("##planemenu")) {
                f.planes.Menu(i);
                f.plane = i;
                if (ImGui::MenuItem(T("fracture.slices.remove"), hotkeys::Label(hotkeys::Hotkey::Delete).c_str()))
                    remove = true;
                ImGui::EndPopup();
            }
            // Its two sides, whole: the plane reaches half of each from its middle.
            const auto side = [&](const char* id, const char* tip, f32& half) {
                ImGui::TableNextColumn();
                f32 whole = half * 2.0f;
                ImGui::SetNextItemWidth(-FLT_MIN);
                if (ImGui::DragFloat(id, &whole, size * 0.005f, size * 1e-4f, size * 100.0f, LengthFormat(size),
                                     ImGuiSliderFlags_AlwaysClamp)) {
                    half = std::max(whole * 0.5f, size * 5e-5f);
                    dirty_ = true;
                }
                Tip(tip);
            };
            side("##width", "fracture.slices.width.tip", plane.width);
            side("##height", "fracture.slices.height.tip", plane.height);
            ImGui::TableNextColumn();
            if (ImGui::SmallButton("x")) {
                if (!f.planes.Has(i))
                    f.planes.Click(i, false, false);
                remove = true;
            }
            Tip("fracture.slices.remove.tip");
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (remove) {
        const std::vector<u32>& rows = f.planes.Rows();
        for (auto row = rows.rbegin(); row != rows.rend(); ++row)
            editing_.planes.erase(editing_.planes.begin() + *row);
        f.plane = ~0u;
        dirty_ = true;
    }

    constexpr std::size_t kMost = 32;
    ImGui::BeginDisabled(!boxed || editing_.planes.size() >= kMost);
    if (ImGui::Button(Id("fracture.slices.add").c_str())) {
        // Beside the picked plane, like it; else across the meshes' middle.
        edit::FracturePlane plane = f.plane < editing_.planes.size()
                                        ? editing_.planes[f.plane]
                                        : edit::PlaneAcross(low, high, Vector3f{0, 0, 1});
        const auto taken = [&] {
            return std::find(editing_.planes.begin(), editing_.planes.end(), plane) != editing_.planes.end();
        };
        // Two planes in one place are one cut.
        for (u32 guard = 0; guard < 64 && taken(); ++guard)
            plane.centre = plane.centre + plane.normal * (0.08f * size);
        editing_.planes.push_back(plane);
        f.plane = static_cast<u32>(editing_.planes.size()) - 1;
        dirty_ = true;
    }
    Tip("fracture.slices.add.tip");
    ImGui::SameLine();
    if (ImGui::Button(Id("fracture.slices.spread").c_str()))
        ImGui::OpenPopup("##fracture.slices.spread");
    Tip("fracture.slices.spread.tip");
    ImGui::EndDisabled();
    if (ImGui::BeginPopup("##fracture.slices.spread")) {
        const char* axes[] = {"X", "Y", "Z"};
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.0f);
        ImGui::Combo(Id("fracture.slices.along").c_str(), &spreadAxis_, axes, 3);
        Tip("fracture.slices.along.tip");
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.0f);
        ImGui::DragInt(Id("fracture.slices.count").c_str(), &spreadCount_, 0.1f, 1, 16, "%d", ImGuiSliderFlags_AlwaysClamp);
        Tip("fracture.slices.count.tip");
        f32 jitter = spreadJitter_ * 100.0f;
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.0f);
        if (ImGui::DragFloat(Id("fracture.slices.jitter").c_str(), &jitter, 0.5f, 0.0f, 100.0f, "%.0f %%",
                             ImGuiSliderFlags_AlwaysClamp))
            spreadJitter_ = std::clamp(jitter / 100.0f, 0.0f, 1.0f);
        Tip("fracture.slices.jitter.tip");
        f32 tilt = spreadTilt_ * 57.29578f;
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.0f);
        if (ImGui::DragFloat(Id("fracture.slices.tilt").c_str(), &tilt, 0.2f, 0.0f, 30.0f, "%.0f\xC2\xB0",
                             ImGuiSliderFlags_AlwaysClamp))
            spreadTilt_ = std::clamp(tilt, 0.0f, 30.0f) / 57.29578f;
        Tip("fracture.slices.tilt.tip");
        if (ImGui::Button(Id("fracture.slices.spread.add").c_str())) {
            const Vector3f normal = spreadAxis_ == 0 ? Vector3f{1, 0, 0} : spreadAxis_ == 1 ? Vector3f{0, 1, 0} : Vector3f{0, 0, 1};
            // A draw of its own each time, so two sets do not lean alike.
            const u32 seed = editing_.seed + static_cast<u32>(editing_.planes.size()) * 7919u;
            for (const edit::FracturePlane& plane : edit::SpreadPlanes(
                     low, high, normal, static_cast<u32>(std::clamp(spreadCount_, 1, 16)), spreadJitter_, spreadTilt_, seed))
                if (editing_.planes.size() < kMost)
                    editing_.planes.push_back(plane);
            dirty_ = true;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    // The pieces keep their skin, on bones of their own.
    if (ImGui::Checkbox(Id("fracture.cut_skeleton").c_str(), &editing_.cutSkeleton))
        dirty_ = true;
    Tip("fracture.cut_skeleton.tip");
    if (!editing_.cutSkeleton)
        return;
    NoteText(T("fracture.cut_skeleton.note"));
    // A ragdoll the model has already rides the same bones: cut with them,
    // each piece has its own part of it.
    if (ownBodiesGeneration_ != session.Generation() || ownBodiesSession_ != session.Serial() ||
        ownBodiesTargets_ != editing_.targets) {
        ownBodiesGeneration_ = session.Generation();
        ownBodiesSession_ = session.Serial();
        ownBodiesTargets_ = editing_.targets;
        ownBodies_ = edit::BodiesOnTargets(session.Document(), session.ModelIndex(), editing_);
    }
    if (ownBodies_ == 0)
        return;
    if (ImGui::Checkbox(Id("fracture.cut_ragdoll").c_str(), &editing_.cutRagdoll))
        dirty_ = true;
    Tip("fracture.cut_ragdoll.tip");
    // What the draft made of it.
    if (editing_.cutRagdoll && f.draft && f.draft->result.ok() && f.draft->settings.cutRagdoll &&
        !f.draft->made.parts.empty()) {
        char made[192];
        i18n::Format(made, sizeof(made), "fracture.cut_ragdoll.made",
                     static_cast<unsigned>(f.draft->made.parts.size()),
                     static_cast<unsigned>(f.draft->made.joints.size()),
                     static_cast<unsigned>(f.draft->made.severed));
        NoteText(made);
    }
}

void FractureEditor::BuildFilling(edit::EditSession& session) {
    if (!ui::Section("fracture.filling", ui::Icon::Material, false))
        return;
    const WorkshopState::Fracture& f = ctx_.app.Edit().Workshop().fracture;
    const wem::Document& document = session.Document();
    const wem::Model& model = document.models[session.ModelIndex()];
    const std::string same = T("fracture.filling.same");
    const std::string copy = T("fracture.filling.new.copy");
    const std::string over = T("fracture.filling.new.texture");
    std::string shown = same;
    if (editing_.filling == 1)
        shown = copy;
    else if (editing_.filling == 2)
        shown = over + (editing_.fillingTexture < document.textures.size()
                            ? ": " + TextureLabel(document.textures[editing_.fillingTexture])
                            : std::string());
    else if (editing_.inside < model.materialSlots.size())
        shown = model.materialSlots[editing_.inside];
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 11.0f);
    if (ImGui::BeginCombo(Id("fracture.filling").c_str(), shown.c_str())) {
        if (ImGui::Selectable(same.c_str(), editing_.filling == 0 && editing_.inside == wem::kInvalidIndex)) {
            editing_.filling = 0;
            editing_.inside = wem::kInvalidIndex;
            dirty_ = true;
        }
        for (u32 s = 0; s < model.materialSlots.size(); ++s) {
            ImGui::PushID(static_cast<int>(s));
            if (ImGui::Selectable(model.materialSlots[s].c_str(), editing_.filling == 0 && editing_.inside == s)) {
                editing_.filling = 0;
                editing_.inside = s;
                dirty_ = true;
            }
            ImGui::PopID();
        }
        ImGui::Separator();
        // A material of its own, made with the fracture: one square by default.
        if (ImGui::Selectable(copy.c_str(), editing_.filling == 1)) {
            editing_.filling = 1;
            editing_.inside = wem::kInvalidIndex;
            editing_.fillingUvs = 1;
            dirty_ = true;
        }
        Tip("fracture.filling.new.copy.tip");
        // Over a texture: Warcraft III's and StarCraft's sets make a material that
        // way (`MaterialGame::append`).
        const wem::Game game = wem::GameOf(document.defaultProfile);
        if ((game == wem::Game::Warcraft || game == wem::Game::StarCraft) && ImGui::BeginMenu(over.c_str())) {
            for (u32 t = 0; t < document.textures.size(); ++t) {
                if (document.textures[t].path.empty())
                    continue;
                ImGui::PushID(static_cast<int>(t));
                if (ImGui::MenuItem(TextureLabel(document.textures[t]).c_str(), nullptr,
                                    editing_.filling == 2 && editing_.fillingTexture == t)) {
                    editing_.filling = 2;
                    editing_.fillingTexture = t;
                    editing_.inside = wem::kInvalidIndex;
                    editing_.fillingUvs = 1;
                    dirty_ = true;
                }
                ImGui::PopID();
            }
            ImGui::EndMenu();
        }
        ImGui::EndCombo();
    }
    Tip("fracture.filling.tip");
    // Laid over the outside's own UVs, one square would cover them.
    const bool own = editing_.filling != 0 || editing_.inside != wem::kInvalidIndex;
    const char* layouts[] = {T("fracture.filling.uvs.tiled"), T("fracture.filling.uvs.square")};
    int layout = own ? editing_.fillingUvs : 0;
    ImGui::BeginDisabled(!own);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
    if (ImGui::Combo(Id("fracture.filling.uvs").c_str(), &layout, layouts, 2)) {
        editing_.fillingUvs = static_cast<u8>(layout);
        dirty_ = true;
    }
    ImGui::EndDisabled();
    Tip(own ? "fracture.filling.uvs.tip" : "fracture.filling.uvs.same.tip");
    ImGui::SameLine();
    if (layout == 0) {
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 4.0f);
        if (ImGui::DragFloat(Id("fracture.uv_scale").c_str(), &editing_.uvScale, 0.01f, 0.05f, 20.0f, "%.2f"))
            dirty_ = true;
        Tip("fracture.uv_scale.tip");
        return;
    }
    static constexpr u32 kSizes[] = {256, 512, 1024, 2048, 4096};
    char size[16];
    std::snprintf(size, sizeof(size), "%u", editing_.mapSize);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.0f);
    if (ImGui::BeginCombo(Id("fracture.filling.map").c_str(), size)) {
        for (const u32 option : kSizes) {
            std::snprintf(size, sizeof(size), "%u", option);
            if (ImGui::Selectable(size, editing_.mapSize == option)) {
                editing_.mapSize = option;
                dirty_ = true;
            }
        }
        ImGui::EndCombo();
    }
    Tip("fracture.filling.map.tip");
    // How much texture a unit gets: many pieces are a large filling.
    if (f.draft && f.draft->result.ok() && f.draft->result.fillingIslands > 0) {
        char line[160];
        i18n::Format(line, sizeof(line), "fracture.filling.readout", f.draft->result.fillingIslands,
                     static_cast<double>(f.draft->result.fillingDensity *
                                         static_cast<f32>(f.draft->spec.mapSize)),
                     f.draft->spec.mapSize);
        NoteText(line);
    }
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
        i18n::Format(count, sizeof(count), "fracture.stays.count",
                     static_cast<unsigned>(f.draft->statics.size()) - fixed, fixed);
        label = label + "   " + count;
    }
    ImGui::BeginDisabled(!ready);
    const bool open = ui::Section("fracture.stays", ui::Icon::Pin, false, label.c_str());
    ImGui::EndDisabled();
    if (!open || !ready)
        return;

    if (f.picking) {
        if (ImGui::Button(Id("fracture.pick.pieces.here").c_str()))
            f.picking = false;
        KeyTip("fracture.pick.pieces.tip", hotkeys::Hotkey::FracturePickPieces);
    }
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

void FractureEditor::BuildWhen(edit::EditSession& session) {
    const wem::Document& document = session.Document();
    const u32 owner = session.ModelIndex();
    if (!ui::Section("fracture.when", ui::Icon::Animation))
        return;
    // The clip, and the time in it.
    u32 death = wem::kInvalidIndex;
    for (u32 c = 0; c < document.clips.size() && death == wem::kInvalidIndex; ++c)
        if (document.clips[c].model == owner && wem::IsDeathClipName(document.clips[c].name))
            death = c;
    const bool chosen = editing_.clip < document.clips.size() && document.clips[editing_.clip].model == owner;
    const std::string automatic = T("fracture.blast.clip.auto");
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9.0f);
    std::vector<u32> clips;
    for (u32 c = 0; c < document.clips.size(); ++c)
        if (document.clips[c].model == owner)
            clips.push_back(c);
    if (ui::SearchCombo combo(Id("fracture.blast.clip").c_str(),
                              chosen ? document.clips[editing_.clip].name.c_str() : automatic.c_str(), clips.size());
        combo) {
        if (combo.Row(automatic.c_str(), !chosen)) {
            editing_.clip = wem::kInvalidIndex;
            dirty_ = true;
        }
        dirty_ |= ui::AnimationRows(combo, document, clips, editing_.clip);
    }
    Tip("fracture.blast.clip.tip");
    const u32 clip = chosen ? editing_.clip : death;
    // Timelines start at 0: the start is never before the clip. A slider over
    // the whole clip, so where in it reads at a glance.
    const f32 end = clip != wem::kInvalidIndex ? std::max(document.clips[clip].duration, 0.0f) : 3.0f;
    ImGui::SameLine();
    const f32 label = ImGui::CalcTextSize(T("fracture.blast.at")).x + ImGui::GetStyle().ItemInnerSpacing.x;
    ImGui::SetNextItemWidth(std::max(ImGui::GetContentRegionAvail().x - label, ImGui::GetFontSize() * 5.0f));
    if (ImGui::SliderFloat(Id("fracture.blast.at").c_str(), &editing_.at, 0.0f, end, "%.2f s",
                           ImGuiSliderFlags_AlwaysClamp))
        dirty_ = true;
    Tip("fracture.blast.at.tip");
    if (clip == wem::kInvalidIndex)
        NoteText(T("fracture.blast.clip.added"));

    // How fast the pieces fly once they let go. A game that runs its own
    // physics plays them at its own pace.
    if (!wem::Profile(document.defaultProfile).physics.switches) {
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9.0f);
        if (ImGui::SliderFloat(Id("fracture.time_scale").c_str(), &editing_.timeScale, edit::kFractureTimeScaleMin,
                               edit::kFractureTimeScaleMax, "%.2fx",
                               ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_Logarithmic))
            dirty_ = true;
        Tip("fracture.time_scale.tip");
        if (editing_.timeScale != 1.0f) {
            ImGui::SameLine();
            if (ImGui::Button(Id("fracture.time_scale.reset").c_str())) {
                editing_.timeScale = 1.0f;
                dirty_ = true;
            }
            Tip("fracture.time_scale.reset.tip");
        }
    }

    // What draws until then, and in every other clip: the whole mesh, which
    // the pieces take the place of, or the pieces riding a bone each. Only
    // where the game's file can say so.
    if (edit::GatesWritten(document)) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(T("fracture.before"));
        ImGui::SameLine();
        static constexpr const char* kBefore[] = {"fracture.before.auto", "fracture.before.whole",
                                                  "fracture.before.pieces"};
        int before = static_cast<int>(editing_.before);
        if (Switch(kBefore, before)) {
            editing_.before = static_cast<edit::FractureBefore>(before);
            dirty_ = true;
        }
        if (editing_.before == edit::FractureBefore::Auto && !editing_.targets.empty())
            NoteText(T(edit::WholeBefore(document, owner, editing_) ? "fracture.before.note.whole"
                                                               : "fracture.before.note.pieces"));
    }
}

void FractureEditor::BuildStart(edit::EditSession& session) {
    ViewerApp& app = ctx_.app;
    WorkshopState::Fracture& f = app.Edit().Workshop().fracture;
    const wem::Document& document = session.Document();
    const u32 owner = session.ModelIndex();
    // Open is shown: the view draws the start while the section is open.
    ImGui::SetNextItemOpen(f.blastShown);
    f.blastShown = ui::Section("fracture.start", ui::Icon::Blast, false);
    if (!f.blastShown)
        return;
    using edit::FracturePush;
    using edit::FractureRelease;

    // The quick starts: a push, a release and its time, and how loose the
    // pieces sit, together (NEXT §4.2). With no push, pieces that lock
    // together stand: the two that fall by gravity alone loosen them.
    struct Quick {
        const char* key;
        FracturePush push;
        FractureRelease release;
        f32 over;
        f32 loosen;
    };
    static constexpr Quick kQuick[] = {
        {"fracture.quick.explosion", FracturePush::Blast, FractureRelease::AllAtOnce, 0.0f, 0.0f},
        {"fracture.quick.collapse", FracturePush::None, FractureRelease::BottomUp, 1.0f, 0.2f},
        {"fracture.quick.implosion", FracturePush::Implode, FractureRelease::Outward, 0.5f, 0.0f},
        {"fracture.quick.crumble", FracturePush::None, FractureRelease::TopDown, 2.0f, 0.2f},
    };
    const f32 right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    bool first = true;
    for (const Quick& quick : kQuick) {
        const f32 width = ImGui::CalcTextSize(T(quick.key)).x + ImGui::GetStyle().FramePadding.x * 2.0f;
        if (!first && ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + width <= right)
            ImGui::SameLine();
        first = false;
        const bool staggered = quick.release != FractureRelease::AllAtOnce;
        const bool lit = editing_.push == quick.push && editing_.release == quick.release &&
                         editing_.loosen == quick.loosen && (!staggered || editing_.over == quick.over);
        if (lit)
            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        if (ImGui::Button(Id(quick.key).c_str())) {
            editing_.push = quick.push;
            editing_.release = quick.release;
            editing_.loosen = quick.loosen;
            if (staggered)
                editing_.over = quick.over;
            dirty_ = true;
        }
        if (lit)
            ImGui::PopStyleColor();
        Tip((std::string(quick.key) + ".tip").c_str());
    }

    bool decay = false;
    for (const wem::Clip& c : document.clips)
        decay = decay || (c.model == owner && wem::IsDecayClipName(c.name));

    // The push: out from the centre, in toward it, or gravity alone.
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(T("fracture.push"));
    ImGui::SameLine();
    static constexpr const char* kPushes[] = {"fracture.push.blast", "fracture.push.implode", "fracture.push.none"};
    int push = static_cast<int>(editing_.push);
    if (Switch(kPushes, push)) {
        editing_.push = static_cast<FracturePush>(push);
        dirty_ = true;
    }
    if (editing_.push != FracturePush::None) {
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.0f);
        if (ImGui::DragFloat(Id("fracture.blast.strength").c_str(), &editing_.strength, 0.1f, 0.0f, 1000.0f, "%.1f g",
                             ImGuiSliderFlags_AlwaysClamp))
            dirty_ = true;
        Tip("fracture.blast.strength.tip");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.0f);
        if (ImGui::DragFloat(Id("fracture.blast.length").c_str(), &editing_.length, 0.005f, 0.01f, 2.0f, "%.2f s",
                             ImGuiSliderFlags_AlwaysClamp))
            dirty_ = true;
        Tip("fracture.blast.length.tip");
    }

    // The release: when each piece lets go.
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(T("fracture.release"));
    ImGui::SameLine();
    const char* releases[] = {T("fracture.release.all"), T("fracture.release.bottom_up"),
                              T("fracture.release.top_down"), T("fracture.release.outward")};
    int release = static_cast<int>(editing_.release);
    // As wide as its longest choice: German's is twice English's.
    f32 widest = 0.0f;
    for (const char* text : releases)
        widest = std::max(widest, ImGui::CalcTextSize(text).x);
    ImGui::SetNextItemWidth(widest + ImGui::GetFrameHeight() + ImGui::GetStyle().FramePadding.x * 2.0f);
    if (ImGui::Combo("##fracture.release", &release, releases, 4)) {
        editing_.release = static_cast<FractureRelease>(release);
        if (editing_.release != FractureRelease::AllAtOnce && !(editing_.over > 0.0f))
            editing_.over = 1.0f;
        dirty_ = true;
    }
    Tip("fracture.release.tip");
    if (editing_.release != FractureRelease::AllAtOnce) {
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.0f);
        if (ImGui::DragFloat(Id("fracture.release.over").c_str(), &editing_.over, 0.01f, 0.05f, 10.0f, "%.2f s",
                             ImGuiSliderFlags_AlwaysClamp))
            dirty_ = true;
        Tip("fracture.release.over.tip");
    }

    // The centre and its reach, while something reads them.
    if (editing_.UsesCentre()) {
        // The key as bound now, not as shipped. With no push it is only a place.
        NoteText(hotkeys::Expand(T(editing_.push != FracturePush::None ? "fracture.blast.note" : "fracture.centre.note"))
                 .c_str());
        Vector3f centre{0, 0, 0};
        f32 radius = 0.0f;
        const bool placed = edit::BlastOf(document, owner, editing_, f.draft.get(), centre, radius);
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.0f);
        ImGui::BeginDisabled(!placed);
        if (ImGui::DragFloat(Id("fracture.blast.radius").c_str(), &radius, std::max(radius * 0.005f, 1e-4f), 0.001f,
                             1e6f, LengthFormat(radius), ImGuiSliderFlags_AlwaysClamp)) {
            editing_.blastSet = true;
            editing_.blastCentre = centre;
            editing_.blastRadius = radius;
            dirty_ = true;
        }
        Tip("fracture.blast.radius.tip");
        ImGui::SameLine();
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
    }

    if (decay) {
        if (ImGui::Checkbox(Id("fracture.decay_follows").c_str(), &editing_.decayFollows))
            dirty_ = true;
        Tip("fracture.decay_follows.tip");
    }
}

void FractureEditor::BuildBodies() {
    if (!ui::Section("fracture.physics", ui::Icon::Physics, false))
        return;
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
    if (Percent("fracture.loosen", editing_.loosen, 0.4f))
        dirty_ = true;
    Tip("fracture.loosen.tip");
}

void FractureEditor::BuildSimulate() {
    ViewerApp& app = ctx_.app;
    WorkshopState::Fracture& f = app.Edit().Workshop().fracture;
    const bool ready = f.draft && f.draft->result.ok() && f.draft->made.clip < f.draft->document.clips.size();
    // Open is simulating: the view plays the recording while it is.
    ImGui::BeginDisabled(!ready);
    ImGui::SetNextItemOpen(f.simulate && ready);
    const bool open = ui::Section("fracture.simulate", ui::Icon::Play, false);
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
            NoteText(T("fracture.sim.recording"));
        } else if (f.recording && !f.recording->error.empty()) {
            std::snprintf(line, sizeof(line), T("fracture.sim.failed"), f.recording->error.c_str());
            ui::Warn(ui::kWarnAmber, line);
        } else if (f.recording) {
            const edit::FractureReadout& r = f.readout;
            if (r.settledAt >= 0.0f) {
                std::snprintf(line, sizeof(line), T("fracture.sim.settled"), static_cast<double>(r.settledAt));
                NoteText(line);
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
                NoteText(line);
            }
        }
    }
}

} // namespace whiteout::flakes

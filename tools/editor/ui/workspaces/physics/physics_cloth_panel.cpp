#include "ui/text_layout.h"
#include "ui/workspaces/physics/physics_cloth_panel.h"

#include "app/viewer_app.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/element_selection.h"
#include "edit/physics_create.h"
#include "edit/physics_edits.h"
#include "edit/physics_modes.h"
#include "edit/physics_problems.h"
#include "edit/physics_select.h"
#include "imgui_palette.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "number_fields.h"
#include "ui/hotkeys.h"
#include "ui/select_glyphs.h"
#include "ui/services/physics_cloth_tool.h"
#include "ui/ui_context.h"
#include "ui/widgets.h"
#include "ui/workspaces/physics/physics_create_tool.h"
#include "ui/workspaces/physics/physics_inspector.h"
#include "ui/workspaces/physics/physics_overlay.h"
#include "ui/workspaces/physics/physics_ribbon.h"
#include "ui/workspaces/physics/physics_widgets.h"

#include <imgui.h>
#include <imgui_stdlib.h>
#include <whiteout/models/wem/physics/materials.h>

#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

using physics_ui::T;
using physics_ui::Id;
using physics_ui::Note;
using physics_ui::NodeName;
using physics_ui::Contains;
using physics_ui::CageKindKey;
using physics_ui::BoneChecklist;
using physics_ui::GlyphButton;
using physics_ui::TipOrRefusal;
using physics_ui::EnumCombo;

using Kind = edit::PhysicsPick::Kind;
using Step = edit::ClothStep;
using Part = PhysicsInspector::ClothPart;

constexpr const char* kMiddot = " \xC2\xB7 ";

struct StepRow {
    Step step;
    const char* key;
};
constexpr StepRow kSteps[] = {
    {Step::Faces, "physics.cloth.step.faces"},
    {Step::Hang, "physics.cloth.step.hang"},
    {Step::Collide, "physics.cloth.step.collide"},
    {Step::Feel, "physics.cloth.step.feel"},
};

void Tip(const char* key) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ui::Tooltip(hotkeys::Expand(T(key)).c_str());
}

std::string Formatted(const char* key, int a, int b = 0) {
    char text[192];
    std::snprintf(text, sizeof text, T(key), a, b);
    return text;
}

std::string ClothName(const wem::Cloth& cloth) {
    if (cloth.recipe)
        return cloth.recipe->name;
    char text[96];
    i18n::Format(text, sizeof text, "physics.section_name", static_cast<int>(cloth.cage.mesh),
                 static_cast<int>(cloth.cage.section));
    return text;
}

std::string PresetName(const wem::Cloth& cloth) {
    const std::optional<u32> preset = wem::MatchClothPreset(cloth);
    return preset ? T(("physics.cloth.preset." + std::string(wem::Sc2ClothPresets()[*preset].name)).c_str())
                  : T("physics.cloth.preset.custom");
}

/// A collider's shape as the Draw row names it: a capsule of no length is a
/// sphere.
edit::ColliderShape ShapeOf(const wem::ClothCollider& collider) {
    if (collider.kind == wem::ClothColliderKind::Plane)
        return edit::ColliderShape::Plane;
    return collider.length <= 0.0f ? edit::ColliderShape::Sphere : edit::ColliderShape::Capsule;
}

} // namespace

PhysicsClothPanel::PhysicsClothPanel(UiContext& ctx, PhysicsOverlay& overlay, PhysicsRibbon& ribbon,
                                     PhysicsInspector& inspector)
    : ctx_(ctx), overlay_(overlay), ribbon_(ribbon), inspector_(inspector) {}

u32 PhysicsClothPanel::CurrentCloth(edit::EditSession& session) {
    const wem::PhysicsSet& physics = session.Document().models[session.ModelIndex()].physics;
    const edit::PhysicsPick* primary = session.PhysicsPicks().Primary();
    if (primary != nullptr && primary->kind == Kind::Cloth && physics.cloth(primary->id) != nullptr)
        current_ = primary->id;
    else if (primary == nullptr || primary->kind != Kind::Collider)
        current_ = 0;
    if (current_ != 0 && physics.cloth(current_) == nullptr)
        current_ = 0;
    if (current_ == 0 && physics.cloths.size() == 1)
        current_ = physics.cloths.front().id;
    return current_;
}

const edit::ClothCounts& PhysicsClothPanel::CountsOf(edit::EditSession& session, u32 cloth) {
    if (countsSession_ != session.Serial() || countsGeneration_ != session.Generation()) {
        countsSession_ = session.Serial();
        countsGeneration_ = session.Generation();
        counts_.clear();
    }
    for (const auto& [id, counts] : counts_)
        if (id == cloth)
            return counts;
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const wem::Cloth* record = model.physics.cloth(cloth);
    counts_.push_back({cloth, record ? edit::ClothCountsOf(model, *record) : edit::ClothCounts{}});
    return counts_.back().second;
}

void PhysicsClothPanel::Build(edit::EditSession& session) {
    edit::PhysicsViewOptions& view = session.PhysicsView();
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const u32 cloth = CurrentCloth(session);
    // Cloth opened anew opens its step (§6.3): Faces, armed, with no cloth.
    const int frame = ImGui::GetFrameCount();
    if (drawnFrame_ != frame - 1 || drawnSession_ != session.Serial())
        OpenStep(session, edit::StepOnEntry(model, model.physics.cloth(cloth), view.clothStep));
    drawnFrame_ = frame;
    drawnSession_ = session.Serial();
    // *Choose faces*, however it was armed, is Faces open.
    if (view.chooseFaces && view.clothStep != Step::Faces)
        OpenStep(session, Step::Faces);
    ImGui::Spacing();
    BuildLists(session);
    BuildSteps(session, cloth);
    const edit::PhysicsPick* primary = session.PhysicsPicks().Primary();
    if (primary != nullptr && primary->kind == Kind::Collider) {
        ImGui::Separator();
        inspector_.BuildInspector(session);
    }
    inspector_.BuildGameLine(session);
    inspector_.BuildProblems(session, edit::ProblemArea::Cloth);
}

void PhysicsClothPanel::OpenStep(edit::EditSession& session, edit::ClothStep step) {
    edit::PhysicsViewOptions& view = session.PhysicsView();
    // With no cloth Faces is the only step.
    if (step != Step::Faces && session.Document().models[session.ModelIndex()].physics.cloths.empty())
        return;
    view.clothStep = step;
    // What the last step armed goes down; a brush stays through Hang, Collide
    // and Feel (§6.4).
    if (step != Step::Faces) {
        if (view.chooseFaces) {
            view.chooseFaces = false;
            view.clothFaces = 0;
            overlay_.Faces().Cancel();
        }
        view.byBone = false;
    }
    if (step != Step::Collide) {
        view.fitOnClick = view.fromBodies = false;
        if (overlay_.Create().ArmedMode() == PhysicsCreateTool::Mode::Collider)
            overlay_.Create().Disarm();
    }
    // Faces is the tool it holds: open, it is armed -- on the picked cloth's
    // faces when it was made here (W8), else for a new one.
    if (step == Step::Faces) {
        view.brush = edit::PhysicsViewOptions::Brush::None;
        if (!view.chooseFaces) {
            if (edit::ClothFacesOnOpen(session.Document().models[session.ModelIndex()], session.PhysicsPicks()) != 0)
                ribbon_.ClothFaces();
            else
                ribbon_.ChooseFaces();
        }
    }
}

void PhysicsClothPanel::NewCloth(edit::EditSession& session) {
    session.PhysicsPicks().Clear();
    current_ = 0;
    edit::PhysicsViewOptions& view = session.PhysicsView();
    // *Faces…* for a cloth given up: the faces chosen are a new cloth's.
    if (view.clothFaces != 0) {
        view.clothFaces = 0;
        overlay_.Faces().Command(session, edit::ElementCommand::None);
    }
    OpenStep(session, Step::Faces);
}

void PhysicsClothPanel::Leave(edit::EditSession& session) {
    edit::PhysicsViewOptions& view = session.PhysicsView();
    view.byBone = view.fitOnClick = view.fromBodies = false;
    view.brush = edit::PhysicsViewOptions::Brush::None;
    if (overlay_.Create().ArmedMode() == PhysicsCreateTool::Mode::Collider)
        overlay_.Create().Disarm();
    renaming_ = 0;
}

// ---- The lists (§6.2) --------------------------------------------------------

void PhysicsClothPanel::BuildLists(edit::EditSession& session) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    edit::PhysicsSelection& picks = session.PhysicsPicks();
    const edit::PhysicsPick* primary = picks.Primary();
    // A row's verbs change the lists: they run once the rows are drawn.
    std::function<void()> deferred;
    ImGui::SeparatorText(T("physics.cloth.list.cloths"));
    if (model.physics.cloths.empty())
        Note("physics.cloth.list.none");
    for (const wem::Cloth& cloth : model.physics.cloths) {
        const u32 id = cloth.id;
        ImGui::PushID(static_cast<int>(id));
        // *Active*: whether the cloth draws its simulation.
        bool active = cloth.active;
        if (ImGui::Checkbox("##active", &active))
            deferred = [&session, &model, id, active] {
                if (const wem::Cloth* record = model.physics.cloth(id)) {
                    wem::Cloth changed = *record;
                    changed.active = active;
                    session.Commit(edit::SetCloth(session.Document(), session.ModelIndex(), changed));
                }
            };
        if (ImGui::IsItemHovered())
            ui::Tooltip(T("physics.cloth.active.tip"));
        ImGui::SameLine();
        if (renaming_ == id) {
            // Rename: Enter keeps it, a click away or Esc leaves it as it was.
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (!renameFocused_) {
                ImGui::SetKeyboardFocusHere();
                renameFocused_ = true;
            }
            if (ImGui::InputText("##rename", &renameText_, ImGuiInputTextFlags_EnterReturnsTrue)) {
                const std::string name = renameText_;
                deferred = [&session, id, name] {
                    session.Commit(edit::RenameCloth(session.Document(), session.ModelIndex(), id, name));
                };
                renaming_ = 0;
            } else if (ImGui::IsItemDeactivated()) {
                renaming_ = 0;
            }
            ImGui::PopID();
            continue;
        }
        std::string label = ClothName(cloth) + "  " +
                            Formatted("physics.cloth.list.particles", static_cast<int>(CountsOf(session, id).particles)) +
                            kMiddot + PresetName(cloth);
        if (!cloth.recipe)
            label += kMiddot + std::string(T("physics.cloth.list.from_file"));
        // Where animations key *Active*, in how many: a click opens Simulate on
        // the first, the cloth picked for its lane there.
        const std::vector<u32> keyed = edit::ClipsKeyingActive(session.Document(), session.ModelIndex(), id);
        const std::string keyedText =
            keyed.empty() ? std::string() : Formatted("physics.cloth.list.keyed", static_cast<int>(keyed.size()));
        const ImGuiStyle& style = ImGui::GetStyle();
        const f32 more = ImGui::GetFrameHeight();
        const f32 keyedWidth =
            keyed.empty() ? 0.0f : ImGui::CalcTextSize(keyedText.c_str()).x + style.FramePadding.x * 2.0f + style.ItemSpacing.x;
        const f32 width = ImGui::GetContentRegionAvail().x - more - style.ItemSpacing.x - keyedWidth;
        const bool picked = primary != nullptr && primary->kind == Kind::Cloth && primary->id == id;
        if (ui::PickRow(label.c_str(), picked || current_ == id, ImGuiSelectableFlags_AllowOverlap,
                        ImVec2(width, 0.0f)))
            picks.Set({Kind::Cloth, id});
        if (!cloth.recipe && ImGui::IsItemHovered())
            ui::Tooltip(T("physics.cloth.imported_note"));
        if (!keyed.empty()) {
            ImGui::SameLine();
            if (ImGui::SmallButton((keyedText + "##keyed").c_str()))
                deferred = [this, &picks, id, clip = keyed.front()] {
                    picks.Set({Kind::Cloth, id});
                    ctx_.app.Edit().SetPhysicsMode(edit::PhysicsMode::Simulate);
                    ctx_.app.Edit().SetSimulateClip(clip);
                };
            if (ImGui::IsItemHovered())
                ui::Tooltip(T("physics.cloth.list.keyed.tip"));
        }
        // The row's menu: Rename, Faces…, Remake, Delete.
        ImGui::SameLine();
        if (ImGui::Button("\xE2\x80\xA6##rowmenu", ImVec2(more, 0.0f)))
            ImGui::OpenPopup("##row");
        if (ImGui::BeginPopup("##row")) {
            const edit::ClothRows rows = edit::ClothRowsOf(cloth);
            const std::string name = ClothName(cloth);
            if (ImGui::MenuItem(Id("physics.cloth.rename").c_str(), nullptr, false, rows.rename)) {
                renaming_ = id;
                renameText_ = name;
                renameFocused_ = false;
            }
            if (ImGui::MenuItem(Id("physics.cloth.faces").c_str(), nullptr, false, rows.update))
                deferred = [this, &session, &picks, id] {
                    picks.Set({Kind::Cloth, id});
                    ribbon_.ClothFaces();
                    OpenStep(session, Step::Faces);
                };
            if (ImGui::MenuItem(Id("physics.cloth.remake").c_str(), nullptr, false, rows.remake))
                deferred = [this, &picks, id] {
                    picks.Set({Kind::Cloth, id});
                    ribbon_.RemakeCloth();
                };
            if (ImGui::MenuItem(Id("physics.cloth.delete").c_str()))
                deferred = [this, &picks, id] {
                    picks.Set({Kind::Cloth, id});
                    ribbon_.DeleteCloth();
                };
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }
    if (ImGui::Button(Id("physics.cloth.new").c_str(), ImVec2(-FLT_MIN, 0.0f)))
        deferred = [this, &session] { NewCloth(session); };
    Tip("physics.cloth.new.tip");

    // The colliders, each with the cloths that use it.
    if (!model.physics.colliders.empty()) {
        ImGui::SeparatorText(T("physics.cloth.list.colliders"));
        const bool sc2 = !wem::IsWc3(session.Profile());
        for (const wem::ClothCollider& collider : model.physics.colliders) {
            std::string users;
            for (const wem::Cloth& cloth : model.physics.cloths)
                if (Contains(cloth.colliders, collider.id))
                    users += (users.empty() ? "" : ", ") + ClothName(cloth);
            // Under StarCraft II one no cloth uses still ships: a rider's cape
            // drapes over a mount's by it.
            if (users.empty())
                users = T(sc2 ? "physics.cloth.list.offered" : "physics.cloth.list.unused");
            const std::string label = NodeName(model.nodes, collider.node) + kMiddot +
                                      T(edit::ColliderShapeKey(ShapeOf(collider))) + kMiddot + users + "##collider" +
                                      std::to_string(collider.id);
            const bool picked = primary != nullptr && primary->kind == Kind::Collider && primary->id == collider.id;
            if (ImGui::Selectable(label.c_str(), picked))
                picks.Set({Kind::Collider, collider.id});
        }
    }
    if (deferred)
        deferred();
}

// ---- The steps (§6.3) --------------------------------------------------------

std::string PhysicsClothPanel::Summary(edit::EditSession& session, edit::ClothStep step, u32 cloth) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const wem::Cloth* record = model.physics.cloth(cloth);
    if (record == nullptr)
        return {};
    const edit::ClothCounts& counts = CountsOf(session, cloth);
    switch (step) {
    case Step::Faces:
        return Formatted("physics.cloth.step.faces_said", static_cast<int>(counts.faces));
    case Step::Hang: {
        std::string said =
            Formatted("physics.cloth.step.hang_said", static_cast<int>(counts.pinned),
                      static_cast<int>(counts.particles));
        if (counts.hangsFrom < model.nodes.size()) {
            char text[192];
            std::snprintf(text, sizeof text, T("physics.cloth.step.hangs_from"),
                          NodeName(model.nodes, counts.hangsFrom).c_str());
            said += kMiddot + std::string(text);
        }
        return said;
    }
    case Step::Collide:
        return Formatted("physics.cloth.step.collide_said", static_cast<int>(record->colliders.size()));
    default:
        return PresetName(*record);
    }
}

void PhysicsClothPanel::BuildSteps(edit::EditSession& session, u32 cloth) {
    edit::PhysicsViewOptions& view = session.PhysicsView();
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const bool any = !model.physics.cloths.empty();
    ImGui::Spacing();
    for (u32 i = 0; i < std::size(kSteps); ++i) {
        const StepRow& row = kSteps[i];
        // With no cloth Faces is the only step.
        if (!any && row.step != Step::Faces)
            continue;
        // One open at a time, by a click on its header or its key; a click on
        // the open one leaves it open.
        const bool open = view.clothStep == row.step;
        std::string label = std::to_string(i + 1) + "  " + T(row.key);
        if (!open)
            if (const std::string said = Summary(session, row.step, cloth); !said.empty())
                label += "   " + said;
        label += "###clothstep" + std::to_string(i);
        ImGui::SetNextItemOpen(open, ImGuiCond_Always);
        if (ImGui::CollapsingHeader(label.c_str()) != open && !open)
            OpenStep(session, row.step);
        if (ImGui::IsItemHovered())
            ui::Tooltip(hotkeys::Expand(T((std::string(row.key) + ".tip").c_str())).c_str());
        if (!open)
            continue;
        ImGui::PushID(static_cast<int>(i));
        switch (row.step) {
        case Step::Faces:
            BuildFaces(session);
            break;
        case Step::Hang:
            BuildBrushes(session);
            if (cloth != 0)
                inspector_.BuildClothPart(session, cloth, Part::Hang);
            else
                Note("physics.cloth.step.no_cloth");
            break;
        case Step::Collide:
            if (cloth != 0)
                inspector_.BuildClothPart(session, cloth, Part::Collide);
            BuildCollideTools(session);
            break;
        default:
            if (cloth != 0)
                inspector_.BuildClothPart(session, cloth, Part::Feel);
            else
                Note("physics.cloth.step.no_cloth");
            break;
        }
        ImGui::PopID();
        ImGui::Spacing();
    }
    // *Simulation mesh*, folded under the four: Auto is right for most cloths.
    if (const wem::Cloth* record = model.physics.cloth(cloth); record != nullptr && record->recipe) {
        const std::string label = std::string(T("physics.cloth.step.mesh")) + "   " + T(CageKindKey(record->recipe->cage)) +
                                  ", " +
                                  Formatted("physics.cloth.list.particles",
                                            static_cast<int>(CountsOf(session, cloth).particles)) +
                                  "###clothmesh";
        if (ImGui::CollapsingHeader(label.c_str()))
            inspector_.BuildClothPart(session, cloth, Part::Mesh);
    }
}

void PhysicsClothPanel::BuildFaces(edit::EditSession& session) {
    edit::PhysicsViewOptions& view = session.PhysicsView();
    ClothFaceTool& faces = overlay_.Faces();
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const ImGuiStyle& style = ImGui::GetStyle();
    const f32 full = ImGui::GetContentRegionAvail().x;
    const auto arm = [&] {
        if (!view.chooseFaces)
            ribbon_.ChooseFaces();
    };

    if (GlyphButton(Id(view.clothFaces != 0 ? "physics.cloth.choose_for" : "physics.cloth.choose").c_str(),
                    ui::Icon::PickFace, view.chooseFaces, ImVec2(full, 0.0f)))
        ribbon_.ChooseFaces();
    Tip("physics.cloth.choose.tip");
    // The ways to choose (§4.2): the Mesh workspace's, and a bone's.
    const f32 third = (full - style.ItemSpacing.x * 2.0f) / 3.0f;
    if (GlyphButton(Id("physics.cloth.by_bone").c_str(), ui::Icon::ByBone, view.byBone, ImVec2(third, 0.0f))) {
        arm();
        view.byBone = !view.byBone;
    }
    Tip("physics.cloth.by_bone.tip");
    ImGui::SameLine();
    if (GlyphButton(Id("physics.cloth.brush").c_str(), ui::Icon::RegionBrush, view.faceBrush, ImVec2(third, 0.0f))) {
        arm();
        view.faceBrush = !view.faceBrush;
    }
    Tip("physics.cloth.brush.tip");
    // The selection's own glyphs (select_glyphs.h), the Through the Mesh
    // workspace's levels share; no key runs them here.
    using V = ui::SelectVerb;
    constexpr hotkeys::Hotkey kNoKeys = hotkeys::Hotkey::Count;
    ImGui::SameLine();
    bool& through = session.ElementToolState().through;
    if (ui::SelectButton(V::Through, {.keys = kNoKeys, .size = ImVec2(third, 0.0f), .active = through}))
        through = !through;
    struct Command {
        V verb;
        const char* key;
        edit::ElementCommand command;
    };
    static constexpr Command kCommands[] = {
        {V::Grow, "physics.cloth.grow", edit::ElementCommand::Grow},
        {V::Shrink, "physics.cloth.shrink", edit::ElementCommand::Shrink},
        {V::None, "physics.cloth.clear", edit::ElementCommand::None},
    };
    for (usize i = 0; i < std::size(kCommands); ++i) {
        if (i != 0)
            ImGui::SameLine();
        if (ui::SelectButton(kCommands[i].verb,
                             {.label = T(kCommands[i].key), .keys = kNoKeys, .size = ImVec2(third, 0.0f)}))
            faces.Command(session, kCommands[i].command);
    }
    Note("physics.cloth.choose.note");

    // The readout: what the faces would make (§4.2), and under StarCraft II
    // against the 256 the game runs.
    const edit::ChosenFaces& chosen = faces.Chosen(session);
    if (chosen.split) {
        ImGui::TextColored(ui::ChromeInk(ImVec4(0.95f, 0.6f, 0.35f, 1.0f)), "%s", T("physics.cloth.why.meshes"));
    } else if (!chosen.empty()) {
        const wem::ClothPreview& preview = faces.Preview(session);
        char line[256];
        i18n::Format(line, sizeof line, "physics.cloth.readout", static_cast<int>(preview.faces),
                     static_cast<int>(preview.points), static_cast<int>(preview.pinned),
                     static_cast<int>(preview.particles));
        ui::WrappedText(line);
        std::snprintf(line, sizeof line, "%s %s", T("physics.cloth.made_as"),
                      T(CageKindKey(preview.kind)));
        ui::WrappedText(line);
        if (!wem::IsWc3(session.Profile())) {
            ui::WrappedText(
                Formatted("physics.cloth.of_256", static_cast<int>(preview.particles)).c_str());
            if (preview.particles > 256)
                ImGui::TextColored(ui::ChromeInk(ImVec4(0.95f, 0.6f, 0.35f, 1.0f)), "%s", T("physics.cloth.over_256"));
        }
    } else {
        Note("physics.cloth.none_chosen");
    }

    // The cage and how fine it is, open: the view draws the cage they make.
    wem::ClothRecipe& form = view.clothForm;
    ImGui::SetNextItemWidth(full * 0.6f);
    EnumCombo(Id("physics.cloth.cage").c_str(), form.cage, static_cast<u32>(wem::ClothCageKind::Count), &CageKindKey);
    Tip("physics.cloth.cage.tip");
    if (form.cage == wem::ClothCageKind::FromFaces) {
        // The cage modelled by hand: chosen first, kept, then the faces that draw.
        char kept[96];
        std::snprintf(kept, sizeof kept, T("physics.cloth.own_cage"), static_cast<int>(view.clothCageFaces.size()));
        ImGui::TextUnformatted(kept);
        ImGui::SameLine();
        ImGui::BeginDisabled(chosen.empty() || chosen.split);
        if (ImGui::SmallButton(Id("physics.cloth.own_cage.use").c_str())) {
            view.clothCageFaces = chosen.faces;
            view.clothCageMesh = chosen.mesh;
            faces.Command(session, edit::ElementCommand::None);
        }
        ImGui::EndDisabled();
        Tip("physics.cloth.own_cage.use.tip");
        if (view.clothCageFaces.empty())
            Note("physics.cloth.own_cage.none");
    }
    // The faces as they are, or a cage of the user's own, take no count.
    ImGui::BeginDisabled(form.cage == wem::ClothCageKind::AsModelled || form.cage == wem::ClothCageKind::FromFaces);
    int particles = particlesDraft_ >= 0 ? particlesDraft_ : static_cast<int>(form.particles);
    ImGui::SetNextItemWidth(full * 0.6f);
    ui::SliderInt(Id("physics.cloth.particles").c_str(), &particles, 12, 256, "%d", ImGuiSliderFlags_AlwaysClamp);
    particlesDraft_ = ImGui::IsItemActive() ? particles : -1;
    if (ImGui::IsItemDeactivatedAfterEdit())
        form.particles = static_cast<u32>(particles);
    ImGui::EndDisabled();
    Tip("physics.cloth.particles.tip");
    if (form.cage == wem::ClothCageKind::Auto && !chosen.empty() && !chosen.split &&
        faces.Preview(session).kind == wem::ClothCageKind::AsModelled)
        Note("physics.cloth.particles.as_modelled");

    // The rest of a new cloth's recipe, folded: Auto is right for most (§6.3).
    if (ui::Section("physics.cloth.options", ui::Icon::More, false)) {
        ImGui::SetNextItemWidth(full * 0.6f);
        ui::SliderFloat(Id("physics.cloth.threshold").c_str(), &form.threshold, 0.01f, 1.0f, "%.2f");
        Tip("physics.cloth.threshold.tip");
        f32 reach = form.reach * 100.0f;
        ImGui::SetNextItemWidth(full * 0.6f);
        if (ui::SliderFloat(Id("physics.cloth.reach").c_str(), &reach, 0.5f, 50.0f, "%.1f%%"))
            form.reach = reach / 100.0f;
        Tip("physics.cloth.reach.tip");
        // The cloth bones: the proposal until ticked by hand.
        ImGui::SeparatorText(T("physics.cloth.bones"));
        std::vector<u32> shown = form.bones;
        if (shown.empty() && !chosen.empty() && !chosen.split)
            shown = faces.Preview(session).bones;
        if (BoneChecklist("physics.cloth.bones.edit", model.nodes, shown, "physics.cloth.bones.none"))
            form.bones = shown;
        if (!form.bones.empty()) {
            ImGui::SameLine();
            if (ImGui::Button(Id("physics.cloth.bones.propose").c_str()))
                form.bones.clear();
            Tip("physics.cloth.bones.propose.tip");
        } else {
            Note("physics.cloth.bones.proposed");
        }
    }

    ImGui::Spacing();
    const char* why = ribbon_.CanMakeCloth();
    ImGui::BeginDisabled(why != nullptr);
    if (GlyphButton(Id(view.clothFaces != 0 ? "physics.cloth.update" : "physics.make_cloth").c_str(), ui::Icon::Cloth,
                    false, ImVec2(full, 0.0f)))
        ribbon_.MakeCloth();
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ui::Tooltip(why ? T(why) : hotkeys::WithKeys(T("physics.make_cloth.tip"), hotkeys::Hotkey::Apply).c_str());
}

void PhysicsClothPanel::BuildBrushes(edit::EditSession& session) {
    edit::PhysicsViewOptions& view = session.PhysicsView();
    using Brush = edit::PhysicsViewOptions::Brush;
    const f32 half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
    if (GlyphButton(Id("physics.pin_brush").c_str(), ui::Icon::Pin, view.brush == Brush::Pin, ImVec2(half, 0.0f)))
        ribbon_.ToggleBrush(true);
    if (ImGui::IsItemHovered())
        ui::Tooltip(hotkeys::WithKeys(T("physics.pin_brush.tip"), hotkeys::Hotkey::PhysicsPinBrush).c_str());
    ImGui::SameLine();
    if (GlyphButton(Id("physics.free_brush").c_str(), ui::Icon::Unlocked, view.brush == Brush::Free, ImVec2(half, 0.0f)))
        ribbon_.ToggleBrush(false);
    if (ImGui::IsItemHovered())
        ui::Tooltip(hotkeys::WithKeys(T("physics.free_brush.tip"), hotkeys::Hotkey::PhysicsFreeBrush).c_str());
    // The brush's size, on screen.
    ImGui::SetNextItemWidth(-physics_ui::kLabelWidth);
    ui::SliderFloat(Id("physics.cloth.brush_size").c_str(), &view.brushPixels, 4.0f, 200.0f, "%.0f px");
    Tip("physics.cloth.brush_size.tip");
}

void PhysicsClothPanel::BuildCollideTools(edit::EditSession& session) {
    edit::PhysicsViewOptions& view = session.PhysicsView();
    PhysicsCreateTool& create = overlay_.Create();
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const ImGuiStyle& style = ImGui::GetStyle();
    const f32 full = ImGui::GetContentRegionAvail().x;
    const f32 half = (full - style.ItemSpacing.x) * 0.5f;
    const f32 third = (full - style.ItemSpacing.x * 2.0f) / 3.0f;
    const bool drawing = create.ArmedMode() == PhysicsCreateTool::Mode::Collider;
    ImGui::SeparatorText(T("physics.cloth.collide.make"));
    // Fit on click: a click on a bone fits it a capsule (`C` arms it).
    if (GlyphButton(Id("physics.cloth.fit_on_click").c_str(), ui::Icon::Envelope, view.fitOnClick, ImVec2(half, 0.0f))) {
        edit::ArmClothClick(view, view.fitOnClick ? edit::ClothClick::None : edit::ClothClick::FitOnClick);
        if (view.fitOnClick)
            create.Disarm();
    }
    if (ImGui::IsItemHovered())
        ui::Tooltip(hotkeys::WithKeys(T("physics.cloth.fit_on_click.tip"), hotkeys::Hotkey::PhysicsAddCollider).c_str());
    ImGui::SameLine();
    // From bodies: a click on a dim body makes its capsule or sphere one.
    if (GlyphButton(Id("physics.cloth.from_bodies").c_str(), ui::Icon::Capsule, view.fromBodies, ImVec2(half, 0.0f))) {
        edit::ArmClothClick(view, view.fromBodies ? edit::ClothClick::None : edit::ClothClick::FromBodies);
        if (view.fromBodies)
            create.Disarm();
    }
    Tip("physics.cloth.from_bodies.tip");
    // Draw: a capsule, a sphere, and a plane where the game has one.
    static constexpr edit::ColliderShape kShapes[] = {edit::ColliderShape::Capsule, edit::ColliderShape::Sphere,
                                                      edit::ColliderShape::Plane};
    static constexpr ui::Icon kIcons[] = {ui::Icon::Capsule, ui::Icon::Sphere, ui::Icon::MakePlanar};
    const bool planes = edit::OffersFor(session.Profile()).planeColliders;
    ImGui::TextUnformatted(T("physics.cloth.draw"));
    for (u32 i = 0; i < 3; ++i) {
        if (kShapes[i] == edit::ColliderShape::Plane && !planes)
            continue;
        if (i != 0)
            ImGui::SameLine();
        ImGui::PushID(200 + static_cast<i32>(i));
        const bool lit = drawing && create.ColliderKind() == kShapes[i];
        if (GlyphButton(Id(edit::ColliderShapeKey(kShapes[i])).c_str(), kIcons[i], lit, ImVec2(third, 0.0f))) {
            if (lit) {
                create.Disarm();
            } else {
                view.fitOnClick = view.fromBodies = false;
                create.ArmCollider(kShapes[i]);
            }
        }
        Tip(i == 2 ? "physics.cloth.collider_plane.tip" : "physics.cloth.collider_draw.tip");
        ImGui::PopID();
    }
    // From bodies' checklist: each capsule or sphere of a body, ticked while it
    // is a collider. A body made a collider stays a body.
    if (view.fromBodies) {
        struct Tick {
            u32 body, shape;
            bool on;
        };
        std::optional<Tick> tick;
        bool any = false;
        for (const wem::PhysicsBody& body : model.physics.bodies)
            for (u32 s = 0; s < body.shapes.size(); ++s) {
                if (!wem::CollidesCloth(body.shapes[s]))
                    continue;
                any = true;
                bool on = wem::ShapeCollider(model.physics, body.id, s) != nullptr;
                std::string label = NodeName(model.nodes, body.node);
                if (body.shapes.size() > 1)
                    label += " " + std::to_string(s + 1);
                label += "##shape" + std::to_string(body.id) + "_" + std::to_string(s);
                if (ImGui::Checkbox(label.c_str(), &on))
                    tick = Tick{body.id, s, on};
            }
        if (!any)
            Note("physics.cloth.from_bodies.none");
        if (tick)
            session.Commit(
                edit::SetShapeCollider(session.Document(), session.ModelIndex(), tick->body, tick->shape, tick->on));
    }
    Note(drawing            ? "physics.create.note.collider"
         : view.fitOnClick  ? "physics.cloth.fit_on_click.note"
         : view.fromBodies  ? "physics.cloth.from_bodies.note"
                            : "physics.cloth.collide.note");
}

} // namespace whiteout::flakes

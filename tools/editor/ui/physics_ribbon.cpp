#include "ui/physics_ribbon.h"

#include "app/viewer_app.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/element_selection.h"
#include "edit/physics_modes.h"
#include "edit/physics_click.h"
#include "edit/physics_create.h"
#include "edit/physics_edits.h"
#include "edit/physics_problems.h"
#include "edit/physics_ragdoll.h"
#include "edit/physics_simulate.h"
#include "edit/physics_wheel_commands.h"
#include "edit/timeline_state.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "ui/hotkeys.h"
#include "ui/physics_cloth_panel.h"
#include "ui/physics_cloth_tool.h"
#include "ui/physics_create_tool.h"
#include "ui/physics_list_window.h"
#include "ui/physics_overlay.h"
#include "ui/physics_rig_panel.h"
#include "ui/physics_wheel.h"
#include "ui/select_glyphs.h"
#include "ui/ui_context.h"
#include "ui/ui_metrics.h"

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
using hotkeys::Hotkey;

const char* T(const char* key) {
    return i18n::tr(key);
}

/// @p key's text with the key as its ImGui id: two keys that read the same in
/// some language stay two items.
std::string Id(const char* key) {
    return std::string(T(key)) + "###" + key;
}

/// One small button: its word, its glyph, what it runs, and why it cannot.
struct Command {
    const char* id;
    ui::Icon icon;
    const char* key;
    const char* tip;
    std::function<void()> run;
    /// A catalog key saying why it cannot run; null when it can.
    const char* refusal = nullptr;
    bool active = false;
    Hotkey hotkey = Hotkey::Count;
};

/// @p commands in columns of up to three, each column as wide as its widest.
void Columns(const std::vector<Command>& commands) {
    for (usize start = 0; start < commands.size(); start += 3) {
        const usize end = std::min(commands.size(), start + 3);
        std::vector<const char*> labels;
        for (usize i = start; i < end; ++i)
            labels.push_back(T(commands[i].key));
        const f32 width = ui::RibbonSmallButtonWidth(labels.data(), static_cast<i32>(labels.size()));
        ui::BeginRibbonRows(3, 0.0f);
        for (usize i = start; i < end; ++i) {
            const Command& command = commands[i];
            const bool enabled = command.refusal == nullptr;
            if (ui::RibbonSmallButton(command.id, command.icon, labels[i - start], enabled, command.active, width) &&
                enabled)
                command.run();
            if (!ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                continue;
            if (!enabled)
                ui::Tooltip(T(command.refusal));
            else
                ui::Tooltip(hotkeys::WithKeys(hotkeys::Expand(T(command.tip)).c_str(), command.hotkey).c_str());
        }
        ui::EndRibbonRows();
        if (end < commands.size())
            ImGui::SameLine();
    }
}

} // namespace

PhysicsRibbon::PhysicsRibbon(UiContext& ctx, PhysicsOverlay& overlay, PhysicsListWindow& list)
    : ctx_(ctx), overlay_(overlay), list_(list) {}

void PhysicsRibbon::BuildLeading() {
    BuildMode();
    // Rig's tools come before the gizmo and its Selection after it (§5.1);
    // Cloth has no Selection group: its cloths and colliders are listed on its
    // panel (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §6.1).
    const edit::PhysicsMode mode = ctx_.app.Edit().PhysicsModeNow();
    if (mode == edit::PhysicsMode::Rig) {
        BuildTool();
    } else if (mode == edit::PhysicsMode::Cloth) {
        BuildCloth();
    } else if (mode == edit::PhysicsMode::Test) {
        // Test's Run and World before its Selection
        // (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §7.1).
        BuildRun();
        BuildTestWorld();
    } else {
        BuildSelection();
    }
}

// Each mode's groups (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §12): Play and
// Reset are the Test row's under the view in Rig and Cloth (P16).
void PhysicsRibbon::BuildTrailing() {
    switch (ctx_.app.Edit().PhysicsModeNow()) {
    case edit::PhysicsMode::Simulate:
        BuildSwitch();
        BuildWorld();
        BuildBake();
        return;
    case edit::PhysicsMode::Cloth:
        BuildColliders();
        return;
    case edit::PhysicsMode::Test:
        BuildSelection();
        return;
    default:
        BuildSelection();
        BuildTune();
        return;
    }
}

void PhysicsRibbon::BuildMode() {
    EditService& editor = ctx_.app.Edit();
    const edit::PhysicsMode now = editor.PhysicsModeNow();
    // Each mode's button counts its own rows of Problems; the Test's Report
    // takes the place of its count (§4).
    u32 counts[static_cast<usize>(edit::PhysicsMode::Count)] = {};
    if (const edit::EditSession* session = editor.Session()) {
        const std::vector<edit::PhysicsProblem>& problems = PhysicsProblemsOf(*session, editor.SimulateRecording());
        counts[static_cast<usize>(edit::PhysicsMode::Rig)] = edit::CountIn(problems, edit::ProblemArea::Rigid);
        counts[static_cast<usize>(edit::PhysicsMode::Cloth)] = edit::CountIn(problems, edit::ProblemArea::Cloth);
        counts[static_cast<usize>(edit::PhysicsMode::Simulate)] = edit::CountIn(problems, edit::ProblemArea::Bake);
    }
    static constexpr Hotkey kKeys[] = {Hotkey::PhysicsModeRig, Hotkey::PhysicsModeCloth, Hotkey::PhysicsModeTest,
                                       Hotkey::PhysicsModeSimulate};
    static constexpr const char* kIds[] = {"##physics.mode.rig", "##physics.mode.cloth", "##physics.mode.test",
                                           "##physics.simulate"};
    ui::RibbonGroup(T("physics.mode"), ui::Icon::Physics, [&] {
        // Two rows of two: Rig and Cloth over Test and Simulate.
        std::string labels[std::size(kKeys)];
        for (u32 m = 0; m < std::size(kKeys); ++m) {
            labels[m] = T(edit::PhysicsModeKey(static_cast<edit::PhysicsMode>(m)));
            if (counts[m] > 0)
                labels[m] += " (" + std::to_string(counts[m]) + ")";
        }
        for (u32 column = 0; column < 2; ++column) {
            const char* words[] = {labels[column].c_str(), labels[column + 2].c_str()};
            const f32 width = ui::RibbonSmallButtonWidth(words, 2);
            ui::BeginRibbonRows(2, 0.0f);
            for (const u32 m : {column, column + 2}) {
                const auto mode = static_cast<edit::PhysicsMode>(m);
                if (ui::RibbonSmallButton(kIds[m], edit::PhysicsModeIcon(mode), labels[m].c_str(), true, now == mode,
                                          width))
                    editor.SetPhysicsMode(mode);
                if (ImGui::IsItemHovered())
                    ui::Tooltip(hotkeys::WithKeys(T((std::string(edit::PhysicsModeKey(mode)) + ".tip").c_str()),
                                                  kKeys[m])
                                    .c_str());
            }
            ui::EndRibbonRows();
            if (column == 0)
                ImGui::SameLine();
        }
    });
}

void PhysicsRibbon::BuildSwitch() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    wem::Document& document = session->Document();
    const u32 model = session->ModelIndex();
    const u32 clip = session->Timeline().clip;
    const bool valid = edit::IsModelClip(document, model, clip);
    const u32 ms = static_cast<u32>(std::max(session->PhysicsView().sim.ms, 0));
    // What the picks give each verb: a body that keys its own switch, a rig.
    bool bodies = false, rigs = false;
    for (const edit::PhysicsPick& pick : session->PhysicsPicks().items) {
        bodies |= pick.kind == edit::PhysicsPick::Kind::Body &&
                  edit::Keyable(document.models[model], {edit::SwitchRow::Kind::Body, pick.id});
        rigs |= pick.kind == edit::PhysicsPick::Kind::Rig;
    }
    const char* noBody = !valid ? "timeline.no_animation" : bodies ? nullptr : "physics.sim.refused.no_body";
    const char* noRig = !valid ? "timeline.no_animation" : rigs ? nullptr : "physics.sim.refused.no_rig";
    const auto run = [session, &document, model, clip, ms](edit::SwitchVerb verb, u8 which) {
        session->Commit(edit::SwitchPicks(document, model, clip, session->PhysicsPicks(), ms, verb, which));
        session->PhysicsPicks().spans.clear();
    };
    ui::RibbonGroup(T("physics.sim.group.switch"), ui::Icon::Physics, [&] {
        Columns({
            {"##physics.sim.dynamic", ui::Icon::Physics, "physics.sim.switch.dynamic", "physics.sim.switch.dynamic.tip",
             [&] { run(edit::SwitchVerb::On, edit::kSwitchBodies); }, noBody, false, Hotkey::PhysicsSwitch},
            {"##physics.sim.follows", ui::Icon::Animation, "physics.sim.switch.follows", "physics.sim.switch.follows.tip",
             [&] { run(edit::SwitchVerb::Off, edit::kSwitchBodies); }, noBody, false, Hotkey::PhysicsSwitch},
            {"##physics.sim.ragdoll", ui::Icon::Ragdoll, "physics.sim.span.ragdoll_now", "physics.sim.switch.ragdoll.tip",
             [&] { run(edit::SwitchVerb::Toggle, edit::kSwitchRigs); }, noRig, false, Hotkey::PhysicsSwitch},
        });
    });
}

void PhysicsRibbon::BuildWorld() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    wem::Document& document = session->Document();
    const u32 model = session->ModelIndex();
    const u32 clip = session->Timeline().clip;
    const char* noClip = edit::IsModelClip(document, model, clip) ? nullptr : "timeline.no_animation";
    const u32 ms = static_cast<u32>(std::max(session->PhysicsView().sim.ms, 0));
    const auto add = [session, &document, model, clip, ms](wem::BakeWorldForce::Kind kind) {
        // A setting, not a key: the clip stays on its window.
        session->Commit(
            edit::SpanEdit(document, model, {clip}, [&] { edit::AddWorldForce(document, clip, kind, ms); }, false));
    };
    ui::RibbonGroup(T("physics.sim.world"), ui::Icon::Wind, [&] {
        Columns({
            {"##physics.sim.add_wind", ui::Icon::Wind, "physics.sim.menu.add_wind", "physics.sim.add_wind.tip",
             [&] { add(wem::BakeWorldForce::Kind::Wind); }, noClip},
            {"##physics.sim.add_blast", ui::Icon::Blast, "physics.sim.menu.add_blast", "physics.sim.add_blast.tip",
             [&] { add(wem::BakeWorldForce::Kind::Blast); }, noClip},
        });
    });
}

void PhysicsRibbon::BuildBake() {
    EditService& editor = ctx_.app.Edit();
    edit::EditSession* session = editor.Session();
    if (!session)
        return;
    wem::Document& document = session->Document();
    const u32 model = session->ModelIndex();
    const u32 clip = session->Timeline().clip;
    const bool valid = edit::IsModelClip(document, model, clip);
    const bool baked = valid && document.clips[clip].physics && document.clips[clip].physics->baked;
    const std::vector<u32> setUp = edit::SetUpClips(document, model);
    const char* busy = editor.Baking() ? "physics.bake.refused.busy" : nullptr;
    ui::RibbonGroup(T("physics.bake.group"), ui::Icon::Frames, [&] {
        Columns({
            {"##physics.bake", ui::Icon::Frames, baked ? "physics.bake.rebake" : "physics.bake.bake",
             baked ? "physics.bake.rebake.tip" : "physics.bake.bake.tip", [&] { editor.StartBake({clip}); },
             !valid ? "timeline.no_animation" : busy},
            {"##physics.bake_all", ui::Icon::Tracks, "physics.bake.all_short", "physics.bake.all.tip",
             [&] { editor.StartBake(setUp); }, setUp.empty() ? "physics.bake.refused.none_set_up" : busy},
            {"##physics.unbake", ui::Icon::Undo, "physics.bake.unbake", "physics.bake.unbake.tip",
             [&] { session->Commit(edit::UnbakeEdit(document, model, clip)); },
             !baked ? "physics.bake.refused.not_baked" : busy},
        });
    });
}

// ---- The verbs --------------------------------------------------------------

namespace {

/// Commits what @p verb makes into @p session and picks what it made of
/// @p kind; a new ragdoll it made is the one *New bodies join* names now.
template <class Verb>
void Make(edit::EditSession* session, Verb verb, edit::PhysicsPick::Kind kind = edit::PhysicsPick::Kind::Body) {
    if (!session)
        return;
    std::vector<u32> made;
    if (!session->Commit(verb(session->Document(), session->ModelIndex(), &made)))
        return;
    session->PhysicsPicks().SetAll(
        edit::PicksOfMade(session->Document().models[session->ModelIndex()].physics, made, kind));
    edit::NoteMadeRig(session->Document(), session->ModelIndex(), made, session->PhysicsView().join);
}

/// What @p session's selection gives a verb that needs @p need.
std::vector<u32> Resolved(const edit::EditSession& session, edit::PhysicsNeed need) {
    return edit::Resolve(session.Document().models[session.ModelIndex()], session.PhysicsPicks(), need).ids;
}

} // namespace

void PhysicsRibbon::AddBodies() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    // The last kind the Create tab armed, made as its form says (R§7.2).
    PhysicsCreateTool& create = overlay_.Create();
    create.SyncForm(*session);
    Make(session, [&](wem::Document& document, u32 model, std::vector<u32>* made) {
        return edit::AddBodiesAs(document, model, Resolved(*session, edit::PhysicsNeed::Bones),
                                 session->PhysicsView().bodyKind, create.Form(), made);
    });
}

void PhysicsRibbon::Ragdoll() {
    RunRagdoll(edit::RagdollCommand::Grow);
}

void PhysicsRibbon::RunRagdoll(edit::RagdollCommand verb) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    wem::Document& document = session->Document();
    const u32 m = session->ModelIndex();
    edit::PhysicsViewOptions& view = session->PhysicsView();
    const wem::Model& model = document.models[m];
    const u32 rig = edit::ChosenRagdoll(model.physics, view.ragdoll);
    const wem::PhysicsRig* chosen = model.physics.rig(rig);
    const wem::RagdollRecipe recipe = chosen && chosen->recipe ? *chosen->recipe : wem::RagdollRecipe{};
    const std::vector<u32> bones = Resolved(*session, edit::PhysicsNeed::Bones);
    const char* name = T("physics.rig.ragdoll");
    // Made from @p points: the chosen ragdoll updated, else a new one built.
    const auto from = [&](const std::vector<u32>& points, std::vector<u32>* made) {
        return rig != 0 ? edit::UpdateRagdoll(document, m, rig, points, recipe)
                        : edit::BuildRagdoll(document, m, points, recipe, wem::RigStart::OnDeath, name, made);
    };
    std::vector<u32> made;
    edit::PhysicsEdit edit;
    switch (verb) {
    case edit::RagdollCommand::Grow:
        edit = edit::GrowRagdoll(document, m, rig, bones, name, &made);
        break;
    case edit::RagdollCommand::SelectFigure:
        session->PhysicsPicks().SetAll(edit::PointPicks(edit::SelectFigure(model, recipe)));
        return;
    case edit::RagdollCommand::FromFigure:
        edit = from(edit::SelectFigure(model, recipe), &made);
        break;
    case edit::RagdollCommand::New: {
        const wem::RagdollRecipe fresh;
        edit = edit::BuildRagdoll(document, m, bones.empty() ? edit::SelectFigure(model, fresh) : bones, fresh,
                                  wem::RigStart::OnDeath, name, &made);
        break;
    }
    case edit::RagdollCommand::RefitAll:
        edit = edit::RefitAll(document, m, rig);
        break;
    case edit::RagdollCommand::Add:
        edit = edit::AddToRagdoll(document, m, rig, bones);
        break;
    case edit::RagdollCommand::Remove:
        edit = edit::RemoveFromRagdoll(document, m, rig, bones);
        break;
    case edit::RagdollCommand::FromPicks:
        edit = from(bones, &made);
        break;
    case edit::RagdollCommand::Delete:
        edit = edit::DeleteRagdoll(document, m, rig);
        // The next one made, or the default, is "the ragdoll" now.
        view.ragdoll = wem::kInvalidIndex;
        break;
    }
    if (!session->Commit(std::move(edit)) || made.empty())
        return;
    // A new rig is the one the tab shows, and its bodies are picked.
    view.ragdoll = made.back();
    session->PhysicsPicks().SetAll(
        edit::PicksOfMade(session->Document().models[m].physics, made, edit::PhysicsPick::Kind::Body));
}

void PhysicsRibbon::AddColliders() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    Make(session, [&](wem::Document& document, u32 model, std::vector<u32>* made) {
        return edit::AddColliders(document, model, Resolved(*session, edit::PhysicsNeed::Bones), made);
    });
}

void PhysicsRibbon::Connect() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    // *Join the N selected* in the last joint kind (R§7.4); the new joints
    // are picked, for their handles.
    PhysicsCreateTool& create = overlay_.Create();
    create.SyncForm(*session);
    const std::vector<edit::PhysicsPick> picks = session->PhysicsPicks().items;
    Make(
        session,
        [&](wem::Document& document, u32 model, std::vector<u32>* made) {
            return edit::JoinSelected(document, model, picks, create.Form(), made);
        },
        edit::PhysicsPick::Kind::Joint);
}

namespace {

/// The cloth the selection's primary is, or 0.
u32 PickedCloth(const edit::EditSession& session) {
    const edit::PhysicsPick* primary = session.PhysicsPicks().Primary();
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    return primary && primary->kind == edit::PhysicsPick::Kind::Cloth && model.physics.cloth(primary->id)
               ? primary->id
               : 0;
}

} // namespace

void PhysicsRibbon::ChooseFaces() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    edit::PhysicsViewOptions& view = session->PhysicsView();
    view.chooseFaces = !view.chooseFaces;
    view.clothFaces = 0;
    overlay_.Faces().Cancel();
    if (view.chooseFaces) {
        overlay_.Create().Disarm();
        view.brush = edit::PhysicsViewOptions::Brush::None;
    }
}

const char* PhysicsRibbon::CanMakeCloth() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return "physics.cloth.why.no_faces";
    const edit::PhysicsViewOptions& view = session->PhysicsView();
    const edit::ChosenFaces& chosen = overlay_.Faces().Chosen(*session);
    // *Faces…*: the cloth's own faces are allowed back.
    if (view.clothFaces != 0)
        return chosen.split ? "physics.cloth.why.meshes" : chosen.empty() ? "physics.cloth.why.no_faces" : nullptr;
    if (const char* why = edit::CanMakeClothFrom(session->Document(), session->ModelIndex(), chosen))
        return why;
    // *From other faces* needs its cage, of the same mesh.
    if (view.clothForm.cage == wem::ClothCageKind::FromFaces)
        return view.clothCageMesh != chosen.mesh
                   ? "physics.cloth.why.no_cage_faces"
                   : wem::CanUseCageFaces(session->Document(), session->ModelIndex(), chosen.mesh, chosen.faces,
                                          view.clothCageFaces);
    return nullptr;
}

void PhysicsRibbon::MakeCloth() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || CanMakeCloth() != nullptr)
        return;
    edit::PhysicsViewOptions& view = session->PhysicsView();
    ClothFaceTool& faces = overlay_.Faces();
    const edit::ChosenFaces chosen = faces.Chosen(*session);
    const wem::ClothRecipe recipe = faces.Recipe(*session);
    const u32 model = session->ModelIndex();
    std::vector<u32> made;
    bool done = false;
    if (view.clothFaces != 0) {
        done = session->Commit(edit::RemakeCloth(session->Document(), model, view.clothFaces, recipe, &chosen));
        if (done)
            made.push_back(view.clothFaces);
    } else {
        const std::span<const u32> cage = recipe.cage == wem::ClothCageKind::FromFaces
                                              ? std::span<const u32>(view.clothCageFaces)
                                              : std::span<const u32>();
        done = session->Commit(edit::MakeClothFrom(session->Document(), model, chosen, recipe, &made, cage));
    }
    if (!done || made.empty())
        return;
    // Made: the tool goes down, the cloth is picked, and Hang opens on its
    // pins (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §6.3).
    view.chooseFaces = false;
    view.clothFaces = 0;
    view.byBone = false;
    view.clothStep = edit::ClothStep::Hang;
    view.clothCageFaces.clear();
    view.clothCageMesh = wem::kInvalidIndex;
    faces.Cancel();
    session->PhysicsPicks().Set({edit::PhysicsPick::Kind::Cloth, made.front()});
}

void PhysicsRibbon::RemakeCloth() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    const u32 cloth = session ? PickedCloth(*session) : 0;
    if (cloth == 0)
        return;
    const wem::Cloth* record = session->Document().models[session->ModelIndex()].physics.cloth(cloth);
    if (!record->recipe)
        return;
    const wem::ClothRecipe recipe = *record->recipe;
    session->Commit(edit::RemakeCloth(session->Document(), session->ModelIndex(), cloth, recipe));
}

void PhysicsRibbon::DeleteCloth() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    const u32 cloth = session ? PickedCloth(*session) : 0;
    if (cloth != 0 && session->Commit(edit::DeleteCloth(session->Document(), session->ModelIndex(), cloth)))
        session->PhysicsPicks().Clear();
}

void PhysicsRibbon::ClothFaces() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    const u32 cloth = session ? PickedCloth(*session) : 0;
    if (cloth == 0)
        return;
    edit::PhysicsViewOptions& view = session->PhysicsView();
    overlay_.Create().Disarm();
    view.brush = edit::PhysicsViewOptions::Brush::None;
    view.chooseFaces = true;
    view.clothFaces = cloth;
    if (const wem::Cloth* record = session->Document().models[session->ModelIndex()].physics.cloth(cloth);
        record && record->recipe)
        view.clothForm = *record->recipe;
    overlay_.Faces().ChooseCloth(*session, cloth);
}

void PhysicsRibbon::Setup(edit::SetupKind kind) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    PhysicsCreateTool& create = overlay_.Create();
    create.SyncForm(*session);
    Make(session, [&](wem::Document& document, u32 model, std::vector<u32>* made) {
        return edit::MakeSetup(document, model, Resolved(*session, edit::PhysicsNeed::Bones), kind, create.Form(),
                               T(edit::SetupKindKey(kind)), made);
    });
}

void PhysicsRibbon::RigFromStage() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    Make(session, [&](wem::Document& document, u32 model, std::vector<u32>* made) {
        return edit::RigFromStage(document, model, session->PhysicsView().stage, made);
    });
}

void PhysicsRibbon::Fit() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (session)
        session->Commit(edit::FitShapes(session->Document(), session->ModelIndex(),
                                        Resolved(*session, edit::PhysicsNeed::Records)));
}

namespace {

/// The picked bodies, else the chosen ragdoll's: what a whole-ragdoll tool
/// acts on (R§13.7, §13.8).
std::vector<u32> BodiesOrRagdoll(const edit::EditSession& session) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    std::vector<u32> bodies = edit::Resolve(model, session.PhysicsPicks(), edit::PhysicsNeed::Bodies).ids;
    if (bodies.empty())
        if (const wem::PhysicsRig* rig =
                model.physics.rig(edit::ChosenRagdoll(model.physics, session.PhysicsView().ragdoll)))
            bodies = rig->bodies;
    return bodies;
}

} // namespace

void PhysicsRibbon::Scale(bool grow) {
    if (edit::EditSession* session = ctx_.app.Edit().Session())
        session->Commit(edit::ScaleShapes(session->Document(), session->ModelIndex(),
                                          Resolved(*session, edit::PhysicsNeed::Bodies), grow ? 1.1f : 1.0f / 1.1f));
}

void PhysicsRibbon::FitToMeshSelection() {
    if (edit::EditSession* session = ctx_.app.Edit().Session())
        session->Commit(edit::FitToPoints(session->Document(), session->ModelIndex(),
                                          Resolved(*session, edit::PhysicsNeed::Bodies), MeshPickPoints(*session)));
}

void PhysicsRibbon::FitToBones() {
    if (edit::EditSession* session = ctx_.app.Edit().Session())
        session->Commit(edit::RefitToBones(session->Document(), session->ModelIndex(),
                                           Resolved(*session, edit::PhysicsNeed::Bodies), session->PhysicsView().influence,
                                           overlay_.Create().Form().hullPoints));
}

void PhysicsRibbon::FitToBoneLength() {
    if (edit::EditSession* session = ctx_.app.Edit().Session())
        session->Commit(edit::FitToBoneLength(session->Document(), session->ModelIndex(),
                                              Resolved(*session, edit::PhysicsNeed::Bodies)));
}

void PhysicsRibbon::Balance() {
    if (edit::EditSession* session = ctx_.app.Edit().Session())
        session->Commit(edit::BalanceMasses(session->Document(), session->ModelIndex(), BodiesOrRagdoll(*session)));
}

void PhysicsRibbon::ClearOverlaps() {
    if (edit::EditSession* session = ctx_.app.Edit().Session())
        session->Commit(edit::ClearOverlaps(session->Document(), session->ModelIndex(), BodiesOrRagdoll(*session)));
}

void PhysicsRibbon::LimitsFromAnimation(std::span<const u32> clips, f32 margin) {
    if (edit::EditSession* session = ctx_.app.Edit().Session())
        session->Commit(edit::LimitsFromAnimation(session->Document(), session->ModelIndex(),
                                                  Resolved(*session, edit::PhysicsNeed::Joints), clips, margin));
}

void PhysicsRibbon::Mirror() {
    // Warcraft III's +Y is the figure's left: a character mirrors across XZ.
    Make(ctx_.app.Edit().Session(), [&](wem::Document& document, u32 model, std::vector<u32>* made) {
        const std::vector<u32> picked = Resolved(*ctx_.app.Edit().Session(), edit::PhysicsNeed::Records);
        return edit::MirrorRecords(document, model, picked, wem::skinning::MirrorAxis::Y, made);
    });
}

void PhysicsRibbon::Delete() {
    overlay_.DeletePicked();
}

void PhysicsRibbon::ToggleBrush(bool pin) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    using Brush = edit::PhysicsViewOptions::Brush;
    edit::PhysicsViewOptions& view = session->PhysicsView();
    const Brush wanted = pin ? Brush::Pin : Brush::Free;
    if (view.brush == wanted) {
        edit::ArmClothClick(view, edit::ClothClick::None);
        return;
    }
    // The brush takes the left button: Fit on click, From bodies and a drawn
    // collider go down.
    edit::ArmClothClick(view, pin ? edit::ClothClick::PinBrush : edit::ClothClick::FreeBrush);
    if (overlay_.Create().ArmedMode() == PhysicsCreateTool::Mode::Collider)
        overlay_.Create().Disarm();
}

void PhysicsRibbon::TogglePreview() {
    EditService& edits = ctx_.app.Edit();
    edits.SetPhysicsPreview(!edits.PhysicsPreviewPlaying());
}

void PhysicsRibbon::ResetPreview() {
    // Back to rest, and the click back to the tools (EDIT_MODE_PHYSICS_MODES_REDESIGN.md
    // §7.3): the run stops as well as starting again.
    EditService& edits = ctx_.app.Edit();
    edits.ResetPhysicsPreview();
    edits.SetPhysicsPreview(false);
}

// ---- The groups -------------------------------------------------------------

namespace {

/// One glyph of a row (R§10): its name, @p tipKey's words and its keys as the
/// tooltip, or its name and the reason it cannot run.
ui::RibbonPress Glyph(bool first, const char* id, ui::Icon icon, const char* key, const char* refusal,
                      bool active = false, bool menu = false, Hotkey hotkey = Hotkey::Count,
                      const char* tipKey = nullptr) {
    if (!first)
        ImGui::SameLine(0.0f, ui::RibbonIconGap());
    const bool enabled = refusal == nullptr;
    std::string name = T(key);
    if (tipKey != nullptr)
        name += "\n" + hotkeys::Expand(T(tipKey));
    const std::string tip = enabled ? hotkeys::WithKeys(name.c_str(), hotkey) : name + "\n" + T(refusal);
    return ui::RibbonIconButton(id, icon, tip.c_str(), enabled, active, menu);
}

/// The hovered button's tooltip: @p tip with @p hotkey's keys, or @p refusal.
void TipOr(const char* refusal, const char* tip, Hotkey hotkey = Hotkey::Count) {
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        return;
    ui::Tooltip(refusal != nullptr ? T(refusal) : hotkeys::WithKeys(hotkeys::Expand(T(tip)).c_str(), hotkey).c_str());
}

std::string SectionName(u32 mesh, u32 section) {
    char text[96];
    std::snprintf(text, sizeof text, T("physics.section_name"), static_cast<int>(mesh), static_cast<int>(section));
    return text;
}

} // namespace

void PhysicsRibbon::Menu(const char* popup, const ui::PopupAnchor& anchor, edit::PhysicsSubmenu submenu,
                         bool rowsOnly) {
    ui::SetNextPopupUnder(anchor);
    if (!ImGui::BeginPopup(popup))
        return;
    if (edit::EditSession* session = ctx_.app.Edit().Session(); session && wheel_)
        wheel_->BuildMenu(*session, submenu, rowsOnly);
    ImGui::EndPopup();
}

void PhysicsRibbon::BuildSelection() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const wem::Model& model = session->Document().models[session->ModelIndex()];
    edit::PhysicsViewOptions& view = session->PhysicsView();
    edit::PhysicsSelection& picks = session->PhysicsPicks();
    const usize problems = PhysicsProblemsOf(*session, ctx_.app.Edit().SimulateRecording()).size();
    struct Filter {
        u8 filter;
        ui::Icon icon;
        const char* id;
        const char* key;
        Hotkey hotkey;
    };
    static constexpr Filter kFilters[] = {
        {edit::kPickBones, ui::Icon::PickBones, "##physics.pick.bones", "physics.pick.bones", Hotkey::Level1},
        {edit::kPickBodies, ui::Icon::PickBodies, "##physics.pick.bodies", "physics.pick.bodies", Hotkey::Level2},
        {edit::kPickJoints, ui::Icon::PickJoints, "##physics.pick.joints", "physics.pick.joints", Hotkey::Level3},
    };
    struct Verb {
        edit::PhysicsSelectVerb verb;
        ui::SelectVerb look;
    };
    using S = edit::PhysicsSelectVerb;
    static constexpr Verb kVerbs[] = {
        {S::All, ui::SelectVerb::All},
        {S::None, ui::SelectVerb::None},
        {S::Invert, ui::SelectVerb::Invert},
    };
    // One column, so the group is as narrow as its glyphs: the list, lit while
    // it is open and counting the problems (R§15), with how a drag picks
    // beside it; keys 1-4's filter, one kind lit or none when everything is;
    // and the set commands with Chain, in the glyphs every Selection group
    // wears (select_glyphs.h).
    ui::RibbonGroup(T("ribbon.group.selection"), ui::Icon::Pointer, [&] {
        std::string label = T("physics.ribbon.list");
        if (problems > 0)
            label += " (" + std::to_string(problems) + ")";
        ui::BeginRibbonRows(3, 0.0f);
        if (ui::RibbonSmallButton("##physics.list", ui::Icon::List, label.c_str(), true, list_.IsOpen())) {
            if (list_.IsOpen())
                list_.Close();
            else
                list_.Open();
        }
        TipOr(nullptr, "physics.list.open.tip", Hotkey::SelectList);
        ImGui::SameLine(0.0f, ui::RibbonIconGap());
        ui::DragGlyphs(true, session->ElementToolState().lasso, nullptr);
        for (usize i = 0; i < std::size(kFilters); ++i) {
            const Filter& f = kFilters[i];
            const bool on = view.filter == f.filter;
            if (Glyph(i == 0, f.id, f.icon, f.key, nullptr, on, false, f.hotkey) == ui::RibbonPress::Main)
                view.filter = on ? edit::kPickEverything : f.filter;
        }
        for (usize i = 0; i < std::size(kVerbs); ++i) {
            const Verb& v = kVerbs[i];
            const auto chosen = edit::SelectedBy(model, picks, view.filter, v.verb);
            const std::string tip = ui::SelectTip(v.look, nullptr, chosen ? nullptr : "physics.wheel.select.nothing");
            if (ui::SelectGlyphWith(i == 0, v.look, tip, chosen.has_value()) == ui::RibbonPress::Main && chosen)
                picks.SetAll(*chosen);
        }
        const auto chain = edit::SelectedBy(model, picks, view.filter, S::Chain);
        if (Glyph(false, "##physics.chain", ui::Icon::BodyChain, "physics.select.chain",
                  chain ? nullptr : "physics.wheel.select.nothing") == ui::RibbonPress::Main &&
            chain)
            picks.SetAll(*chain);
        ui::EndRibbonRows();
    });
}

void PhysicsRibbon::BuildTool() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || rig_ == nullptr)
        return;
    edit::PhysicsViewOptions& view = session->PhysicsView();
    PhysicsCreateTool& create = overlay_.Create();
    const edit::PhysicsTool lit = rig_->Lit();
    const bool hasRagdoll =
        edit::ChosenRagdoll(session->Document().models[session->ModelIndex()].physics, view.ragdoll) != 0;
    ui::RibbonGroup(T("ribbon.group.physics_tool"), ui::Icon::Capsule, [&] {
        using Press = ui::RibbonPress;
        // Each a toggle, lit while it is the tool in hand; its ▾ is the
        // wheel's ring of the same name (§5.1).
        const auto tool = [&](bool first, const char* id, ui::Icon icon, const char* name, const char* tip,
                              edit::PhysicsTool which, const char* popup, const std::function<void()>& light) {
            if (!first)
                ImGui::SameLine(0.0f, ui::RibbonIconGap());
            const std::string text = std::string(T(name)) + "\n" + hotkeys::Expand(T(tip));
            const Press press = ui::RibbonIconButton(id, icon, text.c_str(), true, lit == which, true);
            const ui::PopupAnchor anchor = ui::RibbonIconAnchor();
            if (press == Press::Main) {
                if (lit == which) {
                    rig_->LightAuto(false);
                    create.Disarm();
                } else {
                    light();
                }
            } else if (press == Press::Menu) {
                ImGui::OpenPopup(popup);
            }
            return anchor;
        };
        ui::BeginRibbonRows(2, 0.0f);
        const ui::PopupAnchor bodyAt =
            tool(true, "##physics.tool.body", edit::ShapeKindIcon(view.bodyKind), "physics.tool.body",
                 "physics.tool.body.tip", edit::PhysicsTool::Body, "##physics.body.menu", [&] {
                     rig_->LightAuto(false);
                     create.ArmBody(view.bodyKind, view);
                 });
        Menu("##physics.body.menu", bodyAt, edit::PhysicsSubmenu::Body);
        const ui::PopupAnchor jointAt =
            tool(false, "##physics.tool.joint", edit::JointKindIcon(view.jointKind), "physics.tool.joint",
                 "physics.tool.joint.tip", edit::PhysicsTool::Joint, "##physics.joint.menu", [&] {
                     rig_->LightAuto(false);
                     create.ArmJoin(view.jointKind, view);
                 });
        Menu("##physics.joint.menu", jointAt, edit::PhysicsSubmenu::Joint);
        const ui::PopupAnchor fieldAt =
            tool(true, "##physics.tool.field", edit::ForceKindIcon(view.forceKind), "physics.tool.field",
                 "physics.tool.field.tip", edit::PhysicsTool::Field, "##physics.force.menu", [&] {
                     rig_->LightAuto(false);
                     create.ArmForce(view.forceKind, view.forceVolume, view);
                 });
        Menu("##physics.force.menu", fieldAt, edit::PhysicsSubmenu::Force);
        const ui::PopupAnchor autoAt =
            tool(false, "##physics.tool.auto", ui::Icon::Ragdoll, "physics.tool.auto", "physics.tool.auto.tip",
                 edit::PhysicsTool::Auto, "##physics.ragdoll.menu", [&] { rig_->LightAuto(true); });
        ui::SetNextPopupUnder(autoAt);
        if (ImGui::BeginPopup("##physics.ragdoll.menu")) {
            if (wheel_) {
                wheel_->BuildMenu(*session, edit::PhysicsSubmenu::Ragdoll);
                ImGui::Separator();
                wheel_->BuildMenu(*session, edit::PhysicsSubmenu::RagdollPoints);
            }
            ImGui::Separator();
            if (ImGui::MenuItem(Id("physics.ragdoll.delete").c_str(), nullptr, false, hasRagdoll))
                RunRagdoll(edit::RagdollCommand::Delete);
            ImGui::EndPopup();
        }
        ui::EndRibbonRows();
    });
}

void PhysicsRibbon::BuildTune() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const wem::Model& model = session->Document().models[session->ModelIndex()];
    edit::PhysicsViewOptions& view = session->PhysicsView();
    const std::vector<u32> records = Resolved(*session, edit::PhysicsNeed::Records);
    const char* noRecords = records.empty() ? "physics.refused.no_picks" : nullptr;
    const char* noRagdoll = BodiesOrRagdoll(*session).empty() ? "physics.refused.no_ragdoll" : nullptr;
    const bool locked = !records.empty() && edit::AllLocked(model.physics, records);
    // State, Material, Shapes, Range and Pivot are the panel's and the
    // wheel's (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §5.1, §12).
    ui::RibbonGroup(T("ribbon.group.physics_tune"), ui::Icon::Auto, [&] {
        using Press = ui::RibbonPress;
        // A ▾ glyph runs its default where it has one, and otherwise opens.
        const auto menu = [&](bool first, const char* id, ui::Icon icon, const char* key, const char* refusal,
                              const char* popup, edit::PhysicsSubmenu submenu, const std::function<void()>& run,
                              Hotkey hotkey = Hotkey::Count) {
            const Press press = Glyph(first, id, icon, key, refusal, false, true, hotkey);
            const ui::PopupAnchor anchor = ui::RibbonIconAnchor();
            if (press == Press::Main && run)
                run();
            else if (press != Press::None)
                ImGui::OpenPopup(popup);
            // The wheel's Setups… opens this one.
            else if (openSetups_ && submenu == edit::PhysicsSubmenu::Setups) {
                ImGui::OpenPopup(popup);
                openSetups_ = false;
            }
            Menu(popup, anchor, submenu);
        };
        using M = edit::PhysicsSubmenu;
        ui::BeginRibbonRows(3, 0.0f);
        menu(true, "##physics.tune.fit", ui::Icon::Auto, "physics.fit", noRecords, "##physics.fit.menu", M::Fit,
             [this] { Fit(); }, Hotkey::PhysicsFit);
        if (Glyph(false, "##physics.mirror", ui::Icon::Mirror, "physics.mirror", noRecords, false, false,
                  Hotkey::PhysicsMirror, "physics.mirror.tip") == Press::Main)
            Mirror();
        if (Glyph(false, "##physics.symmetric", ui::Icon::Symmetry, "physics.symmetric", nullptr, view.symmetric,
                  false, Hotkey::PhysicsSymmetric, "physics.symmetric.tip") == Press::Main)
            view.symmetric = !view.symmetric;
        if (Glyph(true, "##physics.tune.balance", ui::Icon::Normalize, "physics.wheel.balance", noRagdoll) == Press::Main)
            Balance();
        if (Glyph(false, "##physics.tune.overlaps", ui::Icon::Collapse, "physics.wheel.clear_overlaps", noRagdoll) ==
            Press::Main)
            ClearOverlaps();
        if (Glyph(false, "##physics.tune.lock", ui::Icon::Padlock, locked ? "physics.menu.unlock" : "physics.menu.lock",
                  noRecords, locked, false, Hotkey::PhysicsLock) == Press::Main)
            session->Commit(edit::SetLocked(session->Document(), session->ModelIndex(), records, !locked));
        menu(true, "##physics.setups", edit::SetupKindIcon(edit::SetupKind::HangingChain), "physics.create.setups",
             nullptr, "##physics.setups.menu", M::Setups, nullptr);
        ui::EndRibbonRows();
    });
}

void PhysicsRibbon::BuildRun() {
    const bool playing = ctx_.app.Edit().PhysicsPreviewPlaying();
    edit::EditSession* session = ctx_.app.Edit().Session();
    ui::RibbonGroup(T("ribbon.group.physics_run"), ui::Icon::Play, [&] {
        using Press = ui::RibbonPress;
        if (ui::RibbonButton("##physics.play", playing ? ui::Icon::Pause : ui::Icon::Play,
                             T(playing ? "physics.pause" : "physics.play"), true, playing))
            TogglePreview();
        TipOr(nullptr, "physics.play.tip", Hotkey::PlayPause);
        ui::BeginRibbonRows(2, 0.0f);
        if (Glyph(true, "##physics.reset", ui::Icon::GoStart, "physics.reset", nullptr, false, false,
                  Hotkey::GoToStart) == Press::Main)
            ResetPreview();
        // The Test ring's list: the speeds and the floor.
        const Press speed = Glyph(false, "##physics.test.speed", ui::Icon::ScaleTime, "physics.test.speed", nullptr,
                                  false, true);
        const ui::PopupAnchor speedAt = ui::RibbonIconAnchor();
        if (speed != Press::None)
            ImGui::OpenPopup("##physics.speed.menu");
        Menu("##physics.speed.menu", speedAt, edit::PhysicsSubmenu::Test, true);
        const bool floor = session != nullptr && session->PhysicsView().test.floor;
        if (Glyph(true, "##physics.test.floor", ui::Icon::Extents, "physics.test.floor", nullptr, floor) == Press::Main &&
            session != nullptr)
            session->PhysicsView().test.floor = !floor;
        ui::EndRibbonRows();
    });
}

void PhysicsRibbon::BuildTestWorld() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    ui::RibbonGroup(T("physics.test.world"), ui::Icon::Wind, [&] {
        using Press = ui::RibbonPress;
        ui::BeginRibbonRows(2, 0.0f);
        // A click turns the wind on and off; its ▾ sets it and the blast (R§25.4).
        const bool wind = session != nullptr && session->PhysicsView().test.wind;
        const Press world = Glyph(true, "##physics.test.world", ui::Icon::Wind, "physics.test.wind", nullptr, wind,
                                  true, Hotkey::Count, "physics.test.world.tip");
        const ui::PopupAnchor worldAt = ui::RibbonIconAnchor();
        if (world == Press::Main && session != nullptr)
            session->PhysicsView().test.wind = !wind;
        else if (world == Press::Menu)
            ImGui::OpenPopup("##physics.world.menu");
        else if (holdWorld_)
            ImGui::OpenPopup("##physics.world.menu", ImGuiPopupFlags_NoReopen);
        WorldMenu(worldAt);
        if (Glyph(true, "##physics.test.blast_now", ui::Icon::Blast, "physics.test.blast_now", nullptr) == Press::Main)
            ctx_.app.Edit().BlastPhysics();
        ui::EndRibbonRows();
    });
}

void PhysicsRibbon::BuildWorldFields(edit::EditSession& session) {
    edit::PhysicsTestOptions& test = session.PhysicsView().test;
    const auto channel = [](const char* label, u32& world) {
        if (ImGui::BeginCombo(label, T(edit::WorldChannelKey(world)))) {
            for (u32 c = 0; c < edit::kWorldChannels; ++c)
                if (ImGui::Selectable(Id(edit::WorldChannelKey(c)).c_str(), world == c))
                    world = c;
            ImGui::EndCombo();
        }
    };
    ImGui::PushItemWidth(ui::kPhysicsTargetComboWidth);
    // Both sections name a strength and a channel: each its own id scope.
    ImGui::PushID("wind");
    ImGui::SeparatorText(T("physics.test.wind"));
    ImGui::SliderFloat(Id("physics.test.wind_heading").c_str(), &test.windHeading, -180.0f, 180.0f, "%.0f\xC2\xB0");
    ImGui::SliderFloat(Id("physics.test.wind_rise").c_str(), &test.windRise, -60.0f, 60.0f, "%.0f\xC2\xB0");
    ImGui::SliderFloat(Id("physics.test.wind_strength").c_str(), &test.windStrength, 0.0f, 1.0f, "%.2f g");
    ImGui::SliderFloat(Id("physics.test.gusts").c_str(), &test.gusts, 0.0f, 1.0f, "%.2f");
    if (ImGui::IsItemHovered())
        ui::Tooltip(T("physics.test.gusts.tip"));
    ImGui::SliderFloat(Id("physics.test.gust_speed").c_str(), &test.gustSpeed, 0.05f, 4.0f, "%.2f");
    channel(Id("physics.test.wind_channel").c_str(), test.windChannel);
    ImGui::PopID();
    ImGui::PushID("blast");
    ImGui::SeparatorText(T("physics.test.blast"));
    ImGui::SliderFloat(Id("physics.test.blast_strength").c_str(), &test.blastStrength, 0.0f, 50.0f, "%.0f g");
    ImGui::SliderFloat(Id("physics.test.blast_radius").c_str(), &test.blastRadius, 0.1f, 5.0f, "%.2f");
    if (ImGui::IsItemHovered())
        ui::Tooltip(T("physics.test.in_heights.tip"));
    ImGui::SliderFloat(Id("physics.test.blast_height").c_str(), &test.blastHeight, -0.5f, 2.0f, "%.2f");
    if (ImGui::IsItemHovered())
        ui::Tooltip(T("physics.test.in_heights.tip"));
    channel(Id("physics.test.blast_channel").c_str(), test.blastChannel);
    ImGui::PopID();
    ImGui::PopItemWidth();
}

void PhysicsRibbon::WorldMenu(const ui::PopupAnchor& anchor) {
    ui::SetNextPopupUnder(anchor);
    if (!ImGui::BeginPopup("##physics.world.menu"))
        return;
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (session != nullptr) {
        if (wheel_)
            wheel_->BuildMenu(*session, edit::PhysicsSubmenu::TestWorld);
        BuildWorldFields(*session);
        ImGui::Spacing();
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ui::kPhysicsTargetComboWidth * 1.6f);
        ImGui::TextDisabled("%s", T("physics.test.world.note"));
        ImGui::PopTextWrapPos();
    }
    ImGui::EndPopup();
}

void PhysicsRibbon::BuildCloth() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || cloth_ == nullptr)
        return;
    const wem::Model& owner = session->Document().models[session->ModelIndex()];
    edit::PhysicsViewOptions& view = session->PhysicsView();
    const u32 picked = PickedCloth(*session);
    const wem::Cloth* pickedCloth = picked != 0 ? owner.physics.cloth(picked) : nullptr;
    const char* noPicked = pickedCloth == nullptr ? "physics.cloth.why.no_cloth_picked" : nullptr;
    const char* noRecipe = noPicked ? noPicked : !pickedCloth->recipe ? "physics.cloth.why.imported" : nullptr;
    const char* noCloth = owner.physics.cloths.empty() ? "physics.refused.no_cloth" : nullptr;
    const char* noPainted = noRecipe                           ? noRecipe
                            : !pickedCloth->recipe->pinsByHand ? "physics.cloth.pins_by_rule.none"
                                                               : nullptr;
    using Brush = edit::PhysicsViewOptions::Brush;
    using Press = ui::RibbonPress;
    // Nothing here is folded: the cloth tools are the mode (§6.1). Glyphs, as
    // a Selection group's are, and Hang's three in Cloth's own group: each
    // group after Mode reserves its folded room, and at 1280 in German seven
    // left Mode none.
    ui::RibbonGroup(T("ribbon.group.physics_cloth"), ui::Icon::Cloth, [&] {
        ui::BeginRibbonRows(3, 0.0f);
        if (Glyph(true, "##physics.cloth.new", ui::Icon::Cloth, "physics.cloth.new", nullptr, false, false,
                  Hotkey::Count, "physics.cloth.new.tip") == Press::Main)
            cloth_->NewCloth(*session);
        if (Glyph(false, "##physics.cloth.faces", ui::Icon::PickFace, "physics.cloth.faces", noRecipe, false, false,
                  Hotkey::Count, "physics.cloth.faces.tip") == Press::Main)
            ClothFaces();
        if (Glyph(true, "##physics.remake_cloth", ui::Icon::Restart, "physics.cloth.remake", noRecipe, false, false,
                  Hotkey::Count, "physics.cloth.remake.tip") == Press::Main)
            RemakeCloth();
        if (Glyph(false, "##physics.delete_cloth", ui::Icon::Delete, "physics.cloth.delete", noPicked, false, false,
                  Hotkey::Count, "physics.cloth.delete.tip") == Press::Main)
            DeleteCloth();
        // Hang: the brushes, which leave the step as it is (T14), and the rule.
        if (Glyph(true, "##physics.pin_brush", ui::Icon::Pin, "physics.pin_brush", noCloth, view.brush == Brush::Pin,
                  false, Hotkey::PhysicsPinBrush, "physics.pin_brush.tip") == Press::Main)
            ToggleBrush(true);
        if (Glyph(false, "##physics.free_brush", ui::Icon::Unlocked, "physics.free_brush", noCloth,
                  view.brush == Brush::Free, false, Hotkey::PhysicsFreeBrush, "physics.free_brush.tip") == Press::Main)
            ToggleBrush(false);
        if (Glyph(false, "##physics.cloth.pins_by_rule", ui::Icon::Restart, "physics.cloth.pins_by_rule", noPainted,
                  false, false, Hotkey::Count, "physics.cloth.pins_by_rule.tip") == Press::Main)
            session->Commit(edit::PinsByRule(session->Document(), session->ModelIndex(), picked));
        ui::EndRibbonRows();
    });
    // Choose: Faces' ways, each opening Faces; this mode's selection, so it
    // has no Selection group.
    ui::RibbonGroup(T("ribbon.group.physics_choose"), ui::Icon::PickFace, [&] {
        const auto arm = [&] {
            if (view.clothStep != edit::ClothStep::Faces || !view.chooseFaces)
                cloth_->OpenStep(*session, edit::ClothStep::Faces);
        };
        const auto command = [&](edit::ElementCommand verb) {
            arm();
            overlay_.Faces().Command(*session, verb);
        };
        using V = ui::SelectVerb;
        ui::BeginRibbonRows(3, 0.0f);
        if (Glyph(true, "##physics.cloth.by_bone", ui::Icon::ByBone, "physics.cloth.by_bone", nullptr, view.byBone,
                  false, Hotkey::Count, "physics.cloth.by_bone.tip") == Press::Main) {
            arm();
            view.byBone = !view.byBone;
        }
        if (Glyph(false, "##physics.cloth.brush", ui::Icon::RegionBrush, "physics.cloth.brush", nullptr, view.faceBrush,
                  false, Hotkey::Count, "physics.cloth.brush.tip") == Press::Main) {
            arm();
            view.faceBrush = !view.faceBrush;
        }
        if (ui::SelectGlyphWith(false, V::Linked, ui::SelectTip(V::Linked, nullptr, nullptr, Hotkey::Count)) ==
            Press::Main)
            command(edit::ElementCommand::Linked);
        bool& through = session->ElementToolState().through;
        if (ui::SelectGlyphWith(true, V::Through, ui::SelectTip(V::Through, nullptr, nullptr, Hotkey::Count), true,
                                through) == Press::Main)
            through = !through;
        if (ui::SelectGlyphWith(false, V::Grow, ui::SelectTip(V::Grow, nullptr, nullptr, Hotkey::Count)) == Press::Main)
            command(edit::ElementCommand::Grow);
        if (ui::SelectGlyphWith(false, V::Shrink, ui::SelectTip(V::Shrink, nullptr, nullptr, Hotkey::Count)) ==
            Press::Main)
            command(edit::ElementCommand::Shrink);
        if (ui::SelectGlyphWith(true, V::None, ui::SelectTip(V::None, nullptr, nullptr, Hotkey::Count)) == Press::Main)
            command(edit::ElementCommand::None);
        ui::EndRibbonRows();
    });
}

void PhysicsRibbon::BuildColliders() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || cloth_ == nullptr)
        return;
    edit::PhysicsViewOptions& view = session->PhysicsView();
    PhysicsCreateTool& create = overlay_.Create();
    const bool drawing = create.ArmedMode() == PhysicsCreateTool::Mode::Collider;
    const bool planes = edit::OffersFor(session->Profile()).planeColliders;
    // Each opens Collide with its way armed (§6.4).
    const auto collide = [&](bool fit, bool bodies) {
        cloth_->OpenStep(*session, edit::ClothStep::Collide);
        create.Disarm();
        edit::ArmClothClick(view, fit      ? edit::ClothClick::FitOnClick
                                  : bodies ? edit::ClothClick::FromBodies
                                           : edit::ClothClick::None);
    };
    ui::RibbonGroup(T("ribbon.group.physics_colliders"), ui::Icon::Envelope, [&] {
        using Press = ui::RibbonPress;
        ui::BeginRibbonRows(3, 0.0f);
        const bool fitting = view.fitOnClick && view.clothStep == edit::ClothStep::Collide;
        if (Glyph(true, "##physics.cloth.fit_on_click", ui::Icon::Envelope, "physics.cloth.fit_on_click", nullptr,
                  fitting, false, Hotkey::PhysicsAddCollider, "physics.cloth.fit_on_click.tip") == Press::Main)
            collide(!fitting, false);
        // Draw ▾: the kinds the game offers, each drawn by hand.
        const Press draw = Glyph(false, "##physics.cloth.draw", ui::Icon::Capsule, "physics.cloth.draw", nullptr,
                                 drawing, true, Hotkey::Count, "physics.cloth.collider_draw.tip");
        const ui::PopupAnchor anchor = ui::RibbonIconAnchor();
        if (draw != Press::None)
            ImGui::OpenPopup("##physics.cloth.draw.menu");
        ui::SetNextPopupUnder(anchor);
        if (ImGui::BeginPopup("##physics.cloth.draw.menu")) {
            static constexpr edit::ColliderShape kShapes[] = {edit::ColliderShape::Capsule, edit::ColliderShape::Sphere,
                                                              edit::ColliderShape::Plane};
            for (const edit::ColliderShape shape : kShapes) {
                if (shape == edit::ColliderShape::Plane && !planes)
                    continue;
                if (ImGui::MenuItem(Id(edit::ColliderShapeKey(shape)).c_str(), nullptr,
                                    drawing && create.ColliderKind() == shape)) {
                    collide(false, false);
                    create.ArmCollider(shape);
                }
            }
            ImGui::EndPopup();
        }
        const bool marking = view.fromBodies && view.clothStep == edit::ClothStep::Collide;
        if (Glyph(true, "##physics.cloth.from_bodies", ui::Icon::Capsule, "physics.cloth.from_bodies", nullptr, marking,
                  false, Hotkey::Count, "physics.cloth.from_bodies.tip") == Press::Main)
            collide(false, !marking);
        ui::EndRibbonRows();
    });
}

} // namespace whiteout::flakes

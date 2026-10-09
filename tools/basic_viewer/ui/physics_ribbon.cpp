#include "ui/physics_ribbon.h"

#include "app/viewer_app.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/physics_create.h"
#include "edit/physics_edits.h"
#include "edit/physics_ragdoll.h"
#include "edit/physics_simulate.h"
#include "edit/timeline_state.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "ui/hotkeys.h"
#include "ui/physics_create_tool.h"
#include "ui/physics_list_window.h"
#include "ui/physics_overlay.h"
#include "ui/physics_wheel.h"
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
    BuildSelection();
    if (!ctx_.app.Edit().PhysicsSimulating())
        BuildCreate();
}

void PhysicsRibbon::BuildTrailing() {
    if (ctx_.app.Edit().PhysicsSimulating()) {
        BuildSwitch();
        BuildWorld();
        BuildBake();
        return;
    }
    BuildTune();
    BuildTest();
    BuildCloth();
}

void PhysicsRibbon::BuildMode() {
    EditService& editor = ctx_.app.Edit();
    const bool simulating = editor.PhysicsSimulating();
    ui::RibbonGroup(T("physics.mode"), ui::Icon::Physics, [&] {
        const char* labels[] = {T("physics.mode.setup"), T("physics.mode.simulate")};
        const f32 width = ui::RibbonSmallButtonWidth(labels, 2);
        ui::BeginRibbonRows(2, 0.0f);
        if (ui::RibbonSmallButton("##physics.setup", ui::Icon::Settings, labels[0], true, !simulating, width))
            editor.SetPhysicsSimulate(false);
        if (ImGui::IsItemHovered())
            ui::Tooltip(T("physics.mode.setup.tip"));
        if (ui::RibbonSmallButton("##physics.simulate", ui::Icon::Animation, labels[1], true, simulating, width))
            editor.SetPhysicsSimulate(true);
        if (ImGui::IsItemHovered())
            ui::Tooltip(T("physics.mode.simulate.tip"));
        ui::EndRibbonRows();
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
/// @p kind.
template <class Verb>
void Make(edit::EditSession* session, Verb verb, edit::PhysicsPick::Kind kind = edit::PhysicsPick::Kind::Body) {
    if (!session)
        return;
    std::vector<u32> made;
    if (session->Commit(verb(session->Document(), session->ModelIndex(), &made)))
        session->PhysicsPicks().SetAll(
            edit::PicksOfMade(session->Document().models[session->ModelIndex()].physics, made, kind));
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
    // Made: the tool goes down and the cloth is picked, for its inspector.
    view.chooseFaces = false;
    view.clothFaces = 0;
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
    Brush& brush = session->PhysicsView().brush;
    const Brush wanted = pin ? Brush::Pin : Brush::Free;
    brush = brush == wanted ? Brush::None : wanted;
}

void PhysicsRibbon::TogglePreview() {
    EditService& edits = ctx_.app.Edit();
    edits.SetPhysicsPreview(!edits.PhysicsPreviewPlaying());
}

void PhysicsRibbon::ResetPreview() {
    ctx_.app.Edit().ResetPhysicsPreview();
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
        ui::Icon icon;
        const char* id;
        const char* key;
        Hotkey hotkey;
    };
    using S = edit::PhysicsSelectVerb;
    static constexpr Verb kVerbs[] = {
        {S::All, ui::Icon::SelectAll, "##physics.all", "edit.select_all", Hotkey::SelectAll},
        {S::None, ui::Icon::SelectNone, "##physics.none", "edit.select_none", Hotkey::SelectNone},
        {S::Invert, ui::Icon::SelectInvert, "##physics.invert", "edit.select_invert", Hotkey::SelectInvert},
        {S::Chain, ui::Icon::BodyChain, "##physics.chain", "physics.select.chain", Hotkey::Count},
    };
    // One row each, so the group is as narrow as its glyphs: the list, lit
    // while it is open and counting the problems (R§15); keys 1-4's filter,
    // one kind lit or none when everything is; and the selection's verbs.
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
        for (usize i = 0; i < std::size(kFilters); ++i) {
            const Filter& f = kFilters[i];
            const bool on = view.filter == f.filter;
            if (Glyph(i == 0, f.id, f.icon, f.key, nullptr, on, false, f.hotkey) == ui::RibbonPress::Main)
                view.filter = on ? edit::kPickEverything : f.filter;
        }
        for (usize i = 0; i < std::size(kVerbs); ++i) {
            const Verb& v = kVerbs[i];
            const auto chosen = edit::SelectedBy(model, picks, view.filter, v.verb);
            if (Glyph(i == 0, v.id, v.icon, v.key, chosen ? nullptr : "physics.wheel.select.nothing", false, false,
                      v.hotkey) == ui::RibbonPress::Main &&
                chosen)
                picks.SetAll(*chosen);
        }
        ui::EndRibbonRows();
    });
}

void PhysicsRibbon::BuildCreate() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const wem::Document& document = session->Document();
    const u32 model = session->ModelIndex();
    edit::PhysicsViewOptions& view = session->PhysicsView();
    const std::vector<u32> bones = Resolved(*session, edit::PhysicsNeed::Bones);
    const bool joinable = edit::JoinableCount(session->PhysicsPicks().items) != 0;
    const bool hasRagdoll = edit::ChosenRagdoll(document.models[model].physics, view.ragdoll) != 0;
    // Shift+B needs a figure only when it has neither a ragdoll nor bones.
    const char* ragdollRefusal = !bones.empty() || hasRagdoll ? nullptr : edit::CanRagdollFromRig(document, model);
    const char* bodyRefusal = edit::CanAddBodies(document, model, bones);
    const char* joinRefusal = joinable ? nullptr : "physics.refused.no_nodes";
    const char* noPicks = session->PhysicsPicks().Empty() ? "physics.refused.no_picks" : nullptr;
    ui::RibbonGroup(T("ribbon.group.physics_create"), ui::Icon::Capsule, [&] {
        using Press = ui::RibbonPress;
        // Glyphs with a ▾, so the group stays open at 1280 in every language
        // (R§10): each runs its key's verb, and its ▾ the wheel's ring of the
        // same name. A refused verb stays lit, for the ring, whose rows say
        // what each needs, and its click opens that instead.
        const auto verb = [&](bool first, const char* id, ui::Icon icon, const char* name, const char* tip,
                              const char* refusal, Hotkey hotkey, const char* popup,
                              const std::function<void()>& run) {
            if (!first)
                ImGui::SameLine(0.0f, ui::RibbonIconGap());
            std::string text = std::string(T(name)) + "\n" + hotkeys::Expand(T(tip));
            if (refusal != nullptr)
                text += "\n" + std::string(T(refusal));
            const Press press =
                ui::RibbonIconButton(id, icon, hotkeys::WithKeys(text.c_str(), hotkey).c_str(), true, false, true);
            const ui::PopupAnchor anchor = ui::RibbonIconAnchor();
            if (press == Press::Main && refusal == nullptr && run)
                run();
            else if (press != Press::None)
                ImGui::OpenPopup(popup);
            return anchor;
        };
        ui::BeginRibbonRows(2, 0.0f);
        const ui::PopupAnchor ragdollAt =
            verb(true, "##physics.ragdoll", ui::Icon::Ragdoll, "physics.ragdoll", "physics.ragdoll.tip",
                 ragdollRefusal, Hotkey::PhysicsRagdoll, "##physics.ragdoll.menu", [this] { Ragdoll(); });
        ui::SetNextPopupUnder(ragdollAt);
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
        // Body: B in the last kind; its ▾ makes one of each kind on the picked
        // bones, or arms the Create tool when none are picked.
        const ui::PopupAnchor bodyAt =
            verb(false, "##physics.body", edit::ShapeKindIcon(view.bodyKind), "physics.wheel.body",
                 "physics.add_body.tip", bodyRefusal, Hotkey::PhysicsAddBody, "##physics.body.menu",
                 [this] { AddBodies(); });
        Menu("##physics.body.menu", bodyAt, bones.empty() ? edit::PhysicsSubmenu::Body : edit::PhysicsSubmenu::BodyAs);
        const ui::PopupAnchor jointAt =
            verb(false, "##physics.joint", ui::Icon::ConeTwist, "physics.wheel.joint", "physics.connect.tip",
                 joinRefusal, Hotkey::PhysicsConnect, "##physics.joint.menu", [this] { Connect(); });
        Menu("##physics.joint.menu", jointAt, edit::PhysicsSubmenu::Joint);
        const ui::PopupAnchor setupsAt =
            verb(true, "##physics.setups", edit::SetupKindIcon(edit::SetupKind::HangingChain),
                 "physics.create.setups", "physics.create.setups.tip", nullptr, Hotkey::Count, "##physics.setups.menu",
                 nullptr);
        Menu("##physics.setups.menu", setupsAt, edit::PhysicsSubmenu::Setups);
        if (Glyph(false, "##physics.mirror", ui::Icon::Mirror, "physics.mirror", noPicks, false, false,
                  Hotkey::PhysicsMirror, "physics.mirror.tip") == Press::Main)
            Mirror();
        if (Glyph(false, "##physics.symmetric", ui::Icon::Symmetry, "physics.symmetric", nullptr, view.symmetric,
                  false, Hotkey::PhysicsSymmetric, "physics.symmetric.tip") == Press::Main)
            view.symmetric = !view.symmetric;
        ui::EndRibbonRows();
    });
}

void PhysicsRibbon::BuildTune() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const wem::Model& model = session->Document().models[session->ModelIndex()];
    const std::vector<u32> records = Resolved(*session, edit::PhysicsNeed::Records);
    const char* noRecords = records.empty() ? "physics.refused.no_picks" : nullptr;
    const char* noBodies = Resolved(*session, edit::PhysicsNeed::Bodies).empty() ? "physics.refused.no_picks" : nullptr;
    const char* noJoints = Resolved(*session, edit::PhysicsNeed::Joints).empty() ? "physics.refused.no_picks" : nullptr;
    const char* noRagdoll = BodiesOrRagdoll(*session).empty() ? "physics.refused.no_ragdoll" : nullptr;
    const bool locked = !records.empty() && edit::AllLocked(model.physics, records);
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
            Menu(popup, anchor, submenu);
        };
        using M = edit::PhysicsSubmenu;
        ui::BeginRibbonRows(3, 0.0f);
        menu(true, "##physics.tune.fit", ui::Icon::Auto, "physics.fit", noRecords, "##physics.fit.menu", M::Fit,
             [this] { Fit(); }, Hotkey::PhysicsFit);
        menu(false, "##physics.tune.shape", ui::Icon::Capsule, "physics.inspector.shapes", noBodies,
             "##physics.shape.menu", M::Shape, nullptr);
        menu(false, "##physics.tune.state", ui::Icon::Physics, "physics.menu.state", noBodies, "##physics.state.menu",
             M::State, nullptr);
        menu(true, "##physics.tune.material", ui::Icon::Envelope, "physics.menu.material", noBodies,
             "##physics.material.menu", M::Material, nullptr);
        menu(false, "##physics.tune.range", ui::Icon::ConeTwist, "physics.inspector.range", noJoints,
             "##physics.range.menu", M::Range, nullptr);
        menu(false, "##physics.tune.pivot", ui::Icon::Rotate, "physics.inspector.pivot_axes", noJoints,
             "##physics.pivot.menu", M::PivotAxes, nullptr);
        if (Glyph(true, "##physics.tune.balance", ui::Icon::Normalize, "physics.wheel.balance", noRagdoll) == Press::Main)
            Balance();
        if (Glyph(false, "##physics.tune.lock", ui::Icon::Padlock, locked ? "physics.menu.unlock" : "physics.menu.lock",
                  noRecords, locked, false, Hotkey::PhysicsLock) == Press::Main)
            session->Commit(edit::SetLocked(session->Document(), session->ModelIndex(), records, !locked));
        ui::EndRibbonRows();
    });
}

void PhysicsRibbon::BuildTest() {
    const bool playing = ctx_.app.Edit().PhysicsPreviewPlaying();
    ui::RibbonGroup(T("ribbon.group.physics_test"), ui::Icon::Play, [&] {
        using Press = ui::RibbonPress;
        if (ui::RibbonButton("##physics.play", playing ? ui::Icon::Pause : ui::Icon::Play,
                             T(playing ? "physics.pause" : "physics.play"), true, playing))
            TogglePreview();
        TipOr(nullptr, "physics.play.tip", Hotkey::PlayPause);
        using M = edit::PhysicsSubmenu;
        const auto menu = [&](bool first, const char* id, ui::Icon icon, const char* key, const char* popup,
                              M submenu, bool rowsOnly) {
            const Press press = Glyph(first, id, icon, key, nullptr, false, true);
            const ui::PopupAnchor anchor = ui::RibbonIconAnchor();
            if (press != Press::None)
                ImGui::OpenPopup(popup);
            Menu(popup, anchor, submenu, rowsOnly);
        };
        ui::BeginRibbonRows(2, 0.0f);
        if (Glyph(true, "##physics.reset", ui::Icon::GoStart, "physics.reset", nullptr, false, false,
                  Hotkey::GoToStart) == Press::Main)
            ResetPreview();
        menu(false, "##physics.test.start", ui::Icon::Sequences, "physics.test.start", "##physics.start.menu",
             M::TestStart, false);
        menu(true, "##physics.test.drop", ui::Icon::Drop, "physics.test.drop", "##physics.drop.menu", M::TestDrop,
             false);
        // The Test ring's list: the speeds and the floor.
        menu(false, "##physics.test.speed", ui::Icon::ScaleTime, "physics.test.speed", "##physics.speed.menu", M::Test,
             true);
        // The world's forces (R§25.4): a click turns the wind on and off, its
        // ▾ sets it and the blast.
        edit::EditSession* session = ctx_.app.Edit().Session();
        const bool wind = session != nullptr && session->PhysicsView().test.wind;
        const Press world = Glyph(false, "##physics.test.world", ui::Icon::Wind, "physics.test.world", nullptr, wind,
                                  true, Hotkey::Count, "physics.test.world.tip");
        const ui::PopupAnchor worldAt = ui::RibbonIconAnchor();
        if (world == Press::Main && session != nullptr)
            session->PhysicsView().test.wind = !wind;
        else if (world == Press::Menu)
            ImGui::OpenPopup("##physics.world.menu");
        else if (holdWorld_)
            ImGui::OpenPopup("##physics.world.menu", ImGuiPopupFlags_NoReopen);
        WorldMenu(worldAt);
        ui::EndRibbonRows();
    });
}

void PhysicsRibbon::WorldMenu(const ui::PopupAnchor& anchor) {
    ui::SetNextPopupUnder(anchor);
    if (!ImGui::BeginPopup("##physics.world.menu"))
        return;
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (session != nullptr) {
        if (wheel_)
            wheel_->BuildMenu(*session, edit::PhysicsSubmenu::TestWorld);
        edit::PhysicsTestOptions& test = session->PhysicsView().test;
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
        ImGui::Spacing();
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ui::kPhysicsTargetComboWidth * 1.6f);
        ImGui::TextDisabled("%s", T("physics.test.world.note"));
        ImGui::PopTextWrapPos();
    }
    ImGui::EndPopup();
}

void PhysicsRibbon::BuildCloth() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const wem::Document& document = session->Document();
    const u32 model = session->ModelIndex();
    const wem::Model& owner = document.models[model];
    edit::PhysicsViewOptions& view = session->PhysicsView();
    const std::vector<u32> bones = Resolved(*session, edit::PhysicsNeed::Bones);
    const char* noCloth = owner.physics.cloths.empty() ? "physics.refused.no_cloth" : nullptr;
    const u32 picked = PickedCloth(*session);
    const wem::Cloth* pickedCloth = picked != 0 ? owner.physics.cloth(picked) : nullptr;
    const char* noPicked = pickedCloth == nullptr ? "physics.cloth.why.no_cloth_picked" : nullptr;
    const char* noRecipe = noPicked ? noPicked : !pickedCloth->recipe ? "physics.cloth.why.imported" : nullptr;
    using Brush = edit::PhysicsViewOptions::Brush;
    // Folded: cloth, colliders and a pose stage's rig are seldom made, and
    // never beside a ragdoll (R§10).
    ui::RibbonFoldedGroup(T("ribbon.group.physics_cloth"), ui::Icon::Cloth, [&] {
        Columns({
            {"##physics.add_collider", ui::Icon::Envelope, "physics.add_collider", "physics.add_collider.tip",
             [this] { AddColliders(); }, bones.empty() ? "physics.refused.no_nodes" : nullptr, false,
             Hotkey::PhysicsAddCollider},
            {"##physics.choose_faces", ui::Icon::PickFace, "physics.cloth.choose", "physics.cloth.choose.tip",
             [this] { ChooseFaces(); }, nullptr, view.chooseFaces},
            {"##physics.make_cloth", ui::Icon::Cloth, "physics.make_cloth", "physics.make_cloth.tip",
             [this] { MakeCloth(); }, CanMakeCloth(), false, Hotkey::Apply},
            {"##physics.remake_cloth", ui::Icon::Restart, "physics.cloth.remake", "physics.cloth.remake.tip",
             [this] { RemakeCloth(); }, noRecipe},
            {"##physics.delete_cloth", ui::Icon::Delete, "physics.cloth.delete", "physics.cloth.delete.tip",
             [this] { DeleteCloth(); }, noPicked},
            {"##physics.rig_from_stage", ui::Icon::Sequences, "physics.rig_from_stage", "physics.rig_from_stage.tip",
             [this] { RigFromStage(); }, edit::CanRigFromStage(document, model, view.stage)},
            {"##physics.pin_brush", ui::Icon::Pin, "physics.pin_brush", "physics.pin_brush.tip",
             [this] { ToggleBrush(true); }, noCloth, view.brush == Brush::Pin, Hotkey::PhysicsPinBrush},
            {"##physics.free_brush", ui::Icon::Unlocked, "physics.free_brush", "physics.free_brush.tip",
             [this] { ToggleBrush(false); }, noCloth, view.brush == Brush::Free, Hotkey::PhysicsFreeBrush},
            {"##physics.show_cloth", ui::Icon::Visible, "physics.show_cloth", "physics.show_cloth.tip",
             [&view] { view.showCloth = !view.showCloth; }, nullptr, view.showCloth},
            {"##physics.show_joints", ui::Icon::Link, "physics.show_joints", "physics.show_joints.tip",
             [&view] { view.showJoints = !view.showJoints; }, nullptr, view.showJoints},
            {"##physics.show_drivers", ui::Icon::PickPoint, "physics.show_drivers", "physics.show_drivers.tip",
             [&view] { view.showDrivers = !view.showDrivers; }, nullptr, view.showDrivers},
        });
        // What Rig from stage acts on.
        ImGui::NewLine();
        ImGui::SeparatorText(T("physics.targets"));
        const bool staged = view.stage < owner.poseStages.size();
        ImGui::SetNextItemWidth(ui::kPhysicsTargetComboWidth);
        if (ImGui::BeginCombo(Id("physics.target.stage").c_str(),
                              staged ? owner.poseStages[view.stage].name.c_str() : T("physics.target.none"))) {
            for (u32 i = 0; i < owner.poseStages.size(); ++i) {
                if (owner.poseStages[i].kind != wem::StageKind::Ragdoll)
                    continue;
                if (ImGui::Selectable((owner.poseStages[i].name + "##stage" + std::to_string(i)).c_str(),
                                      view.stage == i))
                    view.stage = i;
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered())
            ui::Tooltip(T("physics.target.stage.tip"));
    });
}

} // namespace whiteout::flakes

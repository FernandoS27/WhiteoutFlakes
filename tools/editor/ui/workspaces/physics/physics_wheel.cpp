#include "ui/workspaces/physics/physics_wheel.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/edit_units.h"
#include "edit/physics_click.h"
#include "edit/physics_cloth.h"
#include "edit/physics_create.h"
#include "edit/physics_modes.h"
#include "edit/physics_ragdoll.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "ui/services/physics_cloth_tool.h"
#include "ui/ui_context.h"
#include "ui/ui_metrics.h"
#include "ui/workspaces/physics/physics_cloth_panel.h"
#include "ui/workspaces/physics/physics_create_tool.h"
#include "ui/workspaces/physics/physics_list_window.h"
#include "ui/workspaces/physics/physics_overlay.h"
#include "ui/workspaces/physics/physics_panel.h"
#include "ui/workspaces/physics/physics_ribbon.h"

#include <whiteout/models/wem/physics/materials.h>

#include <algorithm>
#include <cstdio>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
using edit::PhysicsSubmenu;
using C = edit::PhysicsWheelCommand;
using Kind = edit::PhysicsPick::Kind;

/// The popup's half of a ring. The items point into @p ring's strings, so the
/// ring outlives the entries for the length of the draw.
std::vector<WheelEntry> EntriesOf(const edit::PhysicsWheelRing& ring) {
    std::vector<WheelEntry> entries;
    entries.reserve(ring.items.size());
    for (const edit::PhysicsWheelItem& item : ring.items) {
        WheelEntry entry;
        entry.item.icon = item.icon;
        entry.item.label = item.label.c_str();
        entry.item.enabled = item.enabled;
        entry.item.submenu = item.opens != PhysicsSubmenu::None;
        entry.item.note = item.note.empty() ? nullptr : item.note.c_str();
        entry.item.check = item.check;
        entry.opens = static_cast<u8>(item.opens);
        entry.id = item.id;
        entry.sticky = item.sticky;
        entries.push_back(entry);
    }
    return entries;
}

/// The body the primary is, or the first on the bone it is.
const wem::PhysicsBody* PrimaryBody(const wem::Model& model, const edit::PhysicsSelection& picks) {
    const edit::PhysicsPick* primary = picks.Primary();
    if (primary == nullptr)
        return nullptr;
    return primary->kind == Kind::Body   ? model.physics.body(primary->id)
           : primary->kind == Kind::Bone ? model.physics.firstBodyOn(primary->id)
                                         : nullptr;
}

edit::PhysicsReach ReachOf(const wem::Model& model, const edit::PhysicsSelection& picks, edit::PhysicsNeed need) {
    const edit::PhysicsResolved resolved = edit::Resolve(model, picks, need);
    return {resolved.applied, resolved.of};
}

} // namespace

PhysicsWheel::PhysicsWheel(UiContext& ctx, PhysicsOverlay& overlay, PhysicsListWindow& list, PhysicsPanel& panel,
                           PhysicsRibbon& ribbon)
    : ctx_(ctx), overlay_(overlay), list_(list), panel_(panel), ribbon_(ribbon) {}

edit::PhysicsWheelState PhysicsWheel::State(const edit::EditSession& session, edit::PhysicsRing ring) const {
    const wem::Document& document = session.Document();
    const u32 m = session.ModelIndex();
    const wem::Model& model = document.models[m];
    const edit::PhysicsSelection& picks = session.PhysicsPicks();
    const edit::PhysicsViewOptions& view = session.PhysicsView();
    edit::PhysicsWheelState state;
    state.tr = [](const char* key) { return i18n::tr(key); };
    state.format = &i18n::FormatArgs;
    state.ring = ring;
    state.bones = ReachOf(model, picks, edit::PhysicsNeed::Bones);
    state.bodies = ReachOf(model, picks, edit::PhysicsNeed::Bodies);
    state.joints = ReachOf(model, picks, edit::PhysicsNeed::Joints);
    state.records = ReachOf(model, picks, edit::PhysicsNeed::Records);
    state.playing = ctx_.app.Edit().PhysicsPreviewPlaying();
    state.filter = view.filter;
    state.bodyKind = view.bodyKind;
    state.jointKind = view.jointKind;
    state.forceKind = view.forceKind;
    state.forceVolume = view.forceVolume;
    if (const edit::PhysicsPick* primary = picks.Primary(); primary != nullptr && primary->kind == Kind::Force)
        if (const wem::ForceFieldPayload* field = edit::ForceFieldOf(model, primary->id)) {
            state.fieldKind = field->kind;
            state.fieldVolume = field->volume;
        }
    state.showJoints = view.showJoints;
    state.showCloth = view.showCloth;
    state.showDrivers = view.showDrivers;
    state.anyHidden = !view.hidden.empty() || view.isolated;
    state.mode = view.mode;
    state.toolLit = view.mode == edit::PhysicsMode::Rig && panel_.Rig().Lit() != edit::PhysicsTool::None;
    for (u32 i = 0; i < model.poseStages.size(); ++i)
        if (model.poseStages[i].kind == wem::StageKind::Ragdoll)
            state.stages.push_back({i, model.poseStages[i].name, edit::CanRigFromStage(document, m, i)});
    const std::vector<u32> bones = edit::Resolve(model, picks, edit::PhysicsNeed::Bones).ids;
    state.addBody = edit::CanAddBodies(document, m, bones);
    state.ragdoll = edit::CanRagdollFromRig(document, m);
    state.hasRagdoll = edit::ChosenRagdoll(model.physics, view.ragdoll) != 0;
    state.symmetric = view.symmetric;
    state.test = view.test;
    state.offers = edit::OffersFor(session.Profile());
    state.unit = edit::EditSize(document, 1.0f);
    for (u32 c = 0; c < document.clips.size(); ++c)
        if (document.clips[c].model == m)
            state.clips.emplace_back(c, document.clips[c].name);
    state.meshPicks = !MeshPickPoints(const_cast<edit::EditSession&>(session)).empty();
    for (u32 v = 0; v < static_cast<u32>(edit::PhysicsSelectVerb::Count); ++v)
        state.selectable[v] =
            edit::SelectedBy(model, picks, view.filter, static_cast<edit::PhysicsSelectVerb>(v)).has_value();
    state.selectable[static_cast<usize>(edit::PhysicsSelectVerb::WithProblems)] = !PhysicsProblemsOf(session, ctx_.app.Edit().SimulateRecording()).empty();
    if (const edit::PhysicsPick* primary = picks.Primary()) {
        if (const wem::PhysicsBody* body = primary->kind == Kind::Body ? model.physics.body(primary->id) : nullptr) {
            state.state = edit::BodyStateOf(model.physics, *body, wem::GameOf(document.defaultProfile));
            if (body->sc2)
                state.material = body->sc2->physicsMaterial;
        }
        if (const wem::PhysicsJoint* joint = primary->kind == Kind::Joint ? model.physics.joint(primary->id) : nullptr) {
            state.kind = joint->kind;
            state.collide = joint->collideConnected;
            for (u32 op = 0; op < static_cast<u32>(edit::JointFrameOp::Count); ++op)
                state.reframe[op] = edit::CanReframe(model, *joint, static_cast<edit::JointFrameOp>(op));
        }
        const wem::PhysicsBody* body = primary->kind == Kind::Body   ? model.physics.body(primary->id)
                                       : primary->kind == Kind::Bone ? model.physics.firstBodyOn(primary->id)
                                                                     : nullptr;
        if (body != nullptr && !body->shapes.empty()) {
            state.shapes = static_cast<u32>(body->shapes.size());
            state.shapeKind = body->shapes[std::min<u32>(picks.shape, state.shapes - 1)].kind;
        }
    }
    state.locked = edit::AllLocked(model.physics, edit::Resolve(model, picks, edit::PhysicsNeed::Records).ids);
    // Cloth's rings (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §9).
    const edit::PhysicsPick* primary = picks.Primary();
    if (const wem::Cloth* cloth =
            primary != nullptr && primary->kind == Kind::Cloth ? model.physics.cloth(primary->id) : nullptr) {
        state.clothRecipe = cloth->recipe.has_value();
        state.pinsPainted = cloth->recipe && cloth->recipe->pinsByHand;
        state.clothPreset = wem::MatchClothPreset(*cloth);
    }
    const wem::ClothCollider* collider =
        primary != nullptr && primary->kind == Kind::Collider ? model.physics.collider(primary->id) : nullptr;
    for (const wem::Cloth& cloth : model.physics.cloths) {
        std::string name;
        if (cloth.recipe) {
            name = cloth.recipe->name;
        } else {
            char text[96];
            i18n::Format(text, sizeof text, "physics.section_name", static_cast<int>(cloth.cage.mesh),
                         static_cast<int>(cloth.cage.section));
            name = text;
        }
        const bool uses = collider != nullptr &&
                          std::find(cloth.colliders.begin(), cloth.colliders.end(), collider->id) != cloth.colliders.end();
        state.cloths.push_back({cloth.id, std::move(name), uses});
    }
    using Brush = edit::PhysicsViewOptions::Brush;
    state.brush = view.brush == Brush::Pin ? 1 : view.brush == Brush::Free ? 2 : 0;
    state.fitOnClick = view.fitOnClick;
    state.fromBodies = view.fromBodies;
    state.byBone = view.byBone;
    state.faceBrush = view.faceBrush;
    state.through = const_cast<edit::EditSession&>(session).ElementToolState().through;
    if (overlay_.Create().ArmedMode() == PhysicsCreateTool::Mode::Collider)
        state.drawing = overlay_.Create().ColliderKind();
    state.wholeModel = wem::GameOf(session.Profile()) == wem::Game::StarCraft;
    return state;
}

void PhysicsWheel::Build() {
    ViewerApp& app = ctx_.app;
    const DocumentState& doc = app.Documents().ActiveState();
    edit::EditSession* session = app.Edit().Session();
    const bool shown = doc.mode == ViewerMode::Edit && session && doc.workspace == Workspace::Physics &&
                       session->ModelIndex() < session->Document().models.size();
    if (!shown) {
        StandDown();
        return;
    }
    // Another document's buffer: a ring opened on one model must not fire on
    // the next tab's.
    if (session != session_) {
        popup_.Close();
        session_ = session;
    }

    const ImGuiIO& io = ImGui::GetIO();
    const bool harness = shotHold_;
    if (!popup_.IsOpen()) {
        // R§9.1's precedence, highest first: ImGui wants the mouse; a left
        // drag is in flight; the Create tool is armed, or has just taken this
        // click as its step back. The wheel is last.
        const bool taken = io.WantCaptureMouse || ImGui::IsMouseDown(ImGuiMouseButton_Left) ||
                           overlay_.Dragging() || overlay_.Create().Busy() || overlay_.TookRightClick();
        if ((taken || !WheelPopup::QuickRightClick()) && !harness)
            return;
        const ImVec2 at = harness ? ImGui::GetMainViewport()->GetCenter() : io.MousePos;
        // A right click on something not picked picks it, as the node wheel's
        // does (R§9.1), but in the Ragdoll tab, where the picks are the plan.
        // The overlay is built first, so `Hovered` is this frame's; the
        // harness opens its ring on a staged selection.
        if (!harness && !panel_.RagdollShowing())
            if (const std::optional<edit::PhysicsPick>& under = overlay_.Hovered();
                under && !session->PhysicsPicks().Contains(*under))
                session->PhysicsPicks().Set(*under);
        // Which ring is decided here, and does not change while it is up.
        ring_ = edit::PhysicsRingOf(session->PhysicsPicks(), app.Edit().PhysicsPreviewPlaying(),
                                    session->PhysicsView().mode);
        session_ = session;
        popup_.Open(at, harness);
        if (harness && shotSubmenu_ != PhysicsSubmenu::None)
            popup_.OpenSubmenu(static_cast<u8>(shotSubmenu_));
    }

    const auto open = static_cast<PhysicsSubmenu>(popup_.Submenu());
    const edit::PhysicsWheelState state = State(*session, ring_);
    const edit::PhysicsWheelRing first = edit::BuildPhysicsRing(state);
    const edit::PhysicsWheelRing child =
        open != PhysicsSubmenu::None ? edit::BuildPhysicsSubmenu(open, state) : edit::PhysicsWheelRing{};
    const std::vector<WheelEntry> firstEntries = EntriesOf(first);
    const std::vector<WheelEntry> childEntries = EntriesOf(child);

    tools::WheelStyle style;
    style.radius = ui::kNodeWheelRadius;
    style.deadZone = ui::kNodeWheelDeadZone;
    style.reach = ui::kNodeWheelReach;
    style.rowWidth = ui::kSkinWheelRowWidth;
    const WheelPopup::Outcome outcome = popup_.Build(firstEntries, first.sectors, childEntries, child.sectors, style);
    // Up this frame, or dismissed by this frame's click: the overlay keeps its
    // hands off the next one, so a click that closed the ring picks nothing.
    overlay_.BlockForFrame();
    if (outcome.fired != tools::kNoSector) {
        const std::vector<WheelEntry>& from = outcome.ring == 0 ? firstEntries : childEntries;
        Run(*session, from[static_cast<usize>(outcome.fired)].id);
    }
}

void PhysicsWheel::StandDown() {
    popup_.Close();
    shotHold_ = false;
    session_ = nullptr;
}

void PhysicsWheel::BuildMenu(edit::EditSession& session, PhysicsSubmenu submenu, bool rowsOnly) {
    const edit::PhysicsRing ring = edit::PhysicsRingOf(session.PhysicsPicks(), ctx_.app.Edit().PhysicsPreviewPlaying(),
                                                       session.PhysicsView().mode);
    MenuRows(session, State(session, ring), submenu, rowsOnly);
}

void PhysicsWheel::MenuRows(edit::EditSession& session, const edit::PhysicsWheelState& state, PhysicsSubmenu submenu,
                            bool rowsOnly) {
    const edit::PhysicsWheelRing ring = edit::BuildPhysicsSubmenu(submenu, state);
    const usize sectors = static_cast<usize>(ring.sectors);
    for (usize i = rowsOnly ? sectors : 0; i < ring.items.size(); ++i) {
        const edit::PhysicsWheelItem& item = ring.items[i];
        // An empty direction keeps the ring's shape; a menu has none to keep.
        if (item.label.empty())
            continue;
        if (i == sectors && sectors > 0 && !rowsOnly)
            ImGui::Separator();
        ImGui::PushID(static_cast<i32>(i));
        if (item.opens != PhysicsSubmenu::None) {
            if (ImGui::BeginMenu(item.label.c_str(), item.enabled)) {
                MenuRows(session, state, item.opens, false);
                ImGui::EndMenu();
            }
        } else if (ImGui::MenuItem(item.label.c_str(), nullptr, item.check == tools::WheelCheck::On, item.enabled)) {
            Run(session, item.id);
        }
        if (!item.note.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ui::Tooltip(item.note.c_str());
        ImGui::PopID();
    }
}

void PhysicsWheel::Run(edit::EditSession& session, u32 id) {
    const u32 arg = edit::PhysicsWheelArgOf(id);
    wem::Document& document = session.Document();
    const u32 m = session.ModelIndex();
    const wem::Model& model = document.models[m];
    edit::PhysicsSelection& picks = session.PhysicsPicks();
    edit::PhysicsViewOptions& view = session.PhysicsView();
    const auto ids = [&](edit::PhysicsNeed need) { return edit::Resolve(model, picks, need).ids; };
    switch (edit::PhysicsWheelCommandOf(id)) {
    case C::AddBody:
        ribbon_.AddBodies();
        break;
    case C::AddBodyAs:
        view.bodyKind = static_cast<wem::PhysicsShapeKind>(arg);
        ribbon_.AddBodies();
        break;
    // The tools stand in the Create tab, which comes up with them.
    case C::ArmBody:
        panel_.ShowTab(PhysicsPanel::Tab::Create);
        overlay_.Create().ArmBody(static_cast<wem::PhysicsShapeKind>(arg), view);
        break;
    case C::ArmForce:
        panel_.ShowTab(PhysicsPanel::Tab::Create);
        overlay_.Create().ArmForce(static_cast<wem::ForceKind>(arg), view.forceVolume, view);
        break;
    case C::ForceVolume:
        view.forceVolume = static_cast<wem::ForceVolume>(arg);
        if (overlay_.Create().ArmedMode() == PhysicsCreateTool::Mode::Force)
            overlay_.Create().ArmForce(overlay_.Create().ForceKind(), view.forceVolume, view);
        break;
    case C::SetForceKind:
    case C::SetForceVolume: {
        std::vector<edit::ForceState> fields;
        for (const edit::PhysicsPick& pick : session.PhysicsPicks().items)
            if (const wem::ForceFieldPayload* field =
                    pick.kind == Kind::Force ? edit::ForceFieldOf(model, pick.id) : nullptr) {
                edit::ForceState state{pick.id, *field};
                if (edit::PhysicsWheelCommandOf(id) == C::SetForceKind)
                    state.field.kind = static_cast<wem::ForceKind>(arg);
                else
                    state.field.volume = static_cast<wem::ForceVolume>(arg);
                fields.push_back(state);
            }
        session.Commit(edit::SetForceFields(document, m, fields));
        break;
    }
    case C::Wind:
        view.test.wind = !view.test.wind;
        break;
    case C::Blast:
        ctx_.app.Edit().BlastPhysics();
        break;
    case C::BlastAtStart:
        view.test.blastAtStart = !view.test.blastAtStart;
        break;
    case C::ArmJoin:
        panel_.ShowTab(PhysicsPanel::Tab::Create);
        overlay_.Create().ArmJoin(static_cast<wem::JointKind>(arg), view);
        break;
    case C::Join:
        ribbon_.Connect();
        break;
    case C::Ragdoll:
        ribbon_.RunRagdoll(static_cast<edit::RagdollCommand>(arg));
        break;
    case C::Fit:
        ribbon_.Fit();
        break;
    case C::Mirror:
        ribbon_.Mirror();
        break;
    case C::Delete:
        ribbon_.Delete();
        break;
    case C::Lock:
        session.Commit(edit::SetLocked(document, m, ids(edit::PhysicsNeed::Records), arg != 0));
        break;
    case C::Retype:
        session.Commit(edit::RetypeJoints(document, m, ids(edit::PhysicsNeed::Joints), static_cast<wem::JointKind>(arg)));
        break;
    case C::SetState:
        session.Commit(edit::SetBodiesState(document, m, ids(edit::PhysicsNeed::Bodies), static_cast<edit::BodyState>(arg)));
        break;
    case C::SetMaterial:
        session.Commit(edit::SetBodiesMaterial(document, m, ids(edit::PhysicsNeed::Bodies), arg));
        break;
    case C::Collide:
        session.Commit(edit::SetCollide(document, m, ids(edit::PhysicsNeed::Joints), arg != 0));
        break;
    case C::Setup:
        ribbon_.Setup(static_cast<edit::SetupKind>(arg));
        break;
    case C::OpenSetups:
        panel_.ShowSetups();
        break;
    case C::Play:
        ribbon_.TogglePreview();
        break;
    case C::Reset:
        ribbon_.ResetPreview();
        break;
    case C::Filter:
        view.filter = static_cast<u8>(arg);
        break;
    case C::List:
        list_.Open();
        break;
    case C::Select:
        if (static_cast<edit::PhysicsSelectVerb>(arg) == edit::PhysicsSelectVerb::WithProblems)
            picks.SetAll(edit::ProblemPicks(PhysicsProblemsOf(session, ctx_.app.Edit().SimulateRecording())));
        else if (const auto chosen = edit::SelectedBy(model, picks, view.filter, static_cast<edit::PhysicsSelectVerb>(arg)))
            picks.SetAll(*chosen);
        break;
    case C::View:
        edit::ApplyView(model, picks, static_cast<edit::PhysicsViewVerb>(arg), view);
        break;
    case C::Frame:
        overlay_.FrameSelection();
        break;
    case C::FrameAll: {
        edit::PhysicsSelection all;
        all.SetAll(edit::AllPicks(model, edit::kPickEverything));
        overlay_.FramePicks(all);
        break;
    }
    case C::ShowJoints:
        view.showJoints = !view.showJoints;
        break;
    case C::ShowCloth:
        view.showCloth = !view.showCloth;
        break;
    case C::ShowDrivers:
        view.showDrivers = !view.showDrivers;
        break;
    case C::Mode:
        ctx_.app.Edit().SetPhysicsMode(static_cast<edit::PhysicsMode>(arg));
        break;
    case C::FitBones:
        ribbon_.FitToBones();
        break;
    case C::ToolDown:
        overlay_.Create().Disarm();
        panel_.Rig().LightAuto(false);
        break;
    case C::RigFromStage:
        view.stage = arg;
        ribbon_.RigFromStage();
        break;
    // The active shape of the primary body (R§13.2, §13.3).
    case C::ChangeShape:
        if (const wem::PhysicsBody* body = PrimaryBody(model, picks))
            session.Commit(edit::ChangeShape(document, m, body->id, picks.shape, static_cast<wem::PhysicsShapeKind>(arg)));
        break;
    case C::AddShape:
        if (const wem::PhysicsBody* body = PrimaryBody(model, picks))
            session.Commit(edit::AddShape(document, m, body->id, view.bodyKind));
        break;
    case C::RemoveShape:
        if (const wem::PhysicsBody* body = PrimaryBody(model, picks))
            session.Commit(edit::RemoveShape(document, m, body->id, picks.shape));
        break;
    case C::FitMesh:
        ribbon_.FitToMeshSelection();
        break;
    case C::FitBoneLength:
        ribbon_.FitToBoneLength();
        break;
    case C::Scale:
        ribbon_.Scale(arg != 0);
        break;
    case C::ClearOverlaps:
        ribbon_.ClearOverlaps();
        break;
    case C::Balance:
        ribbon_.Balance();
        break;
    case C::FromAnimation:
        ribbon_.LimitsFromAnimation({}, 10.0f * 3.14159265f / 180.0f);
        break;
    case C::Symmetric:
        view.symmetric = !view.symmetric;
        break;
    // The Test's options; a new start or drop takes from the next run on, so
    // the run starts again.
    case C::TestStart:
        view.test.start = static_cast<edit::PhysicsTestOptions::Start>(arg);
        ctx_.app.Edit().ResetPhysicsPreview();
        break;
    case C::TestClip:
        view.test.start = edit::PhysicsTestOptions::Start::Clip;
        view.test.clip = arg;
        view.test.startTime = 0.0f;
        ctx_.app.Edit().ResetPhysicsPreview();
        break;
    case C::TestDrop:
        view.test.drop = static_cast<f32>(arg);
        ctx_.app.Edit().ResetPhysicsPreview();
        break;
    case C::TestRandomTilt:
        view.test.randomTilt = !view.test.randomTilt;
        ctx_.app.Edit().ResetPhysicsPreview();
        break;
    case C::TestSpeed:
        view.test.speed = arg == 0 ? 1.0f : arg == 1 ? 0.5f : 0.25f;
        break;
    case C::TestFloor:
        view.test.floor = !view.test.floor;
        break;
    case C::Range:
        session.Commit(edit::ApplyRangeTo(document, m, ids(edit::PhysicsNeed::Joints), static_cast<edit::RangePreset>(arg)));
        break;
    case C::Reframe:
        session.Commit(edit::ReframeJoints(document, m, ids(edit::PhysicsNeed::Joints), static_cast<edit::JointFrameOp>(arg)));
        break;
    // Cloth's (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §9), each opening the step
    // it belongs to.
    case C::NewCloth:
        panel_.Cloth().NewCloth(session);
        break;
    case C::ClothFaces:
        ribbon_.ClothFaces();
        break;
    case C::ClothRemake:
        ribbon_.RemakeCloth();
        break;
    case C::ClothDelete:
        ribbon_.DeleteCloth();
        break;
    case C::ClothPreset: {
        const edit::PhysicsPick* primary = picks.Primary();
        const wem::Cloth* cloth =
            primary != nullptr && primary->kind == Kind::Cloth ? model.physics.cloth(primary->id) : nullptr;
        if (cloth != nullptr && arg < wem::Sc2ClothPresets().size()) {
            wem::Cloth changed = *cloth;
            wem::ApplyClothPreset(changed, wem::Sc2ClothPresets()[arg]);
            session.Commit(edit::SetCloth(document, m, changed));
        }
        break;
    }
    case C::Brush:
        if (view.clothStep == edit::ClothStep::Faces)
            panel_.Cloth().OpenStep(session, edit::ClothStep::Hang);
        ribbon_.ToggleBrush(arg != 0);
        break;
    case C::PinsByRule:
        if (const edit::PhysicsPick* primary = picks.Primary(); primary != nullptr && primary->kind == Kind::Cloth)
            session.Commit(edit::PinsByRule(document, m, primary->id));
        break;
    case C::FitOnClick:
    case C::FromBodies: {
        const bool fit = edit::PhysicsWheelCommandOf(id) == C::FitOnClick;
        const bool on = !(fit ? view.fitOnClick : view.fromBodies);
        panel_.Cloth().OpenStep(session, edit::ClothStep::Collide);
        overlay_.Create().Disarm();
        edit::ArmClothClick(view, !on ? edit::ClothClick::None
                                  : fit ? edit::ClothClick::FitOnClick
                                        : edit::ClothClick::FromBodies);
        break;
    }
    case C::DrawCollider:
        panel_.Cloth().OpenStep(session, edit::ClothStep::Collide);
        view.fitOnClick = view.fromBodies = false;
        overlay_.Create().ArmCollider(static_cast<edit::ColliderShape>(arg));
        break;
    case C::UsedBy: {
        const edit::PhysicsPick* primary = picks.Primary();
        const wem::Cloth* cloth = model.physics.cloth(arg);
        if (primary != nullptr && primary->kind == Kind::Collider && cloth != nullptr) {
            wem::Cloth changed = *cloth;
            if (std::find(changed.colliders.begin(), changed.colliders.end(), primary->id) != changed.colliders.end())
                std::erase(changed.colliders, primary->id);
            else
                changed.colliders.push_back(primary->id);
            session.Commit(edit::SetCloth(document, m, changed));
        }
        break;
    }
    case C::ChooseWay:
        if (view.clothStep != edit::ClothStep::Faces || !view.chooseFaces)
            panel_.Cloth().OpenStep(session, edit::ClothStep::Faces);
        if (arg == 0)
            view.byBone = !view.byBone;
        else if (arg == 1)
            view.faceBrush = !view.faceBrush;
        else
            session.ElementToolState().through = !session.ElementToolState().through;
        break;
    case C::ChooseCommand:
        if (view.clothStep != edit::ClothStep::Faces || !view.chooseFaces)
            panel_.Cloth().OpenStep(session, edit::ClothStep::Faces);
        overlay_.Faces().Command(session, static_cast<edit::ElementCommand>(arg));
        break;
    // What the Test lets go, which starts the run again; Loop takes at once.
    case C::TestRagdolls:
        view.test.ragdolls = static_cast<edit::PhysicsTestOptions::Ragdolls>(arg);
        ctx_.app.Edit().ResetPhysicsPreview();
        break;
    case C::TestLoop:
        view.test.loop = !view.test.loop;
        break;
    case C::None:
    case C::Count:
        break;
    }
}

} // namespace whiteout::flakes

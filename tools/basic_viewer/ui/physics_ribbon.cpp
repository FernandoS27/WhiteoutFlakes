#include "ui/physics_ribbon.h"

#include "app/viewer_app.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/physics_edits.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "ui/hotkeys.h"
#include "ui/physics_overlay.h"
#include "ui/ui_context.h"

#include <imgui.h>

#include <algorithm>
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

/// The ids of @p made that are bodies, else all of them: what a new thing
/// leaves picked.
std::vector<u32> BodiesFirst(const wem::PhysicsSet& physics, const std::vector<u32>& made) {
    std::vector<u32> bodies;
    for (const u32 id : made)
        if (physics.body(id) != nullptr)
            bodies.push_back(id);
    return bodies.empty() ? made : bodies;
}

} // namespace

PhysicsRibbon::PhysicsRibbon(UiContext& ctx, PhysicsOverlay& overlay) : ctx_(ctx), overlay_(overlay) {}

void PhysicsRibbon::Build() {
    BuildCreate();
    BuildEdit();
    BuildCloth();
    BuildPreview();
}

// ---- The verbs --------------------------------------------------------------

namespace {

/// Commits what @p verb makes into @p session and picks it.
template <class Verb>
void Make(edit::EditSession* session, Verb verb) {
    if (!session)
        return;
    std::vector<u32> made;
    if (session->Commit(verb(session->Document(), session->ModelIndex(), &made)))
        session->PhysicsView().picked =
            BodiesFirst(session->Document().models[session->ModelIndex()].physics, made);
}

} // namespace

void PhysicsRibbon::AddBodies() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    Make(session, [&](wem::Document& document, u32 model, std::vector<u32>* made) {
        return edit::AddBodies(document, model, session->PhysicsView().nodes, made);
    });
}

void PhysicsRibbon::Ragdoll() {
    Make(ctx_.app.Edit().Session(), [](wem::Document& document, u32 model, std::vector<u32>* made) {
        return edit::RagdollFromRig(document, model, T("physics.rig.ragdoll"), made);
    });
}

void PhysicsRibbon::AddColliders() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    Make(session, [&](wem::Document& document, u32 model, std::vector<u32>* made) {
        return edit::AddColliders(document, model, session->PhysicsView().nodes, made);
    });
}

void PhysicsRibbon::Connect() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    std::vector<u32> made;
    const std::vector<u32> picked = session->PhysicsView().picked;
    // The new joint is picked, for its handles.
    if (session->Commit(edit::ConnectBodies(session->Document(), session->ModelIndex(), picked, &made)))
        session->PhysicsView().picked = made;
}

void PhysicsRibbon::MakeCloth() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    Make(session, [&](wem::Document& document, u32 model, std::vector<u32>* made) {
        const edit::PhysicsViewOptions& view = session->PhysicsView();
        return edit::MakeCloth(document, model, view.clothMesh, view.clothSection, made);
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
        session->Commit(edit::FitShapes(session->Document(), session->ModelIndex(), session->PhysicsView().picked));
}

void PhysicsRibbon::Mirror() {
    // Warcraft III's +Y is the figure's left: a character mirrors across XZ.
    Make(ctx_.app.Edit().Session(), [&](wem::Document& document, u32 model, std::vector<u32>* made) {
        const std::vector<u32> picked = ctx_.app.Edit().Session()->PhysicsView().picked;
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

void PhysicsRibbon::BuildCreate() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const wem::Document& document = session->Document();
    const u32 model = session->ModelIndex();
    const edit::PhysicsViewOptions& view = session->PhysicsView();
    ui::RibbonGroup(T("ribbon.group.physics_create"), ui::Icon::Capsule, [&] {
        Columns({
            {"##physics.add_body", ui::Icon::Capsule, "physics.add_body", "physics.add_body.tip",
             [this] { AddBodies(); }, edit::CanAddBodies(document, model, view.nodes), false, Hotkey::PhysicsAddBody},
            {"##physics.ragdoll", ui::Icon::Physics, "physics.ragdoll", "physics.ragdoll.tip", [this] { Ragdoll(); },
             edit::CanRagdollFromRig(document, model), false, Hotkey::PhysicsRagdoll},
            {"##physics.add_collider", ui::Icon::Envelope, "physics.add_collider", "physics.add_collider.tip",
             [this] { AddColliders(); }, view.nodes.empty() ? "physics.refused.no_nodes" : nullptr, false,
             Hotkey::PhysicsAddCollider},
            {"##physics.connect", ui::Icon::Link, "physics.connect", "physics.connect.tip", [this] { Connect(); },
             edit::CanConnect(document, model, view.picked), false, Hotkey::PhysicsConnect},
            {"##physics.make_cloth", ui::Icon::Cloth, "physics.make_cloth", "physics.make_cloth.tip",
             [this] { MakeCloth(); }, edit::CanMakeCloth(document, model, view.clothMesh, view.clothSection)},
            {"##physics.rig_from_stage", ui::Icon::Sequences, "physics.rig_from_stage", "physics.rig_from_stage.tip",
             [this] { RigFromStage(); }, edit::CanRigFromStage(document, model, view.stage)},
        });
    });
}

void PhysicsRibbon::BuildEdit() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const char* none = session->PhysicsView().picked.empty() ? "physics.refused.no_picks" : nullptr;
    ui::RibbonGroup(T("ribbon.group.physics_edit"), ui::Icon::Edit, [&] {
        Columns({
            {"##physics.fit", ui::Icon::Auto, "physics.fit", "physics.fit.tip", [this] { Fit(); }, none, false,
             Hotkey::PhysicsFit},
            {"##physics.mirror", ui::Icon::Mirror, "physics.mirror", "physics.mirror.tip", [this] { Mirror(); }, none,
             false, Hotkey::PhysicsMirror},
            {"##physics.delete", ui::Icon::Delete, "physics.delete", "physics.delete.tip", [this] { Delete(); }, none,
             false, Hotkey::Delete},
        });
    });
}

void PhysicsRibbon::BuildCloth() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    edit::PhysicsViewOptions& view = session->PhysicsView();
    const bool cloth = !session->Document().models[session->ModelIndex()].physics.cloths.empty();
    const char* noCloth = cloth ? nullptr : "physics.refused.no_cloth";
    using Brush = edit::PhysicsViewOptions::Brush;
    ui::RibbonGroup(T("ribbon.group.physics_cloth"), ui::Icon::Cloth, [&] {
        Columns({
            {"##physics.pin_brush", ui::Icon::Pin, "physics.pin_brush", "physics.pin_brush.tip",
             [this] { ToggleBrush(true); }, noCloth, view.brush == Brush::Pin, Hotkey::PhysicsPinBrush},
            {"##physics.free_brush", ui::Icon::Unlocked, "physics.free_brush", "physics.free_brush.tip",
             [this] { ToggleBrush(false); }, noCloth, view.brush == Brush::Free, Hotkey::PhysicsFreeBrush},
            {"##physics.show_cloth", ui::Icon::Visible, "physics.show_cloth", "physics.show_cloth.tip",
             [&view] { view.showCloth = !view.showCloth; }, nullptr, view.showCloth},
            {"##physics.show_joints", ui::Icon::Link, "physics.show_joints", "physics.show_joints.tip",
             [&view] { view.showJoints = !view.showJoints; }, nullptr, view.showJoints},
        });
    });
}

void PhysicsRibbon::BuildPreview() {
    const bool playing = ctx_.app.Edit().PhysicsPreviewPlaying();
    ui::RibbonGroup(T("ribbon.group.physics_preview"), ui::Icon::Play, [&] {
        if (ui::RibbonButton("##physics.play", playing ? ui::Icon::Pause : ui::Icon::Play,
                             T(playing ? "physics.pause" : "physics.play"), true, playing))
            TogglePreview();
        if (ImGui::IsItemHovered())
            ui::Tooltip(hotkeys::WithKeys(T("physics.play.tip"), Hotkey::PlayPause).c_str());
        ImGui::SameLine();
        Columns({
            {"##physics.reset", ui::Icon::GoStart, "physics.reset", "physics.reset.tip", [this] { ResetPreview(); },
             nullptr, false, Hotkey::GoToStart},
        });
    });
}

} // namespace whiteout::flakes

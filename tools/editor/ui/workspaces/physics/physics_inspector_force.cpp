// The Physics inspector's force field form (physics_inspector.h).

#include "ui/workspaces/physics/physics_inspector.h"

#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/node_edits.h"
#include "edit/physics_death.h"
#include "edit/physics_edits.h"
#include "edit/physics_forces.h"
#include "edit/physics_wheel_commands.h"
#include "imgui_ribbon.h"
#include "ui/force_channels.h"
#include "ui/hotkeys.h"
#include "ui/widgets.h"
#include "ui/workspaces/physics/physics_create_tool.h"
#include "ui/workspaces/physics/physics_list_window.h"
#include "ui/workspaces/physics/physics_overlay.h"
#include "ui/workspaces/physics/physics_panel.h"
#include "ui/workspaces/physics/physics_ribbon.h"
#include "ui/workspaces/physics/physics_widgets.h"

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
using Kind = edit::PhysicsPick::Kind;

using physics_ui::T;
using physics_ui::Id;
using physics_ui::Note;
using physics_ui::NodeName;
using physics_ui::GlyphButton;
using physics_ui::EnumCombo;
using physics_ui::KeyTip;
using physics_ui::MixedCheckbox;
using physics_ui::ShownAs;
using physics_ui::kLabelWidth;
using physics_ui::ChannelGridOf;
using physics_ui::kDegrees;

} // namespace

void PhysicsInspector::BuildForce(edit::EditSession& session, u32 node) {
    wem::Document& document = session.Document();
    const u32 m = session.ModelIndex();
    const wem::Model& model = document.models[m];
    const wem::ForceFieldPayload* current = edit::ForceFieldOf(model, node);
    if (current == nullptr) {
        Note("physics.inspector.none");
        forceEditing_ = false;
        return;
    }
    if (forceNode_ != node || !forceEditing_)
        force_ = *current;
    forceNode_ = node;
    wem::ForceFieldPayload& field = force_;
    bool editing = false;
    const auto settled = [&] {
        editing |= ImGui::IsItemActive();
        return ImGui::IsItemDeactivatedAfterEdit();
    };
    // Every picked field takes a change, as one entry (§11.6).
    std::vector<u32> nodes{node};
    for (const edit::PhysicsPick& pick : session.PhysicsPicks().items)
        if (pick.kind == Kind::Force && pick.id != node && edit::ForceFieldOf(model, pick.id) != nullptr)
            nodes.push_back(pick.id);
    const auto changeAll = [&](auto change) {
        std::vector<edit::ForceState> changed;
        for (const u32 n : nodes) {
            edit::ForceState state{n, *edit::ForceFieldOf(model, n)};
            change(state.field);
            changed.push_back(state);
        }
        session.Commit(edit::SetForceFields(document, m, changed));
    };
    // Whether the picked fields disagree on what @p of reads: shown as —, but
    // while one of these is being edited.
    const auto differ = [&](auto of) {
        return !forceEditing_ && std::any_of(nodes.begin(), nodes.end(), [&](u32 n) {
            return of(*edit::ForceFieldOf(model, n)) != of(field);
        });
    };
    const f32 g = edit::OneG(document);

    ImGui::PushID("physics.force");
    // Its name, and the bone it hangs from, a link.
    const wem::Node& self = model.nodes.nodes[node];
    ImGui::TextUnformatted(self.name.c_str());
    if (self.parent < model.nodes.size()) {
        ImGui::SameLine();
        ImGui::TextDisabled("%s", T("physics.force.on"));
        ImGui::SameLine();
        if (ImGui::SmallButton(NodeName(model.nodes, self.parent).c_str()))
            session.PhysicsPicks().Set({Kind::Bone, self.parent});
        // On a bone it rides the bone's animation; unlinked, it stays put.
        ImGui::SameLine();
        if (ImGui::SmallButton(Id("edit.unlink").c_str()))
            session.Commit(edit::LinkNodes(document, m, nodes, wem::kInvalidNode));
        if (ImGui::IsItemHovered())
            ui::Tooltip(T("edit.unlink.tip"));
    }
    const f32 half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
    const bool kindsDiffer = differ([](const wem::ForceFieldPayload& f) { return f.kind; });
    for (u32 i = 0; i < edit::kCreateForceKinds.size(); ++i) {
        const wem::ForceKind kind = edit::kCreateForceKinds[i];
        const bool lit = !kindsDiffer && field.kind == kind;
        if (i % 2 != 0)
            ImGui::SameLine();
        ImGui::PushID(static_cast<i32>(i));
        if (GlyphButton(Id(edit::ForceKindKey(kind)).c_str(), edit::ForceKindIcon(kind), lit,
                        ImVec2(half, 0.0f)) &&
            !lit)
            changeAll([kind](wem::ForceFieldPayload& each) { each.kind = kind; });
        if (ImGui::IsItemHovered())
            ui::Tooltip(T((std::string(edit::ForceKindKey(kind)) + ".tip").c_str()));
        ImGui::PopID();
    }
    if (!kindsDiffer && !edit::PushesBodies(field.kind, field.volume))
        Note("physics.force.particles_only");
    ImGui::PushItemWidth(-kLabelWidth);
    wem::ForceVolume volume = field.volume;
    if (EnumCombo(Id("physics.force.volume").c_str(), volume, static_cast<u32>(wem::ForceVolume::Count),
                  &edit::ForceVolumeKey, differ([](const wem::ForceFieldPayload& f) { return f.volume; })))
        changeAll([volume](wem::ForceFieldPayload& each) {
            // A cone's height is an angle's cosine; anything else's a length.
            if ((volume == wem::ForceVolume::Cone) != (each.volume == wem::ForceVolume::Cone)) {
                if (volume == wem::ForceVolume::Cone)
                    edit::SetConeAngle(each, 3.14159265f / 6.0f);
                else
                    each.height = each.width;
            }
            each.volume = volume;
        });
    KeyTip("physics.force.volume");
    const bool strengthsDiffer = differ([](const wem::ForceFieldPayload& f) { return f.strength; });
    ImGui::DragFloat(Id("physics.force.strength").c_str(), &field.strength, std::max(g * 0.01f, 0.01f), -1.0e9f,
                     1.0e9f, ShownAs("%.4g", strengthsDiffer));
    if (ImGui::IsItemHovered())
        ui::Tooltip(T("physics.force.strength.tip"));
    if (settled()) {
        const f32 now = field.strength;
        changeAll([now](wem::ForceFieldPayload& each) { each.strength = now; });
    }
    if (g > 0.0f && !strengthsDiffer) {
        char text[96];
        std::snprintf(text, sizeof text, T("physics.force.in_g"), static_cast<double>(field.strength / g));
        ImGui::TextDisabled("%s", text);
    }
    // A height and a length whole, as the Art Tools' spinners show them: the
    // record keeps half of each.
    const auto size = [&](const char* key, f32 wem::ForceFieldPayload::* member, f32 shown = 1.0f) {
        f32 whole = field.*member * shown;
        if (ImGui::DragFloat(Id(key).c_str(), &whole, std::max(whole * 0.01f, 0.01f), 0.0f, 1.0e9f,
                             ShownAs("%.4g", differ([member](const wem::ForceFieldPayload& f) { return f.*member; }))))
            field.*member = whole / shown;
        if (settled()) {
            const f32 now = field.*member;
            changeAll([member, now](wem::ForceFieldPayload& each) { each.*member = now; });
        }
    };
    switch (field.volume) {
    case wem::ForceVolume::Box:
        size("physics.force.width", &wem::ForceFieldPayload::width);
        size("physics.force.length", &wem::ForceFieldPayload::length, 2.0f);
        size("physics.force.height", &wem::ForceFieldPayload::height, 2.0f);
        break;
    case wem::ForceVolume::Cylinder:
        size("physics.force.radius", &wem::ForceFieldPayload::width);
        size("physics.force.height", &wem::ForceFieldPayload::height, 2.0f);
        if (ImGui::IsItemHovered())
            ui::Tooltip(T("physics.force.cylinder_height.tip"));
        break;
    case wem::ForceVolume::Cone: {
        size("physics.force.radius", &wem::ForceFieldPayload::width);
        f32 degrees = edit::ConeAngle(field) * kDegrees;
        if (ImGui::DragFloat(Id("physics.force.angle").c_str(), &degrees, 0.5f, 1.0f, 179.0f,
                             ShownAs("%.0f\xC2\xB0",
                                     differ([](const wem::ForceFieldPayload& f) { return edit::ConeAngle(f); }))))
            edit::SetConeAngle(field, degrees / kDegrees);
        if (settled()) {
            const f32 now = degrees / kDegrees;
            changeAll([now](wem::ForceFieldPayload& each) { edit::SetConeAngle(each, now); });
        }
        break;
    }
    default:
        size("physics.force.radius", &wem::ForceFieldPayload::width);
        break;
    }
    const auto flag = [&](const char* key, bool wem::ForceFieldPayload::* member) {
        bool on = field.*member;
        if (MixedCheckbox(Id(key).c_str(), on, differ([member](const wem::ForceFieldPayload& f) { return f.*member; })))
            changeAll([member, on](wem::ForceFieldPayload& each) { each.*member = on; });
        KeyTip(key);
    };
    flag("physics.force.falloff", &wem::ForceFieldPayload::falloff);
    flag("physics.force.height_gradient", &wem::ForceFieldPayload::heightGradient);
    flag("physics.force.unbounded", &wem::ForceFieldPayload::unbounded);
    flag("physics.force.affects_bodies", &wem::ForceFieldPayload::affectsBodies);
    flag("physics.force.affects_particles", &wem::ForceFieldPayload::affectsParticles);
    ImGui::PopItemWidth();

    ImGui::SeparatorText(T("physics.inspector.channels"));
    u32 mixed = 0;
    for (const u32 other : nodes)
        mixed |= edit::ForceFieldOf(model, other)->channels ^ field.channels;
    if (const i32 bit = ChannelGridOf(field.channels, mixed); bit >= 0) {
        const bool on = (field.channels >> bit & 1u) == 0 || (mixed >> bit & 1u) != 0;
        changeAll([bit, on](wem::ForceFieldPayload& each) {
            each.channels = on ? each.channels | (1u << bit) : each.channels & ~(1u << bit);
        });
    }
    ImGui::PushItemWidth(-kLabelWidth);
    if (u32 channels = field.channels; ui::WorldProfileCombo(channels)) {
        const u32 world = channels & 0xFFFF0000u;
        changeAll([world](wem::ForceFieldPayload& each) { each.channels = (each.channels & 0xFFFFu) | world; });
    }
    ImGui::PopItemWidth();
    // What it reaches, and a way to pick them.
    const std::vector<u32> bodies = edit::BodiesPushedBy(model, field);
    if (bodies.empty()) {
        Note("physics.force.pushes_none");
    } else {
        char text[96];
        std::snprintf(text, sizeof text, T("physics.force.pushes"), static_cast<int>(bodies.size()));
        ImGui::TextUnformatted(text);
        ImGui::SameLine();
        if (ImGui::SmallButton(Id("physics.force.select_pushed").c_str())) {
            std::vector<edit::PhysicsPick> picks;
            for (const u32 id : bodies)
                picks.push_back({Kind::Body, id});
            session.PhysicsPicks().SetAll(picks);
        }
    }
    ImGui::Spacing();
    // All that is picked, as the Delete key and the ribbon do.
    if (ImGui::Button(Id("physics.delete").c_str()))
        ribbon_.Delete();
    if (ImGui::IsItemHovered())
        ui::Tooltip(hotkeys::WithKeys(T("physics.delete.tip"), hotkeys::Hotkey::Delete).c_str());
    ImGui::PopID();
    forceEditing_ = editing;
}

} // namespace whiteout::flakes

// The Effects panel's StarCraft II *Pushed by* (EDIT_MODE_SC2_EFFECTS_PLAN.md X9,
// D§11.2-§11.3): the model's force fields that take a system's channels, which
// the stage brings With forces, each with its strength edited as Physics edits
// it (one `PhysicsEdit` a drag) and a way into Physics for the rest.

#include "ui/effect_aids.h"

#include "edit/edit_session.h"
#include "edit/physics_forces.h"
#include "localization.h"

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

const char* T(const char* key) {
    return i18n::tr(key);
}

} // namespace

void EffectAids::BuildSc2Fields(edit::EditSession& session, u32 node) {
    wem::Document& document = session.Document();
    const u32 m = session.ModelIndex();
    const wem::Model& model = document.models[m];
    const auto* p = node < model.nodes.size() ? std::get_if<wem::Sc2ParticleEmitterPayload>(&model.nodes.nodes[node].payload)
                                              : nullptr;
    if (!p || p->isCopy())
        return;
    // The channels the system takes, as a field's bits: Local 1-16 low, World 1-8 above.
    const u32 mask = p->localForces | (static_cast<u32>(p->worldForces) << edit::kFirstWorldChannel);
    std::vector<u32> pushing;
    for (const u32 n : edit::ForceFieldsOf(model))
        if (const wem::ForceFieldPayload* field = edit::ForceFieldOf(model, n); field && (field->channels & mask) != 0)
            pushing.push_back(n);
    if (mask == 0 && pushing.empty())
        return;
    if (shotPane_ == 3)
        ImGui::SetScrollHereY(0.0f);
    if (!ImGui::CollapsingHeader(T("effects.fields.pane"), ImGuiTreeNodeFlags_DefaultOpen))
        return;
    ImGui::PushID("sc2-fields");
    if (pushing.empty()) {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextDisabled("%s", T("effects.fields.none"));
        ImGui::PopTextWrapPos();
    }
    const f32 g = edit::OneG(document);
    for (const u32 n : pushing) {
        const wem::ForceFieldPayload& field = *edit::ForceFieldOf(model, n);
        ImGui::PushID(static_cast<int>(n));
        const std::string& name = model.nodes.nodes[n].name;
        ImGui::TextUnformatted(name.empty() ? T(edit::ForceKindKey(field.kind)) : name.c_str());
        ImGui::SameLine();
        ImGui::TextDisabled("%s", T(edit::ForceKindKey(field.kind)));
        // A working copy while the drag lasts; its release is one entry.
        if (fieldNode_ != n || !fieldEditing_)
            fieldStrength_ = field.strength;
        ImGui::SetNextItemWidth(120.0f);
        ImGui::DragFloat(T("physics.force.strength"), &fieldStrength_, std::max(g * 0.01f, 0.01f), -1.0e9f, 1.0e9f,
                         "%.2f");
        if (ImGui::IsItemActive()) {
            fieldNode_ = n;
            fieldEditing_ = true;
        }
        if (ImGui::IsItemDeactivatedAfterEdit()) {
            edit::ForceState state{n, field};
            state.field.strength = fieldStrength_;
            const edit::ForceState changed[] = {state};
            session.Commit(edit::SetForceFields(document, m, changed));
            fieldEditing_ = false;
        }
        ImGui::SameLine();
        // The panel switches the workspace once the frame's panes are drawn.
        if (ImGui::SmallButton(T("effects.fields.show_in_physics"))) {
            session.Selection().Set(n);
            showInPhysics_ = true;
        }
        ImGui::PopID();
    }
    ImGui::PopID();
}

} // namespace whiteout::flakes

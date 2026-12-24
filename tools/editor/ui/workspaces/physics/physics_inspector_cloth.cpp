// The Physics inspector's cloth and cloth collider forms, and the fields Cloth's
// steps show of one (physics_inspector.h).

#include "ui/workspaces/physics/physics_inspector.h"

#include "edit/edit_session.h"
#include "edit/physics_cloth.h"
#include "edit/physics_death.h"
#include "edit/physics_edits.h"
#include "imgui_ribbon.h"
#include "number_fields.h"
#include "ui/widgets.h"
#include "ui/workspaces/physics/physics_create_tool.h"
#include "ui/workspaces/physics/physics_list_window.h"
#include "ui/workspaces/physics/physics_overlay.h"
#include "ui/workspaces/physics/physics_panel.h"
#include "ui/workspaces/physics/physics_ribbon.h"
#include "ui/workspaces/physics/physics_widgets.h"

#include <imgui.h>
#include <whiteout/models/wem/physics/materials.h>

#include <algorithm>
#include <cstdio>
#include <optional>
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
using physics_ui::BakeIntoKey;
using physics_ui::BoneChecklist;
using physics_ui::LitButton;
using physics_ui::TipOrRefusal;
using physics_ui::EnumCombo;
using physics_ui::kLabelWidth;

const char* ColliderKey(wem::ClothColliderKind kind) {
    return kind == wem::ClothColliderKind::Plane ? "physics.collider.plane" : "physics.collider.capsule";
}

std::string SectionName(u32 mesh, u32 section) {
    char text[96];
    i18n::Format(text, sizeof text, "physics.section_name", static_cast<int>(mesh), static_cast<int>(section));
    return text;
}

/// A cloth's fields, a few rows each, for the pick's fields and Cloth's steps
/// alike: an edit commits @p cloth and gives what it changed to every cloth of
/// @p ids (§11.6), a field held marks @p editing. Each tooltip is Blizzard's
/// sentence for the field (D§8).
struct ClothFields {
    edit::EditSession& session;
    wem::Cloth& cloth;
    bool& editing;
    std::vector<u32> ids;

    void Commit() const {
        const u32 model = session.ModelIndex();
        session.Commit(
            edit::SetCloths(session.Document(), model, edit::SpreadCloth(session.Document(), model, ids, cloth)));
    }
    /// The cloth made again with the draft's recipe: a change to its cage shows
    /// at once, with no *Remake* to press.
    void Remake() const {
        const u32 model = session.ModelIndex();
        session.BeginGroup(T("physics.cloth.remake"));
        for (const wem::Cloth& each : edit::SpreadCloth(session.Document(), model, ids, cloth))
            if (each.recipe)
                session.Commit(edit::RemakeCloth(session.Document(), model, each.id, *each.recipe));
        session.EndGroup();
    }
    /// Whether the picked cloths disagree on what @p get reads: shown as —.
    template <class Get>
    bool Mixed(Get get) const {
        if (editing || ids.size() < 2)
            return false;
        const std::optional<f32> mine = get(cloth);
        return std::any_of(ids.begin(), ids.end(), [&](u32 id) {
            const wem::Cloth* other = Owner().physics.cloth(id);
            const std::optional<f32> theirs = other ? get(*other) : std::nullopt;
            return theirs && theirs != mine;
        });
    }
    bool Settled() const {
        editing |= ImGui::IsItemActive();
        return ImGui::IsItemDeactivatedAfterEdit();
    }
    static void Tip(const char* key) {
        if (ImGui::IsItemHovered())
            ui::Tooltip(T((std::string(key) + ".tip").c_str()));
    }
    void Amount(const char* key, f32 wem::Cloth::*field, f32 high) const {
        const bool mixed = Mixed([&](const wem::Cloth& c) { return std::optional<f32>(c.*field); });
        ui::DragFloat(Id(key).c_str(), &(cloth.*field), 0.01f, 0.0f, high, mixed ? "\xE2\x80\x94" : "%.3f");
        Tip(key);
        if (Settled())
            Commit();
    }
    void Amount(const char* key, f32 wem::Sc2ClothParams::*field, f32 high) const {
        const bool mixed =
            Mixed([&](const wem::Cloth& c) { return c.sc2 ? std::optional<f32>((*c.sc2).*field) : std::nullopt; });
        ui::DragFloat(Id(key).c_str(), &((*cloth.sc2).*field), 0.01f, 0.0f, high,
                      mixed ? "\xE2\x80\x94" : "%.3f");
        Tip(key);
        if (Settled())
            Commit();
    }
    const wem::Model& Owner() const {
        return session.Document().models[session.ModelIndex()];
    }

    void Bones() const {
        if (BoneChecklist("physics.cloth.bones.edit", Owner().nodes, cloth.recipe->bones, "physics.cloth.bones.none"))
            Commit();
    }
    void Threshold() const {
        ui::SliderFloat(Id("physics.cloth.threshold").c_str(), &cloth.recipe->threshold, 0.01f, 1.0f, "%.2f");
        Tip("physics.cloth.threshold");
        if (Settled())
            Commit();
    }
    void Cage() const {
        if (EnumCombo(Id("physics.cloth.cage").c_str(), cloth.recipe->cage, static_cast<u32>(wem::ClothCageKind::Count),
                      &CageKindKey))
            Remake();
        Tip("physics.cloth.cage");
    }
    void Particles() const {
        // The faces as they are, or a cage of the user's own, take no count.
        const wem::ClothCageKind cage = cloth.recipe->cage;
        ImGui::BeginDisabled(cage == wem::ClothCageKind::AsModelled || cage == wem::ClothCageKind::FromFaces);
        int budget = static_cast<int>(cloth.recipe->particles);
        if (ui::SliderInt(Id("physics.cloth.particles").c_str(), &budget, 12, 256, "%d", ImGuiSliderFlags_AlwaysClamp))
            cloth.recipe->particles = static_cast<u32>(budget);
        if (Settled())
            Remake();
        ImGui::EndDisabled();
        Tip("physics.cloth.particles");
    }
    void Reach() const {
        f32 reach = cloth.recipe->reach * 100.0f;
        if (ui::SliderFloat(Id("physics.cloth.reach").c_str(), &reach, 0.5f, 50.0f, "%.1f%%"))
            cloth.recipe->reach = reach / 100.0f;
        Tip("physics.cloth.reach");
        if (Settled())
            Remake();
    }
    void BakeInto() const {
        if (EnumCombo(Id("physics.cloth.bake_into").c_str(), cloth.recipe->bakeInto,
                      static_cast<u32>(wem::ClothBakeInto::Count), &BakeIntoKey))
            Commit();
        Tip("physics.cloth.bake_into");
    }
    /// The preset its values are, or Custom: worked out, never stored (R§11.2).
    void Preset() const {
        const std::span<const wem::ClothPreset> presets = wem::Sc2ClothPresets();
        const std::optional<u32> preset = wem::MatchClothPreset(cloth);
        const std::string presetName = preset ? T(("physics.cloth.preset." + std::string(presets[*preset].name)).c_str())
                                              : T("physics.cloth.preset.custom");
        if (ImGui::BeginCombo(Id("physics.cloth.preset").c_str(), presetName.c_str())) {
            for (u32 i = 0; i < presets.size(); ++i) {
                const std::string key = "physics.cloth.preset." + std::string(presets[i].name);
                if (ImGui::Selectable(T(key.c_str()), preset == i)) {
                    wem::ApplyClothPreset(cloth, presets[i]);
                    Commit();
                }
                if (ImGui::IsItemHovered())
                    ui::Tooltip(T((key + ".tip").c_str()));
            }
            ImGui::EndCombo();
        }
    }
    /// The presets as chips, the one its values are lit (§6.3's Feel).
    void PresetChips() const {
        const std::span<const wem::ClothPreset> presets = wem::Sc2ClothPresets();
        const std::optional<u32> preset = wem::MatchClothPreset(cloth);
        const f32 width = (ImGui::GetContentRegionAvail().x -
                           ImGui::GetStyle().ItemSpacing.x * static_cast<f32>(presets.size() - 1)) /
                          static_cast<f32>(presets.size());
        for (u32 i = 0; i < presets.size(); ++i) {
            const std::string key = "physics.cloth.preset." + std::string(presets[i].name);
            if (i > 0)
                ImGui::SameLine();
            if (LitButton(Id(key.c_str()).c_str(), preset == i, ImVec2(width, 0.0f)) && preset != i) {
                wem::ApplyClothPreset(cloth, presets[i]);
                Commit();
            }
            if (ImGui::IsItemHovered())
                ui::Tooltip(T((key + ".tip").c_str()));
        }
        if (!preset)
            Note("physics.cloth.preset.custom_note");
    }
    void Active() const {
        if (ImGui::Checkbox(Id("physics.cloth.active").c_str(), &cloth.active))
            Commit();
        Tip("physics.cloth.active");
    }
    void Tuning() const {
        Amount("physics.cloth.density", &wem::Cloth::density, 1000.0f);
        Amount("physics.cloth.damping", &wem::Cloth::damping, 100.0f);
        Amount("physics.cloth.friction", &wem::Cloth::friction, 10.0f);
        Amount("physics.cloth.stretch", &wem::Cloth::stretchStiffness, 1.0f);
        Amount("physics.cloth.bend", &wem::Cloth::bendStiffness, 1.0f);
        ui::DragFloat(Id("physics.body.gravity_scale").c_str(), &cloth.gravityScale, 0.01f, -10.0f, 10.0f, "%.2f");
        Tip("physics.cloth.gravity");
        if (Settled())
            Commit();
        ui::DragFloat3(Id("physics.cloth.wind").c_str(), &cloth.wind.x, 0.1f);
        Tip("physics.cloth.wind");
        if (Settled())
            Commit();
    }
    /// StarCraft II's eight.
    void Sc2() const {
        using P = wem::Sc2ClothParams;
        Amount("physics.cloth.tracking", &P::tracking, 1.0f);
        Amount("physics.cloth.horizontal", &P::horizontalStiffness, 1.0f);
        Amount("physics.cloth.shear", &P::shearStiffness, 1.0f);
        Amount("physics.cloth.explosion", &P::explosionScale, 10.0f);
        Amount("physics.cloth.wind_scale", &P::windScale, 10.0f);
        Amount("physics.cloth.drag", &P::dragFactor, 10.0f);
        Amount("physics.cloth.lift", &P::liftFactor, 10.0f);
        Amount("physics.cloth.sphere", &P::sphereStiffness, 1.0f);
    }
    /// A checkbox per collider of the model: whether this cloth uses it.
    void Colliders() const {
        const wem::Model& owner = Owner();
        for (const wem::ClothCollider& collider : owner.physics.colliders) {
            bool uses = Contains(cloth.colliders, collider.id);
            ImGui::PushID(static_cast<int>(collider.id));
            if (ImGui::Checkbox(NodeName(owner.nodes, collider.node).c_str(), &uses)) {
                if (uses)
                    cloth.colliders.push_back(collider.id);
                else
                    std::erase(cloth.colliders, collider.id);
                Commit();
            }
            ImGui::PopID();
        }
    }
};

} // namespace

void PhysicsInspector::BuildCollider(edit::EditSession& session, bool& editing) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    wem::ClothCollider& collider = collider_;
    // What changed goes to every picked collider (§11.6).
    const std::vector<u32> picked =
        edit::Resolve(document.models[model], session.PhysicsPicks(), edit::PhysicsNeed::Records).ids;
    const auto commit = [&] {
        session.Commit(edit::SetColliders(document, model, edit::SpreadCollider(document, model, picked, collider)));
    };
    const auto settled = [&] {
        editing |= ImGui::IsItemActive();
        return ImGui::IsItemDeactivatedAfterEdit();
    };
    ImGui::TextUnformatted(NodeName(document.models[model].nodes, collider.node).c_str());
    // A shape's own follows the shape: it is edited there.
    const bool follows = collider.body != 0;
    if (follows)
        Note("physics.collider.follows_note");
    ImGui::BeginDisabled(follows);
    // The profile's kinds alone: a plane only where the game has one.
    const bool planes = edit::OffersFor(session.Profile()).planeColliders || collider.kind == wem::ClothColliderKind::Plane;
    if (EnumCombo(Id("physics.collider.kind").c_str(), collider.kind,
                  planes ? static_cast<u32>(wem::ClothColliderKind::Count) : static_cast<u32>(wem::ClothColliderKind::Plane),
                  &ColliderKey))
        commit();
    const f32 speed = std::max(collider.radius * 0.01f, 0.01f);
    ui::DragFloat(Id("physics.shape.radius").c_str(), &collider.radius, speed, 0.0f, 1.0e6f, "%.3f");
    if (settled())
        commit();
    if (collider.kind == wem::ClothColliderKind::Capsule) {
        ui::DragFloat(Id("physics.shape.length").c_str(), &collider.length, speed, 0.0f, 1.0e6f, "%.3f");
        if (settled())
            commit();
    }
    ImGui::EndDisabled();
    if (collider.kind == wem::ClothColliderKind::Plane)
        Note("physics.collider.plane_note");
}

void PhysicsInspector::BuildCloth(edit::EditSession& session, bool& editing) {
    const wem::Model& owner = session.Document().models[session.ModelIndex()];
    wem::Cloth& cloth = cloth_;
    const ClothFields fields{session, cloth, editing,
                             edit::Resolve(owner, session.PhysicsPicks(), edit::PhysicsNeed::Records).ids};
    ImGui::TextUnformatted(cloth.recipe ? cloth.recipe->name.c_str()
                                        : SectionName(cloth.cage.mesh, cloth.cage.section).c_str());
    // How many particles hold on, of how many.
    const edit::ClothCounts counts = edit::ClothCountsOf(owner, cloth);
    char line[128];
    i18n::Format(line, sizeof line, "physics.cloth.pins", static_cast<int>(counts.pinned),
                 static_cast<int>(counts.particles));
    ImGui::TextUnformatted(line);

    // How it was made, and the commands that make it again (D§6.2).
    if (cloth.recipe) {
        ImGui::SeparatorText(T("physics.cloth.recipe"));
        fields.Bones();
        fields.Threshold();
        fields.Cage();
        fields.Particles();
        fields.Reach();
        fields.BakeInto();
        const f32 third = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * 2.0f) / 3.0f;
        if (ImGui::Button(Id("physics.cloth.remake").c_str(), ImVec2(third, 0.0f)))
            ribbon_.RemakeCloth();
        ClothFields::Tip("physics.cloth.remake");
        ImGui::SameLine();
        if (ImGui::Button(Id("physics.cloth.faces").c_str(), ImVec2(third, 0.0f)))
            ribbon_.ClothFaces();
        ClothFields::Tip("physics.cloth.faces");
        ImGui::SameLine();
        if (ImGui::Button(Id("physics.cloth.delete").c_str(), ImVec2(third, 0.0f)))
            ribbon_.DeleteCloth();
        ClothFields::Tip("physics.cloth.delete");
    } else {
        Note("physics.cloth.imported_note");
    }

    ImGui::SeparatorText(T("physics.cloth.tuning"));
    fields.Preset();
    fields.Active();
    fields.Tuning();
    if (cloth.sc2 && ui::Section("physics.cloth.sc2", ui::Icon::Gamepad, false))
        fields.Sc2();
    if (!owner.physics.colliders.empty()) {
        ImGui::SeparatorText(T("physics.cloth.colliders"));
        fields.Colliders();
    }
    Note("physics.cloth.preview_note");
}

void PhysicsInspector::BuildClothPart(edit::EditSession& session, u32 id, ClothPart part) {
    const wem::Model& owner = session.Document().models[session.ModelIndex()];
    const wem::Cloth* stored = owner.physics.cloth(id);
    if (stored == nullptr)
        return;
    // The frame's first part takes the document's cloth again, unless a field
    // was held through the last frame: its draft is what the field shows.
    const int frame = ImGui::GetFrameCount();
    if (partFrame_ != frame) {
        if (partId_ != id || !partEditing_)
            part_ = *stored;
        partId_ = id;
        partFrame_ = frame;
        partEditing_ = false;
    }
    bool editing = false;
    const ClothFields fields{session, part_, editing, {id}};
    const edit::ClothRows rows = edit::ClothRowsOf(*stored);
    const bool sc2 = !wem::IsWc3(session.Profile());
    ImGui::PushID("physics.cloth.part");
    ImGui::PushID(static_cast<int>(part));
    ImGui::PushItemWidth(-kLabelWidth);
    switch (part) {
    case ClothPart::Hang:
        if (rows.threshold)
            fields.Threshold();
        if (rows.bones)
            fields.Bones();
        if (rows.pinsByRule) {
            // The painted pins taken back: the recipe's rule again (§6.3).
            const bool painted = part_.recipe->pinsByHand;
            ImGui::BeginDisabled(!painted);
            if (ImGui::Button(Id("physics.cloth.pins_by_rule").c_str()))
                session.Commit(edit::PinsByRule(session.Document(), session.ModelIndex(), id));
            ImGui::EndDisabled();
            TipOrRefusal("physics.cloth.pins_by_rule.tip", painted ? nullptr : "physics.cloth.pins_by_rule.none");
        }
        if (rows.bakeInto)
            fields.BakeInto();
        // Where StarCraft II plays the cloth bones' own keys (§6.3's table).
        if (sc2 && rows.bones)
            Note("physics.cloth.hang.sc2");
        Note(rows.threshold ? "physics.cloth.hang.note" : "physics.cloth.hang.file");
        break;
    case ClothPart::Collide:
        if (owner.physics.colliders.empty())
            Note("physics.cloth.collide.none");
        else
            fields.Colliders();
        break;
    case ClothPart::Feel:
        fields.PresetChips();
        fields.Tuning();
        // StarCraft II's eight: open where the game runs them, folded elsewhere.
        if (part_.sc2) {
            if (sc2)
                ImGui::SeparatorText(T("physics.cloth.sc2"));
            if (sc2 || ui::Section("physics.cloth.sc2", ui::Icon::Gamepad, false))
                fields.Sc2();
        }
        break;
    case ClothPart::Mesh:
        if (!rows.simulationMesh)
            break;
        fields.Cage();
        fields.Particles();
        fields.Reach();
        if (ImGui::Button(Id("physics.cloth.remake").c_str()) && stored->recipe)
            session.Commit(
                edit::RemakeCloth(session.Document(), session.ModelIndex(), id, *stored->recipe));
        ClothFields::Tip("physics.cloth.remake");
        break;
    }
    ImGui::PopItemWidth();
    ImGui::PopID();
    ImGui::PopID();
    partEditing_ |= editing;
}

} // namespace whiteout::flakes

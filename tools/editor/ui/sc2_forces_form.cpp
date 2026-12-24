#include "ui/sc2_forces_form.h"

#include "edit/edit_session.h"
#include "edit/node_edits.h"
#include "edit/physics_forces.h"
#include "imgui_dp.h"
#include "imgui_palette.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "number_fields.h"
#include "ui/force_channels.h"
#include "ui/form_kit.h"
#include "ui/text_layout.h"

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <optional>
#include <string>
#include <vector>

namespace whiteout::flakes::ui {

namespace {

namespace wem = ::whiteout::models::wem;

using form_kit::T;

/// The game collects this many fields for a system a frame, its own model's
/// first (`CElementBased_CollectForceFields`).
constexpr u32 kFieldsTaken = 8;

/// A system's channels as one mask (Local 1-16 low, World 1-8 above), and the
/// mass its elements take a push by: a particle's at random between mass and
/// range under Mass random (SC2_PARTICLE_RE.md §5); a ribbon reads no range.
struct System {
    u32 mask = 0;
    f32 mass = 0.0f;
    std::optional<f32> massUpTo;
};

std::optional<System> SystemOf(const wem::Node& node) {
    constexpr u32 kMassRandom = 0x4u; // additionalFlags: mass random
    if (const auto* p = std::get_if<wem::Sc2ParticleEmitterPayload>(&node.payload); p && !p->isCopy()) {
        System s{p->localForces | (static_cast<u32>(p->worldForces) << edit::kFirstWorldChannel), p->mass, {}};
        if ((p->additionalFlags & kMassRandom) != 0)
            s.massUpTo = p->massRandom;
        return s;
    }
    if (const auto* r = std::get_if<wem::Sc2RibbonEmitterPayload>(&node.payload))
        return System{r->localForces | (static_cast<u32>(r->worldForces) << edit::kFirstWorldChannel), r->mass, {}};
    return std::nullopt;
}

/// @p mask back into the payload's two words, as one entry @p commit takes with
/// the channels @p bits it is about.
void SetMask(edit::EditSession& session, u32 node, u32 mask, u32 bits, const Sc2ForcesCommit& commit) {
    wem::NodeTree& tree = *session.Nodes();
    edit::NodeProps props = edit::CaptureNodeProps(tree, node);
    const u16 local = static_cast<u16>(mask & 0xFFFFu);
    const u16 world = static_cast<u16>(mask >> edit::kFirstWorldChannel);
    if (auto* p = std::get_if<wem::Sc2ParticleEmitterPayload>(&props.payload)) {
        p->localForces = local;
        p->worldForces = world;
    } else if (auto* r = std::get_if<wem::Sc2RibbonEmitterPayload>(&props.payload)) {
        r->localForces = local;
        r->worldForces = world;
    }
    edit::NodePropsEdit e = edit::SetNodeProps(tree, node, std::move(props));
    if (commit)
        commit(std::move(e), bits);
    else if (!e.empty())
        session.Commit(std::move(e));
}

/// A field by its name, or by its kind where it has none.
std::string NameOf(const wem::Model& model, u32 node) {
    const std::string& name = model.nodes.nodes[node].name;
    if (!name.empty())
        return name;
    const wem::ForceFieldPayload* field = edit::ForceFieldOf(model, node);
    return T(edit::ForceKindKey(field ? field->kind : wem::ForceKind::Radial));
}

std::string Joined(const std::vector<std::string>& items) {
    std::string out;
    for (const std::string& item : items)
        out += (out.empty() ? "" : ", ") + item;
    return out;
}

/// The channels of @p bits by name: `Local 3, Wind`.
std::string ChannelNames(u32 bits) {
    std::vector<std::string> names;
    for (u32 bit = 0; bit < edit::kFirstWorldChannel + edit::kWorldChannels; ++bit) {
        if ((bits >> bit & 1u) == 0)
            continue;
        if (bit < edit::kFirstWorldChannel) {
            char text[48];
            std::snprintf(text, sizeof text, T("physics.channels.local_n"), static_cast<int>(bit + 1));
            names.push_back(text);
        } else {
            names.push_back(T(edit::WorldChannelKey(bit - edit::kFirstWorldChannel)));
        }
    }
    return Joined(names);
}

/// A field's strength while it is dragged, the session's: the release is one
/// entry, as the Physics workspace's is.
struct Sc2ForceDrag {
    u32 node = ~0u;
    bool editing = false;
    f32 strength = 0.0f;
};

void Wrapped(const char* text, const ImVec4* colour = nullptr) {
    if (colour)
        ui::WrappedTextColored(*colour, text);
    else
        ui::WrappedTextDisabled(text);
}

} // namespace

u32 BuildSc2Forces(edit::EditSession& session, u32 node, u32 mixed, const Sc2ForcesCommit& commit) {
    wem::Document& document = session.Document();
    const u32 m = session.ModelIndex();
    if (m >= document.models.size() || node >= document.models[m].nodes.size())
        return ~0u;
    const wem::Model& model = document.models[m];
    const std::optional<System> system = SystemOf(model.nodes.nodes[node]);
    if (!system)
        return ~0u;
    const u32 mask = system->mask;
    const std::vector<u32> fields = edit::ForceFieldsOf(model);
    // Every channel a field of the model is on: the export keeps a Local
    // channel only where one is (L6).
    u32 own = 0;
    for (const u32 n : fields)
        own |= edit::ForceFieldOf(model, n)->channels;
    const auto namesOn = [&](u32 bits) {
        std::vector<std::string> names;
        for (const u32 n : fields)
            if ((edit::ForceFieldOf(model, n)->channels & bits) != 0)
                names.push_back(NameOf(model, n));
        return Joined(names);
    };
    ImGui::PushID("sc2-forces");

    // ---- The channels: the Art Tools' grid, eight to a row where it fits ----
    ChannelGridLook look;
    const f32 spacing = ImGui::GetStyle().ItemSpacing.x;
    const f32 cell = ImGui::CalcTextSize("16").x + ImGui::GetStyle().FramePadding.x * 4.0f;
    look.localColumns = ImGui::GetContentRegionAvail().x >= 8.0f * cell + 7.0f * spacing ? 8 : 4;
    look.localKey = "effects.forces.local";
    look.worldKey = "effects.forces.world";
    look.quiet = ~own & 0xFFFFu;
    look.mixed = mixed;
    look.tip = [&](u32 bit) {
        const std::string on = namesOn(1u << bit);
        char text[512];
        if (bit < edit::kFirstWorldChannel) {
            if (on.empty())
                std::snprintf(text, sizeof text, T("effects.forces.local_unused"), static_cast<int>(bit + 1));
            else
                i18n::Format(text, sizeof text, "effects.forces.local_tip",
                             static_cast<int>(bit + 1), on.c_str());
            return std::string(text);
        }
        std::string tip = T("effects.forces.world_tip");
        if (!on.empty()) {
            std::snprintf(text, sizeof text, T("effects.forces.world_own"), on.c_str());
            tip += "\n";
            tip += text;
        }
        return tip;
    };
    if (const i32 bit = ChannelGrid(mask, look); bit >= 0) {
        // From a mark, on for all of them.
        const u32 one = 1u << bit;
        SetMask(session, node, (mixed & one) != 0 ? mask | one : mask ^ one, one, commit);
    }

    // ---- Pushed by: each field of the model, and why one does not push ----
    ImGui::SeparatorText(T("effects.fields.pane"));
    if (fields.empty())
        Wrapped(T("effects.forces.no_fields"));
    const ImVec4 warn = ChromeInk(ImGui::GetStyleColorVec4(ImGuiCol_PlotHistogram));
    Sc2ForceDrag& drag = session.State<Sc2ForceDrag>();
    const f32 g = edit::OneG(document);
    u32 show = ~0u;
    u32 taken = 0;
    for (const u32 n : fields) {
        const wem::ForceFieldPayload& field = *edit::ForceFieldOf(model, n);
        const u32 shared = field.channels & mask;
        ImGui::PushID(static_cast<i32>(n));
        // Ticked: it shares a channel. Ticking puts the system on the field's
        // first Local channel (its first World one if it has none); unticking
        // takes the system off every channel it shares with the field.
        bool pushes = shared != 0;
        const u32 local = field.channels & 0xFFFFu;
        const u32 pick = local != 0 ? local : field.channels;
        const u32 first = pick & (~pick + 1u);
        const u32 next = pushes ? mask & ~field.channels : mask | first;
        ImGui::BeginDisabled(field.channels == 0);
        if (ImGui::Checkbox("##pushes", &pushes))
            SetMask(session, node, next, mask ^ next, commit);
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayShort)) {
            char text[512];
            std::string tip;
            if (field.channels == 0) {
                tip = T("effects.forces.no_channel");
            } else {
                std::snprintf(text, sizeof text, T(shared != 0 ? "effects.forces.pushes" : "effects.forces.would_push"),
                              ChannelNames(shared != 0 ? shared : first).c_str());
                tip = text;
                // What the same change does to the model's other fields.
                std::vector<std::string> others;
                for (const u32 o : fields) {
                    const u32 channels = edit::ForceFieldOf(model, o)->channels;
                    if (o != n && ((channels & mask) != 0) != ((channels & next) != 0))
                        others.push_back(NameOf(model, o));
                }
                if (!others.empty()) {
                    std::snprintf(text, sizeof text, T(shared != 0 ? "effects.forces.also_stops" : "effects.forces.also_starts"),
                                  Joined(others).c_str());
                    tip += "\n";
                    tip += text;
                }
            }
            Tooltip(tip.c_str());
        }
        ImGui::SameLine();
        ImGui::TextUnformatted(NameOf(model, n).c_str());
        ImGui::SameLine();
        ImGui::TextDisabled("%s \xC2\xB7 %s", T(edit::ForceKindKey(field.kind)), T(edit::ForceVolumeKey(field.volume)));
        // Its strength, edited as Physics edits it.
        ImGui::Indent(ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x);
        f32 strength = drag.editing && drag.node == n ? drag.strength : field.strength;
        ImGui::SetNextItemWidth(ui::Dp(120.0f));
        ui::DragFloat(T("physics.force.strength"), &strength, std::max(g * 0.01f, 0.01f), -1.0e9f, 1.0e9f, "%.2f");
        if (ImGui::IsItemActive()) {
            drag.node = n;
            drag.editing = true;
            drag.strength = strength;
        }
        if (ImGui::IsItemDeactivatedAfterEdit() && drag.node == n) {
            edit::ForceState state{n, field};
            state.field.strength = drag.strength;
            const edit::ForceState changed[] = {state};
            session.Commit(edit::SetForceFields(document, m, changed));
        }
        if (ImGui::IsItemDeactivated() && drag.node == n)
            drag.editing = false;
        ImGui::SameLine();
        if (ImGui::SmallButton(T("effects.fields.show_in_physics")))
            show = n;
        // What keeps a field that shares a channel from pushing.
        if (shared != 0) {
            if (!field.affectsParticles) {
                Wrapped(T("effects.forces.bodies_only"), &warn);
                if (ImGui::SmallButton(T("effects.forces.push_elements"))) {
                    edit::ForceState state{n, field};
                    state.field.affectsParticles = true;
                    const edit::ForceState changed[] = {state};
                    session.Commit(edit::SetForceFields(document, m, changed));
                }
            } else if (field.strength == 0.0f) {
                Wrapped(T("effects.forces.no_strength"), &warn);
            } else if (++taken > kFieldsTaken) {
                Wrapped(T("effects.forces.past_eight"), &warn);
            }
        }
        ImGui::Unindent(ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x);
        ImGui::PopID();
    }

    // How a push lands on an element: by its mass.
    if (mask != 0) {
        char text[160];
        if (system->massUpTo)
            i18n::Format(text, sizeof text, "effects.forces.mass_range",
                         static_cast<double>(system->mass), static_cast<double>(*system->massUpTo));
        else
            std::snprintf(text, sizeof text, T("effects.forces.mass"), static_cast<double>(system->mass));
        ImGui::Spacing();
        Wrapped(text);
        Wrapped(T("effects.forces.mass_note"));
    }
    ImGui::PopID();
    return show;
}

} // namespace whiteout::flakes::ui

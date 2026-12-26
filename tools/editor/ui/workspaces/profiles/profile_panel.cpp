#include "edit/node_filter.h"
#include "edit/node_shapes.h"
#include "edit/profile_mask.h"
#include "imgui_ribbon.h"
#include "ui/node_filter_bar.h"
#include "ui/text_layout.h"
#include "ui/track_controls.h"
#include "ui/widgets.h"
#include "ui/workspaces/profiles/profile_panel.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/profile_edits.h"
#include "export/pbr_encode.h"
#include "export/sc2_corn_build.h"
#include "io/wem/wem_profiles.h"
#include "localization.h"
#include "settings_ini.h"
#include "ui/form_kit.h"
#include "ui/hotkeys.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"
#include "ui/workspace_layout.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

using form_kit::T;
using form_kit::Note;

/// A command that says why when it is refused, rather than greying out mute.
bool CommandButton(const char* labelKey, const char* tipKey, edit::ProfileRefusal refusal) {
    ImGui::BeginDisabled(refusal != edit::ProfileRefusal::None);
    const bool pressed = ImGui::Button(T(labelKey));
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", T(refusal == edit::ProfileRefusal::None ? tipKey
                                                                         : edit::ProfileRefusalKey(refusal)));
    return pressed && refusal == edit::ProfileRefusal::None;
}

void Line(const char* formatKey, int value) {
    char line[160];
    std::snprintf(line, sizeof(line), T(formatKey), value);
    ImGui::TextUnformatted(line);
}

/// What a Warcraft III model has for a StarCraft set added from it to make:
/// the rows of the Add window that have something to act on.
struct Wc3Effects {
    bool emitters = false;
    bool popcorn = false;
    bool children = false;
    bool events = false;
};

Wc3Effects EffectsOf(const wem::Document& document) {
    Wc3Effects has;
    if (document.models.empty())
        return has;
    for (const wem::Node& node : document.models.front().nodes.nodes) {
        if (node.removed)
            continue;
        switch (node.kind) {
        case wem::NodeKind::Wc3ParticleEmitter1:
        case wem::NodeKind::Wc3ParticleEmitter2:
        case wem::NodeKind::Wc3RibbonEmitter:
            has.emitters = true;
            break;
        case wem::NodeKind::Wc3CornEmitter:
            has.emitters = has.popcorn = true;
            break;
        default:
            break;
        }
        if (const auto* pe = std::get_if<wem::Wc3ParticleEmitter1Payload>(&node.payload);
            pe != nullptr && !pe->spawnModel.path.empty())
            has.children = true;
        if (const auto* at = std::get_if<wem::AttachmentPayload>(&node.payload);
            at != nullptr && node.kind == wem::NodeKind::Attachment && !at->asset.path.empty())
            has.children = true;
        if (std::holds_alternative<wem::EventPayload>(node.payload))
            has.events = true;
    }
    return has;
}

/// A combo over @p kinds, its hint under it.
void ChoiceRow(const char* labelKey, int& value, const char* const* kinds, const char* const* hints,
               int count, f32 wrap) {
    const char* names[4] = {};
    for (int i = 0; i < count; ++i)
        names[i] = T(kinds[i]);
    ImGui::SetNextItemWidth(ui::kTextureFormatComboWidth);
    ImGui::Combo(T(labelKey), &value, names, count);
    value = std::clamp(value, 0, count - 1);
    Note(hints[value], wrap);
}

/// The popup's rows Settings keeps (`[Export]`). The StarCraft ones are the
/// `.m3` export's and share its keys (ui/export_dialogs.cpp).
std::array<ExportRow, 5> CrossingRows(bool textures, bool particles, bool popcorn, int children, int events) {
    return {{{"ProfileTextures", textures ? 1.0 : 0.0},
             {"ProfileParticles", particles ? 1.0 : 0.0},
             {"M3PopcornFx", popcorn ? 1.0 : 0.0},
             {"M3ChildModels", static_cast<f64>(children)},
             {"M3EventObjects", static_cast<f64>(events)}}};
}

} // namespace

ProfilePanel::ProfilePanel(UiContext& ctx) : ctx_(ctx) {}

wem::ProfileId ProfilePanel::Selected(const edit::EditSession& session) const {
    return edit::WorkspaceProfile(selected_) ? selected_ : session.Profile();
}

wem::ProfileId ProfilePanel::DeriveSource(const edit::EditSession& session) const {
    return edit::WorkspaceProfile(from_) && session.Document().carries(from_) ? from_ : session.Profile();
}

void ProfilePanel::Build() {
    ViewerApp& app = ctx_.app;
    const DocumentState& state = app.Documents().ActiveState();
    edit::EditSession* session = app.Edit().Session();
    if (state.mode != ViewerMode::Edit || state.workspace != Workspace::Profiles || !session)
        return;
    // The Save the Add asked for has run: made where it gave the model a folder.
    if (addAfterSave_ && !ctx_.saveRequested) {
        addAfterSave_ = false;
        if (app.Edit().WritesBeside()) {
            edit::CrossingChoices choices;
            choices.textures = savedTextures_;
            choices.particles = savedParticles_;
            choices.popcorn = savedPopcorn_;
            choices.childModels = static_cast<u8>(savedChildren_);
            choices.eventObjects = static_cast<u8>(savedEvents_);
            app.Edit().AddProfile(crossProfile_, crossFrom_, &choices);
        }
    }

    // The Nodes inspector's frame: the panels are never up together.
    if (ui::BeginSidePanel(app, Workspace::Profiles, T("ribbon.mode.profiles"))) {
        Note("profiles.panel.intro");
        ImGui::Spacing();
        BuildList(*session);
        ImGui::Spacing();
        BuildDetails(*session);
        ImGui::Spacing();
        BuildLeftOut(*session);
        ImGui::Spacing();
        ImGui::Separator();
        Note("profiles.panel.independent");
    }
    ImGui::End();
    BuildCrossPopup(*session);
}

void ProfilePanel::RequestAdd(wem::ProfileId profile, wem::ProfileId from) {
    // Asked wherever the crossing bakes; Classic made from StarCraft does not.
    const bool toWc3 = wem::IsWc3Hd(profile) && wem::IsStarCraft(from);
    const edit::EditSession* session = ctx_.app.Edit().Session();
    const bool fromPbr =
        from == wem::ProfileId::Generic && session && EncodesPbrSurfaces(session->Document(), profile);
    if (!toWc3 && !fromPbr && !(wem::IsStarCraft(profile) && wem::IsWc3(from))) {
        ctx_.app.Edit().AddProfile(profile, from);
        return;
    }
    std::array<ExportRow, 5> rows =
        CrossingRows(crossTextures_, crossParticles_, crossPopcorn_, crossChildren_, crossEvents_);
    LoadExportRows(rows);
    crossTextures_ = rows[0].value != 0;
    crossParticles_ = rows[1].value != 0;
    crossPopcorn_ = rows[2].value != 0;
    crossChildren_ = std::clamp(static_cast<int>(rows[3].value), 0, 3);
    crossEvents_ = std::clamp(static_cast<int>(rows[4].value), 0, 2);
    crossRequested_ = true;
    crossProfile_ = profile;
    crossFrom_ = from;
}

void ProfilePanel::BuildCrossPopup(edit::EditSession& session) {
    if (crossRequested_) {
        ImGui::OpenPopup("###profile.cross");
        crossRequested_ = false;
    }
    char title[256];
    i18n::Format(title, sizeof(title), "profiles.cross.title",
                 T(edit::ProfileNameKey(crossProfile_)), T(edit::ProfileNameKey(crossFrom_)));
    if (!ui::BeginModal(title, "###profile.cross", ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings))
        return;
    ViewerApp& app = ctx_.app;
    const f32 wrap = ImGui::GetFontSize() * 26.0f;
    const bool toWc3 = wem::IsWc3(crossProfile_);
    // Neither game's effects: its maps are all there is to choose.
    const bool fromPbr = crossFrom_ == wem::ProfileId::Generic;
    Note(toWc3 ? "profiles.cross.prompt" : "profiles.cross.prompt_sc2", wrap);
    ImGui::Spacing();
    // Both write beside the model; one with no folder is saved first.
    const bool beside = app.Edit().WritesBeside();
    bool textures = crossTextures_;
    if (ImGui::Checkbox(T("profiles.cross.textures"), &textures))
        crossTextures_ = textures;
    Note(fromPbr ? "profiles.cross.textures_hint_pbr"
         : toWc3 ? "profiles.cross.textures_hint"
                 : "profiles.cross.textures_hint_sc2",
         wrap);
    bool particles = false;
    bool popcorn = false;
    int children = 0;
    int events = 0;
    if (!toWc3 && !fromPbr) {
        // The `.m3` export's effect choices, each made this set's alone.
        const Wc3Effects has = EffectsOf(session.Document());
        ImGui::Spacing();
        particles = has.emitters && crossParticles_;
        ImGui::BeginDisabled(!has.emitters);
        if (ImGui::Checkbox(T("profiles.cross.emitters"), &particles))
            crossParticles_ = particles;
        ImGui::EndDisabled();
        Note(has.emitters ? "profiles.cross.emitters_hint" : "profiles.cross.no_systems", wrap);
        ImGui::Indent();
        popcorn = particles && has.popcorn && crossPopcorn_;
        ImGui::BeginDisabled(!particles || !has.popcorn);
        if (ImGui::Checkbox(T("dialog.m3.corn_effects"), &popcorn))
            crossPopcorn_ = popcorn;
        ImGui::EndDisabled();
        if (has.popcorn)
            Note("profiles.cross.popcorn_hint", wrap);
        ImGui::Unindent();
        ImGui::Spacing();
        // In `ChildModels` and `EventObjects` order.
        static constexpr const char* kChildKinds[] = {
            "dialog.m3.child_models_off", "dialog.m3.child_models_particles", "dialog.m3.child_models_inline",
            "dialog.m3.child_models_separate"};
        static constexpr const char* kChildHints[] = {
            "dialog.m3.child_models_off_hint", "dialog.m3.child_models_particles_hint",
            "dialog.m3.child_models_inline_hint", "dialog.m3.child_models_separate_hint"};
        static constexpr const char* kEventKinds[] = {"dialog.m3.event_objects_off",
                                                      "dialog.m3.event_objects_particles",
                                                      "dialog.m3.event_objects_projectors"};
        static constexpr const char* kEventHints[] = {"dialog.m3.event_objects_off_hint",
                                                      "dialog.m3.event_objects_particles_hint",
                                                      "dialog.m3.event_objects_projectors_hint"};
        ImGui::BeginDisabled(!has.children);
        ChoiceRow("dialog.m3.child_models", crossChildren_, kChildKinds, kChildHints, 4, wrap);
        ImGui::EndDisabled();
        ImGui::BeginDisabled(!has.events);
        ChoiceRow("dialog.m3.event_objects", crossEvents_, kEventKinds, kEventHints, 3, wrap);
        ImGui::EndDisabled();
        children = has.children ? crossChildren_ : 0;
        events = has.events ? crossEvents_ : 0;
        Note("profiles.cross.held_sc2", wrap);
    }
    if (toWc3 && !fromPbr) {
        ImGui::Spacing();
        const bool systems = CarriesSc2Emitters(session.Document());
        particles = systems && crossParticles_;
        ImGui::BeginDisabled(!systems);
        if (ImGui::Checkbox(T("profiles.cross.particles"), &particles))
            crossParticles_ = particles;
        ImGui::EndDisabled();
        Note(systems ? "dialog.mdx.particles_sc2_hint" : "profiles.cross.no_systems", wrap);
    }
    if (!beside)
        Note("profiles.cross.no_folder", wrap);
    ImGui::Separator();
    const bool confirm = ImGui::Button(T("profiles.add"), ImVec2(ui::kDialogButtonWidth, 0.0f)) ||
                         hotkeys::Pressed(hotkeys::Hotkey::Apply);
    ImGui::SameLine();
    const bool cancel =
        ImGui::Button(T("app.cancel"), ImVec2(ui::kDialogCancelWidth, 0.0f)) || hotkeys::Pressed(hotkeys::Hotkey::Cancel);
    // Model particles and separate models are files, and so is a projector's
    // splat; written in, a child or a spawn needs none.
    const bool writes = textures || particles || children == 1 || children == 3 || events == 2;
    if (confirm)
        SaveExportRows(CrossingRows(crossTextures_, crossParticles_, crossPopcorn_, crossChildren_, crossEvents_));
    if (confirm && !beside && writes) {
        addAfterSave_ = true;
        savedTextures_ = textures;
        savedParticles_ = particles;
        savedPopcorn_ = popcorn;
        savedChildren_ = children;
        savedEvents_ = events;
        ctx_.saveRequested = true;
    } else if (confirm) {
        edit::CrossingChoices choices;
        choices.textures = textures;
        choices.particles = particles;
        choices.popcorn = popcorn;
        choices.childModels = static_cast<u8>(children);
        choices.eventObjects = static_cast<u8>(events);
        app.Edit().AddProfile(crossProfile_, crossFrom_, &choices);
    }
    if (confirm || cancel)
        ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

void ProfilePanel::BuildList(edit::EditSession& session) {
    ViewerApp& app = ctx_.app;
    const std::vector<edit::ProfileRow> rows =
        edit::ProfileRows(session.Document(), session.ModelIndex(), session.Profile());
    const wem::ProfileId selected = Selected(session);
    constexpr ImGuiTableFlags kTable =
        ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit;
    if (!ImGui::BeginTable("##profiles", 3, kTable))
        return;
    ImGui::TableSetupColumn(T("profiles.col.profile"), ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn(T("profiles.col.state"), ImGuiTableColumnFlags_WidthFixed);
    ImGui::TableSetupColumn(T("profiles.col.materials"), ImGuiTableColumnFlags_WidthFixed);
    ImGui::TableHeadersRow();
    wem::ProfileId activate = wem::ProfileId::Count;
    for (const edit::ProfileRow& row : rows) {
        ImGui::TableNextRow();
        ImGui::PushID(static_cast<int>(row.profile));
        if (!row.carried)
            ImGui::PushStyleColor(ImGuiCol_Text, ui::RowQuietInk(row.profile == selected));
        ImGui::TableNextColumn();
        if (ui::PickRow(T(edit::ProfileNameKey(row.profile)), row.profile == selected,
                        ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick)) {
            selected_ = row.profile;
            // A double click is Make Active, where Make Active would be taken.
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                activate = row.profile;
        }
        ImGui::TableNextColumn();
        // On the picked row's accent the accent's own ink would not be read.
        if (row.active) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(row.profile == selected ? ImGuiCol_Text
                                                                                                  : ImGuiCol_CheckMark));
            ImGui::TextUnformatted(T("profiles.state.active"));
            ImGui::PopStyleColor();
        } else {
            ImGui::TextUnformatted(T(row.carried ? "profiles.state.carried" : "profiles.state.absent"));
        }
        ImGui::TableNextColumn();
        if (row.carried)
            ImGui::Text("%u", row.materials);
        else
            ImGui::TextUnformatted("-");
        if (!row.carried)
            ImGui::PopStyleColor();
        ImGui::PopID();
    }
    ImGui::EndTable();
    if (activate != wem::ProfileId::Count &&
        edit::CanActivateProfile(session.Document(), activate, session.Profile()) ==
            edit::ProfileRefusal::None)
        app.Edit().ActivateProfile(activate);
}

void ProfilePanel::BuildLeftOut(edit::EditSession& session) {
    const wem::Document& document = session.Document();
    const wem::ProfileId profile = Selected(session);
    if (!document.carries(profile))
        return;
    const u32 m = session.ModelIndex();
    const edit::LeftOutOfProfile left = edit::LeftOutOf(document, m, profile);
    char label[96];
    std::snprintf(label, sizeof(label), T("profiles.left_out"), static_cast<u32>(left.count()));
    if (!ui::Section("profiles.left_out", ui::Icon::Hidden, true, label))
        return;
    if (left.count() == 0) {
        Note("profiles.left_out.none");
        return;
    }
    const wem::Model& model = document.models[m];
    std::snprintf(label, sizeof(label), T("edit.list.hold"), T(edit::ProfileNameKey(profile)));

    // As tall as its rows, up to a dozen: a profile added from another game
    // leaves out every effect of the other's.
    constexpr f32 kMostRows = 12.0f;
    const f32 rowHeight = ImGui::GetFrameHeightWithSpacing();
    const f32 rows = std::min(static_cast<f32>(left.count()), kMostRows);
    ImGui::BeginChild("##leftout", ImVec2(0.0f, rows * rowHeight + ImGui::GetStyle().ItemSpacing.y));
    std::vector<u32> addNodes;
    std::vector<u32> addMeshes;
    using Kind = UiContext::GoToRequest::Kind;
    // The arrow and the button before a row's name.
    const auto lead = [&](Kind kind, u32 index, bool shown) {
        if (shown) {
            ui::GoToButton(ctx_, "##goto", kind, index);
        } else {
            // Out of the profile being edited too: no workspace has it to show.
            ImGui::BeginDisabled();
            ImGui::ArrowButton("##goto", ImGuiDir_Right);
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ui::Tooltip(i18n::Formatted("profiles.left_out.unseen", T(edit::ProfileNameKey(session.Profile())))
                                .c_str());
        }
        ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
        const bool add = track_ui::ToolButton("##add", ui::Icon::Add, false, label, T("profiles.left_out.add.tip"));
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        return add;
    };
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(left.count()), rowHeight);
    while (clipper.Step()) {
        for (int at = clipper.DisplayStart; at < clipper.DisplayEnd; ++at) {
            const usize i = static_cast<usize>(at);
            ImGui::PushID(at);
            if (i < left.meshes.size()) {
                const u32 mesh = left.meshes[i];
                if (lead(Kind::Mesh, mesh, edit::MeshDrawnIn(model.meshes[mesh], session.DrawnProfile())))
                    addMeshes.push_back(mesh);
                ui::PartRowLabel(ui::Icon::Mesh, ImGui::GetColorU32(ImGuiCol_Text), ui::MeshLabel(model, mesh), {},
                                 false);
            } else {
                const auto& [node, helper] = left.nodes[i - left.meshes.size()];
                const wem::Node& self = model.nodes.nodes[node];
                if (lead(Kind::Node, node, session.PresenceOf(node) != wem::NodePresence::Absent))
                    addNodes.push_back(node);
                ui::NodeRowLabel(self.kind, edit::NodeStateColorRgba(self, edit::NodeEmphasis::Near),
                                 edit::RowName(self), {}, false);
                if (helper) {
                    ImGui::SameLine();
                    ImGui::TextDisabled("%s", T("profiles.left_out.helper"));
                    if (ImGui::IsItemHovered())
                        ui::Tooltip(T("profiles.left_out.helper.tip"));
                }
            }
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
    const wem::ProfileMask bits = edit::ProfileMaskBits(document, profile);
    if (!addMeshes.empty())
        session.Commit(edit::SetMeshProfiles(session.Document(), m, addMeshes, bits, true));
    if (!addNodes.empty())
        session.Commit(edit::SetNodeProfiles(session.Document(), m, addNodes, bits, true));
}

void ProfilePanel::BuildDetails(edit::EditSession& session) {
    ViewerApp& app = ctx_.app;
    const wem::Document& document = session.Document();
    const wem::ProfileId profile = Selected(session);
    const std::vector<edit::ProfileRow> rows =
        edit::ProfileRows(document, session.ModelIndex(), session.Profile());
    const auto found = std::find_if(rows.begin(), rows.end(),
                                    [&](const edit::ProfileRow& row) { return row.profile == profile; });
    if (found == rows.end())
        return;
    const edit::ProfileRow& row = *found;

    ImGui::SeparatorText(T(edit::ProfileNameKey(profile)));
    if (row.carried) {
        Line("profiles.detail.materials", static_cast<int>(row.materials));
        Line("profiles.detail.sections", static_cast<int>(row.sections));
        Line("profiles.detail.channels", static_cast<int>(row.channels));
        if (const u32 version = io::MdxVersionForWemProfile(profile))
            Line("profiles.detail.written", static_cast<int>(version));
        else if (const u32 m3 = io::M3VersionForWemProfile(profile))
            Line("profiles.detail.written_m3", static_cast<int>(m3));
        else
            Note("profiles.detail.written.none");
        if (row.isDefault)
            Note("profiles.detail.default");
    } else {
        Note("profiles.state.absent");
    }
    if (profile == wem::ProfileId::Generic)
        Note("profiles.detail.generic");
    if (profile == wem::ProfileId::Wc3Definitive)
        Note("profiles.detail.definitive");
    ImGui::Spacing();

    if (!row.carried) {
        // Only a carried profile can be derived from; the list offers the
        // editor's three, the ones this workspace can speak for.
        const wem::ProfileId from = DeriveSource(session);
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.6f);
        if (ImGui::BeginCombo(T("profiles.derive_from"), T(edit::ProfileNameKey(from)))) {
            for (const wem::ProfileId source : edit::kWorkspaceProfiles) {
                if (!document.carries(source))
                    continue;
                if (ImGui::Selectable(T(edit::ProfileNameKey(source)), source == from))
                    from_ = source;
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", T("profiles.derive_from.tip"));
        if (wem::IsStarCraft(profile) && wem::IsWc3(from))
            Note("profiles.detail.crosses");
        else if (wem::IsWc3(profile) && wem::IsStarCraft(from))
            Note("profiles.detail.crosses_wc3");
        if (CommandButton("profiles.add", "profiles.add.tip", edit::CanAddProfile(document, profile, from)))
            RequestAdd(profile, from);
        // Reforged and Definitive hold the same materials, so one is made of
        // the other by name alone, and so do StarCraft II and Heroes: offered
        // where there is one to rename. On its own line: the label names a
        // profile, and is long in any catalog.
        if (const wem::ProfileId twin = edit::ConvertSource(document, profile); twin != wem::ProfileId::Count) {
            char label[160];
            std::snprintf(label, sizeof(label), T("profiles.convert"), T(edit::ProfileNameKey(twin)));
            if (ImGui::Button(label))
                app.Edit().ConvertProfile(profile);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", T(wem::IsStarCraft(profile) ? "profiles.convert.tip_game"
                                                                    : "profiles.convert.tip"));
        }
        return;
    }
    // What Make Active will do, said before it is pressed: across games it is
    // a conversion, or the undo of the one that left this profile.
    if (wem::GameOf(profile) != wem::GameOf(document.defaultProfile) && profile != wem::ProfileId::Generic) {
        const bool back = edit::CursorBeforeMove(session, profile) != edit::kNoMove;
        Note(back ? "profiles.detail.moves_back" : "profiles.detail.moves");
        if (!back && edit::MoveRestatesRig(document, profile))
            Note("profiles.detail.restates");
    }
    if (CommandButton("profiles.activate", "profiles.activate.tip",
                      edit::CanActivateProfile(document, profile, session.Profile())))
        app.Edit().ActivateProfile(profile);
    ImGui::SameLine();
    if (CommandButton("profiles.delete", "profiles.delete.tip",
                      edit::CanRemoveProfile(document, profile, session.Profile())))
        app.Edit().RemoveProfile(profile);
}

} // namespace whiteout::flakes

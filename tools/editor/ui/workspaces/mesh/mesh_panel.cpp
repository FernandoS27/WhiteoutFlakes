#include "ui/hotkeys.h"
#include "ui/text_layout.h"
#include "ui/widgets.h"
#include "ui/workspaces/mesh/mesh_panel.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/anim_channels.h"
#include "edit/drawn_file.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/live_symmetry.h"
#include "edit/material_edits.h"
#include "edit/mesh_stats.h"
#include "edit/mesh_steps.h"
#include "edit/profile_edits.h"
#include "edit/profile_mask.h"
#include "export/lod_simplify.h"
#include "export/retopo_quantize.h"
#include "io/wem/wem_profiles.h"
#include "localization.h"
#include "ui/form_kit.h"
#include "ui/services/curve_editor.h"
#include "ui/services/element_overlay.h"
#include "ui/services/mesh_overlay.h"
#include "ui/tool_caddy.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"
#include "ui/workspace_layout.h"

#include <imgui.h>
// The mixed state of a checkbox (§5.3): ImGuiItemFlags_MixedValue lives here,
// and this file is the only one that needs it.
#include <imgui_internal.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <set>
#include <string>
#include <utility>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

constexpr u32 kNoMesh = ~0u;
/// "Differs across the selection", in a combo's preview. ASCII: the atlas is
/// Latin, and an em dash would draw as a box.
constexpr const char* kMixed = "--";

using form_kit::T;

/// @p key's sentence, with @p hotkey's keys under it; a null @p key leaves
/// the keys alone.
void Tip(const char* key, hotkeys::Hotkey hotkey = hotkeys::Hotkey::Count) {
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        return;
    if (!key)
        ui::Tooltip(hotkeys::KeysLine(hotkey).c_str());
    else if (hotkey == hotkeys::Hotkey::Count)
        ui::Tooltip(T(key));
    else
        ui::Tooltip(hotkeys::WithKeys(T(key), hotkey).c_str());
}

std::string SlotLabel(const wem::Model& model, u32 slot) {
    // No material at all (§6.1): a mesh may wear none, and does until one is
    // chosen for it. It draws in the editor's no-material colour, and the word
    // says so rather than a number naming nothing.
    if (slot == wem::kInvalidIndex)
        return T("edit.mesh.material.none");
    char buffer[160];
    std::snprintf(buffer, sizeof(buffer), "[%u] %s", slot,
                  slot < model.materialSlots.size() ? model.materialSlots[slot].c_str() : "?");
    return buffer;
}

u32 SlotOf(const wem::Mesh& mesh) {
    return mesh.sections.empty() ? wem::kInvalidIndex : mesh.sections.front().materialSlot;
}

u32 Triangles(const wem::Mesh& mesh) {
    return edit::TriangleCount(mesh);
}

/// How many animations of the model key @p channel.
i32 ClipsKeying(const wem::Document& document, u32 model, u32 channel) {
    i32 count = 0;
    for (const wem::Clip& clip : document.clips) {
        if (clip.model != model)
            continue;
        bool keys = false;
        for (const wem::SubTrackContainer& container : clip.containers)
            for (const wem::SubTrack& track : container.subTracks)
                keys = keys || track.channel == channel;
        count += keys ? 1 : 0;
    }
    return count;
}

/// A hatched square over a swatch: its value differs across the selection.
void HatchLastSwatch() {
    const ImVec2 lo = ImGui::GetItemRectMin();
    const f32 side = ImGui::GetFrameHeight();
    const ImVec2 hi(lo.x + side, lo.y + side);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(lo, hi, IM_COL32(60, 60, 60, 255));
    for (f32 x = -side; x < side; x += 4.0f)
        dl->AddLine(ImVec2(lo.x + std::max(x, 0.0f), lo.y + std::max(-x, 0.0f)),
                    ImVec2(lo.x + std::min(x + side, side), lo.y + std::min(side - x, side)),
                    IM_COL32(170, 170, 170, 255), 1.0f);
}

} // namespace

MeshPanel::MeshPanel(UiContext& ctx, MeshOverlay& overlay, ElementOverlay& elements, CurveEditor& curveEditor)
    : ctx_(ctx), overlay_(overlay), elements_(elements), curveEditor_(curveEditor) {}

void MeshPanel::Build() {
    ViewerApp& app = ctx_.app;
    const DocumentState& state = app.Documents().ActiveState();
    edit::EditSession* session = app.Edit().Session();
    // Another buffer than the gesture's: that gesture's "before" is not this
    // document's, so it is dropped rather than committed here.
    if (gestureOpen_ && session != gestureSession_) {
        gestureOpen_ = false;
        gestureBefore_.clear();
        ctx_.liveTint.Clear(app);
    }
    if (state.mode != ViewerMode::Edit || state.workspace != Workspace::Mesh || !session) {
        if (gestureOpen_ && session)
            EndGesture(*session);
        mergeRequested_ = false;
        deleteRequested_ = false;
        nameRefused_ = false;
        return;
    }

    // The Nodes inspector's frame: the panels are never up together.
    if (ui::BeginSidePanel(app, Workspace::Mesh, T("ribbon.mode.mesh")) && ImGui::BeginTabBar("##meshpanel")) {
        const ImGuiTabItemFlags overviewFlags =
            shotTab_ == 0 ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
        const ImGuiTabItemFlags createFlags =
            shotTab_ == 1 ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
        if (ImGui::BeginTabItem(T("edit.panel.tab.overview"), nullptr, overviewFlags)) {
            BuildOverviewTab(*session);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem(T("edit.panel.tab.create"), nullptr, createFlags)) {
            BuildCreateTab(*session);
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::End();
    BuildMergePopup(*session);
    BuildDeletePopup(*session);
}

void MeshPanel::BuildSymmetryLine(edit::EditSession& session) {
    if (!elements_.SymmetryOn() || elements_.SymmetryArmed())
        return;
    const u32 meshes = static_cast<u32>(std::as_const(session).Document().models[session.ModelIndex()].meshes.size());
    for (u32 m = 0; m < meshes; ++m) {
        const wem::geom::SymmetryForm* form = edit::SymmetryFormOf(session, m);
        if (!form)
            continue;
        char line[256];
        if (form->turns) {
            std::snprintf(line, sizeof(line), T("edit.mesh.symmetry.on.radial"), static_cast<i32>(form->turns->count));
        } else {
            // Each side as its nearest axis, which is how the caddy names it.
            std::string sides;
            for (const wem::geom::SymmetryPlane& plane : form->planes) {
                const f32 at[3] = {plane.normal.x, plane.normal.y, plane.normal.z};
                const f32 far[3] = {std::abs(at[0]), std::abs(at[1]), std::abs(at[2])};
                const usize axis = static_cast<usize>(std::max_element(far, far + 3) - far);
                sides += sides.empty() ? "" : " ";
                sides += at[axis] < 0.0f ? '-' : '+';
                sides += static_cast<char>('X' + axis);
            }
            std::snprintf(line, sizeof(line), T("edit.mesh.symmetry.on"), sides.c_str());
        }
        ImGui::Spacing();
        ui::WrappedText(line);
        break;
    }
    if (ImGui::Button(T("edit.mesh.symmetry.place")))
        elements_.PlaceSymmetry();
    ImGui::SameLine();
    if (ImGui::Button(T("edit.mesh.symmetry.off")))
        elements_.Symmetry();
}

void MeshPanel::BuildOverviewTab(edit::EditSession& session) {
    BuildList(session);
    BuildSymmetryLine(session);
    if (session.Level() == edit::MeshLevel::Mesh)
        BuildForm(session);
    else
        BuildLevelForm(session);
}

// ---- Create (§3.16) --------------------------------------------------------------

void MeshPanel::BuildCreateTab(edit::EditSession& session) {
    edit::ElementTools& tools = session.ElementToolState();
    ImGui::Spacing();
    // Where it lands, and what it is: the ribbon's Create and the wheel's make
    // the same call, and all three say the same thing about it (§3.16).
    ui::WrappedText(T(session.Level() == edit::MeshLevel::Mesh
                          ? "edit.mesh.panel.create.where"
                          : "edit.mesh.panel.create.where.level"));
    if (const char* refusal = elements_.Refusal())
        ui::WrappedText(T(refusal));
    // Which step the shape in hand is on, in the words the pointer uses. The
    // level form says this in its Tool section (§5.5); at the Mesh level there
    // is no such section, and this tab is where the button that took the shape
    // in hand was pressed -- so this is where the eye already is.
    const edit::MeshDraft& draft = elements_.Draft();
    if (draft.tool == edit::ToolId::Primitive && !edit::Done(draft)) {
        char step[192];
        i18n::Format(step, sizeof(step), "edit.mesh.step.of",
                     static_cast<int>(edit::StepNumber(draft)),
                     static_cast<int>(edit::StepCount(draft)),
                     hotkeys::Expand(T(edit::StepKey(draft))).c_str());
        ui::WrappedText(step);
    }

    // Two to a row, as the Nodes inspector's types are. A press takes the shape
    // IN HAND: the view then asks where it goes, how big its base is and how
    // tall it stands (UX §7.6), at this level as at every other. The shape
    // below is what those steps start from, and what they write back into.
    // No "Create" header over them: the tab is already called that, and a
    // separator that repeats the tab's own name is a line saying nothing.
    ImGui::Spacing();
    static constexpr std::pair<edit::PrimitiveKind, const char*> kKinds[] = {
        {edit::PrimitiveKind::Box, "edit.mesh.tool.primitive.box"},
        {edit::PrimitiveKind::Plane, "edit.mesh.tool.primitive.plane"},
        {edit::PrimitiveKind::Cylinder, "edit.mesh.tool.primitive.cylinder"},
        {edit::PrimitiveKind::Cone, "edit.mesh.tool.primitive.cone"},
        {edit::PrimitiveKind::Sphere, "edit.mesh.tool.primitive.sphere"},
    };
    const f32 half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
    i32 column = 0;
    for (const auto& [kind, key] : kKinds) {
        if (column++ % 2 != 0)
            ImGui::SameLine();
        if (ImGui::Button(T(key), ImVec2(half, 0.0f)))
            elements_.Primitive(kind);
    }

    // Create's own fields, drawn from `FieldsOf` like every other tool's, so the
    // caddy at the shape and this tab cannot disagree about what Create reads.
    // Sides and segments are named for what they do rather than for which
    // primitive reads them, and the tips say which.
    ImGui::SeparatorText(T("edit.mesh.panel.create.shape"));
    ImGui::PushItemWidth(-ImGui::GetFontSize() * 7.5f);
    BuildToolFields(edit::FieldsOf(edit::ToolId::Primitive, session.Level(), tools), tools, AmountRange{});
    ImGui::PopItemWidth();
}

// ---- The list (§5.2) -------------------------------------------------------------

void MeshPanel::BuildList(edit::EditSession& session) {
    ViewerApp& app = ctx_.app;
    DocumentState& state = app.Documents().ActiveState();
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    edit::MeshSelection& picks = session.MeshPicks();
    const u32 count = static_cast<u32>(model.meshes.size());
    std::vector<u32> rows(count);
    for (u32 m = 0; m < count; ++m)
        rows[m] = m;

    // A pick in the view scrolls the list to it, once.
    const bool scroll = picks.Items() != scrolledFor_;
    scrolledFor_ = picks.Items();

    const f32 height = std::min(ImGui::GetTextLineHeightWithSpacing() * (count + 1.5f),
                                ImGui::GetContentRegionAvail().y * 0.4f);
    constexpr ImGuiTableFlags kTable = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY |
                                       ImGuiTableFlags_BordersInnerV |
                                       ImGuiTableFlags_SizingFixedFit;
    if (!ImGui::BeginTable("##meshes", 6, kTable, ImVec2(0.0f, height)))
        return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("##eye", ImGuiTableColumnFlags_WidthFixed);
    ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed);
    ImGui::TableSetupColumn(T("edit.mesh.name"), ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn(T("edit.mesh.section.material"), ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn("##tris", ImGuiTableColumnFlags_WidthFixed);
    ImGui::TableSetupColumn("##state", ImGuiTableColumnFlags_WidthFixed);
    ImGui::TableHeadersRow();

    static const wem::MdxConverter converter;
    // The header pushes each column's index too: row 0's eye would be the eye
    // column's header without a scope of its own.
    ImGui::PushID("rows");
    for (u32 m = 0; m < count; ++m) {
        const wem::Mesh& mesh = model.meshes[m];
        const MeshOverlay::Absent absent = overlay_.WhyAbsent(m);
        ImGui::TableNextRow();
        ImGui::PushID(static_cast<int>(m));

        // The eye: the view's hidden set, the Geosets ▸ checkbox's value.
        ImGui::TableNextColumn();
        const std::vector<u32>& geosets =
            m < state.drawn->Parts().size() ? state.drawn->Parts()[m] : std::vector<u32>{};
        bool visible = true;
        for (const u32 g : geosets)
            visible = visible && !std::binary_search(state.hiddenGeosets.begin(),
                                                     state.hiddenGeosets.end(), static_cast<i32>(g));
        if (ImGui::Checkbox("##eye", &visible)) {
            for (const u32 g : geosets) {
                auto& hidden = state.hiddenGeosets;
                const auto at = std::lower_bound(hidden.begin(), hidden.end(), static_cast<i32>(g));
                if (!visible && (at == hidden.end() || *at != static_cast<i32>(g)))
                    hidden.insert(at, static_cast<i32>(g));
                else if (visible && at != hidden.end() && *at == static_cast<i32>(g))
                    hidden.erase(at);
            }
        }
        Tip("edit.mesh.row.eye");

        const bool dim = absent != MeshOverlay::Absent::None;
        if (dim)
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TableNextColumn();
        char index[16];
        std::snprintf(index, sizeof(index), "%u", m);
        const bool selected = picks.Contains(m);
        // Outside the drawn profile: listed, out of reach, and a right-click
        // away from being in it again.
        const bool outside = absent == MeshOverlay::Absent::OutOfProfile;
        if (ImGui::Selectable(index, selected,
                              ImGuiSelectableFlags_SpanAllColumns |
                                  ImGuiSelectableFlags_AllowOverlap |
                                  ImGuiSelectableFlags_AllowDoubleClick) &&
            !outside) {
            const ImGuiIO& io = ImGui::GetIO();
            anchor_ = edit::ListClick(picks, anchor_, m, io.KeyCtrl, io.KeyShift, rows);
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                overlay_.FrameMesh(m);
            scrolledFor_ = picks.Items();
        }
        if (ImGui::IsItemHovered()) {
            overlay_.SetListHover(m);
            if (absent != MeshOverlay::Absent::None) {
                char tip[256];
                switch (absent) {
                case MeshOverlay::Absent::ViewHidden:
                    std::snprintf(tip, sizeof(tip), "%s", T("edit.mesh.row.view_hidden"));
                    break;
                case MeshOverlay::Absent::OutOfProfile:
                    std::snprintf(tip, sizeof(tip), T("edit.mesh.row.outside"),
                                  T(edit::ProfileNameKey(session.Profile())));
                    break;
                default:
                    std::snprintf(tip, sizeof(tip), "%s", T("edit.mesh.row.model_hidden"));
                    break;
                }
                ImGui::SetTooltip("%s", tip);
            }
        }
        if (outside && ImGui::BeginPopupContextItem("##outside")) {
            char label[160];
            std::snprintf(label, sizeof(label), T("edit.list.hold"), T(edit::ProfileNameKey(session.Profile())));
            if (ImGui::MenuItem(label)) {
                const wem::ProfileMask bits = edit::ProfileMaskBits(session.Document(), session.Profile()) |
                                              wem::ProfileBit(session.DrawnProfile());
                const u32 mesh[1] = {m};
                session.Commit(edit::SetMeshProfiles(session.Document(), session.ModelIndex(), mesh, bits, true));
            }
            ImGui::EndPopup();
        }
        if (scroll && selected && m == picks.Primary())
            ImGui::SetScrollHereY(0.5f);

        ImGui::TableNextColumn();
        ImGui::TextUnformatted(mesh.name.c_str());
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(SlotLabel(model, SlotOf(mesh)).c_str());
        ImGui::TableNextColumn();
        ImGui::Text("%u", Triangles(mesh));

        // The state glyphs, each with what it means.
        ImGui::TableNextColumn();
        const wem::GeosetFlags flags =
            mesh.sections.empty() ? wem::GeosetFlags{} : converter.geosetFlags(mesh.sections.front());
        const auto glyph = [&](bool on, const char* letter, const char* key) {
            if (!on)
                return;
            ImGui::TextUnformatted(letter);
            Tip(key);
            ImGui::SameLine(0.0f, 2.0f);
        };
        glyph(overlay_.ModelHides(m), "H", "edit.mesh.row.model_hidden");
        glyph((flags.selection & wem::GeosetFlags::kUnselectable) != 0, "U", "edit.mesh.unselectable.tip");
        glyph((flags.animation & wem::GeosetFlags::kDropShadow) != 0, "S", "edit.mesh.drop_shadow.tip");
        glyph(edit::AnimationsKeyingMesh(session.Document(), session.ModelIndex(), m) > 0, "K",
              "edit.mesh.row.keyed");
        ImGui::NewLine();
        if (dim)
            ImGui::PopStyleColor();
        ImGui::PopID();
    }
    ImGui::PopID();
    ImGui::EndTable();
}

// ---- The form (§5.3, §6) ----------------------------------------------------------

template <class Change>
void MeshPanel::WriteLive(edit::EditSession& session, bool tint, Change change) {
    wem::Model& model = session.Document().models[session.ModelIndex()];
    if (!gestureOpen_) {
        gestureOpen_ = true;
        gestureTint_ = tint;
        gestureSession_ = &session;
        gestureBefore_ = edit::CaptureMeshPropsOf(model, session.MeshPicks().Items());
    }
    edit::WriteMeshProps(model, session.MeshPicks().Items(), change);
    session.MarkWritten();
    if (tint)
        ctx_.liveTint.Write(ctx_.app, session, session.MeshPicks().Items());
}

template <class Change>
void MeshPanel::WriteNow(edit::EditSession& session, Change change) {
    if (gestureOpen_)
        EndGesture(session);
    wem::Model& model = session.Document().models[session.ModelIndex()];
    auto before = edit::CaptureMeshPropsOf(model, session.MeshPicks().Items());
    edit::WriteMeshProps(model, session.MeshPicks().Items(), change);
    session.Commit(edit::MakeMeshPropsEdit(model, std::move(before)));
}

void MeshPanel::EndGesture(edit::EditSession& session) {
    gestureOpen_ = false;
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    // Commit first, then hold: the held generation is the committed one.
    session.Commit(edit::MakeMeshPropsEdit(model, std::move(gestureBefore_)));
    gestureBefore_.clear();
    if (gestureTint_)
        ctx_.liveTint.Hold(session);
    gestureTint_ = false;
}

void MeshPanel::BuildForm(edit::EditSession& session) {
    // A drag ends the frame after nothing is active: a colour popup's own
    // widgets keep it open while they are held.
    if (gestureOpen_ && !ImGui::IsAnyItemActive())
        EndGesture(session);

    const edit::MeshSelection& picks = session.MeshPicks();
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    if (picks.Empty() || picks.Primary() >= model.meshes.size()) {
        ImGui::Spacing();
        ui::WrappedText(T("edit.mesh.panel.pick"));
        // The model's own setting needs no mesh picked, and the Topology
        // section works over every offered mesh when none is (§5.5).
        ImGui::PushItemWidth(-ImGui::GetFontSize() * 7.5f);
        BuildTopologySection(session);
        BuildLodSection(session);
        ImGui::PopItemWidth();
        return;
    }
    char line[256];
    i18n::Format(line, sizeof(line), "edit.mesh.panel.count", static_cast<int>(picks.Count()),
                 model.meshes[picks.Primary()].name.c_str());
    ImGui::TextUnformatted(line);

    ImGui::PushItemWidth(-ImGui::GetFontSize() * 7.5f);
    BuildMeshSection(session);
    BuildMaterialSection(session);
    BuildColourSection(session);
    BuildFlagsSection(session);
    BuildAnimationSection(session);
    BuildTopologySection(session);
    BuildStatistics(session, picks.Items());
    BuildLodSection(session);
    ImGui::PopItemWidth();

    if (maskRequest_) {
        const MaskRequest request = *std::exchange(maskRequest_, std::nullopt);
        if (gestureOpen_)
            EndGesture(session);
        session.Commit(edit::SetMeshProfiles(session.Document(), session.ModelIndex(), picks.Items(),
                                             request.bits, request.on));
    }
}

void MeshPanel::BuildMeshSection(edit::EditSession& session) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const edit::MeshSelection& picks = session.MeshPicks();
    if (!ImGui::CollapsingHeader(T("edit.mesh.section.mesh"), ImGuiTreeNodeFlags_DefaultOpen))
        return;

    // A name belongs to one mesh.
    if (picks.Count() == 1) {
        const u32 m = picks.Primary();
        if (nameMesh_ != m || (!ImGui::IsAnyItemActive() && !nameRefused_)) {
            nameBuffer_ = model.meshes[m].name;
            nameMesh_ = m;
        }
        if (nameRefused_)
            ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(120, 30, 30, 255));
        ImGui::InputText(T("edit.mesh.name"), &nameBuffer_);
        if (nameRefused_)
            ImGui::PopStyleColor();
        Tip("edit.mesh.name.tip");
        if (ImGui::IsItemDeactivatedAfterEdit()) {
            // The list has to show something.
            nameRefused_ = nameBuffer_.empty();
            if (!nameRefused_)
                WriteNow(session, [&](edit::MeshProps& p) { p.name = nameBuffer_; });
        }
    }

    // A document holds LOD 0 alone, and the export generates the rest
    // (EDIT_MODE_MODELLING_DESIGN.md §8): what is left to say is whether a
    // mesh is drawn at every level, never reduced. A classic file has nowhere
    // to put it, and an `.m3` export writes no ladder at all.
    if (edit::WritesLevelLadder(session.DrawnProfile())) {
        const bool classic = io::MdxVersionForWemProfile(session.DrawnProfile()) <= 800;
        std::set<bool> every;
        for (const u32 m : picks.Items())
            every.insert(model.meshes[m].lodLevel == wem::kAllLods);
        bool everyLevel = every.size() == 1 && *every.begin();
        ImGui::BeginDisabled(classic);
        ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, every.size() > 1);
        if (ImGui::Checkbox(T("edit.mesh.every_level"), &everyLevel))
            WriteNow(session, [&](edit::MeshProps& p) { p.lodLevel = everyLevel ? wem::kAllLods : 0u; });
        ImGui::PopItemFlag();
        ImGui::EndDisabled();
        Tip(classic ? "edit.mesh.lod.classic" : "edit.mesh.every_level.tip");
    }

    // Which of the document's profiles draw the picked meshes: a box each,
    // mixed where they differ (edit/profile_mask.h). Left out of the drawn
    // one, a mesh leaves the view and the pick with it.
    std::vector<wem::ProfileMask> masks;
    for (const u32 m : picks.Items())
        for (const wem::MeshSection& section : model.meshes[m].sections)
            masks.push_back(section.profiles);
    if (masks.empty())
        return;
    ImGui::TextUnformatted(T("edit.mask.section"));
    const wem::Document& document = session.Document();
    for (const wem::ProfileId profile : edit::kWorkspaceProfiles) {
        if (!document.carries(profile))
            continue;
        const wem::ProfileMask bits = edit::ProfileMaskBits(document, profile);
        const edit::MaskShare share = edit::ShareOf(masks, bits);
        bool on = share == edit::MaskShare::All;
        ImGui::PushID(static_cast<int>(profile));
        ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, share == edit::MaskShare::Some);
        const bool clicked = ImGui::Checkbox(T(edit::ProfileNameKey(profile)), &on);
        ImGui::PopItemFlag();
        Tip("edit.mask.mesh.tip");
        ImGui::PopID();
        // A mixed box takes every mesh in on its click.
        if (clicked)
            maskRequest_ = MaskRequest{bits, share != edit::MaskShare::All};
    }
}

void MeshPanel::BuildMaterialSection(edit::EditSession& session) {
    ViewerApp& app = ctx_.app;
    wem::Model& model = session.Document().models[session.ModelIndex()];
    const edit::MeshSelection& picks = session.MeshPicks();
    if (!ImGui::CollapsingHeader(T("edit.mesh.section.material"), ImGuiTreeNodeFlags_DefaultOpen))
        return;
    std::set<u32> slots;
    std::vector<edit::SectionRef> sections;
    for (const u32 m : picks.Items()) {
        slots.insert(SlotOf(model.meshes[m]));
        for (u32 s = 0; s < model.meshes[m].sections.size(); ++s)
            sections.push_back({m, s});
    }
    // The combo and its Go To. `shown` is what the combo reads, `usable` what
    // it offers; no material IS a value, spelt `kInvalidIndex`, so a pick is
    // an optional.
    const auto combo = [&](const std::set<u32>& shown, const auto& usable) {
        std::optional<u32> picked;
        const std::string preview = shown.size() == 1 ? SlotLabel(model, *shown.begin()) : kMixed;
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() -
                                ImGui::GetStyle().ItemSpacing.x);
        if (ImGui::BeginCombo("##material", preview.c_str())) {
            // First, above every slot: none. A mesh made here starts with none, so
            // the state has to be reachable again once one has been chosen.
            if (ImGui::Selectable(SlotLabel(model, wem::kInvalidIndex).c_str(),
                                  shown.size() == 1 && *shown.begin() == wem::kInvalidIndex))
                picked = wem::kInvalidIndex;
            for (u32 slot = 0; slot < model.materialSlots.size(); ++slot) {
                ImGui::BeginDisabled(!usable(slot));
                if (ImGui::Selectable(SlotLabel(model, slot).c_str(), shown.size() == 1 && *shown.begin() == slot))
                    picked = slot;
                ImGui::EndDisabled();
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        // Nothing to go to when the selection wears no material.
        const bool goable = slots.size() == 1 && *slots.begin() != wem::kInvalidIndex;
        ui::GoToButton(ctx_, "##gotomaterial", UiContext::GoToRequest::Kind::Material,
                       goable ? *slots.begin() : wem::kInvalidIndex, goable);
        return picked;
    };

    // A document carrying several profiles has a row for each that draws the
    // selection (§6.1): what the meshes read as wearing there, and a pick that
    // is that profile's alone.
    std::vector<wem::ProfileId> profiles;
    for (const wem::ProfileId profile : edit::kWorkspaceProfiles)
        if (session.Document().carries(profile) && model.setFor(profile))
            profiles.push_back(profile);
    std::optional<u32> picked;
    std::optional<wem::ProfileId> pickedIn;
    if (profiles.size() < 2) {
        // Disabled where a selected section's profiles do not bind it (§6.1,
        // the coverage rule); the pick is refused whole anyway.
        picked = combo(slots, [&](u32 slot) {
            for (const edit::SectionRef& ref : sections)
                if (!edit::SectionCanUse(model, model.meshes[ref.mesh].sections[ref.section], slot))
                    return false;
            return true;
        });
    } else {
        // Read by comparing materials, so once per selection and commit.
        if (shownSession_ != &session || shownFor_ != picks.Items() || shownGeneration_ != session.Generation()) {
            shownSession_ = &session;
            shownFor_ = picks.Items();
            shownGeneration_ = session.Generation();
            shown_.clear();
            for (const wem::ProfileId profile : profiles)
                shown_.emplace_back(profile, edit::SlotsShownIn(session.Document(), session.ModelIndex(), sections,
                                                                profile));
        }
        for (const auto& [profile, shown] : shown_) {
            if (shown.empty())
                continue;
            ImGui::PushID(static_cast<int>(profile));
            ImGui::TextUnformatted(T(edit::ProfileNameKey(profile)));
            Tip("edit.mesh.material.profile.tip");
            // A material the profile has no block for has nothing to copy.
            const wem::ProfileId row = profile;
            if (const std::optional<u32> one = combo(std::set<u32>(shown.begin(), shown.end()), [&](u32 slot) {
                    return edit::SlotBound(model, slot, row);
                })) {
                picked = one;
                pickedIn = profile;
            }
            ImGui::PopID();
        }
    }
    // The viewer's colour, not the mesh's: shown where it is being drawn.
    if (slots.count(wem::kInvalidIndex) != 0) {
        const Vector3f& was = app.Edit().NoMaterialColor();
        f32 colour[3] = {was.x, was.y, was.z};
        if (ImGui::ColorEdit3(T("edit.mesh.material.nonecolour"), colour,
                              ImGuiColorEditFlags_Float | ImGuiColorEditFlags_NoInputs))
            app.Edit().SetNoMaterialColor({colour[0], colour[1], colour[2]}, false);
        if (ImGui::IsItemDeactivatedAfterEdit())
            app.Edit().SetNoMaterialColor(app.Edit().NoMaterialColor(), true);
        Tip("edit.mesh.material.nonecolour.tip");
    }
    if (!picked)
        return;
    if (gestureOpen_)
        EndGesture(session);
    if (!pickedIn) {
        session.Commit(edit::SetSectionMaterials(session.Document(), session.ModelIndex(), sections, *picked));
        return;
    }
    // A material of their own, its block and the sections on it: one step.
    session.BeginGroup(T("edit.mesh.material.profile.undo"));
    for (edit::ProfileMaterialEdit& one :
         edit::SetSectionMaterialsIn(session.Document(), session.ModelIndex(), sections, *pickedIn, *picked)) {
        session.Commit(std::move(one.own));
        session.Commit(std::move(one.block));
        session.Commit(std::move(one.sections));
    }
    session.EndGroup();
}

void MeshPanel::BuildColourSection(edit::EditSession& session) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const edit::MeshSelection& picks = session.MeshPicks();
    const bool open = ImGui::CollapsingHeader(T("edit.mesh.section.colour"), ImGuiTreeNodeFlags_DefaultOpen);
    Tip("edit.mesh.section.colour.tip");
    if (!open)
        return;
    const edit::MeshProps primary = edit::CaptureMeshProps(model.meshes[picks.Primary()]);
    bool mixedColour = false;
    bool mixedAlpha = false;
    for (const u32 m : picks.Items()) {
        const edit::MeshProps p = edit::CaptureMeshProps(model.meshes[m]);
        mixedColour = mixedColour || p.tint.color != primary.tint.color;
        mixedAlpha = mixedAlpha || p.tint.alpha != primary.tint.alpha;
    }

    // The file's own value, shown unconverted (§6.2): what BuildAllGeosets
    // multiplies into the geoset's bytes.
    f32 colour[3] = {primary.tint.color.x, primary.tint.color.y, primary.tint.color.z};
    if (ImGui::ColorEdit3(T("edit.mesh.colour"), colour,
                          ImGuiColorEditFlags_Float | ImGuiColorEditFlags_NoInputs)) {
        const Vector3f value{colour[0], colour[1], colour[2]};
        WriteLive(session, true, [&](edit::MeshProps& p) { p.tint.color = value; });
    }
    if (mixedColour)
        HatchLastSwatch();

    f32 alpha = primary.tint.alpha;
    if (mixedAlpha)
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    // Typing 0 hides the mesh and keeps this value for when it is shown again.
    if (ImGui::DragFloat(T("edit.mesh.alpha"), &alpha, 0.005f, 0.0f, 1.0f, mixedAlpha ? kMixed : "%.3f",
                         ImGuiSliderFlags_AlwaysClamp)) {
        const f32 value = alpha;
        WriteLive(session, true, [&](edit::MeshProps& p) { p.tint.alpha = value; });
    }
    if (mixedAlpha)
        ImGui::PopStyleColor();

    // A keyed mesh edits its rest, and says so (§6.2).
    i32 keyed = 0;
    for (const u32 m : picks.Items())
        keyed = std::max(keyed, edit::AnimationsKeyingMesh(session.Document(), session.ModelIndex(), m));
    if (keyed > 0) {
        char line[256];
        std::snprintf(line, sizeof(line), T("edit.mesh.keyed_rest"), keyed);
        ui::WrappedText(line);
        if (ImGui::ArrowButton("##curves", ImGuiDir_Right)) {
            std::vector<edit::TrackRow> rows;
            for (const u32 m : picks.Items()) {
                const auto mine = edit::GeosetTracks(session.Document(), session.ModelIndex(), m);
                rows.insert(rows.end(), mine.begin(), mine.end());
            }
            ctx_.app.Edit().SetWorkspace(Workspace::Animations);
            curveEditor_.OpenTool(rows);
        }
        Tip("edit.mesh.curves");
    }
}

void MeshPanel::BuildFlagsSection(edit::EditSession& session) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const edit::MeshSelection& picks = session.MeshPicks();
    const bool open = ImGui::CollapsingHeader(T("edit.mesh.section.flags"), ImGuiTreeNodeFlags_DefaultOpen);
    Tip("edit.mesh.section.flags.tip");
    if (!open)
        return;
    const edit::MeshProps primary = edit::CaptureMeshProps(model.meshes[picks.Primary()]);
    bool mixedHidden = false, mixedUnselectable = false, mixedShadow = false, mixedGroup = false;
    bool mixedWords = false;
    const auto unselectable = [](const edit::MeshProps& p) {
        return (p.flags.selection & wem::GeosetFlags::kUnselectable) != 0;
    };
    const auto shadow = [](const edit::MeshProps& p) {
        return (p.flags.animation & wem::GeosetFlags::kDropShadow) != 0;
    };
    for (const u32 m : picks.Items()) {
        const edit::MeshProps p = edit::CaptureMeshProps(model.meshes[m]);
        mixedHidden = mixedHidden || p.tint.hidden != primary.tint.hidden;
        mixedUnselectable = mixedUnselectable || unselectable(p) != unselectable(primary);
        mixedShadow = mixedShadow || shadow(p) != shadow(primary);
        mixedGroup = mixedGroup || p.selectionGroup != primary.selectionGroup;
        mixedWords = mixedWords || p.flags != primary.flags;
    }

    const auto check = [&](const char* key, const char* tip, bool value, bool mixed, auto write) {
        bool v = value && !mixed;
        ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, mixed);
        if (ImGui::Checkbox(T(key), &v))
            WriteNow(session, [&](edit::MeshProps& p) { write(p, v); });
        ImGui::PopItemFlag();
        Tip(tip);
    };
    check("edit.mesh.hidden", "edit.mesh.hidden.tip", primary.tint.hidden, mixedHidden,
          [](edit::MeshProps& p, bool v) { p.tint.hidden = v; });
    check("edit.mesh.unselectable", "edit.mesh.unselectable.tip", unselectable(primary), mixedUnselectable,
          [](edit::MeshProps& p, bool v) {
              p.flags.selection = v ? (p.flags.selection | wem::GeosetFlags::kUnselectable)
                                    : (p.flags.selection & ~wem::GeosetFlags::kUnselectable);
          });
    check("edit.mesh.drop_shadow", "edit.mesh.drop_shadow.tip", shadow(primary), mixedShadow,
          [](edit::MeshProps& p, bool v) {
              p.flags.animation = v ? (p.flags.animation | wem::GeosetFlags::kDropShadow)
                                    : (p.flags.animation & ~wem::GeosetFlags::kDropShadow);
          });

    i32 group = primary.selectionGroup;
    if (ImGui::InputInt(T("edit.mesh.selection_group"), &group)) {
        const u16 value = static_cast<u16>(std::clamp(group, 0, 0xFFFF));
        WriteLive(session, false, [&](edit::MeshProps& p) { p.selectionGroup = value; });
    }
    Tip("edit.mesh.selection_group.tip");
    if (mixedGroup)
        ImGui::TextDisabled("%s", kMixed);

    // The two raw words (EDIT_MODE §11.4): a bit nobody has named can still be
    // reached, and still round-trips.
    u32 selection = primary.flags.selection;
    if (ImGui::InputScalar(T("edit.mesh.raw_flags"), ImGuiDataType_U32, &selection, nullptr, nullptr,
                           "%08X", ImGuiInputTextFlags_CharsHexadecimal)) {
        const u32 value = selection;
        WriteLive(session, false, [&](edit::MeshProps& p) { p.flags.selection = value; });
    }
    Tip("edit.mesh.raw_flags.tip");
    u32 animation = primary.flags.animation;
    if (ImGui::InputScalar(T("edit.mesh.raw_anim_flags"), ImGuiDataType_U32, &animation, nullptr,
                           nullptr, "%08X", ImGuiInputTextFlags_CharsHexadecimal)) {
        const u32 value = animation;
        WriteLive(session, false, [&](edit::MeshProps& p) { p.flags.animation = value; });
    }
    Tip("edit.mesh.raw_anim_flags.tip");
    if (mixedWords)
        ImGui::TextDisabled("%s", kMixed);
}

void MeshPanel::BuildAnimationSection(edit::EditSession& session) {
    const edit::MeshSelection& picks = session.MeshPicks();
    if (!ImGui::CollapsingHeader(T("edit.mesh.section.animation")))
        return;
    // What keys these meshes, read-only; the Curve Editor edits it.
    for (const u32 m : picks.Items()) {
        for (const edit::TrackRow& row :
             edit::GeosetTracks(session.Document(), session.ModelIndex(), m)) {
            const i32 clips = row.channel == edit::kNoChannel
                                  ? 0
                                  : ClipsKeying(session.Document(), session.ModelIndex(), row.channel);
            char line[256];
            std::snprintf(line, sizeof(line), "%s  %s: %d", session.Document()
                              .models[session.ModelIndex()]
                              .meshes[m]
                              .name.c_str(),
                          T(row.nameKey), clips);
            ImGui::BulletText("%s", line);
        }
    }
    if (ImGui::ArrowButton("##curvesanim", ImGuiDir_Right)) {
        std::vector<edit::TrackRow> rows;
        for (const u32 m : picks.Items()) {
            const auto mine = edit::GeosetTracks(session.Document(), session.ModelIndex(), m);
            rows.insert(rows.end(), mine.begin(), mine.end());
        }
        ctx_.app.Edit().SetWorkspace(Workspace::Animations);
        curveEditor_.OpenTool(rows);
    }
    Tip("edit.mesh.curves");
}

void MeshPanel::BuildStatistics(edit::EditSession& session, const std::vector<u32>& meshes) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    if (!ImGui::CollapsingHeader(T("edit.mesh.section.stats")))
        return;
    // What the file gets: the document's profile, or the drawn one where it
    // edits Generic, which is no `.mdx` profile (C54).
    const wem::ProfileId profile =
        session.Profile() == wem::ProfileId::Generic ? session.DrawnProfile() : session.Profile();
    const edit::MeshStats stats = edit::CountMeshes(model, meshes, false);
    // What `toMdx` writes after splitting at seams: the export's own path,
    // once per selection change or commit, and not on every frame of a drag.
    if ((statsFor_ != meshes || statsRevision_ != session.Generation()) && !elements_.Dragging()) {
        statsFor_ = meshes;
        statsRevision_ = session.Generation();
        writtenVertices_ = edit::WrittenVertices(session.Document(), session.ModelIndex(), meshes, profile);
    }
    char line[160];
    const auto stat = [](const char* key, const std::string& value) {
        ImGui::TextUnformatted(i18n::Formatted("app.label_value", T(key), value).c_str());
    };
    stat("edit.mesh.stats.vertices", std::to_string(stats.vertices));
    std::snprintf(line, sizeof(line), T("edit.mesh.stats.vertices_written"),
                  static_cast<int>(writtenVertices_));
    ImGui::SameLine();
    ImGui::TextDisabled("%s", line);
    stat("edit.mesh.stats.triangles", std::to_string(stats.triangles));
    stat("edit.mesh.stats.bones", std::to_string(stats.bones.size()));
    stat("edit.mesh.stats.uv_sets", std::to_string(stats.uvSets));
    stat("edit.mesh.stats.tangents", T(stats.tangents ? "app.yes" : "app.no"));
}

// ---- An element level's sections (EDIT_MODE_MODELLING_DESIGN.md §5.5) ----------------

void MeshPanel::BuildLevelForm(edit::EditSession& session) {
    static constexpr const char* kLevelKeys[] = {"edit.mesh.level.mesh", "edit.mesh.level.vertex",
                                                 "edit.mesh.level.edge", "edit.mesh.level.border",
                                                 "edit.mesh.level.polygon"};
    const usize level = static_cast<usize>(session.Level());
    char title[160];
    std::snprintf(title, sizeof(title), T("edit.mesh.level.title"),
                  T(kLevelKeys[level < std::size(kLevelKeys) ? level : 0]));
    ImGui::Spacing();
    ImGui::TextUnformatted(title);
    // What is selected: "12 polygons in 2 meshes", and what sits in meshes the
    // level does not offer now (hidden with H).
    static constexpr const char* kCountKeys[] = {"", "edit.mesh.select.count.vertices", "edit.mesh.select.count.edges",
                                                 "edit.mesh.select.count.borders", "edit.mesh.select.count.polygons"};
    const auto [count, meshes] = session.ElementPicks().CountAt(session.Level());
    char elements[96];
    std::snprintf(elements, sizeof(elements), T(kCountKeys[level < std::size(kCountKeys) ? level : 0]),
                  static_cast<int>(count));
    char line[160];
    i18n::Format(line, sizeof(line), "edit.mesh.select.count", elements, static_cast<int>(meshes));
    ImGui::TextUnformatted(line);
    if (elements_.Preparing())
        ImGui::TextDisabled("%s", T("edit.mesh.tool.preparing"));
    const edit::LiveGesture* live = session.Live();
    const bool previewing = live && live->tool != edit::LiveTool::Move;
    const bool bending = live && live->tool == edit::LiveTool::Lattice;
    ui::WrappedText(hotkeys::Expand(T(bending      ? "edit.mesh.hint.lattice"
                                      : previewing ? "edit.mesh.hint.preview"
                                                   : "edit.mesh.hint.select"))
                        .c_str());
    // The Tool section (§5.5): the running tool, its parameters and its
    // Apply and Cancel, and a refused command's sentence until the next one
    // (§5.6).
    // The Tool section (§5.5, UX §3): the tool that is running, its fields and
    // its Apply and Cancel, and a refused command's sentence until the next one
    // (§5.6). The rows themselves are `BuildToolFields`, which the caddy also
    // calls: one description, two hosts, and a field cannot appear in one and
    // not the other.
    if (ImGui::CollapsingHeader(T("edit.mesh.section.tool"), ImGuiTreeNodeFlags_DefaultOpen)) {
        edit::ElementTools& tools = session.ElementToolState();
        if (const char* refusal = elements_.Refusal())
            ui::WrappedText(T(refusal));
        const edit::MeshLevel level = session.Level();
        const edit::ToolId running = live ? edit::ToolOf(live->tool, live->level) : edit::ToolId::None;
        // Which step the tool in hand is on, said here as well as at the
        // pointer: the hand is on the mouse, but the eye is often on the panel.
        const edit::MeshDraft& draft = elements_.Draft();
        const edit::ToolId armedTool = running == edit::ToolId::None ? draft.tool : edit::ToolId::None;
        if (elements_.SwiftArmed())
            ui::WrappedText(T("edit.mesh.swift.tip"));
        else if (draft.tool != edit::ToolId::None && !edit::Done(draft)) {
            char step[192];
            i18n::Format(step, sizeof(step), "edit.mesh.step.of",
                         static_cast<int>(edit::StepNumber(draft)),
                         static_cast<int>(edit::StepCount(draft)),
                         hotkeys::Expand(T(edit::StepKey(draft))).c_str());
            ui::WrappedText(step);
        }
        if (running != edit::ToolId::None) {
            // A gesture is open: its own fields, the amount among them, and
            // nothing else in the way. It is the one being adjusted.
            AmountRange amount;
            amount.value = elements_.Amount();
            const auto [low, high] = edit::LiveAmountRange(session);
            amount.low = low;
            amount.high = high;
            const ToolFieldEdit changed = BuildToolFields(edit::FieldsOf(running, level, tools), tools, amount);
            if (changed.param == edit::ToolParam::Amount)
                elements_.SetAmount(changed.amount);
            else if (changed.param == edit::ToolParam::LatticeReset)
                elements_.FieldPressed(changed.param);
            else if (changed.replans && changed.released)
                elements_.ReplanLive();
            if (running == edit::ToolId::LoopSegment || running == edit::ToolId::LoopCut ||
                running == edit::ToolId::Connect) {
                bool adjust = false;
                if (tools.connectSegments > 1) {
                    adjust |= ImGui::SliderFloat(T("edit.mesh.pinch"), &tools.loopPinch, -0.5f, 1.f);
                    adjust |= ImGui::SliderFloat(T("edit.mesh.bias"), &tools.loopBias, -0.9f, 0.9f);
                }
                adjust |= ImGui::SliderFloat(T("edit.mesh.curve"), &tools.loopCurve, 0.f, 1.f);
                if (ImGui::Button(T("viewport.sensitivity.reset"))) {
                    tools.loopPinch = tools.loopBias = tools.loopCurve = 0;
                    elements_.SetAmount(0);
                    adjust = true;
                }
                if (adjust)
                    elements_.ReplanLive();
            }
            if (running == edit::ToolId::Chamfer && level == edit::MeshLevel::Edge) {
                bool adjust = ImGui::Checkbox(T("edit.mesh.strip_width"), &tools.chamferWidth);
                if (tools.chamferSegments > 1)
                    adjust |= ImGui::SliderFloat(T("edit.mesh.bevel_profile"), &tools.chamferProfile, 0.25f, 0.95f);
                if (adjust)
                    elements_.ReplanLive();
                ImGui::Checkbox(T("edit.mesh.tool.hard"), &tools.chamferHard);
                ui::WrappedText(T("edit.mesh.clamped"));
            }
            if (live && !live->plans.empty() && live->plans.front().fellBack)
                ui::WrappedText(T("edit.mesh.tool.extrude.fell_back"));
        } else if (armedTool != edit::ToolId::None) {
            // A tool in hand, waiting on a step of its own: its fields, so the
            // slice's mode or the primitive's size can be set before the click
            // that uses them. Not its amount -- that belongs to a gesture, and
            // there is none yet; a 0.000 Height beside "Click a face" reads
            // like a number you were meant to have set.
            std::vector<edit::ToolField> fields = edit::FieldsOf(armedTool, level, tools);
            std::erase_if(fields,
                          [](const edit::ToolField& f) { return f.kind == edit::FieldKind::Amount; });
            BuildToolFields(fields, tools, AmountRange{});
        } else {
            // Nothing running: the level's tools as BUTTONS. This section used
            // to be a wall of parameters for tools you could not start from it
            // -- a Type combo for an Extrude with no way to extrude, an axis
            // for a Slice with nothing to slice. A tool's parameters belong to
            // the tool while it runs (UX §3); what belongs here is the way in.
            const f32 wide = ImGui::GetContentRegionAvail().x;
            const f32 half = (wide - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
            bool second = false;
            if (level != edit::MeshLevel::Border && level != edit::MeshLevel::Mesh) {
                if (ImGui::Button(T("edit.mesh.path"), ImVec2(half, 0)))
                    elements_.Path(false);
                if (level == edit::MeshLevel::Edge) {
                    ImGui::SameLine();
                    if (ImGui::Button(T("edit.mesh.partial"), ImVec2(half, 0)))
                        elements_.Path(true);
                }
                if (level == edit::MeshLevel::Vertex) {
                    if (ImGui::Button(T("edit.mesh.first"), ImVec2(half, 0)))
                        elements_.CollapsePair(false);
                    ImGui::SameLine();
                    if (ImGui::Button(T("edit.mesh.last"), ImVec2(half, 0)))
                        elements_.CollapsePair(true);
                }
            }
            if (level == edit::MeshLevel::Edge) {
                if (ImGui::Button(T("edit.mesh.swift"), ImVec2(half, 0)))
                    elements_.ArmSwiftLoop();
                ImGui::SameLine();
                if (ImGui::Button(T("edit.mesh.dissolve_loop"), ImVec2(half, 0)))
                    elements_.ShapeChain(edit::ChainTool::Dissolve);
            }
            // What is wrong with the mesh, selected at the level it is wrong at.
            if (level != edit::MeshLevel::Mesh && ImGui::TreeNode(T("edit.mesh.build.inspect"))) {
                using Level = edit::MeshLevel;
                struct Result {
                    int count = -1;
                };
                auto& result = session.State<Result>();
                ImGui::PushID("Inspect");
                ImGui::TextUnformatted(T("edit.list.select"));
                auto issue = [&](const char* key, Level at, auto field) {
                    if (ImGui::Button(T(key), ImVec2(-1, 0)))
                        result.count = elements_.SelectIssues(at, field);
                };
                issue("edit.mesh.level.border", Level::Edge, &edit::MeshIssues::borders);
                issue("edit.mesh.build.loose", Level::Vertex, &edit::MeshIssues::loose);
                issue("edit.mesh.build.flat", Level::Polygon, &edit::MeshIssues::degenerate);
                issue("edit.mesh.build.duplicate", Level::Polygon, &edit::MeshIssues::duplicates);
                issue("edit.mesh.build.nonmanifold", Level::Edge, &edit::MeshIssues::nonManifold);
                if (result.count >= 0)
                    ImGui::TextUnformatted(i18n::Formatted("app.label_value", T("viewport.weights.count"),
                                                           std::to_string(result.count))
                                               .c_str());
                ImGui::PopID();
                ImGui::TreePop();
            }
            if (level != edit::MeshLevel::Mesh && ImGui::TreeNode(T("edit.mesh.shape.title"))) {
                auto& shape = session.State<edit::ShapeSettings>();
                ImGui::PushID("Shape");
                ImGui::Checkbox(T("edit.mesh.shape.soft"), &shape.soft);
                if (shape.soft) {
                    ImGui::DragFloat(T("edit.panel.radius"), &shape.radius, 0.1f, 0.001f, 100000.f,
                                     "%.3f", ImGuiSliderFlags_AlwaysClamp);
                    const char* curves[] = {T("skin.brush.falloff.smooth"), T("skin.brush.falloff.linear"),
                                            T("edit.mesh.shape.sharp")};
                    ImGui::Combo(T("edit.panel.falloff"), &shape.falloff, curves, 3);
                }
                if (ImGui::Checkbox(T("edit.mesh.shape.individual"), &shape.individual) && shape.individual)
                    shape.customPivot = false;
                if (ImGui::Checkbox(T("edit.mesh.shape.pivot"), &shape.customPivot) && shape.customPivot)
                    shape.individual = false;
                if (shape.customPivot)
                    ImGui::DragFloat3("##Pivot", &shape.pivot.x, 0.1f);
                if (ImGui::Button(T("edit.mesh.shape.pick")))
                    elements_.PickPivot();
                if (shape.pickPivot)
                    ui::WrappedText(T("edit.mesh.shape.pick_tip"));
                const char* modes[] = {T("edit.mesh.level.vertex"), T("edit.mesh.level.edge"),
                                       T("edit.mesh.shape.midpoint"), T("edit.mesh.shape.center"),
                                       T("edit.mesh.shape.surface")};
                ImGui::Checkbox(T("edit.snap"), &tools.snapVertex);
                if (ImGui::Combo(T("edit.mesh.shape.feature"), &shape.snap, modes, 5))
                    tools.snapVertex = true;
                ImGui::Separator();
                ImGui::SliderFloat(T("edit.mesh.tool.planar.strength"), &shape.strength, 0.01f, 1.f);
                ImGui::SliderInt(T("edit.mesh.shape.iterations"), &shape.iterations, 1, 50);
                ImGui::Checkbox(T("edit.mesh.shape.pin"), &shape.pinBorders);
                if (ImGui::Button(T("uv.tool.relax")))
                    elements_.ApplyShape(edit::ShapeAction::Relax);
                if (level == edit::MeshLevel::Vertex || level == edit::MeshLevel::Edge) {
                    ImGui::SameLine();
                    if (ImGui::Button(T("edit.mesh.shape.flow")))
                        elements_.ApplyShape(edit::ShapeAction::Flow);
                }
                const auto& meshes = session.Document().models[session.ModelIndex()].meshes;
                if (!meshes.empty()) {
                    ImGui::InputInt(T("edit.mesh.shape.target"), &shape.target);
                    shape.target = std::clamp(shape.target, 0, static_cast<i32>(meshes.size()) - 1);
                    if (ImGui::Button(T("edit.mesh.shape.pick_target"))) {
                        shape.pickPivot = false;
                        shape.pickSurface = !shape.pickSurface;
                    }
                    if (shape.pickSurface)
                        ui::WrappedText(T("edit.mesh.shape.pick_tip"));
                    else
                        ui::WrappedText(meshes[shape.target].name.c_str());
                    ImGui::DragFloat(T("edit.panel.offset"), &shape.offset, 0.01f);
                    if (ImGui::Button(T("edit.mesh.shape.conform")))
                        elements_.ApplyShape(edit::ShapeAction::Conform);
                }
                if (level == edit::MeshLevel::Polygon) {
                    ImGui::DragFloat(T("fracture.thickness"), &shape.thickness, 0.01f, 0.001f, 100000.f,
                                     "%.3f", ImGuiSliderFlags_AlwaysClamp);
                    if (ImGui::Button(T("edit.mesh.shape.solidify")))
                        elements_.ApplyShape(edit::ShapeAction::Solidify);
                    ui::WrappedText(T("edit.mesh.shape.sheet_error"));
                }
                ImGui::PopID();
                ImGui::TreePop();
            }
            if (level != edit::MeshLevel::Mesh && ImGui::TreeNode(T("edit.mesh.chain"))) {
                ImGui::SliderFloat(T("edit.mesh.tool.planar.strength"), &tools.shapeStrength, 0.01f, 1.f);
                if (level == edit::MeshLevel::Edge || level == edit::MeshLevel::Vertex) {
                    if (ImGui::Button(T("edit.mesh.straighten")))
                        elements_.ShapeChain(edit::ChainTool::Straighten);
                    ImGui::SameLine();
                }
                if (ImGui::Button(T("edit.mesh.space_evenly")))
                    elements_.ShapeChain(edit::ChainTool::Space);
                ImGui::DragFloat(T("edit.panel.radius"), &tools.circleRadius, 0.05f, 0.f, 100000.f,
                                 "%.3f", ImGuiSliderFlags_AlwaysClamp);
                ImGui::SliderFloat(T("edit.panel.rotation"), &tools.circleRotation, -180.f, 180.f);
                ImGui::Checkbox(T("edit.mesh.flatten"), &tools.circleFlatten);
                if (ImGui::Button(T("edit.mesh.circularize")))
                    elements_.ShapeChain(edit::ChainTool::Circle);
                ui::WrappedText(T("edit.mesh.closed_chain"));
                ImGui::TreePop();
            }
            for (const edit::ToolId tool : edit::ToolsOffered(level)) {
                if (second)
                    ImGui::SameLine();
                second = !second;
                if (ImGui::Button(T(edit::ToolNameKey(tool)), ImVec2(half, 0.0f)))
                    elements_.StartToolById(tool);
                // What the ribbon's glyph for the same tool says: the word
                // alone names the tool, not what it does or its key.
                const char* tip = edit::ToolTipKey(tool, level);
                const hotkeys::Hotkey hotkey = MeshToolHotkey(tool, level);
                if ((tip || hotkey != hotkeys::Hotkey::Count) && ImGui::IsItemHovered())
                    ui::Tooltip((tip ? hotkeys::WithKeys(hotkeys::Expand(T(tip)).c_str(), hotkey)
                                     : hotkeys::KeysLine(hotkey)).c_str());
            }
        }
        if (previewing) {
            if (ImGui::Button(T("edit.mesh.tool.apply")))
                elements_.ApplyGesture();
            Tip(nullptr, hotkeys::Hotkey::Apply);
            ImGui::SameLine();
            if (ImGui::Button(T("edit.mesh.tool.cancel")))
                elements_.CancelGesture();
            Tip(nullptr, hotkeys::Hotkey::Cancel);
        } else if (armedTool != edit::ToolId::None) {
            // A tool waiting on a pick has nothing to apply yet, and Esc is
            // what puts it down; the button says so rather than leaving the
            // only way out unmentioned.
            if (ImGui::Button(T("edit.mesh.tool.cancel")))
                elements_.Escape();
            Tip(nullptr, hotkeys::Hotkey::Cancel);
        }
    }
    // No Topology section here any more: To Quads, To Polygons, Retriangulate
    // and Triangulate are buttons in the Tool section above, and their
    // parameters belong to whichever of them is running (UX §3). The Mesh level
    // keeps its own, because it has no Tool section to start them from.
    // The Shading section (§5.5): whether what moves is re-shaded, and the
    // angle a tool's new edges harden at (§3.12).
    if (ImGui::CollapsingHeader(T("edit.mesh.section.shading"), ImGuiTreeNodeFlags_DefaultOpen)) {
        edit::ElementTools& tools = session.ElementToolState();
        ImGui::Checkbox(T("edit.mesh.transform.recompute_normals"), &tools.recomputeNormals);
        Tip("edit.mesh.transform.recompute_normals.tip");
        ImGui::SliderFloat(T("edit.mesh.tool.crease_angle"), &tools.creaseAngle, 0.0f, 180.0f, "%.0f");
        Tip("edit.mesh.tool.crease_angle.tip");
        // The walls a border's Extrude and Bevel stand up, given UVs of their
        // own; a polygon Extrude has its Wall UVs.
        if (session.Level() != edit::MeshLevel::Mesh && session.Level() != edit::MeshLevel::Vertex) {
            ImGui::Checkbox(T("edit.mesh.tool.map_walls"), &tools.mapWalls);
            Tip("edit.mesh.tool.map_walls.tip");
        }
    }
    // Statistics at every level (§5.5): the meshes selected at it, else every
    // offered one.
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    std::vector<u32> counted;
    for (u32 m = 0; m < model.meshes.size(); ++m) {
        const edit::ElementSelection* selected = session.ElementPicks().Find(m);
        if (selected && !selected->At(session.Level()).Empty())
            counted.push_back(m);
    }
    if (counted.empty())
        for (u32 m = 0; m < model.meshes.size(); ++m)
            if (overlay_.WhyAbsent(m) == MeshOverlay::Absent::None)
                counted.push_back(m);
    BuildStatistics(session, counted);
}

void MeshPanel::BuildTopologySection(edit::EditSession& session) {
    if (!ImGui::CollapsingHeader(T("edit.mesh.section.topology"), ImGuiTreeNodeFlags_DefaultOpen))
        return;
    edit::ElementTools& tools = session.ElementToolState();
    const edit::LiveGesture* live = session.Live();
    const bool joining = live && live->tool == edit::LiveTool::ToQuads;
    const bool polygon = session.Level() == edit::MeshLevel::Polygon;
    ImGui::BeginDisabled(ctx_.app.Edit().LodPreviewing());
    ImGui::PushID("topology");
    // To Quads: the counts line re-plans on a copy while a slider moves, and
    // an open join re-plans when one is let go (§5.4).
    ImGui::TextUnformatted(T("edit.mesh.tool.to_quads"));
    const ToolFieldEdit joinEdit =
        BuildToolFields(edit::FieldsOf(edit::ToolId::ToQuads, session.Level(), tools), tools, AmountRange{});
    const bool released = joinEdit.released;
    // A hand on the angle is asking WHICH edges join, so light them (UX §7.5).
    if (joinEdit.hovered)
        elements_.AskDissolvePreview(edit::ToolId::ToQuads);
    char line[128];
    if (!joining) {
        const edit::JoinCount counts = elements_.JoinCounts();
        i18n::Format(line, sizeof(line), "edit.mesh.tool.joined", static_cast<int>(counts.joined),
                     static_cast<int>(counts.of));
        ImGui::TextDisabled("%s", line);
        if (ImGui::Button(T("edit.mesh.tool.to_quads")))
            elements_.ToQuads();
        Tip("edit.mesh.tool.to_quads.tip", MeshToolHotkey(edit::ToolId::ToQuads, edit::MeshLevel::Mesh));
    } else {
        if (released)
            elements_.ToQuads();
        if (ImGui::Button(T("edit.mesh.tool.apply")))
            elements_.ApplyGesture();
        Tip(nullptr, hotkeys::Hotkey::Apply);
        ImGui::SameLine();
        if (ImGui::Button(T("edit.mesh.tool.cancel")))
            elements_.CancelGesture();
        Tip(nullptr, hotkeys::Hotkey::Cancel);
    }
    ImGui::Separator();
    // To Polygons, Retriangulate and Triangulate: presses. Its own id, since
    // both tools have a Flagged edges of their own.
    ImGui::PushID("dissolve");
    ImGui::TextUnformatted(T("edit.mesh.tool.to_polygons"));
    if (BuildToolFields(edit::FieldsOf(edit::ToolId::ToPolygons, session.Level(), tools), tools,
                        AmountRange{})
            .hovered)
        elements_.AskDissolvePreview(edit::ToolId::ToPolygons);
    ImGui::BeginDisabled(joining);
    const edit::JoinCount dissolved = elements_.DissolveCounts();
    i18n::Format(line, sizeof(line), "edit.mesh.tool.dissolved", static_cast<int>(dissolved.joined),
                 static_cast<int>(dissolved.of));
    ImGui::TextDisabled("%s", line);
    if (ImGui::Button(T("edit.mesh.tool.to_polygons")))
        elements_.ToPolygons();
    Tip("edit.mesh.tool.to_polygons.tip", hotkeys::Hotkey::ToPolygons);
    if (ImGui::Button(T("edit.mesh.tool.retriangulate")))
        elements_.Retriangulate();
    Tip("edit.mesh.tool.retriangulate.tip", hotkeys::Hotkey::Retriangulate);
    if (polygon) {
        ImGui::SameLine();
        if (ImGui::Button(T("edit.mesh.tool.triangulate")))
            elements_.Triangulate();
        Tip("edit.mesh.tool.triangulate.tip", hotkeys::Hotkey::Triangulate);
    }
    ImGui::EndDisabled();
    ImGui::PopID();
    ImGui::Separator();
    BuildRetopology(tools, joining);
    if (const char* refusal = elements_.Refusal(); refusal && session.Level() == edit::MeshLevel::Mesh)
        ui::WrappedText(T(refusal));
    ImGui::PopID();
    ImGui::EndDisabled();
}

void MeshPanel::BuildRetopology(edit::ElementTools& tools, bool joining) {
    // Retopologize (EDIT_MODE_RETOPOLOGY_DESIGN.md §3): a run on a task, so the
    // fields are read when it starts and the line says how the last one went.
    ImGui::PushID("retopo");
    ImGui::TextUnformatted(T("edit.mesh.tool.retopologize"));
    const char* methods[] = {T("edit.mesh.retopo.method.field"), T("edit.mesh.retopo.method.layout")};
    int method = tools.retopoLayout ? 1 : 0;
    if (ImGui::Combo(T("edit.mesh.retopo.method"), &method, methods, 2))
        tools.retopoLayout = method == 1;
    Tip("edit.mesh.retopo.method.tip");
    const u32 triangles = elements_.RetopoTriangles();
    int target = static_cast<int>(edit::RetopoTarget(tools, triangles));
    if (ImGui::DragInt(T("edit.mesh.retopo.target"), &target, 4.0f, 1, 1000000, "%d", ImGuiSliderFlags_AlwaysClamp))
        tools.retopoQuads = static_cast<u32>(std::max(1, target));
    Tip("edit.mesh.retopo.target.tip");
    char line[192];
    std::snprintf(line, sizeof(line), T("edit.mesh.retopo.source"), static_cast<int>(triangles));
    ImGui::TextDisabled("%s", line);
    const struct {
        const char* key;
        u32 quads;
    } presets[] = {{"edit.mesh.retopo.half", triangles / 2}, {"edit.mesh.retopo.same", triangles},
                   {"edit.mesh.retopo.double", triangles * 2}};
    for (const auto& preset : presets) {
        if (&preset != presets)
            ImGui::SameLine();
        if (ImGui::SmallButton(T(preset.key)))
            tools.retopoQuads = std::max<u32>(1, preset.quads);
    }
    // The adaptive size and the collapse are the layout's alone.
    ImGui::BeginDisabled(!tools.retopoLayout);
    ImGui::SliderFloat(T("edit.mesh.retopo.adaptive"), &tools.retopoAdaptivity, 0.0f, 1.0f, "%.2f");
    Tip(tools.retopoLayout ? "edit.mesh.retopo.adaptive.tip" : "edit.mesh.retopo.layout_only");
    ImGui::EndDisabled();
    ImGui::Checkbox(T("edit.mesh.retopo.sharp"), &tools.retopoSharp);
    Tip("edit.mesh.retopo.sharp.tip");
    ImGui::Checkbox(T("edit.mesh.retopo.seams"), &tools.retopoSeams);
    Tip("edit.mesh.retopo.seams.tip");
    ImGui::BeginDisabled(!tools.retopoLayout);
    ImGui::Checkbox(T("edit.mesh.retopo.collapse"), &tools.retopoCollapse);
    Tip(tools.retopoLayout ? "edit.mesh.retopo.collapse.tip" : "edit.mesh.retopo.layout_only");
    ImGui::EndDisabled();
    ImGui::BeginDisabled(joining || elements_.Retopologizing() || triangles == 0);
    if (ImGui::Button(T("edit.mesh.tool.retopologize")))
        elements_.Retopologize();
    Tip("edit.mesh.tool.retopologize.tip", hotkeys::Hotkey::Retopologize);
    ImGui::EndDisabled();
    if (!RetopoQuantizerAvailable())
        ImGui::TextDisabled("%s", T("edit.mesh.retopo.coarse"));

    using Outcome = ElementOverlay::RetopoStatus::Outcome;
    const ElementOverlay::RetopoStatus& status = elements_.LastRetopo();
    const edit::RetopoSummary& summary = status.summary;
    switch (status.outcome) {
    case Outcome::Written:
        i18n::Format(line, sizeof(line), "edit.mesh.retopo.done", static_cast<int>(summary.quads),
                     static_cast<int>(summary.otherFaces), static_cast<int>(summary.irregular),
                     status.seconds);
        ui::WrappedText(line);
        // Too small for a quad apart from those no try could rebuild whole.
        if (summary.piecesKept > summary.piecesBroken) {
            std::snprintf(line, sizeof(line), T("edit.mesh.retopo.kept"),
                          static_cast<int>(summary.piecesKept - summary.piecesBroken));
            ui::WrappedText(line);
        }
        if (summary.piecesBroken > 0) {
            std::snprintf(line, sizeof(line), T("edit.mesh.retopo.kept_broken"), static_cast<int>(summary.piecesBroken));
            ui::WrappedText(line);
        }
        if (summary.fellBack > 0) {
            std::snprintf(line, sizeof(line), T("edit.mesh.retopo.fell_back"), static_cast<int>(summary.fellBack));
            ui::WrappedText(line);
        }
        // Well over what was asked: the layout's own floor is why.
        if (summary.quads + summary.otherFaces > edit::RetopoTarget(tools, triangles) * 5 / 4 &&
            summary.floor > edit::RetopoTarget(tools, triangles)) {
            std::snprintf(line, sizeof(line), T("edit.mesh.retopo.floor"), static_cast<int>(summary.floor));
            ui::WrappedText(line);
        }
        if (summary.failed > 0) {
            std::snprintf(line, sizeof(line), T("edit.mesh.retopo.some_failed"), static_cast<int>(summary.failed));
            ui::WrappedText(line);
        }
        break;
    case Outcome::Cancelled:
        ui::WrappedText(T("edit.mesh.retopo.cancelled"));
        break;
    case Outcome::Stale:
        ui::WrappedText(T("edit.mesh.retopo.stale"));
        break;
    case Outcome::Failed:
        ui::WrappedText(T(summary.failure == edit::retopo::RetopoReport::Failure::NotManifold
                              ? "edit.mesh.retopo.failed.manifold"
                              : "edit.mesh.retopo.failed"));
        break;
    case Outcome::None:
        break;
    }
    ImGui::PopID();
}

// ---- Levels of detail (EDIT_MODE_MODELLING_DESIGN.md §5.5, §8.2) --------------------

void MeshPanel::BuildLodSection(edit::EditSession& session) {
    // An `.m3` export writes no ladder (EDIT_MODE_SC2_PROFILE_PLAN.md S3.5).
    if (!edit::WritesLevelLadder(session.DrawnProfile()))
        return;
    if (lodsShot_)
        ImGui::SetNextItemOpen(true);
    if (!ImGui::CollapsingHeader(T("edit.mesh.section.lods")))
        return;
    wem::Document& document = session.Document();
    const u32 m = session.ModelIndex();
    if (m >= document.models.size())
        return;
    wem::LodExport& held = document.models[m].lodExport;
    const bool classic = io::MdxVersionForWemProfile(session.DrawnProfile()) <= 800;
    const bool simplifier = LodSimplifierAvailable();

    ImGui::BeginDisabled(classic || !simplifier);
    wem::LodExport next = held;
    if (ImGui::Checkbox(T("edit.mesh.lods.generate"), &next.generate))
        session.Commit(edit::SetLodExport(document, m, next));
    Tip("edit.mesh.lods.generate.tip");
    ImGui::BeginDisabled(!held.generate);
    for (u32 level = 1; level <= 3; ++level) {
        char label[96];
        std::snprintf(label, sizeof(label), T("edit.mesh.lods.ratio"), static_cast<int>(level));
        f32 percent = held.ratios[level - 1] * 100.0f;
        ImGui::PushID(static_cast<int>(level));
        // A drag writes live and is one entry when it ends (§6.5).
        const bool moved = ImGui::SliderFloat(label, &percent, 1.0f, 100.0f, "%.0f%%",
                                              ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::IsItemActivated())
            lodBefore_ = held;
        if (moved) {
            held.ratios[level - 1] = percent / 100.0f;
            session.MarkWritten();
        }
        if (ImGui::IsItemDeactivated() && lodBefore_) {
            edit::LodExportEdit entry;
            entry.before = *lodBefore_;
            entry.after = held;
            session.Commit(std::move(entry));
            lodBefore_.reset();
        }
        Tip("edit.mesh.lods.ratio.tip");
        ImGui::PopID();
    }
    next = held;
    if (ImGui::Checkbox(T("edit.mesh.lods.lock_border"), &next.lockBorders))
        session.Commit(edit::SetLodExport(document, m, next));
    Tip("edit.mesh.lods.lock_border.tip");
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    if (!simplifier)
        ui::WrappedText(T("edit.mesh.lods.nomeshopt"));
    else if (classic)
        ui::WrappedText(T("edit.mesh.lods.classic"));
    else if (held.sourceHadLevels && !held.generate)
        ui::WrappedText(T("edit.mesh.lods.source_had"));

    // Preview level (§8.3): the actor rebuilt from a copy with the ladder
    // made, pinned to one level; never the viewport's saved override (C17).
    // The viewport bar's LOD row is the same pick.
    ImGui::BeginDisabled(ctx_.app.Edit().LodPreviewBlocked() != nullptr);
    const u32 previewing = ctx_.app.Edit().LodPreview();
    static constexpr const char* kLevels[] = {"-", "1", "2", "3"};
    if (ImGui::BeginCombo(T("edit.mesh.lods.preview"), kLevels[std::min<u32>(previewing, 3)])) {
        for (u32 level = 0; level <= 3; ++level)
            if (ImGui::Selectable(kLevels[level], level == previewing))
                ctx_.app.Edit().SetLodPreview(level);
        ImGui::EndCombo();
    }
    Tip("edit.mesh.lods.preview.tip");
    ImGui::EndDisabled();

    // The triangles the export will write, per selected mesh and level.
    const edit::MeshSelection& picks = session.MeshPicks();
    if (picks.Empty() || classic || !simplifier || !held.generate)
        return;
    const bool fresh = lodCountsSession_ == &session && lodCountsFor_ == picks.Items() &&
                       lodCountsGeneration_ == session.Generation() &&
                       edit::SameLodExport(lodCountsSetting_, held);
    if (!fresh) {
        lodCounts_.clear();
        const bool count = ImGui::Button(T("edit.mesh.lods.count")) || lodsShot_;
        lodsShot_ = false;
        if (count) {
            const io::LodSimplifier simplify = MakeLodSimplifier();
            const wem::Model& model = document.models[m];
            for (const u32 mesh : picks.Items()) {
                if (mesh >= model.meshes.size())
                    continue;
                LodCount count;
                count.mesh = mesh;
                const u32 triangles = Triangles(model.meshes[mesh]);
                count.triangles.fill(triangles);
                // An every-level mesh is neither reduced nor copied; the
                // policy's own rules otherwise (`io::GenerateLodLadder`).
                if (model.meshes[mesh].lodLevel == 0 && triangles >= 8) {
                    for (u32 level = 1; level <= 3; ++level) {
                        const u32 target = static_cast<u32>(
                            std::lround(static_cast<f64>(triangles) * held.ratios[level - 1]));
                        if (target >= triangles)
                            continue;
                        wem::Mesh out;
                        io::LodReport report;
                        count.triangles[level] =
                            simplify(model.meshes[mesh], std::max<u32>(target, 1u), held.lockBorders,
                                     out, report)
                                ? report.triangles
                                : 0u;
                    }
                }
                lodCounts_.push_back(count);
            }
            lodCountsSession_ = &session;
            lodCountsFor_ = picks.Items();
            lodCountsGeneration_ = session.Generation();
            lodCountsSetting_ = held;
        }
        Tip("edit.mesh.lods.count.tip");
        return;
    }
    const wem::Model& model = document.models[m];
    for (const LodCount& count : lodCounts_) {
        if (count.mesh >= model.meshes.size())
            continue;
        char line[256];
        i18n::Format(line, sizeof(line), "edit.mesh.lods.written",
                     model.meshes[count.mesh].name.c_str(), static_cast<int>(count.triangles[0]),
                     static_cast<int>(count.triangles[1]), static_cast<int>(count.triangles[2]),
                     static_cast<int>(count.triangles[3]));
        ImGui::TextUnformatted(line);
    }
    if (lodsScroll_)
        ImGui::SetScrollHereY(1.0f);
}

// ---- Merge (§7) -------------------------------------------------------------------

const edit::MergeCheck& MeshPanel::CheckMerge() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session) {
        merge_ = {edit::MergeRefusal::Count, 0};
        return merge_;
    }
    const edit::MeshSelection& picks = session->MeshPicks();
    if (session != mergeSession_ || picks.Items() != mergeFor_ || picks.Primary() != mergePrimary_ ||
        session->Revision() != mergeRevision_) {
        mergeSession_ = session;
        mergeFor_ = picks.Items();
        mergePrimary_ = picks.Primary();
        mergeRevision_ = session->Revision();
        merge_ = edit::CanMerge(session->Document(), session->ModelIndex(), picks, session->DrawnProfile(),
                                io::MdxVersionForWemProfile(session->DrawnProfile()));
    }
    return merge_;
}

void MeshPanel::RequestMerge() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || CheckMerge().refusal != edit::MergeRefusal::None)
        return;
    differences_ = edit::MergeDifferences(session->Document(), session->ModelIndex(), session->MeshPicks());
    if (differences_.empty()) {
        if (gestureOpen_)
            EndGesture(*session);
        session->MergeSelectedMeshes();
        return;
    }
    mergeRequested_ = true;
}

void MeshPanel::BuildMergePopup(edit::EditSession& session) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    if (mergeRequested_) {
        mergeRequested_ = false;
        if (differences_.empty())
            differences_ = edit::MergeDifferences(session.Document(), session.ModelIndex(), session.MeshPicks());
        ImGui::OpenPopup("##mergepopup");
    }
    if (!ImGui::BeginPopupModal("##mergepopup", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        return;
    const edit::MeshSelection& picks = session.MeshPicks();
    const u32 keep = picks.Primary();
    char line[320];
    i18n::Format(line, sizeof(line), "edit.mesh.merge.title", static_cast<int>(picks.Count()),
                 keep < model.meshes.size() ? model.meshes[keep].name.c_str() : "");
    ImGui::TextUnformatted(line);
    ImGui::Separator();
    u32 shown = wem::kInvalidIndex;
    for (const edit::MergeDifference& d : differences_) {
        if (d.mesh != shown) {
            shown = d.mesh;
            std::snprintf(line, sizeof(line), "%s (%u)",
                          d.mesh < model.meshes.size() ? model.meshes[d.mesh].name.c_str() : "?", d.mesh);
            ImGui::TextUnformatted(line);
        }
        switch (d.kind) {
        case edit::MergeDifference::Kind::Material:
            i18n::Format(line, sizeof(line), "edit.mesh.merge.diff.material",
                         SlotLabel(model, d.from).c_str(), SlotLabel(model, d.to).c_str());
            break;
        case edit::MergeDifference::Kind::Colour:
            std::snprintf(line, sizeof(line), "%s", T("edit.mesh.merge.diff.colour"));
            break;
        case edit::MergeDifference::Kind::Alpha:
            std::snprintf(line, sizeof(line), "%s", T("edit.mesh.merge.diff.alpha"));
            break;
        case edit::MergeDifference::Kind::Hidden:
            std::snprintf(line, sizeof(line), "%s", T("edit.mesh.merge.diff.hidden"));
            break;
        case edit::MergeDifference::Kind::Flags:
            std::snprintf(line, sizeof(line), "%s", T("edit.mesh.merge.diff.flags"));
            break;
        case edit::MergeDifference::Kind::Keyed:
            std::snprintf(line, sizeof(line), T("edit.mesh.merge.diff.keyed"), d.count);
            break;
        case edit::MergeDifference::Kind::Links:
            std::snprintf(line, sizeof(line), T("edit.mesh.merge.diff.links"), d.count);
            break;
        }
        ImGui::Indent();
        ImGui::TextUnformatted(line);
        ImGui::Unindent();
    }
    ImGui::Separator();
    if (ImGui::Button(T("edit.mesh.merge.confirm"), ImVec2(ui::kDialogButtonWidth, 0.0f))) {
        ImGui::CloseCurrentPopup();
        differences_.clear();
        if (gestureOpen_)
            EndGesture(session);
        session.MergeSelectedMeshes();
    }
    ImGui::SameLine();
    if (ImGui::Button(T("app.cancel"), ImVec2(ui::kDialogCancelWidth, 0.0f))) {
        ImGui::CloseCurrentPopup();
        differences_.clear();
    }
    ImGui::EndPopup();
}

// ---- Delete (§7.5) -------------------------------------------------------------

void MeshPanel::RequestDelete() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || session->Level() != edit::MeshLevel::Mesh || session->MeshPicks().Empty())
        return;
    deleteRequested_ = true;
}

void MeshPanel::BuildDeletePopup(edit::EditSession& session) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    if (deleteRequested_) {
        deleteRequested_ = false;
        ImGui::OpenPopup("##meshdeletepopup");
    }
    if (!ImGui::BeginPopupModal("##meshdeletepopup", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        return;
    const std::vector<u32> going = session.MeshPicks().Items();
    char line[320];
    // The question names what goes, by name where there is one: a mesh is asked
    // about before it is deleted, because nothing else in this workspace takes
    // geometry away and an accidental Del is a model with a hole in it.
    if (going.size() == 1 && going.front() < model.meshes.size()) {
        const wem::Mesh& one = model.meshes[going.front()];
        i18n::Format(line, sizeof(line), "edit.mesh.delete.one",
                     one.name.empty() ? T("edit.mesh.delete.unnamed") : one.name.c_str(),
                     static_cast<int>(going.front()));
    } else {
        std::snprintf(line, sizeof(line), T("edit.mesh.delete.many"), static_cast<int>(going.size()));
    }
    ImGui::TextUnformatted(line);
    // And what goes WITH them, where anything does: an animation that keys a
    // mesh loses those keys, and nothing puts them back but the undo.
    i32 keyed = 0;
    for (const u32 m : going)
        keyed += edit::AnimationsKeyingMesh(session.Document(), session.ModelIndex(), m);
    if (keyed != 0) {
        std::snprintf(line, sizeof(line), T("edit.mesh.delete.keyed"), keyed);
        ImGui::Indent();
        ImGui::TextUnformatted(line);
        ImGui::Unindent();
    }
    if (going.size() == model.meshes.size())
        ui::WrappedText(T("edit.mesh.delete.all"));
    ImGui::Separator();
    if (ImGui::Button(T("edit.mesh.delete.confirm"), ImVec2(ui::kDialogButtonWidth, 0.0f))) {
        ImGui::CloseCurrentPopup();
        if (gestureOpen_)
            EndGesture(session);
        session.DeleteSelectedMeshes();
    }
    ImGui::SameLine();
    if (ImGui::Button(T("app.cancel"), ImVec2(ui::kDialogCancelWidth, 0.0f)))
        ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

} // namespace whiteout::flakes

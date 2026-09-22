#include "ui/mesh_panel.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/anim_channels.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/material_edits.h"
#include "io/wem/wem_profiles.h"
#include "localization.h"
#include "ui/curve_editor.h"
#include "ui/mesh_overlay.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"

#include <imgui.h>
// The mixed state of a checkbox (§5.3): ImGuiItemFlags_MixedValue lives here,
// and this file is the only one that needs it.
#include <imgui_internal.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cstdio>
#include <set>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

constexpr u32 kNoMesh = ~0u;
constexpr u32 kAllLods = 0xFFFFFFFFu;
/// "Differs across the selection", in a combo's preview. ASCII: the atlas is
/// Latin, and an em dash would draw as a box.
constexpr const char* kMixed = "--";

const char* T(const char* key) {
    return i18n::tr(key);
}

void Tip(const char* key) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", T(key));
}

std::string SlotLabel(const wem::Model& model, u32 slot) {
    char buffer[160];
    std::snprintf(buffer, sizeof(buffer), "[%u] %s", slot,
                  slot < model.materialSlots.size() ? model.materialSlots[slot].c_str() : "?");
    return buffer;
}

u32 SlotOf(const wem::Mesh& mesh) {
    return mesh.sections.empty() ? 0u : mesh.sections.front().materialSlot;
}

u32 Triangles(const wem::Mesh& mesh) {
    const wem::geom::FaceSet& faces = mesh.faceSet();
    u32 count = 0;
    for (const u32 valence : faces.faceValence)
        count += valence >= 3 ? valence - 2 : 0;
    return count;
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

MeshPanel::MeshPanel(UiContext& ctx, MeshOverlay& overlay, CurveEditor& curveEditor)
    : ctx_(ctx), overlay_(overlay), curveEditor_(curveEditor) {}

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
        nameRefused_ = false;
        return;
    }

    // The Nodes inspector's frame, exactly: the panels are never up together.
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const f32 top = ui::ChromeTop(app);
    ImGui::SetNextWindowPos(
        ImVec2(vp->WorkPos.x + vp->WorkSize.x - ui::kNodePanelWidth, vp->WorkPos.y + top));
    ImGui::SetNextWindowSize(ImVec2(ui::kNodePanelWidth, vp->WorkSize.y - top));
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                                        ImGuiWindowFlags_NoCollapse |
                                        ImGuiWindowFlags_NoSavedSettings |
                                        ImGuiWindowFlags_NoBringToFrontOnFocus;
    if (ImGui::Begin(T("ribbon.mode.mesh"), nullptr, kFlags)) {
        BuildList(*session);
        BuildForm(*session);
    }
    ImGui::End();
    BuildMergePopup(*session);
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
    for (u32 m = 0; m < count; ++m) {
        const wem::Mesh& mesh = model.meshes[m];
        const MeshOverlay::Absent absent = overlay_.WhyAbsent(m);
        ImGui::TableNextRow();
        ImGui::PushID(static_cast<int>(m));

        // The eye: the view's hidden set, the Geosets ▸ checkbox's value.
        ImGui::TableNextColumn();
        const std::vector<u32>& geosets =
            m < state.geosetsOfMesh.size() ? state.geosetsOfMesh[m] : std::vector<u32>{};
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
        if (ImGui::Selectable(index, selected,
                              ImGuiSelectableFlags_SpanAllColumns |
                                  ImGuiSelectableFlags_AllowOverlap |
                                  ImGuiSelectableFlags_AllowDoubleClick)) {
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
                case MeshOverlay::Absent::OtherLod:
                    std::snprintf(tip, sizeof(tip), T("edit.mesh.row.other_lod"),
                                  static_cast<int>(mesh.lodLevel));
                    break;
                case MeshOverlay::Absent::ViewHidden:
                    std::snprintf(tip, sizeof(tip), "%s", T("edit.mesh.row.view_hidden"));
                    break;
                default:
                    std::snprintf(tip, sizeof(tip), "%s", T("edit.mesh.row.model_hidden"));
                    break;
                }
                ImGui::SetTooltip("%s", tip);
            }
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
        ImGui::TextWrapped("%s", T("edit.mesh.panel.pick"));
        return;
    }
    char line[256];
    std::snprintf(line, sizeof(line), T("edit.mesh.panel.count"), static_cast<int>(picks.Count()),
                  model.meshes[picks.Primary()].name.c_str());
    ImGui::TextUnformatted(line);

    ImGui::PushItemWidth(-ImGui::GetFontSize() * 7.5f);
    BuildMeshSection(session);
    BuildMaterialSection(session);
    BuildColourSection(session);
    BuildFlagsSection(session);
    BuildAnimationSection(session);
    BuildStatistics(session);
    ImGui::PopItemWidth();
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

    // Level of detail: 0 to 3, Reforged's four, or All. A classic file has
    // nowhere to put it.
    const bool classic = io::MdxVersionForWemProfile(session.DrawnProfile()) <= 800;
    std::set<u32> lods;
    for (const u32 m : picks.Items())
        lods.insert(model.meshes[m].lodLevel);
    const auto lodLabel = [&](u32 lod) -> std::string {
        if (lod == kAllLods)
            return T("edit.mesh.lod.all");
        return std::to_string(lod);
    };
    const std::string preview = lods.size() == 1 ? lodLabel(*lods.begin()) : kMixed;
    ImGui::BeginDisabled(classic);
    if (ImGui::BeginCombo(T("edit.mesh.lod"), preview.c_str())) {
        for (const u32 lod : {0u, 1u, 2u, 3u, kAllLods}) {
            if (ImGui::Selectable(lodLabel(lod).c_str(), lods.size() == 1 && *lods.begin() == lod))
                WriteNow(session, [&](edit::MeshProps& p) { p.lodLevel = lod; });
        }
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
    if (classic)
        Tip("edit.mesh.lod.classic");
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
    const std::string preview = slots.size() == 1 ? SlotLabel(model, *slots.begin()) : kMixed;
    u32 picked = wem::kInvalidIndex;
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() -
                            ImGui::GetStyle().ItemSpacing.x);
    if (ImGui::BeginCombo("##material", preview.c_str())) {
        for (u32 slot = 0; slot < model.materialSlots.size(); ++slot) {
            // Disabled where a selected section's profiles do not bind it
            // (§6.1, the coverage rule); the pick is refused whole anyway.
            bool usable = true;
            for (const edit::SectionRef& ref : sections)
                usable = usable &&
                         edit::SectionCanUse(model, model.meshes[ref.mesh].sections[ref.section], slot);
            ImGui::BeginDisabled(!usable);
            if (ImGui::Selectable(SlotLabel(model, slot).c_str(), slots.size() == 1 && *slots.begin() == slot))
                picked = slot;
            ImGui::EndDisabled();
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    if (ImGui::ArrowButton("##gotomaterial", ImGuiDir_Right) && slots.size() == 1) {
        session.MaterialPicks().slot = *slots.begin();
        app.Edit().SetWorkspace(Workspace::Materials);
    }
    Tip("edit.mesh.material.goto");
    if (picked != wem::kInvalidIndex) {
        if (gestureOpen_)
            EndGesture(session);
        session.Commit(edit::SetSectionMaterials(session.Document(), session.ModelIndex(), sections, picked));
    }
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
        ImGui::TextWrapped("%s", line);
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

void MeshPanel::BuildStatistics(edit::EditSession& session) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const edit::MeshSelection& picks = session.MeshPicks();
    if (!ImGui::CollapsingHeader(T("edit.mesh.section.stats")))
        return;
    u32 vertices = 0, triangles = 0;
    std::set<u32> bones;
    u32 uvSets = 0;
    bool tangents = true;
    for (const u32 m : picks.Items()) {
        const wem::Mesh& mesh = model.meshes[m];
        vertices += mesh.vertexCount();
        triangles += Triangles(mesh);
        for (u32 v = 0; v < mesh.skin.vertexCount(); ++v)
            for (const auto& influence : mesh.skin.forVertex(v))
                if (influence.weight > 0.0f)
                    bones.insert(influence.bone);
        u32 sets = 0;
        while (mesh.attributes.has(wem::geom::names::uv(sets), wem::geom::Domain::Halfedge))
            ++sets;
        uvSets = std::max(uvSets, sets);
        tangents = tangents && mesh.attributes.has(wem::geom::names::kTangent, wem::geom::Domain::Halfedge);
    }
    // What `toMdx` writes after splitting at seams: the export's own path,
    // once per selection change or commit.
    if (statsFor_ != picks.Items() || statsRevision_ != session.Revision()) {
        statsFor_ = picks.Items();
        statsRevision_ = session.Revision();
        writtenVertices_ = 0;
        static const wem::MdxConverter converter;
        for (const u32 m : picks.Items()) {
            u32 written = 0;
            converter.checkGeoset(session.Document(), session.ModelIndex(), model.meshes[m],
                                  session.DrawnProfile(), io::MdxVersionForWemProfile(session.DrawnProfile()),
                                  &written);
            writtenVertices_ += written;
        }
    }
    char line[160];
    ImGui::Text("%s: %u", T("edit.mesh.stats.vertices"), vertices);
    std::snprintf(line, sizeof(line), T("edit.mesh.stats.vertices_written"),
                  static_cast<int>(writtenVertices_));
    ImGui::SameLine();
    ImGui::TextDisabled("%s", line);
    ImGui::Text("%s: %u", T("edit.mesh.stats.triangles"), triangles);
    ImGui::Text("%s: %zu", T("edit.mesh.stats.bones"), bones.size());
    ImGui::Text("%s: %u", T("edit.mesh.stats.uv_sets"), uvSets);
    ImGui::Text("%s: %s", T("edit.mesh.stats.tangents"), T(tangents ? "app.yes" : "app.no"));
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
    std::snprintf(line, sizeof(line), T("edit.mesh.merge.title"), static_cast<int>(picks.Count()),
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
            std::snprintf(line, sizeof(line), T("edit.mesh.merge.diff.material"),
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

void MeshPanel::SelectForShot(const std::vector<u32>& meshes) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || meshes.empty())
        return;
    session->MeshPicks().SetAll(meshes);
    session->MeshPicks().Add(meshes.front());
}

} // namespace whiteout::flakes

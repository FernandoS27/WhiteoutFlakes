#include "edit/select_combine.h"
#include "ui/hotkeys.h"
#include "ui/pick_lists.h"
#include "ui/text_layout.h"
#include "ui/widgets.h"
#include "ui/workspaces/materials/material_panel.h"

#include "app/storage_explorer_host.h"
#include "app/viewer_app.h"
#include "camera_project.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "edit/anim_sample.h"
#include "edit/drawn_file.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/edit_space.h"
#include "edit/element_edits.h"
#include "edit/material_edits.h"
#include "edit/mesh_pick.h"
#include "edit/profile_edits.h"
#include "localization.h"
#include "renderer/core/mesh_overlay.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "texture_thumbnail_cache.h"
#include "ui/form_kit.h"
#include "ui/services/element_overlay.h"
#include "ui/services/material_preview_pool.h"
#include "ui/texture_view.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"
#include "ui/workspace_layout.h"

#include <whiteout/models/wem/materials/ops.h>
#include <whiteout/models/wem/skinning/deform.h>

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cfloat>
#include <cstdio>
#include <string>
#include <utility>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

namespace {

using form_kit::T;

/// The square a row's thumbnail takes. The preview pool fills it (§9.7).
constexpr f32 kThumb = 32.0f;
/// The most of the panel a list takes before it scrolls.
constexpr f32 kListFraction = 0.42f;

/// The bordered box of a list, as tall as its rows up to `kListFraction` of
/// the panel. ImGui::EndChild after, whatever it answers.
bool BeginList(const char* id) {
    const f32 most = std::max(ImGui::GetContentRegionAvail().y * kListFraction, kThumb * 3.0f);
    ImGui::SetNextWindowSizeConstraints(ImVec2(0.0f, 0.0f), ImVec2(FLT_MAX, most));
    return ImGui::BeginChild(id, ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY);
}

/// A set by the name a sentence uses. Generic reaches here as the set a
/// section draws in that does not bind a slot (§4.6), once the Profiles
/// workspace has added one.
const char* ProfileWord(wem::ProfileId profile) {
    return T(edit::ProfileNameKey(profile));
}

/// Definitive has its own, so a model carrying both HD sets shows which binds.
const char* ProfileChip(wem::ProfileId profile) {
    if (wem::IsStarCraft(profile))
        return profile == wem::ProfileId::Heroes ? "HotS" : "SC2";
    if (profile == wem::ProfileId::Wc3Definitive)
        return "DE";
    return profile == wem::ProfileId::Wc3Reforged ? "HD" : "SD";
}

/// A texture as its row names it: the file name (the tooltip has the path), or
/// what a replaceable is (§1.4 — a texture's name is its path).
std::string TextureLabel(const wem::TextureRef& texture) {
    if (texture.replaceableId != 0) {
        for (const ReplaceableTexture& known : KnownReplaceables())
            if (known.id == texture.replaceableId)
                return T(known.key);
        char buffer[64];
        std::snprintf(buffer, sizeof(buffer), "%s %u", T("tex.field.replaceable"),
                      texture.replaceableId);
        return buffer;
    }
    const auto cut = texture.path.find_last_of("/\\");
    return cut == std::string::npos ? texture.path : texture.path.substr(cut + 1);
}

std::string SlotLabel(const wem::Model& model, u32 slot) {
    char buffer[160];
    std::snprintf(buffer, sizeof(buffer), "[%u] %s", slot,
                  slot < model.materialSlots.size() ? model.materialSlots[slot].c_str() : "?");
    return buffer;
}

std::string UsersText(u32 users) {
    if (users == 0)
        return T("mat.panel.unused");
    if (users == 1)
        return T("mat.panel.user");
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), T("mat.panel.users"), static_cast<int>(users));
    return buffer;
}

/// The names of @p rows, the first few of them, one a line.
template <class Label>
void ListRows(const std::vector<u32>& rows, Label&& label) {
    constexpr usize kMost = 6;
    for (usize i = 0; i < rows.size() && i < kMost; ++i)
        ImGui::TextUnformatted(label(rows[i]).c_str());
    if (rows.size() > kMost) {
        char more[64];
        std::snprintf(more, sizeof(more), T("edit.list.more"), static_cast<unsigned>(rows.size() - kMost));
        ImGui::TextDisabled("%s", more);
    }
}

void SmallChip(const char* text, bool on) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(on ? ImGuiCol_Text
                                                                     : ImGuiCol_TextDisabled));
    ImGui::TextUnformatted(text);
    ImGui::PopStyleColor();
}

} // namespace

MaterialPanel::MaterialPanel(UiContext& ctx, CurveEditor& curveEditor, ElementOverlay& elements)
    : ctx_(ctx), curveEditor_(curveEditor), elements_(elements) {}

MaterialPanel::~MaterialPanel() = default;

edit::EditSession* MaterialPanel::Session() const {
    return ctx_.app.Edit().Session();
}

void MaterialPanel::Build() {
    ViewerApp& app = ctx_.app;
    const DocumentState& state = app.Documents().ActiveState();
    if (state.mode != ViewerMode::Edit || state.workspace != Workspace::Materials) {
        // Leaving the workspace ends whatever the panel was in the middle of,
        // a pick waiting on the Storage Explorer included (§5.5).
        names_.Stop();
        viewPress_ = false;
        deleteRequested_ = purgeRequested_ = renameRequested_ = false;
        setConfirm_ = {};
        CancelPick();
        ClearHover();
        return;
    }
    edit::EditSession* session = app.Edit().Session();
    if (!session) {
        ClearHover();
        return;
    }
    session->PruneMaterialPicks();
    if (session->ModelIndex() < session->Document().models.size()) {
        slotPicks_.Follow(session->MaterialPicks().slot,
                          session->Document().models[session->ModelIndex()].materialSlots.size(), session->Serial());
        texturePicks_.Follow(session->MaterialPicks().texture, session->Document().textures.size(), session->Serial());
    }

    EnsureCaches();
    ++frame_;
    if (paneCache_)
        paneCache_->BeginFrame(frame_);
    if (rowCache_)
        rowCache_->BeginFrame(frame_);
    if (!pool_)
        pool_ = std::make_unique<MaterialPreviewPool>(app.Service());
    pool_->BeginFrame(frame_);
    pool_->SetGestureHeld(gestureActive_);
    ApplyPick(*session);
    // Esc cancels a pick waiting on the explorer; closing the explorer did so
    // on its side already.
    if (pickPurpose_ != PickPurpose::None && !pickArrived_ &&
        (hotkeys::Pressed(hotkeys::Hotkey::Cancel) || !app.Explorer().Picking())) {
        CancelPick();
        notice_.clear();
    }
    if (session->Nodes()) {
        HoverInView(*session);
        PickInView(*session);
    } else {
        ClearHover();
    }
    BuildPreviewWindow(*session);

    // The Nodes inspector's frame: the two are never up together, and
    // `ui::InspectorWidth` is what keeps the view cube out of it.
    if (ui::BeginSidePanel(app, Workspace::Materials, T("ribbon.mode.materials")))
        BuildBody(*session);
    ImGui::End();
}

namespace {

/// How often a still pointer over a playing model asks again what is under
/// it, and so the fastest the hover can change there: a part swinging through
/// the pointer must not flash the highlight on and off (photosensitivity).
constexpr f64 kStillRecastSeconds = 0.25;

u64 Fold(u64 hash, const void* data, usize size) {
    for (usize i = 0; i < size; ++i)
        hash = (hash ^ static_cast<const u8*>(data)[i]) * 0x100000001B3ull;
    return hash;
}

} // namespace

void MaterialPanel::ClearHover() {
    hoverSlot_ = wem::kInvalidIndex;
    litParts_.clear();
    castSeconds_ = -1.0;
    if (markedActor_ != 0)
        ctx_.app.Service().SetGeosetMarks(markedActor_, {});
    markedActor_ = 0;
}

void MaterialPanel::HoverInView(edit::EditSession& session) {
    ImGuiIO& io = ImGui::GetIO();
    const renderer::model::Actor* actor = ctx_.app.Playback().FocusActor();
    if (!actor || io.WantCaptureMouse || io.KeyAlt || !ImGui::IsMousePosValid()) {
        ClearHover();
        return;
    }
    const DocumentState& state = ctx_.app.Documents().ActiveState();
    // Asked again at once when the pointer or the document moved. Whatever
    // moves under a still pointer by itself -- the animation, the camera, the
    // model's walk -- is caught up with only now and then.
    u64 key = 0xCBF29CE484222325ull;
    key = Fold(key, &io.MousePos, sizeof(io.MousePos));
    for (const u64 part : {u64{session.Generation()}, session.Serial(), u64{state.rebuildSerial}})
        key = Fold(key, &part, sizeof(part));
    const f64 now = ImGui::GetTime();
    if (key != castKey_ || castSeconds_ < 0.0 || now - castSeconds_ >= kStillRecastSeconds) {
        castKey_ = key;
        castSeconds_ = now;
        CastHover(session, *actor);
    }

    renderer::RenderService& service = ctx_.app.Service();
    if (markedActor_ != 0 && (markedActor_ != actor->handle || litParts_.empty())) {
        service.SetGeosetMarks(markedActor_, {});
        markedActor_ = 0;
    }
    if (litParts_.empty())
        return;
    // Every frame: a rebuild hands them a new actor.
    std::vector<renderer::core::GeosetMark> marks;
    for (const i32 part : litParts_)
        marks.push_back({part, renderer::core::kMeshElementHovered});
    service.SetGeosetMarks(actor->handle, marks);
    markedActor_ = actor->handle;
}

void MaterialPanel::CastHover(edit::EditSession& session, const renderer::model::Actor& actor) {
    hoverSlot_ = wem::kInvalidIndex;
    litParts_.clear();
    const DocumentState& state = ctx_.app.Documents().ActiveState();
    const wem::Document& document = session.Document();
    const u32 modelIndex = session.ModelIndex();
    const wem::Model& model = document.models[modelIndex];
    const std::vector<std::vector<u32>>& parts = state.drawn->Parts();
    const std::vector<std::vector<u32>>& partSections = state.drawn->PartSections();

    // The model plays here (§2.2), so the cast meets it where it is drawn now,
    // and a geoset its alpha hides at this time is neither hit nor lit.
    edit::PoseTime when = ctx_.app.Edit().ActorTime(state, actor);
    if (actor.restPose)
        when = edit::PoseTime{.globals = false, .bind = true};
    std::vector<std::vector<const wem::AnimChannel*>> alphas(model.meshes.size());
    for (u32 m = 0; m < model.meshes.size(); ++m)
        alphas[m].assign(model.meshes[m].sections.size(), nullptr);
    for (const wem::AnimChannel& channel : model.animChannels.channels)
        if (channel.target.kind == wem::TrackTarget::Kind::Section && channel.target.channel == wem::Channel::Alpha &&
            channel.target.mesh < alphas.size() && channel.target.sub < alphas[channel.target.mesh].size())
            alphas[channel.target.mesh][channel.target.sub] = &channel;
    const auto listed = [](const std::vector<i32>& set, u32 geoset) {
        return std::binary_search(set.begin(), set.end(), static_cast<i32>(geoset));
    };
    // A section is drawn through its parts: one with none is out of the
    // profile, and one the view hides or freezes is left out.
    std::vector<u8> pickable(model.meshes.size(), 0);
    std::vector<std::vector<u8>> drawn(model.meshes.size());
    for (u32 m = 0; m < model.meshes.size(); ++m) {
        const std::vector<wem::MeshSection>& sections = model.meshes[m].sections;
        drawn[m].assign(sections.size(), 0);
        if (m >= parts.size() || m >= partSections.size())
            continue;
        for (usize k = 0; k < parts[m].size() && k < partSections[m].size(); ++k) {
            const u32 s = partSections[m][k];
            const u32 part = parts[m][k];
            if (s < sections.size() && !listed(state.hiddenGeosets, part) && !listed(state.frozenGeosets, part) &&
                edit::SectionDrawn(document, modelIndex, sections[s], alphas[m][s], when))
                drawn[m][s] = 1;
        }
        for (const u8 on : drawn[m])
            pickable[m] |= on;
    }

    // Posed again only when the time or the document moved: a paused model
    // under a moving pointer is cast against the same positions.
    u64 poseKey = 0xCBF29CE484222325ull;
    for (const u64 part : {u64{when.clip}, u64{when.ms}, static_cast<u64>(static_cast<i64>(when.globalMs)),
                           u64{actor.restPose}, u64{session.Generation()}, session.Serial()})
        poseKey = Fold(poseKey, &part, sizeof(part));
    poseKey = Fold(poseKey, pickable.data(), pickable.size());
    if (actor.restPose) {
        posed_.clear();
    } else if (poseKey != posedKey_ || posed_.size() != model.meshes.size()) {
        const std::vector<Matrix44f> skin = edit::PoseAt(document, modelIndex, when);
        posed_.resize(model.meshes.size());
        for (u32 m = 0; m < model.meshes.size(); ++m) {
            if (pickable[m] != 0)
                wem::skinning::DeformMeshInto(model.meshes[m], skin, posed_[m]);
            else
                posed_[m].clear();
        }
    }
    posedKey_ = poseKey;

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const tools::CameraProjection camera =
        tools::MakeCameraProjection(ctx_.app.Service().Scene().Camera(), vp->Pos, vp->Size);
    const Matrix44f toRender = edit::DocumentToRender(actor.worldTransform, actor.worldScale, document.space);
    Vector3f origin, direction;
    tools::ScreenToRay(camera, ImGui::GetIO().MousePos, &origin, &direction);
    const edit::MeshHit hit = edit::PickMesh(model, toRender, origin, direction, pickable, posed_, drawn);
    if (!hit.Hit())
        return;
    const wem::Mesh& mesh = model.meshes[hit.mesh];
    const std::span<const u32> sectionOf = mesh.faceSections();
    const u32 section = hit.face < sectionOf.size() ? sectionOf[hit.face] : 0;
    const u32 slot = section < mesh.sections.size() ? mesh.sections[section].materialSlot : wem::kInvalidIndex;
    if (slot >= model.materialSlots.size())
        return;
    // A click selects the material, so every geoset wearing it lights.
    hoverSlot_ = slot;
    for (u32 m = 0; m < model.meshes.size() && m < parts.size() && m < partSections.size(); ++m)
        for (usize k = 0; k < parts[m].size() && k < partSections[m].size(); ++k) {
            const u32 s = partSections[m][k];
            if (s < model.meshes[m].sections.size() && drawn[m][s] != 0 &&
                model.meshes[m].sections[s].materialSlot == slot)
                litParts_.push_back(static_cast<i32>(parts[m][k]));
        }
}

void MaterialPanel::PickInView(edit::EditSession& session) {
    ImGuiIO& io = ImGui::GetIO();
    // A press on a window, or with Alt, is not the view's.
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        viewPress_ = !io.WantCaptureMouse && !io.KeyAlt;
    if (!viewPress_ || !ImGui::IsMouseReleased(ImGuiMouseButton_Left))
        return;
    viewPress_ = false;
    // A press that wandered was the camera's pan. A click selects what the
    // hover shows; a miss keeps the row, since one is always selected (§4).
    constexpr f32 kSlop = ui::kMarqueeThreshold;
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    if (io.MouseDragMaxDistanceSqr[ImGuiMouseButton_Left] > kSlop * kSlop ||
        hoverSlot_ >= model.materialSlots.size())
        return;
    // By the editor's one rule. A material is always picked, so what would
    // leave none leaves the last.
    using edit::SelectCombine;
    const SelectCombine combine = edit::CombineOf(io.KeyCtrl, io.KeyShift, edit::SelectGesture::Click);
    if (combine == SelectCombine::Replace)
        slotPicks_.Click(hoverSlot_, false, false);
    else if (slotPicks_.Has(hoverSlot_) == (combine != SelectCombine::Add))
        slotPicks_.Click(hoverSlot_, true, false);
    else if (combine != SelectCombine::Remove)
        slotPicks_.Menu(hoverSlot_);
    session.MaterialPicks().slot = slotPicks_.Primary();
    layersActive_ = false;
    if (!names_.Renaming(slotPicks_.Primary()))
        names_.Stop();
    if (tab_ != Tab::Materials)
        ShowTab(Tab::Materials);
}

void MaterialPanel::BuildBody(edit::EditSession& session) {
    if (!session.Nodes()) {
        ImGui::TextUnformatted(T("edit.refused.no_model"));
        return;
    }
    RefreshCounts(session);
    if (ImGui::BeginTabBar("##materialpanel")) {
        // UV's link asks for Textures as `ShowTab` does.
        if (ctx_.texturesTabRequested) {
            ctx_.texturesTabRequested = false;
            showTab_ = static_cast<i32>(Tab::Textures);
        }
        const i32 show = showTab_;
        showTab_ = -1;
        const auto flagsFor = [&](Tab tab) {
            return shotTab_ == static_cast<i32>(tab) || show == static_cast<i32>(tab) ? ImGuiTabItemFlags_SetSelected
                                                                                       : ImGuiTabItemFlags_None;
        };
        if (ImGui::BeginTabItem(T("mat.panel.tab.materials"), nullptr, flagsFor(Tab::Materials))) {
            if (tab_ != Tab::Materials)
                notice_.clear();
            tab_ = Tab::Materials;
            BuildMaterialsTab(session);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem(T("mat.panel.tab.textures"), nullptr, flagsFor(Tab::Textures))) {
            if (tab_ != Tab::Textures)
                notice_.clear();
            tab_ = Tab::Textures;
            layersActive_ = false;
            BuildTexturesTab(session);
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    // The popups belong to this window's ID stack, so a request from the ribbon
    // or a key is honoured here rather than where it was made.
    BuildDeletePopup(session);
    BuildPurgePopup(session);
}

void MaterialPanel::RefreshCounts(const edit::EditSession& session) {
    if (countsRevision_ == session.Revision() && countsDocument_ == &session.Document())
        return;
    countsRevision_ = session.Revision();
    countsDocument_ = &session.Document();
    const wem::Document& document = session.Document();
    const wem::Model& model = document.models[session.ModelIndex()];
    slotUsers_.assign(model.materialSlots.size(), 0);
    for (u32 slot = 0; slot < model.materialSlots.size(); ++slot)
        slotUsers_[slot] = static_cast<u32>(edit::UsersOfSlot(model, slot).count());
    textureUsers_.assign(document.textures.size(), 0);
    for (u32 texture = 0; texture < document.textures.size(); ++texture)
        textureUsers_[texture] = wem::CountTextureReferencers(document, texture).total();
}

// ---- Materials --------------------------------------------------------------------

void MaterialPanel::BuildMaterialsTab(edit::EditSession& session) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    if (model.materialSlots.empty()) {
        ImGui::TextDisabled("%s", T("mat.panel.empty"));
        BuildGeosetMaterials(session);
        return;
    }
    // Generic's set has no native block the forms understand. Its slots and the
    // textures are the document's, so the list stays; the forms do not.
    const bool forms = edit::IsMaterialProfile(session.Profile());
    if (forms)
        BuildPreviewPane(session, session.MaterialPicks().slot);
    else
        ui::WrappedText(T("mat.panel.generic"));
    BuildMaterialList(session);
    if (!notice_.empty())
        ui::WrappedText(notice_.c_str());

    const u32 slot = session.MaterialPicks().slot;
    if (slot >= model.materialSlots.size())
        return;
    const bool bound = edit::SlotBound(model, slot, session.Profile());
    if (!forms || !bound)
        ui::SeveralPicked(slotPicks_.Count(), SlotLabel(model, slot).c_str());
    if (forms && !bound)
        BuildUnbound(session, slot);
    else if (forms)
        BuildMaterialForm(session, slot);
    BuildUsedBy(session, slot);
    BuildGeosetMaterials(session);
}

void MaterialPanel::BuildMaterialList(edit::EditSession& session) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    if (!BeginList("##materiallist"))
        return ImGui::EndChild();
    constexpr ImGuiTableFlags kTable = ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit;
    if (ImGui::BeginTable("##materials", 4, kTable)) {
        ImGui::TableSetupColumn("##thumb", ImGuiTableColumnFlags_WidthFixed, kThumb);
        ImGui::TableSetupColumn("##name", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("##sets", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("##users", ImGuiTableColumnFlags_WidthFixed);
        for (u32 slot = 0; slot < model.materialSlots.size(); ++slot) {
            ImGui::PushID(static_cast<int>(slot));
            ImGui::TableNextRow(ImGuiTableRowFlags_None, kThumb);
            const bool bound = edit::SlotBound(model, slot, session.Profile());
            const bool selected = slotPicks_.Has(slot);

            ImGui::TableSetColumnIndex(0);
            // The whole row is the selectable; the cells are drawn over it.
            if (ui::PickRow("##row", selected, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap,
                            ImVec2(0.0f, kThumb))) {
                slotPicks_.Click(slot, ImGui::GetIO().KeyCtrl, ImGui::GetIO().KeyShift);
                session.MaterialPicks().slot = slotPicks_.Primary();
                layersActive_ = false;
                if (!names_.Renaming(slot))
                    names_.Stop();
            }
            const ImVec2 cell = ImGui::GetItemRectMin();
            // A row selected from outside the list — New, a copy, an undo —
            // is brought into view once.
            if (session.MaterialPicks().slot == slot && listedSlot_ != slot)
                ImGui::SetScrollHereY(0.5f);
            if (const ui::RowNames::Asked asked = names_.Menu("mat.delete"); asked.open) {
                slotPicks_.Menu(slot);
                session.MaterialPicks().slot = slot;
                layersActive_ = false;
                if (asked.rename)
                    BeginRename();
                if (asked.remove)
                    RequestDelete();
                if (ImGui::MenuItem(T("mat.copy")))
                    Copy();
                ui::RowNames::EndMenu();
            }
            DrawMaterialThumbnail(session, slot, cell.x, cell.y, kThumb);

            if (!bound)
                ImGui::PushStyleColor(ImGuiCol_Text, ui::RowQuietInk(selected));
            ImGui::TableSetColumnIndex(1);
            ImGui::AlignTextToFramePadding();
            if (names_.Renaming(slot)) {
                BuildRenameField(session, slot);
            } else {
                ImGui::Text("%u", slot);
                ImGui::SameLine();
                ImGui::TextUnformatted(model.materialSlots[slot].c_str());
            }
            ImGui::TableSetColumnIndex(2);
            ImGui::AlignTextToFramePadding();
            bool first = true;
            for (const wem::ProfileMaterialSet& set : model.profileSets) {
                if (!edit::IsMaterialProfile(set.profile))
                    continue;
                if (!first)
                    ImGui::SameLine();
                first = false;
                SmallChip(ProfileChip(set.profile), edit::SlotBound(model, slot, set.profile));
            }
            ImGui::TableSetColumnIndex(3);
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("%s", UsersText(slot < slotUsers_.size() ? slotUsers_[slot] : 0).c_str());
            if (!bound)
                ImGui::PopStyleColor();
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    listedSlot_ = session.MaterialPicks().slot;
    ImGui::EndChild();
}

void MaterialPanel::BuildRenameField(edit::EditSession& session, u32 slot) {
    const std::optional<std::string> name = names_.Field(0.0f, [&](const std::string& typed) -> const char* {
        const wem::Model& model = session.Document().models[session.ModelIndex()];
        switch (edit::CheckMaterialName(model, slot, typed)) {
        case edit::NameProblem::None:
            return nullptr;
        case edit::NameProblem::Empty:
            return "mat.name.empty";
        default:
            return "mat.name.taken";
        }
    });
    if (name)
        session.Commit(edit::RenameMaterial(session.Document(), session.ModelIndex(), slot, *name));
}

void MaterialPanel::BuildUnbound(edit::EditSession& session, u32 slot) {
    char line[128];
    std::snprintf(line, sizeof(line), T("mat.panel.not_in_profile"), ProfileWord(session.Profile()));
    ImGui::Spacing();
    ImGui::TextUnformatted(line);
    std::snprintf(line, sizeof(line), T("mat.panel.add_to_profile"), ProfileWord(session.Profile()));
    if (ImGui::Button(line)) {
        edit::MaterialBindEdit bind = edit::AddMaterialToProfile(
            session.Document(), session.ModelIndex(), slot, session.Profile());
        session.Commit(std::move(bind));
    }
}

void MaterialPanel::BuildUsedBy(edit::EditSession& session, u32 slot) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    if (!ui::Section("mat.section.used_by", ui::Icon::Link, false))
        return;
    const edit::MaterialUsers users = edit::UsersOfSlot(model, slot);
    if (users.count() == 0) {
        ImGui::TextDisabled("%s", T("mat.used_by.none"));
        return;
    }
    // Each user with the arrow that opens it where it is edited.
    using Kind = UiContext::GoToRequest::Kind;
    const auto user = [&](const std::string& name, Kind kind, u32 index, i32 id) {
        ImGui::PushID(id);
        ui::GoToButton(ctx_, "##goto", kind, index);
        ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
        ui::NameText(name);
        ImGui::PopID();
    };
    if (!users.sections.empty()) {
        ImGui::TextDisabled("%s", T("mat.used_by.geosets"));
        i32 id = 0;
        for (const edit::SectionRef& ref : users.sections)
            user(model.meshes[ref.mesh].sections[ref.section].name, Kind::Mesh, ref.mesh, id++);
    }
    if (!users.nodes.empty()) {
        ImGui::TextDisabled("%s", T("mat.used_by.ribbons"));
        for (const u32 node : users.nodes)
            user(model.nodes.nodes[node].name, Kind::Node, node, 1 << 20 | static_cast<i32>(node));
    }
}

void MaterialPanel::BuildTextureUsedBy(edit::EditSession& session, u32 texture) {
    const wem::Document& document = session.Document();
    if (texture >= document.textures.size() || !ui::Section("mat.section.used_by", ui::Icon::Link, false))
        return;
    if (usersDocument_ != &document || usersRevision_ != session.Revision() || usersTexture_ != texture) {
        usersDocument_ = &document;
        usersRevision_ = session.Revision();
        usersTexture_ = texture;
        textureUsersOf_ = edit::UsersOfTexture(document, session.ModelIndex(), texture);
    }
    if (textureUsersOf_.empty()) {
        ImGui::TextDisabled("%s", T("tex.used_by.none"));
        return;
    }
    const wem::Model& model = document.models[session.ModelIndex()];
    using Kind = UiContext::GoToRequest::Kind;
    const auto list = [&](const char* caption, const std::vector<u32>& rows, Kind kind, const auto& nameOf) {
        if (rows.empty())
            return;
        ImGui::TextDisabled("%s", T(caption));
        ImGui::PushID(caption);
        for (const u32 row : rows) {
            ImGui::PushID(static_cast<int>(row));
            ui::GoToButton(ctx_, "##goto", kind, row);
            ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
            ui::NameText(nameOf(row));
            ImGui::PopID();
        }
        ImGui::PopID();
    };
    const auto slotName = [&](u32 slot) {
        return slot < model.materialSlots.size() ? model.materialSlots[slot] : std::string("?");
    };
    list("mat.panel.tab.materials", textureUsersOf_.slots, Kind::Material, slotName);
    list("tex.used_by.sets", textureUsersOf_.sets, Kind::Material, slotName);
    list("tex.used_by.emitters", textureUsersOf_.nodes, Kind::Node,
         [&](u32 node) { return node < model.nodes.nodes.size() ? model.nodes.nodes[node].name : std::string("?"); });
}

void MaterialPanel::BuildGeosetMaterials(edit::EditSession& session) {
    wem::Model& model = session.Document().models[session.ModelIndex()];
    if (!ui::Section("mat.section.geosets", ui::Icon::Mesh, false))
        return;
    for (u32 m = 0; m < model.meshes.size(); ++m) {
        for (u32 s = 0; s < model.meshes[m].sections.size(); ++s) {
            const wem::MeshSection& section = model.meshes[m].sections[s];
            ImGui::PushID(static_cast<int>(m * 4096 + s));
            ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.55f);
            u32 picked = wem::kInvalidIndex;
            if (ui::SearchCombo combo(section.name.c_str(), SlotLabel(model, section.materialSlot).c_str(),
                                      model.materialSlots.size());
                combo) {
                for (u32 slot = 0; slot < model.materialSlots.size(); ++slot) {
                    wem::ProfileId missing = wem::ProfileId::Generic;
                    // Disabled, with the profile named, rather than accepted and
                    // reported later by Validate (§4.6).
                    const bool usable = edit::SectionCanUse(model, section, slot, &missing);
                    const std::string name = SlotLabel(model, slot);
                    if (!combo.Shows(name.c_str()))
                        continue;
                    if (combo.Row(name.c_str(), slot == section.materialSlot, usable))
                        picked = slot;
                    if (!usable && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                        char tip[160];
                        std::snprintf(tip, sizeof(tip), T("mat.assign.not_bound"), ProfileWord(missing));
                        ImGui::SetTooltip("%s", tip);
                    }
                }
            }
            ImGui::PopID();
            if (picked != wem::kInvalidIndex)
                session.Commit(edit::SetSectionMaterials(session.Document(), session.ModelIndex(),
                                                         {{m, s}}, picked));
        }
    }
}

// ---- Textures -----------------------------------------------------------------------

void MaterialPanel::BuildTexturesTab(edit::EditSession& session) {
    if (!shotAdd_.empty())
        AddTexturesFrom(std::exchange(shotAdd_, {}));
    if (session.Document().textures.empty()) {
        ImGui::TextDisabled("%s", T("mat.panel.no_textures"));
        if (!notice_.empty())
            ui::WrappedText(notice_.c_str());
        return;
    }
    BuildTexturePane(session, session.MaterialPicks().texture);
    BuildTextureList(session);
    if (!notice_.empty())
        ui::WrappedText(notice_.c_str());
    if (const u32 texture = session.MaterialPicks().texture; texture < session.Document().textures.size())
        ui::SeveralPicked(texturePicks_.Count(),
                          ("[" + std::to_string(texture) + "] " + TextureLabel(session.Document().textures[texture]))
                              .c_str());
    BuildTextureForm(session, session.MaterialPicks().texture);
    BuildTextureUsedBy(session, session.MaterialPicks().texture);
    BuildRebake(session);
}

// ---- Re-bake through UV set (EDIT_MODE_UV_REDESIGN.md §12) --------------------------

namespace {

/// Where a re-bake writes and what its paths are relative to: the folder of
/// the file the document was saved to, else of the model it was opened from
/// when that is on disk. Empty for a document out of storage (D§9.3).
std::filesystem::path FolderOf(const edit::EditSession& session, const DocumentState& state) {
    std::error_code error;
    if (!session.SavePath().empty()) {
        const std::filesystem::path folder = session.SavePath().parent_path();
        if (std::filesystem::is_directory(folder, error))
            return folder;
    }
    const std::filesystem::path& model = state.modelPath;
    if (!model.empty() && model.is_absolute() && std::filesystem::is_directory(model.parent_path(), error))
        return model.parent_path();
    return {};
}

} // namespace

const edit::UvTransferPlan& MaterialPanel::RebakePlan(edit::EditSession& session) {
    const u32 key = rebakeFrom_ | (rebakeTo_ << 8) | (rebakeResolution_ << 16);
    if (rebakeGeneration_ != session.Generation() || rebakeSession_ != session.Serial() || rebakeKey_ != key) {
        const Document* doc = ctx_.app.Documents().Active();
        const DocumentState& state = ctx_.app.Documents().ActiveState();
        rebakePlan_ = edit::PlanTransfer(session, doc ? doc->provider.get() : nullptr, FolderOf(session, state),
                                         rebakeFrom_, rebakeTo_, rebakeResolution_);
        rebakeGeneration_ = session.Generation();
        rebakeSession_ = session.Serial();
        rebakeKey_ = key;
    }
    return rebakePlan_;
}

void MaterialPanel::Rebake(edit::EditSession& session) {
    const edit::UvTransferPlan plan = RebakePlan(session);
    rebakeReport_.clear();
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const auto say = [&](const char* key, const std::string& name, i32 number) {
        char line[512];
        if (!name.empty())
            std::snprintf(line, sizeof(line), T(key), name.c_str());
        else
            std::snprintf(line, sizeof(line), T(key), number);
        rebakeReport_ = line;
    };
    if (!plan.ok()) {
        say(plan.refusal, plan.refusalMesh < model.meshes.size() ? model.meshes[plan.refusalMesh].name : std::string(),
            static_cast<i32>(plan.refusalSet));
        return;
    }
    const edit::ElementScope scope = elements_.UvScope(session);
    edit::UvSetEdit edit;
    const edit::UvTransferRun run = edit::RunTransfer(scope, plan, session.UvView().padding, edit);
    if (!run.ok()) {
        say(run.refusal, run.path, 0);
        return;
    }
    session.Commit(std::move(edit));
    char line[256];
    std::snprintf(line, sizeof(line), T("edit.uv.transfer.report"), static_cast<int>(run.images));
    rebakeReport_ = line;
    if (run.report.twiceDiffering != 0) {
        std::snprintf(line, sizeof(line), T("edit.uv.transfer.report.twice"), static_cast<int>(run.report.twiceDiffering));
        rebakeReport_ += std::string(" ") + line;
    }
    if (run.report.unmappedFaces != 0) {
        std::snprintf(line, sizeof(line), T("edit.uv.transfer.report.unmapped"), static_cast<int>(run.report.unmappedFaces));
        rebakeReport_ += std::string(" ") + line;
    }
}

void MaterialPanel::BuildRebake(edit::EditSession& session) {
    if (!ui::Section("mat.rebake", ui::Icon::Transfer, false))
        return;
    const wem::Document& document = session.Document();
    const wem::Model& model = document.models[session.ModelIndex()];
    const u32 sets = std::max(1u, edit::UvSetCount(model));
    ui::WrappedText(T("mat.rebake.tip"));
    if (sets < 2) {
        ImGui::TextDisabled("%s", T("mat.rebake.one_set"));
        return;
    }
    rebakeFrom_ = std::min(rebakeFrom_, sets - 1);
    rebakeTo_ = std::min(rebakeTo_, sets - 1);
    const auto setCombo = [&](const char* label, u32& value) {
        const std::string current = std::to_string(value);
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::BeginCombo(label, current.c_str())) {
            for (u32 s = 0; s < sets; ++s)
                if (ImGui::Selectable(std::to_string(s).c_str(), value == s))
                    value = s;
            ImGui::EndCombo();
        }
    };
    setCombo(T("mat.rebake.from"), rebakeFrom_);
    setCombo(T("mat.rebake.to"), rebakeTo_);
    static constexpr u32 kSizes[] = {0, 512, 1024, 2048, 4096};
    const auto sizeText = [&](u32 size) { return size == 0 ? std::string(T("mat.rebake.own")) : std::to_string(size); };
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::BeginCombo(T("mat.rebake.resolution"), sizeText(rebakeResolution_).c_str())) {
        for (const u32 size : kSizes)
            if (ImGui::Selectable(sizeText(size).c_str(), rebakeResolution_ == size))
                rebakeResolution_ = size;
        ImGui::EndCombo();
    }
    const edit::UvTransferPlan& plan = RebakePlan(session);
    for (const edit::UvTransferImage& image : plan.images)
        if (image.texture < document.textures.size())
            ImGui::BulletText("%s", document.textures[image.texture].path.c_str());
    for (const edit::UvTransferSkip& skip : plan.skipped)
        if (skip.texture < document.textures.size())
            ImGui::TextDisabled("%s",
                                i18n::Formatted("app.label_value",
                                                document.textures[skip.texture].path, T(skip.key))
                                    .c_str());
    if (!plan.ok()) {
        // Each refusal key takes one placeholder: the mesh for `no_set`, the
        // set for `strip` and `tiling`, nothing for the rest.
        char why[512];
        if (plan.refusalMesh != wem::kInvalidIndex && plan.refusalMesh < model.meshes.size())
            std::snprintf(why, sizeof(why), T(plan.refusal), model.meshes[plan.refusalMesh].name.c_str());
        else
            std::snprintf(why, sizeof(why), T(plan.refusal), static_cast<int>(plan.refusalSet));
        ui::WrappedText(why);
    }
    ImGui::BeginDisabled(!plan.ok());
    if (ImGui::Button(T("mat.rebake.run"), ImVec2(-1.0f, 0.0f)))
        Rebake(session);
    ImGui::EndDisabled();
    if (!rebakeReport_.empty())
        ui::WrappedText(rebakeReport_.c_str());
}

void MaterialPanel::BuildTextureList(edit::EditSession& session) {
    const wem::Document& document = session.Document();
    if (!BeginList("##texturelist"))
        return ImGui::EndChild();
    constexpr ImGuiTableFlags kTable = ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit;
    if (ImGui::BeginTable("##textures", 4, kTable)) {
        ImGui::TableSetupColumn("##thumb", ImGuiTableColumnFlags_WidthFixed, kThumb);
        ImGui::TableSetupColumn("##name", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("##wrap", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("##users", ImGuiTableColumnFlags_WidthFixed);
        for (u32 t = 0; t < document.textures.size(); ++t) {
            const wem::TextureRef& texture = document.textures[t];
            ImGui::PushID(static_cast<int>(t));
            ImGui::TableNextRow(ImGuiTableRowFlags_None, kThumb);
            ImGui::TableSetColumnIndex(0);
            if (ui::PickRow("##row", texturePicks_.Has(t),
                            ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap,
                            ImVec2(0.0f, kThumb))) {
                texturePicks_.Click(t, ImGui::GetIO().KeyCtrl, ImGui::GetIO().KeyShift);
                session.MaterialPicks().texture = texturePicks_.Primary();
            }
            const ImVec2 cell = ImGui::GetItemRectMin();
            if (session.MaterialPicks().texture == t && listedTexture_ != t)
                ImGui::SetScrollHereY(0.5f);
            DrawTextureThumbnail(document, t, cell.x, cell.y);
            if (!texture.path.empty() && ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", texture.path.c_str());
            if (ImGui::BeginPopupContextItem("##rowmenu")) {
                texturePicks_.Menu(t);
                session.MaterialPicks().texture = t;
                if (ImGui::MenuItem(T("tex.copy")))
                    Copy();
                if (ImGui::MenuItem(T("tex.delete"), hotkeys::Label(hotkeys::Hotkey::Delete).c_str()))
                    RequestDelete();
                ImGui::EndPopup();
            }

            ImGui::TableSetColumnIndex(1);
            ImGui::AlignTextToFramePadding();
            ImGui::Text("%u", t);
            ImGui::SameLine();
            // The row's tooltip has the whole path.
            ImGui::TextUnformatted(ui::FitName(TextureLabel(texture), ImGui::GetContentRegionAvail().x).c_str());
            // The wrap word as two letters, dimmed where the axis clamps.
            ImGui::TableSetColumnIndex(2);
            ImGui::AlignTextToFramePadding();
            SmallChip("U", (texture.flags & 0x1u) != 0);
            ImGui::SameLine(0.0f, 2.0f);
            SmallChip("V", (texture.flags & 0x2u) != 0);
            ImGui::TableSetColumnIndex(3);
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("%s", UsersText(t < textureUsers_.size() ? textureUsers_[t] : 0).c_str());
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    listedTexture_ = session.MaterialPicks().texture;
    ImGui::EndChild();
}

// ---- The Library commands -------------------------------------------------------------

MaterialPanel::LibraryState MaterialPanel::Library() const {
    LibraryState state;
    const edit::EditSession* session = Session();
    if (!session || session->ModelIndex() >= session->Document().models.size())
        return state;
    const wem::Document& document = session->Document();
    const wem::Model& model = document.models[session->ModelIndex()];
    const edit::MaterialSelection& picks = session->MaterialPicks();
    if (tab_ == Tab::Materials) {
        // A StarCraft model's New is a menu of kinds, some needing no texture.
        state.texture = picks.texture < document.textures.size();
        state.kinds = wem::IsStarCraft(session->Profile());
        state.canNew = state.texture || state.kinds;
        state.newRefusalKey = state.canNew ? nullptr : "mat.new.no_texture";
        const bool row = picks.slot < model.materialSlots.size();
        state.canCopy = state.canDelete = state.canRename = row;
        state.unused = static_cast<u32>(edit::UnusedSlots(model).size());
    } else {
        state.canNew = true;
        const bool row = picks.texture < document.textures.size();
        state.canCopy = state.canDelete = row;
        // Relink is the texture form's path field (§5.3); a replaceable has
        // no path to relink.
        state.canRename = row && document.textures[picks.texture].replaceableId == 0;
        state.unused = static_cast<u32>(edit::UnusedTextures(document).size());
    }
    return state;
}

void MaterialPanel::NewMaterial() {
    edit::EditSession* session = Session();
    if (!session)
        return;
    notice_.clear();
    session->Commit(edit::AddMaterial(session->Document(), session->ModelIndex(),
                                      session->MaterialPicks().texture));
}

void MaterialPanel::AddTextureFrom(const wem::TextureRef& texture) {
    edit::EditSession* session = Session();
    if (!session)
        return;
    const u32 existing = edit::FindTexture(session->Document(), texture);
    if (existing != wem::kInvalidIndex) {
        // A duplicate is found, not made (§5.1); Copy is how one is made on purpose.
        session->MaterialPicks().texture = existing;
        notice_ = T("tex.new.found");
        return;
    }
    notice_.clear();
    session->Commit(edit::AddTexture(session->Document(), texture));
}

void MaterialPanel::AddTexturesFrom(std::vector<std::string> paths) {
    edit::EditSession* session = Session();
    if (!session || paths.empty())
        return;
    const auto entry = [](const std::string& path) {
        wem::TextureRef texture;
        texture.path = path;
        // An empty word is clamp, not "no opinion" (§5.1).
        texture.flags = 0x3u;
        return texture;
    };
    // One file is the single add, with its own words.
    if (paths.size() == 1) {
        AddTextureFrom(entry(paths.front()));
        return;
    }
    // Water9 before Water10, whatever order they were clicked in.
    std::sort(paths.begin(), paths.end(), edit::NumberedPathLess);
    paths.erase(std::unique(paths.begin(), paths.end()), paths.end());
    wem::Document& document = session->Document();
    u32 first = wem::kInvalidIndex;
    int added = 0;
    int found = 0;
    // The whole run is one undo step.
    session->BeginGroup(T("tex.new.many.undo"));
    for (const std::string& path : paths) {
        const wem::TextureRef texture = entry(path);
        // A duplicate is found, not made (§5.1).
        u32 index = edit::FindTexture(document, texture);
        if (index != wem::kInvalidIndex) {
            ++found;
        } else {
            edit::TextureAddEdit add = edit::AddTexture(document, texture);
            if (add.empty())
                continue;
            index = add.texture;
            session->Commit(std::move(add));
            ++added;
        }
        if (first == wem::kInvalidIndex)
            first = index;
    }
    session->EndGroup();
    // The run's first is the one selected, added or found.
    if (first != wem::kInvalidIndex)
        session->MaterialPicks().texture = first;
    char note[256];
    i18n::Format(note, sizeof(note), "tex.new.many", added, found);
    notice_ = note;
}

void MaterialPanel::Copy() {
    edit::EditSession* session = Session();
    if (!session)
        return;
    notice_.clear();
    const bool materials = tab_ == Tab::Materials;
    const std::vector<u32> rows = Picked().Rows();
    if (rows.empty())
        return;
    // One undo step however many, and the copies are what is picked after.
    std::vector<u32> made;
    if (rows.size() > 1)
        session->BeginGroup(T(materials ? "mat.copy" : "tex.copy"));
    for (const u32 row : rows) {
        const bool done = materials
                              ? session->Commit(edit::CopyMaterial(session->Document(), session->ModelIndex(), row))
                              : session->Commit(edit::CopyTexture(session->Document(), row));
        if (done)
            made.push_back(materials ? session->MaterialPicks().slot : session->MaterialPicks().texture);
    }
    if (rows.size() > 1)
        session->EndGroup();
    if (materials)
        slotPicks_.Made(made, session->Document().models[session->ModelIndex()].materialSlots.size());
    else
        texturePicks_.Made(made, session->Document().textures.size());
}

void MaterialPanel::RequestDelete() {
    deleteRequested_ = true;
}

void MaterialPanel::DeletePressed() {
    if (layersActive_ && tab_ == Tab::Materials)
        layerDeleteRequested_ = true;
    else
        RequestDelete();
}

void MaterialPanel::BeginRename() {
    renameRequested_ = true;
}

void MaterialPanel::RequestPurge() {
    purgeRequested_ = true;
}

void MaterialPanel::BuildDeletePopup(edit::EditSession& session) {
    wem::Document& document = session.Document();
    const wem::Model& model = document.models[session.ModelIndex()];

    if (renameRequested_) {
        renameRequested_ = false;
        const u32 slot = session.MaterialPicks().slot;
        if (tab_ == Tab::Textures)
            focusPath_ = true;
        if (tab_ == Tab::Materials && slot < model.materialSlots.size())
            names_.Rename(slot, model.materialSlots[slot]);
    }

    if (deleteRequested_) {
        deleteRequested_ = false;
        deleteTab_ = tab_;
        deleteRefusal_.clear();
        notice_.clear();
        const bool materials = tab_ == Tab::Materials;
        deleteTargets_ = Picked().Rows();
        const bool used = std::any_of(deleteTargets_.begin(), deleteTargets_.end(), [&](u32 row) {
            return materials ? edit::UsersOfSlot(model, row).count() != 0
                             : wem::CountTextureReferencers(document, row).total() != 0;
        });
        if (deleteTargets_.empty()) {
            // Nothing in the list.
        } else if (!used) {
            // Unused: removed at once, as one entry (§4.4, §5.4).
            if (materials)
                session.Commit(edit::RemoveMaterialSlots(document, session.ModelIndex(), deleteTargets_,
                                                         wem::kInvalidIndex));
            else
                session.Commit(edit::RemoveTextures(document, deleteTargets_, wem::kInvalidIndex));
        } else {
            deleteReplacement_ = wem::kInvalidIndex;
            ImGui::OpenPopup("##deletepopup");
        }
    }

    if (!ImGui::BeginPopupModal("##deletepopup", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        return;
    const bool materials = deleteTab_ == Tab::Materials;
    ImGui::TextUnformatted(T(materials ? "mat.delete.title" : "tex.delete.title"));
    ImGui::Separator();
    char line[256];
    std::vector<u32> offered;
    if (deleteTargets_.empty() ||
        deleteTargets_.back() >= (materials ? model.materialSlots.size() : document.textures.size())) {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    const auto going = [&](u32 row) {
        return std::find(deleteTargets_.begin(), deleteTargets_.end(), row) != deleteTargets_.end();
    };
    if (materials) {
        ListRows(deleteTargets_, [&](u32 row) { return SlotLabel(model, row); });
        usize sections = 0, nodes = 0, channels = 0;
        // What takes over has to do for every one of them that is used.
        bool first = true;
        for (const u32 row : deleteTargets_) {
            const edit::MaterialUsers users = edit::UsersOfSlot(model, row);
            sections += users.sections.size();
            nodes += users.nodes.size();
            channels += users.channels;
            if (users.count() == 0)
                continue;
            const std::vector<u32> takes = edit::ReplacementSlots(model, row);
            if (std::exchange(first, false))
                offered = takes;
            else
                std::erase_if(offered, [&](u32 slot) { return std::find(takes.begin(), takes.end(), slot) == takes.end(); });
        }
        std::erase_if(offered, going);
        i18n::Format(line, sizeof(line), "mat.delete.users", static_cast<int>(sections), static_cast<int>(nodes));
        ImGui::TextUnformatted(line);
        if (channels != 0) {
            std::snprintf(line, sizeof(line), T("mat.delete.channels"), static_cast<int>(channels));
            ImGui::TextUnformatted(line);
        }
    } else {
        ListRows(deleteTargets_, [&](u32 row) { return TextureLabel(document.textures[row]); });
        wem::TextureReferencerCount users;
        for (const u32 row : deleteTargets_) {
            const wem::TextureReferencerCount of = wem::CountTextureReferencers(document, row);
            users.materialLayers += of.materialLayers;
            users.payloadLinks += of.payloadLinks;
            users.flipbookKeys += of.flipbookKeys;
        }
        i18n::Format(line, sizeof(line), "tex.delete.users", static_cast<int>(users.materialLayers),
                     static_cast<int>(users.payloadLinks), static_cast<int>(users.flipbookKeys));
        ImGui::TextUnformatted(line);
        for (u32 t = 0; t < document.textures.size(); ++t)
            if (!going(t))
                offered.push_back(t);
    }

    if (offered.empty()) {
        ui::WrappedText(T(materials ? "mat.delete.no_replacement" : "tex.delete.no_replacement"));
    } else {
        // Required, and offered only where WEM would take it (§4.4, §4.6).
        if (std::find(offered.begin(), offered.end(), deleteReplacement_) == offered.end())
            deleteReplacement_ = wem::kInvalidIndex;
        const auto label = [&](u32 index) {
            if (index == wem::kInvalidIndex)
                return std::string(T(materials ? "mat.delete.pick" : "tex.delete.pick"));
            if (materials)
                return SlotLabel(model, index);
            char text[160];
            std::snprintf(text, sizeof(text), "[%u] %s", index,
                          TextureLabel(document.textures[index]).c_str());
            return std::string(text);
        };
        ImGui::TextUnformatted(T(materials ? "mat.delete.replace_with" : "tex.delete.replace_with"));
        ImGui::SetNextItemWidth(ui::kNodePanelWidth - 40.0f);
        if (ui::SearchCombo combo("##replacement", label(deleteReplacement_).c_str(), offered.size()); combo)
            for (const u32 index : offered)
                if (combo.Row(label(index).c_str(), index == deleteReplacement_))
                    deleteReplacement_ = index;
    }
    if (!deleteRefusal_.empty())
        ui::WrappedText(deleteRefusal_.c_str());

    ImGui::Separator();
    ImGui::BeginDisabled(deleteReplacement_ == wem::kInvalidIndex);
    if (ImGui::Button(T("mat.delete.confirm"), ImVec2(ui::kDialogButtonWidth, 0.0f))) {
        bool done = false;
        if (materials) {
            edit::MaterialRemoveEdit remove = edit::RemoveMaterialSlots(
                document, session.ModelIndex(), deleteTargets_, deleteReplacement_, &deleteRefusal_);
            done = session.Commit(std::move(remove));
        } else {
            edit::TextureRemoveEdit remove =
                edit::RemoveTextures(document, deleteTargets_, deleteReplacement_, &deleteRefusal_);
            done = session.Commit(std::move(remove));
        }
        if (done)
            ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button(T("app.cancel"), ImVec2(ui::kDialogCancelWidth, 0.0f)))
        ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

void MaterialPanel::BuildPurgePopup(edit::EditSession& session) {
    wem::Document& document = session.Document();
    const wem::Model& model = document.models[session.ModelIndex()];
    const bool materials = tab_ == Tab::Materials;
    const std::vector<u32> unused =
        materials ? edit::UnusedSlots(model) : edit::UnusedTextures(document);
    if (purgeRequested_) {
        purgeRequested_ = false;
        if (!unused.empty())
            ImGui::OpenPopup("##purgepopup");
    }
    if (!ImGui::BeginPopupModal("##purgepopup", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        return;
    char line[128];
    std::snprintf(line, sizeof(line), T(materials ? "mat.purge.confirm" : "tex.purge.confirm"),
                  static_cast<int>(unused.size()));
    ImGui::TextUnformatted(line);
    ListRows(unused, [&](u32 row) {
        return materials ? SlotLabel(model, row) : TextureLabel(document.textures[row]);
    });
    ImGui::Separator();
    if (ImGui::Button(T("mat.delete.confirm"), ImVec2(ui::kDialogButtonWidth, 0.0f))) {
        // Highest first inside the command, so no removal renumbers one still
        // to be made; one entry for all of them.
        if (materials)
            session.Commit(edit::RemoveMaterialSlots(document, session.ModelIndex(), unused,
                                                     wem::kInvalidIndex));
        else
            session.Commit(edit::RemoveTextures(document, unused, wem::kInvalidIndex));
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button(T("app.cancel"), ImVec2(ui::kDialogCancelWidth, 0.0f)))
        ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

} // namespace whiteout::flakes

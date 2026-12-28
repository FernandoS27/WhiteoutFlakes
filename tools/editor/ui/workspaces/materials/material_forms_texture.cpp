// The Materials workspace's textures: one's form, the pane of them all, their
// thumbnails, and the new ones picked from disk or storage (material_panel.h).

#include "ui/hotkeys.h"
#include "ui/widgets.h"
#include "ui/workspaces/materials/material_forms_shared.h"
#include "ui/workspaces/materials/material_panel.h"

#include "app/storage_explorer_host.h"
#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "edit/edit_session.h"
#include "edit/texture_sets.h"
#include "export/texture_io.h"
#include "imgui_dp.h"
#include "imgui_palette.h"
#include "number_fields.h"
#include "texture_thumbnail_cache.h"
#include "ui/file_dialogs.h"
#include "ui/form_kit.h"
#include "ui/services/curve_editor.h"
#include "ui/services/material_preview_pool.h"
#include "ui/texture_view.h"
#include "ui/track_controls.h"
#include "ui/ui_context.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <span>
#include <string>
#include <utility>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

using form_kit::T;
using ui::DrawCheckers;
using ui::DrawFitted;
using ui::ImageKey;
using ui::IsTeamReplaceable;

/// The pane a texture's picture is fitted into, and a row thumbnail's square.
constexpr ui::Dp kPaneHeight{180.0f};
constexpr f32 kRowThumb = 32.0f;
constexpr int kPaneEdge = 1024;
constexpr int kRowEdge = 64;

} // namespace

void MaterialPanel::BuildTextureForm(edit::EditSession& session, u32 texture) {
    const wem::Document& document = session.Document();
    if (texture >= document.textures.size())
        return;
    const wem::TextureRef current = document.textures[texture];
    if (formTexture_ != texture || (!ImGui::IsAnyItemActive() && pathBuffer_ != current.path)) {
        formTexture_ = texture;
        pathBuffer_ = current.path;
    }

    if (focusPath_)
        ImGui::SetNextItemOpen(true);
    if (!ui::Section("mat.section.texture", ui::Icon::Texture))
        return;
    // The renderer takes the replaceable branch before it reads the path, and
    // the radio is that order made visible.
    const bool replaceable = current.replaceableId != 0;
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(T("tex.field.source"));
    ImGui::SameLine();
    if (ImGui::RadioButton(T("tex.field.file"), !replaceable) && replaceable) {
        wem::TextureRef value = current;
        value.replaceableId = 0;
        CommitTexture(session, texture, value);
        return;
    }
    ImGui::SetItemTooltip("%s", T("tex.field.file.tip"));
    ImGui::SameLine();
    if (ImGui::RadioButton(T("tex.field.replaceable"), replaceable) && !replaceable) {
        // The path is cleared, and the undo puts it back.
        wem::TextureRef value = current;
        value.replaceableId = 1;
        value.path.clear();
        CommitTexture(session, texture, value);
        return;
    }
    ImGui::SetItemTooltip("%s", T("tex.field.replaceable.tip"));

    if (!replaceable) {
        if (std::exchange(focusPath_, false))
            ImGui::SetKeyboardFocusHere();
        ImGui::InputText(T("tex.field.path"), &pathBuffer_);
        if (ImGui::IsItemDeactivatedAfterEdit() && pathBuffer_ != current.path) {
            wem::TextureRef value = current;
            value.path = pathBuffer_;
            CommitTexture(session, texture, value);
            return;
        }
        // The end of a long path is what the field has no room for.
        if (!pathBuffer_.empty())
            ImGui::SetItemTooltip("%s", pathBuffer_.c_str());
        if (ImGui::Button(T("tex.field.browse_storage"))) {
            pickPurpose_ = PickPurpose::Relink;
            pickTexture_ = texture;
            ctx_.app.Explorer().BeginPick(
                [this](const std::string& path) {
                    pickedPaths_ = {path};
                    pickArrived_ = true;
                },
                StorageExplorerHost::PickKind::Texture, session.Profile());
        }
        ImGui::SameLine();
        const char* diskRefusal = DiskPickRefusalKey();
        ImGui::BeginDisabled(diskRefusal != nullptr);
        if (ImGui::Button(T("tex.field.browse_disk"))) {
            pickPurpose_ = PickPurpose::Relink;
            pickTexture_ = texture;
            NewTextureFromDisk();
        }
        ImGui::EndDisabled();
        if (diskRefusal)
            ImGui::SetItemTooltip("%s", T(diskRefusal));
    } else {
        const char* known = nullptr;
        for (const ReplaceableTexture& entry : KnownReplaceables())
            if (entry.id == current.replaceableId)
                known = T(entry.key);
        // The switch above has the same words.
        const std::string list = std::string(T("tex.field.replaceable")) + "##list";
        if (ImGui::BeginCombo(list.c_str(), known ? known : T("tex.replaceable.other"))) {
            for (const ReplaceableTexture& entry : KnownReplaceables()) {
                if (ImGui::Selectable(T(entry.key), entry.id == current.replaceableId) &&
                    entry.id != current.replaceableId) {
                    wem::TextureRef value = current;
                    value.replaceableId = entry.id;
                    ImGui::EndCombo();
                    CommitTexture(session, texture, value);
                    return;
                }
            }
            ImGui::EndCombo();
        }
        // Other...: an integer, for an id Warcraft III backs with nothing named.
        u32 id = current.replaceableId;
        if (ui::InputScalar(T("tex.field.replaceable_id"), ImGuiDataType_U32, &id) && id != 0 &&
            id != current.replaceableId) {
            wem::TextureRef value = current;
            value.replaceableId = id;
            CommitTexture(session, texture, value);
            return;
        }
        ImGui::SetItemTooltip("%s", T("tex.field.replaceable_id.tip"));
    }

    // Unticked is clamp, and the tooltip says it in those words (§8.1).
    bool wrapU = (current.flags & 0x1u) != 0;
    bool wrapV = (current.flags & 0x2u) != 0;
    const bool u = ImGui::Checkbox(T("tex.field.wrap_u"), &wrapU);
    ImGui::SetItemTooltip("%s", T("tex.field.wrap.tip"));
    ImGui::SameLine();
    const bool v = ImGui::Checkbox(T("tex.field.wrap_v"), &wrapV);
    ImGui::SetItemTooltip("%s", T("tex.field.wrap.tip"));
    if (u || v) {
        wem::TextureRef value = current;
        value.flags = (current.flags & ~0x3u) | (wrapU ? 0x1u : 0u) | (wrapV ? 0x2u : 0u);
        CommitTexture(session, texture, value);
    }
}

void MaterialPanel::EnsureCaches() {
    const Document* doc = ctx_.app.Documents().Active();
    const void* provider = doc ? doc->provider.get() : nullptr;
    if (paneCache_ && cacheProvider_ == provider)
        return;
    paneCache_.reset();
    rowCache_.reset();
    cacheProvider_ = provider;
    if (!doc || !doc->provider)
        return;
    // The document scene's provider, so a texture missing from the model is
    // missing here too (§8.2).
    paneCache_ = std::make_unique<tools::TextureThumbnailCache>(ctx_.app.Service(), doc->provider,
                                                                /*cap*/ 8, kPaneEdge);
    rowCache_ = std::make_unique<tools::TextureThumbnailCache>(ctx_.app.Service(), doc->provider,
                                                               /*cap*/ 128, kRowEdge);
}

void MaterialPanel::DrawTextureThumbnail(const wem::Document& document, u32 texture, f32 x, f32 y,
                                         f32 size) {
    ui::DrawThumbnail(ImGui::GetWindowDrawList(), rowCache_.get(), frame_, document, texture,
                      ctx_.app.Playback().FocusActor(), ImVec2(x, y), ImVec2(x + size, y + size));
}

void MaterialPanel::BuildTexturePane(edit::EditSession& session, u32 texture) {
    const wem::Document& document = session.Document();
    if (texture >= document.textures.size())
        return;
    const wem::TextureRef& ref = document.textures[texture];

    // The channel buttons: an ORM or a team-colour mask is illegible in RGB.
    constexpr const char* kChannelKeys[] = {"tex.preview.channel.rgb", "tex.preview.channel.r",
                                            "tex.preview.channel.g", "tex.preview.channel.b",
                                            "tex.preview.channel.a"};
    for (u8 c = 0; c < std::size(kChannelKeys); ++c) {
        if (c)
            ImGui::SameLine();
        const bool lit = channel_ == c;
        if (lit)
            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        if (ImGui::SmallButton(T(kChannelKeys[c])))
            channel_ = c;
        if (lit)
            ImGui::PopStyleColor();
    }

    const ImVec2 a = ImGui::GetCursorScreenPos();
    const f32 width = ImGui::GetContentRegionAvail().x;
    const ImVec2 b(a.x + width, a.y + kPaneHeight);
    ImGui::Dummy(ImVec2(width, kPaneHeight));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    DrawCheckers(dl, a, b, 10.0f);

    if (IsTeamReplaceable(ref.replaceableId)) {
        // What the model wears: the focus actor's team colour.
        dl->AddRectFilled(ImVec2(a.x + width * 0.25f, a.y + kPaneHeight * 0.2f),
                          ImVec2(a.x + width * 0.75f, a.y + kPaneHeight * 0.8f),
                          ui::TeamSwatch(ctx_.app.Playback().FocusActor()), 4.0f);
        return;
    }
    const std::string key = ImageKey(document, texture);
    if (key.empty()) {
        ImGui::TextDisabled("%s", T("tex.replaceable.no_file"));
        return;
    }
    if (!paneCache_)
        return;
    const tools::TextureThumbnail& image =
        paneCache_->Acquire(key, frame_, static_cast<tools::TextureChannel>(channel_));
    if (image.ok) {
        DrawFitted(dl, image.texture, image.width, image.height, a, b);
        char info[160];
        i18n::Format(info, sizeof(info), "tex.preview.info", image.width, image.height,
                     image.format.c_str(), image.mips);
        ImGui::TextDisabled("%s, %s", info, T(image.hasAlpha ? "tex.preview.alpha" : "tex.preview.no_alpha"));
    } else if (!image.error.empty()) {
        // Missing here is missing on the model: it draws the placeholder.
        ImGui::TextColored(ui::ChromeInk(ImVec4(0.9f, 0.55f, 0.35f, 1.0f)), "%s", T("tex.preview.missing"));
    }
}

bool MaterialPanel::RenderOffscreen(f32 dt) {
    // Decoded after the frame asked for them, as the explorer's images are.
    if (paneCache_)
        paneCache_->EndFrame();
    if (rowCache_)
        rowCache_->EndFrame();
    if (!pool_)
        return false;
    // A document's cells go when its tab closes or it leaves Edit Mode.
    // Closing a tab never passes through SetWorkspace (C6), so the pool asks
    // the documents rather than waiting to be told.
    std::vector<renderer::SceneId> live;
    const DocumentManager& documents = ctx_.app.Documents();
    for (i32 i = 0; i < documents.Count(); ++i)
        if (const Document* doc = documents.At(i); doc && doc->state.edit)
            live.push_back(doc->scene);
    pool_->KeepOnly(live);
    // It renders only while the workspace is up: every cell it renders was
    // asked for by this frame's panel (§2.2).
    return pool_->Render(dt);
}

void MaterialPanel::Shutdown() {
    paneCache_.reset();
    rowCache_.reset();
    cacheProvider_ = nullptr;
    // Before the device goes, and through DestroyScene (the pool's own Clear).
    pool_.reset();
}

const char* MaterialPanel::DiskPickRefusalKey() const {
    const std::filesystem::path& model = ctx_.app.Documents().ActiveState().modelPath;
    // A model read out of storage names an archive path, not a file on disk.
    if (model.empty() || !model.is_absolute() || !std::filesystem::is_directory(model.parent_path()))
        return "tex.pick.no_folder";
    return nullptr;
}

void MaterialPanel::NewTextureFromStorage() {
    pickPurpose_ = PickPurpose::NewTexture;
    pickTexture_ = edit::wem::kInvalidIndex;
    notice_ = hotkeys::Expand(T("tex.pick.storage"));
    const edit::EditSession* session = Session();
    if (!session)
        return;
    // Several at once: a sequence is a run of files (§5.5).
    ctx_.app.Explorer().BeginPickMany(
        [this](const std::vector<std::string>& paths) {
            pickedPaths_ = paths;
            pickArrived_ = true;
        },
        StorageExplorerHost::PickKind::Texture, session->Profile());
}

void MaterialPanel::NewTextureFromDisk() {
    if (DiskPickRefusalKey())
        return;
    if (pickPurpose_ != PickPurpose::Relink && pickPurpose_ != PickPurpose::LoopFirst)
        pickPurpose_ = PickPurpose::NewTexture;
    const std::filesystem::path folder = ctx_.app.Documents().ActiveState().modelPath.parent_path();
    // A new texture and a loop's frames take a whole run of files; a relink
    // names one.
    std::vector<std::filesystem::path> picked;
    if (pickPurpose_ != PickPurpose::Relink)
        picked = PickTextureFiles(folder);
    else if (const std::optional<std::filesystem::path> one = PickTextureFile(folder))
        picked.push_back(*one);
    if (picked.empty()) {
        pickPurpose_ = PickPurpose::None;
        return;
    }
    // Relative to the model's folder, which is what the adapter's resolver
    // finds and a map archive's layout mirrors. A drive path is refused: a
    // model stores a game path, and copying files beside a model is Save As's
    // job, not a texture field's (§5.6).
    pickedPaths_.clear();
    for (const std::filesystem::path& file : picked) {
        const std::optional<std::string> relative = RelativeToModelFolder(file, folder);
        if (!relative) {
            notice_ = T("tex.pick.outside_folder");
            pickPurpose_ = PickPurpose::None;
            pickedPaths_.clear();
            return;
        }
        pickedPaths_.push_back(*relative);
    }
    pickArrived_ = true;
}

void MaterialPanel::CancelPick() {
    if (pickPurpose_ != PickPurpose::None && ctx_.app.Explorer().Picking())
        ctx_.app.Explorer().CancelPick();
    pickPurpose_ = PickPurpose::None;
    pickArrived_ = false;
}

void MaterialPanel::ApplyPick(edit::EditSession& session) {
    if (!pickArrived_)
        return;
    pickArrived_ = false;
    const PickPurpose purpose = std::exchange(pickPurpose_, PickPurpose::None);
    std::vector<std::string> paths = std::exchange(pickedPaths_, {});
    notice_.clear();
    if (paths.empty())
        return;
    if (purpose == PickPurpose::NewTexture) {
        AddTexturesFrom(std::move(paths));
    } else if (purpose == PickPurpose::Relink && pickTexture_ < session.Document().textures.size()) {
        wem::TextureRef value = session.Document().textures[pickTexture_];
        value.path = paths.front();
        value.replaceableId = 0;
        CommitTexture(session, pickTexture_, value);
    } else if (purpose == PickPurpose::LoopFirst && paths.size() == 1) {
        // Add numbered frames counts up from it; nothing is written yet.
        numberedFirst_ = paths.front();
    } else if (purpose == PickPurpose::LoopFirst) {
        // Several files are the frames themselves, as a numbered run reads,
        // on the map whose Browse was pressed.
        std::sort(paths.begin(), paths.end(), edit::NumberedPathLess);
        paths.erase(std::unique(paths.begin(), paths.end()), paths.end());
        const wem::Document& document = session.Document();
        const edit::TextureSetView view = edit::TextureSetOf(document, session.ModelIndex(), session.Profile(),
                                                             pickMap_.slot, pickMap_.layer, pickMap_.map);
        const u32 last = view.frames.empty() ? wem::kInvalidIndex : view.frames.back().texture;
        const u32 flags = last < document.textures.size() ? document.textures[last].flags : 0x3u;
        std::string why;
        edit::TextureSetEdit edit =
            edit::AppendLoopFrames(session.Document(), session.ModelIndex(), session.Profile(), pickMap_.slot,
                                   pickMap_.layer, pickMap_.map, paths, flags, static_cast<u32>(numberedMs_), &why);
        if (!why.empty())
            notice_ = why;
        // The next run starts after this one.
        if (edit::CommitTextureSet(session, std::move(edit), T("texset.undo.loop")))
            numberedSlot_ = wem::kInvalidIndex;
    }
}

} // namespace whiteout::flakes

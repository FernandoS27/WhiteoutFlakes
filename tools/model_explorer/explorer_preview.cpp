// The tree view's other half: the file selected, large.

#include "explorer_draw.h"
#include "explorer_text.h"
#include "storage_explorer.h"

#include "io/file_content_provider.h"

#include <imgui.h>

#include <algorithm>
#include <string>

namespace whiteout::flakes::tools {

void StorageExplorer::BuildPreviewPane() {
    ImGui::BeginChild("preview", ImVec2(0, 0), ImGuiChildFlags_Borders);
    const auto hint = [&] {
        if (!multiSelect_ || multiSelectHint_.empty())
            return;
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextDisabled("%s", multiSelectHint_.c_str());
        ImGui::PopTextWrapPos();
    };

    if (shown_ == kNone) {
        ImGui::TextDisabled("%s", Tx(Say::SelectToPreview));
        ImGui::Spacing();
        ImGui::TextDisabled("%s", Tx(activateLabel_.empty() ? Say::DoubleClickOpens : Say::DoubleClickUses));
        hint();
        ImGui::EndChild();
        return;
    }

    const u32 item = browser_.ItemOfFile(shown_);
    if (const std::string_view title = item == kNone ? std::string_view() : browser_.View().Title(item);
        !title.empty())
        ImGui::TextWrapped("%s", title.data());
    ImGui::TextWrapped("%s", browser_.List()->PathOf(shown_).c_str());
    BuildActivateButton();

    // What a texture preview is for: the numbers you cannot read off the
    // picture. Drawn before the separator so the image still gets the pane.
    if (shownKind_ == StorageFileKind::Texture && ready_) {
        if (const TextureThumbnail& image =
                textures_->Acquire(shownPath_, frameCounter_, TextureChannel::Rgba, OtherSourceOf(shown_));
            image.ok) {
            ImGui::SameLine();
            ImGui::TextDisabled("%dx%d  %s%s%s", image.width, image.height, image.format.c_str(),
                                image.hasAlpha ? "  " : "", image.hasAlpha ? Tx(Say::Alpha) : "");
        }
    }
    hint();
    ImGui::Separator();

    if (!ready_) {
        ImGui::TextDisabled("%s", Tx(Say::Opening));
    } else if (shownKind_ == StorageFileKind::FaceFx) {
        BuildActorPreview();
    } else if (!IsPlateKind(shownKind_)) {
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const ImVec2 avail = ImGui::GetContentRegionAvail();
        const float edge = (std::max)(48.0f, (std::min)(avail.x, avail.y));
        const ImVec2 p0(origin.x + (std::max)(0.0f, (avail.x - edge) * 0.5f),
                        origin.y + (std::max)(0.0f, (avail.y - edge) * 0.5f));
        BuildPicture(p0, ImVec2(p0.x + edge, p0.y + edge));
    }
    ImGui::EndChild();
}

void StorageExplorer::BuildPicture(const ImVec2& p0, const ImVec2& p1) {
    // One cell is all this view shows, but the pool keeps the last few alive so
    // clicking back and forth along a folder does not reload each time.
    pool_->SetCap(32);
    const TextureThumbnail* image =
        shownKind_ == StorageFileKind::Texture
            ? &textures_->Acquire(shownPath_, frameCounter_, TextureChannel::Rgba, OtherSourceOf(shown_))
            : nullptr;
    const gfx::TextureHandle tex =
        image ? image->texture
              : pool_->Acquire(shownDressed_.empty() ? shownPath_ : shownDressed_, IsEffectKind(shownKind_),
                               frameCounter_, static_cast<int>(p1.x - p0.x), OtherSourceOf(shown_));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (tex != gfx::TextureHandle::Invalid) {
        ImVec2 q0 = p0, q1 = p1;
        if (image) {
            FitRect(p0, p1, image->width, image->height, q0, q1);
            if (image->hasAlpha)
                DrawAlphaCheckers(dl, q0, q1, 1.0f);
        }
        dl->AddImage(static_cast<ImTextureID>(static_cast<std::uint64_t>(tex)), q0, q1);
        return;
    }
    dl->AddRectFilled(p0, p1, ImGui::GetColorU32(ImVec4(0.25f, 0.28f, 0.34f, 1.0f)), 4.0f);
    const char* status = image && !image->error.empty() ? image->error.c_str() : Tx(Say::Loading);
    const ImVec2 size = ImGui::CalcTextSize(status);
    dl->AddText(ImVec2((p0.x + p1.x - size.x) * 0.5f, (p0.y + p1.y - size.y) * 0.5f),
                ImGui::GetColorU32(ImVec4(0.70f, 0.73f, 0.78f, 1.0f)), status);
}

// What tells two actors apart, and what choosing one costs: Warcraft III plays
// an actor only on a model that has every bone it binds, by exact name.
void StorageExplorer::BuildActorPreview() {
    if (const std::string of = ThumbnailKey(shownPath_, OtherSourceOf(shown_).get()); actorOf_ != of) {
        actorOf_ = of;
        actorBones_.clear();
        const std::optional<std::vector<std::uint8_t>> bytes =
            actorReader_ ? SourceOf(shown_).ReadFile(shownPath_) : std::nullopt;
        std::optional<std::vector<std::string>> bones = bytes ? actorReader_(*bytes, shownPath_) : std::nullopt;
        actorRead_ = bones.has_value();
        if (bones)
            actorBones_ = std::move(*bones);
    }
    if (!actorRead_) {
        ImGui::TextDisabled("%s", Tx(Say::NotAnActor));
        return;
    }
    ImGui::TextWrapped("%s", Tx(Say::ActorBones, static_cast<int>(actorBones_.size())).c_str());
    ImGui::Indent();
    for (const std::string& bone : actorBones_)
        ImGui::TextUnformatted(bone.c_str());
    ImGui::Unindent();
}

} // namespace whiteout::flakes::tools

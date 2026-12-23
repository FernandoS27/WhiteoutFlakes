// The Materials panel's re-bake of a texture through another UV set
// (EDIT_MODE_UV_REDESIGN.md §12).

#include "ui/workspaces/materials/material_panel.h"

#include "app/storage_explorer_host.h"
#include "app/viewer_app.h"
#include "camera_project.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "edit/anim_sample.h"
#include "edit/drawn_file.h"
#include "edit/edit_session.h"
#include "edit/element_edits.h"
#include "edit/material_edits.h"
#include "edit/mesh_pick.h"
#include "edit/profile_edits.h"
#include "edit/uv_state.h"
#include "localization.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "texture_thumbnail_cache.h"
#include "ui/form_kit.h"
#include "ui/pick_lists.h"
#include "ui/services/element_overlay.h"
#include "ui/text_layout.h"
#include "ui/texture_view.h"
#include "ui/widgets.h"
#include "ui/workspace_layout.h"

#include <imgui.h>
#include <imgui_stdlib.h>
#include <whiteout/models/wem/materials/ops.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <utility>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

namespace {

using form_kit::T;

} // namespace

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

} // namespace whiteout::flakes

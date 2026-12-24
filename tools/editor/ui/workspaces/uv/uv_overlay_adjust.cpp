// The UV operators that stay adjustable after they ran, and the projector.

#include "ui/workspaces/uv/uv_overlay.h"

#include "app/viewer_app.h"
#include "catalog_rules.h"
#include "documents/playback_controller.h"
#include "edit/drawn_file.h"
#include "edit/edit_document.h"
#include "edit/uv_wheel_commands.h"
#include "localization.h"
#include "number_fields.h"
#include "renderer/core/mesh_overlay.h"
#include "renderer/render_service.h"
#include "ui/hotkeys.h"
#include "ui/services/element_overlay.h"
#include "ui/services/mesh_overlay.h"
#include "ui/ui_layout.h"
#include "ui/widgets.h"

#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/uv/flatten.h>
#include <whiteout/models/wem/geometry/uv/islands.h>

#include <algorithm>

namespace whiteout::flakes {

namespace {

namespace geom = ::whiteout::models::wem::geom;
namespace uv = ::whiteout::models::wem::geom::uv;
namespace wem = ::whiteout::models::wem;

} // namespace

UvOverlay::Command UvOverlay::AdjustCommand(Adjust kind, const edit::UvViewOptions& options) const {
    switch (kind) {
    case Adjust::Unwrap:
        return [](const edit::ElementScope& s) { return edit::Unwrap(s); };
    case Adjust::ReSolve:
        return [](const edit::ElementScope& s) { return edit::ReSolve(s); };
    case Adjust::Pack: {
        const wem::geom::uv::PackOptions pack = edit::PackOptionsOf(options);
        return [pack](const edit::ElementScope& s) { return edit::PackCmd(s, pack); };
    }
    case Adjust::Project: {
        const edit::UvProjectorRecipe recipe = adjustRecipe_;
        return [recipe](const edit::ElementScope& s) { return edit::ProjectRecipeCmd(s, recipe); };
    }
    case Adjust::Density: {
        const f32 texels = adjustTexels_;
        const u32 resolution = adjustResolution_;
        return [texels, resolution](const edit::ElementScope& s) {
            return edit::SetDensityCmd(s, texels, resolution);
        };
    }
    case Adjust::None:
        break;
    }
    return {};
}

void UvOverlay::RunAdjustable(Adjust kind) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || !Active() || kind == Adjust::None)
        return;
    static constexpr const char* kLabels[] = {"",         "uv.tool.unwrap",  "uv.tool.resolve",
                                              "uv.tool.pack", "uv.tool.project", "uv.tool.set_density"};
    // An open projector lands first, as its own entry, so the cursor read
    // here is the command's alone.
    session->Settle();
    const usize before = session->JournalCursor();
    const Command command = AdjustCommand(kind, session->UvView());
    // A projector's frame is its own faces': never the wheel's repeat over
    // another selection.
    if (kind == Adjust::Project)
        Run(command);
    else
        Run(command, i18n::tr(kLabels[static_cast<u32>(kind)]), kind == Adjust::Density);
    adjust_ = {};
    if (session->JournalCursor() != before)
        adjust_ = {kind, session->Generation(), session->JournalCursor()};
}

void UvOverlay::RunSetDensity(f32 texels, u32 resolution) {
    adjustTexels_ = texels;
    adjustResolution_ = resolution;
    RunAdjustable(Adjust::Density);
}

void UvOverlay::DrawAdjust(edit::EditSession& session) {
    if (adjust_.kind == Adjust::None)
        return;
    // Anything since -- an undo, another edit, an open projector -- and it is
    // no longer the last thing done.
    if (session.Generation() != adjust_.generation || session.JournalCursor() != adjust_.cursor ||
        session.HostToken() != nullptr) {
        adjust_ = {};
        return;
    }
    const ui::Rect view = ui::ViewportRectAboveTray(ctx_.app);
    const f32 pad = ImGui::GetStyle().FramePadding.x;
    // Over the status line, its notice row too, which it would hide; in the
    // middle of what the UV window leaves free, and over the window when that
    // is too narrow.
    const f32 status = ImGui::GetFrameHeightWithSpacing() * (notice_.empty() ? 1.0f : 2.0f) + pad * 2.0f;
    const auto [from, to] = window_.FreeBottom(view.min, view.max, status * 4.0f);
    const f32 x = to - from >= ImGui::GetFontSize() * 18.0f ? (from + to) * 0.5f : (view.min.x + view.max.x) * 0.5f;
    ImGui::SetNextWindowPos(ImVec2(x, view.max.y - pad * 1.5f - status), ImGuiCond_Always, ImVec2(0.5f, 1.0f));
    ImGui::SetNextWindowBgAlpha(0.8f);
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                        ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove;
    static constexpr const char* kNames[] = {"",         "uv.tool.unwrap",  "uv.tool.resolve",
                                             "uv.tool.pack", "uv.tool.project", "uv.tool.set_density"};
    edit::UvViewOptions& options = session.UvView();
    bool again = false;
    if (ImGui::Begin("##uvadjust", nullptr, kFlags)) {
        window_.DrawUnderCurrent();
        ImGui::TextDisabled("%s", i18n::tr("uv.adjust.title"));
        ImGui::SameLine();
        ImGui::TextUnformatted(i18n::tr(kNames[static_cast<u32>(adjust_.kind)]));
        if (adjust_.kind == Adjust::Project) {
            // The landing (Q3), as the caddy has it, and the cylinder's Cap;
            // the frame stays the one it closed with.
            edit::UvProjectorRecipe& recipe = adjustRecipe_;
            const bool world = recipe.size == edit::UvProjectSize::World;
            ImGui::SameLine();
            if (ImGui::RadioButton(i18n::tr("uv.projector.density"), !world) && world) {
                recipe.size = edit::UvProjectSize::ModelDensity;
                options.projectSize = 0;
                again = true;
            }
            ImGui::SameLine();
            if (ImGui::RadioButton(i18n::tr("uv.projector.world"), world) && !world) {
                recipe.size = edit::UvProjectSize::World;
                options.projectSize = 1;
                again = true;
            }
            if (world) {
                ImGui::SameLine();
                ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.0f);
                f32 units = recipe.world;
                if (ui::DragFloat("##uvadjustworld", &units, 1.0f, 1.0f, 100000.0f, "%.0f") && units > 0.0f) {
                    recipe.world = units;
                    options.projectWorld = units;
                }
                again = again || ImGui::IsItemDeactivatedAfterEdit();
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("%s", i18n::tr("uv.projector.world.tip"));
            }
            if (recipe.shape == wem::geom::uv::ProjectShape::Cylinder) {
                ImGui::SameLine();
                bool cap = recipe.cap;
                if (ImGui::Checkbox(i18n::tr("uv.projector.cap"), &cap)) {
                    recipe.cap = cap;
                    options.projectCap = cap;
                    again = true;
                }
            }
        } else if (adjust_.kind == Adjust::Density) {
            ImGui::SameLine();
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.0f);
            f32 texels = adjustTexels_;
            if (ui::DragFloat("##uvadjusttexels", &texels, 1.0f, 1.0f, 100000.0f, "%.0f") && texels > 0.0f)
                adjustTexels_ = texels;
            again = again || ImGui::IsItemDeactivatedAfterEdit();
            ImGui::SameLine();
            ImGui::TextUnformatted(i18n::tr("uv.adjust.texels"));
        } else if (adjust_.kind == Adjust::Pack) {
            ImGui::SameLine();
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 4.0f);
            int padding = static_cast<int>(options.padding);
            if (ui::DragInt(i18n::tr("uv.adjust.margin"), &padding, 0.2f, 0, 64))
                options.padding = static_cast<u32>(std::clamp(padding, 0, 64));
            again = again || ImGui::IsItemDeactivatedAfterEdit();
            ImGui::SameLine();
            again = ImGui::Checkbox(i18n::tr("uv.adjust.rotate"), &options.rotate) || again;
        } else {
            // How it flattened (U6): the two methods, one default.
            ImGui::SameLine();
            int method = options.unwrapMethod;
            again = ImGui::RadioButton(i18n::tr("uv.adjust.conformal"), &method, 0) || again;
            ImGui::SameLine();
            again = ImGui::RadioButton(i18n::tr("uv.adjust.min_stretch"), &method, 1) || again;
            options.unwrapMethod = static_cast<u8>(method);
        }
    }
    ImGui::End();
    if (again) {
        const Adjust kind = adjust_.kind;
        session.Undo();
        RunAdjustable(kind);
    }
}

void UvOverlay::OpenProjector(u32 arg) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || !Active())
        return;
    edit::UvViewOptions& options = session->UvView();
    options.lastProject = arg;
    const bool fromView = arg == edit::kProjectView;
    const auto shape = fromView ? wem::geom::uv::ProjectShape::Planar : static_cast<wem::geom::uv::ProjectShape>(arg);
    const edit::UvProjectAxis axis =
        fromView ? edit::UvProjectAxis::View : static_cast<edit::UvProjectAxis>(options.projectAxis);
    const edit::UvProjectView camera = ProjectView(*session);
    Run([&](const edit::ElementScope&) { return projector_.Open(*session, shape, axis, camera); });
}

bool UvOverlay::ProjectorOpen() const {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    return session && projector_.IsOpen(*session);
}

void UvOverlay::ApplyProjector() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    const edit::UvProjector* state = session ? projector_.State(*session) : nullptr;
    if (!state)
        return;
    // What Adjust last projects again: the frame and amounts it closed with.
    adjustRecipe_ = edit::RecipeOf(*state);
    const usize before = session->JournalCursor();
    // Through Run, so an overlap it made is said as a command's would be.
    Run([&](const edit::ElementScope&) {
        projector_.Apply(*session);
        return edit::UvRefusal{};
    });
    adjust_ = {};
    if (session->JournalCursor() != before)
        adjust_ = {Adjust::Project, session->Generation(), session->JournalCursor()};
}

void UvOverlay::CancelProjector() {
    if (edit::EditSession* session = ctx_.app.Edit().Session())
        projector_.Cancel(*session);
}

} // namespace whiteout::flakes

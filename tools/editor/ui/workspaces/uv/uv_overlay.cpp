#include "ui/hotkeys.h"
#include "ui/text_layout.h"
#include "ui/widgets.h"
#include "ui/workspaces/uv/uv_overlay.h"

#include "app/viewer_app.h"
#include "catalog_rules.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "edit/drawn_file.h"
#include "edit/edit_document.h"
#include "edit/element_pick.h"
#include "edit/select_combine.h"
#include "edit/uv_wheel_commands.h"
#include "imgui_palette.h"
#include "localization.h"
#include "ui/services/element_overlay.h"
#include "ui/services/mesh_overlay.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"

#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/uv/flatten.h>
#include <whiteout/models/wem/geometry/uv/islands.h>

#include "renderer/core/mesh_overlay.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_service.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string_view>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace geom = ::whiteout::models::wem::geom;
namespace uv = ::whiteout::models::wem::geom::uv;
namespace wem = ::whiteout::models::wem;

const wem::Mesh* ViewMesh(edit::EditSession& session, const edit::ElementScope& scope, u32 mesh) {
    const edit::PreparedMesh* view = scope.views.Of(mesh);
    if (!view)
        return nullptr;
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    return mesh < model.meshes.size() ? &view->View(model, mesh) : nullptr;
}

/// The element level a UV level publishes at: a UV vertex marks its vertex, a
/// UV edge its edge, a face or an island its polygons.
edit::MeshLevel PublishLevel(edit::UvLevel level) {
    switch (level) {
    case edit::UvLevel::Vertex:
        return edit::MeshLevel::Vertex;
    case edit::UvLevel::Edge:
        return edit::MeshLevel::Edge;
    case edit::UvLevel::Face:
    case edit::UvLevel::Island:
        return edit::MeshLevel::Polygon;
    }
    return edit::MeshLevel::Vertex;
}

/// @p elements (corners, UV edges or faces) as the mesh elements a level
/// publishes.
std::vector<u32> MeshElementsOf(const wem::Mesh& view, edit::UvLevel level, const std::vector<u32>& elements) {
    std::vector<u32> out;
    if (!view.hasConnectivity())
        return out;
    const geom::Topology& topology = view.topology();
    for (const u32 e : elements) {
        if (level == edit::UvLevel::Face || level == edit::UvLevel::Island) {
            out.push_back(e);
        } else if (e < topology.halfedgeCount()) {
            const geom::HalfedgeId h(e);
            out.push_back(level == edit::UvLevel::Vertex ? topology.from(h).value() : geom::Topology::edge(h).value());
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

} // namespace

UvOverlay::UvOverlay(UiContext& ctx, ElementOverlay& elements, MeshOverlay& meshes)
    : ctx_(ctx), elements_(elements), meshes_(meshes),
      projector_(
          ctx, [this](edit::EditSession& session) { return Scope(session); },
          [this](edit::EditSession& session, std::span<const edit::MeshGeometryEdit::Change> changes) {
              LiveWrite(session, changes);
          },
          [this](ImVec2 pointer) -> std::pair<u32, u32> {
              edit::EditSession* session = ctx_.app.Edit().Session();
              if (!session)
                  return {~0u, ~0u};
              const edit::ElementPick face =
                  edit::PickPolygon(elements_.UvTargets(*session), elements_.UvPickViewAt(pointer));
              return face.Hit() ? std::pair<u32, u32>{face.mesh, face.element} : std::pair<u32, u32>{~0u, ~0u};
          }) {}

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
                if (ImGui::DragFloat("##uvadjustworld", &units, 1.0f, 1.0f, 100000.0f, "%.0f") && units > 0.0f) {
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
            if (ImGui::DragFloat("##uvadjusttexels", &texels, 1.0f, 1.0f, 100000.0f, "%.0f") && texels > 0.0f)
                adjustTexels_ = texels;
            again = again || ImGui::IsItemDeactivatedAfterEdit();
            ImGui::SameLine();
            ImGui::TextUnformatted(i18n::tr("uv.adjust.texels"));
        } else if (adjust_.kind == Adjust::Pack) {
            ImGui::SameLine();
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 4.0f);
            int padding = static_cast<int>(options.padding);
            if (ImGui::DragInt(i18n::tr("uv.adjust.margin"), &padding, 0.2f, 0, 64))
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

bool UvOverlay::Active() const {
    ViewerApp& app = ctx_.app;
    const DocumentState& state = app.Documents().ActiveState();
    return state.mode == ViewerMode::Edit && state.workspace == Workspace::Uv && app.Edit().Session() &&
           app.Playback().FocusActor();
}

edit::ElementScope UvOverlay::Scope(edit::EditSession& session) {
    return elements_.UvScope(session);
}

std::vector<u8> UvOverlay::Pickable(edit::EditSession& session) const {
    return elements_.PickableAt(session);
}

bool UvOverlay::Run(const std::function<edit::UvRefusal(const edit::ElementScope&)>& command) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || !Active())
        return false;
    // The checks before, so an overlap or a ring the command makes is said
    // after it (R§14.5), where it happened.
    const edit::UvProblems before = edit::CachedProblems(Scope(*session));
    edit::UvRefusal said = command(Scope(*session));
    if (!said.Refused())
        said = edit::CheckNotice(Scope(*session), before);
    // Nothing is selected at the Mesh level because the UVs wait there, which
    // is what to say rather than to select something.
    if (said.Refused() && session->UvView().meshLevel &&
        std::string_view(said.key) == "edit.uv.refused.empty_selection")
        said.key = "edit.uv.refused.mesh_level";
    ClearNotice();
    noticeGeneration_ = session->Generation();
    if (!said.Refused())
        return true;
    // The sentence's arguments in the order English takes them -- the
    // numbers in turn, the name at each `%s` -- which every catalog keeps.
    const std::string_view english = i18n::English(said.key);
    const u32 numbers[] = {said.count, said.other};
    u32 next = 0;
    std::vector<i18n::FormatArg> args;
    for (usize at = english.find('%'); at != std::string_view::npos;
         at = english.find('%', at + 1)) {
        const usize n = i18n::ConversionLength(english, at);
        if (n == 0)
            continue;
        const char kind = english[at + n - 1];
        if (kind == 's')
            args.emplace_back(said.name.c_str());
        else if (kind != '%')
            args.emplace_back(next < 2 ? numbers[next++] : 0u);
        at += n - 1;
    }
    notice_ = hotkeys::Expand(i18n::FormatArgs(said.key, args).c_str());
    next_ = said.next;
    return false;
}

bool UvOverlay::Run(const Command& command, std::string label, bool needsSelection) {
    const bool ran = Run(command);
    repeat_ = {command, std::move(label), needsSelection};
    return ran;
}

void UvOverlay::RunLast() {
    if (!repeat_.command) {
        Run([](const edit::ElementScope&) { return edit::UvRefusal{"edit.repeat.nothing"}; });
        return;
    }
    // A copy: running it writes over the one kept.
    const Repeat again = repeat_;
    Run(again.command, again.label, again.needsSelection);
}

void UvOverlay::PreviewAngle() {
    angleFrame_ = ImGui::GetFrameCount();
}

edit::UvProjectView UvOverlay::ProjectView(edit::EditSession& session) const {
    edit::UvProjectView view;
    Vector3f ahead, up;
    if (elements_.CameraInDocument(session, ahead, up)) {
        view.look = ahead;
        view.up = up;
    }
    return view;
}

void UvOverlay::SetMeshLevel(bool on) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    edit::UvViewOptions& options = session->UvView();
    options.meshLevel = on;
    if (on)
        options.tool = edit::UvTool::Select;
}

bool UvOverlay::FrameSelection() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || !Active() || session->UvView().meshLevel)
        return false;
    const edit::ElementScope scope = Scope(*session);
    const edit::UvLevel level = session->UvView().level;
    std::vector<std::vector<u32>> selected(scope.offered.size());
    for (u32 m = 0; m < selected.size(); ++m) {
        const edit::UvSelection* picks = edit::ActiveUvPicks(*session).Find(m);
        const wem::Mesh* at = ViewMesh(*session, scope, m);
        if (picks && at && scope.offered[m])
            selected[m] = MeshElementsOf(*at, level, picks->At(level).Items());
    }
    return elements_.FrameElements(*session, PublishLevel(level), selected);
}

std::vector<u32> UvOverlay::MeshesInHand() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || !Active())
        return {};
    std::vector<u32> out;
    if (!session->UvView().meshLevel) {
        const edit::ElementScope scope = Scope(*session);
        const edit::UvLevel level = session->UvView().level;
        for (u32 m = 0; m < scope.offered.size(); ++m)
            if (const edit::UvSelection* picks = edit::ActiveUvPicks(*session).Find(m);
                picks && scope.offered[m] && !picks->At(level).Items().empty())
                out.push_back(m);
    }
    return out.empty() ? session->MeshPicks().Items() : out;
}

void UvOverlay::Select(edit::ElementCommand command) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || !Active())
        return;
    if (!session->UvView().meshLevel) {
        Run([command](const edit::ElementScope& s) { return edit::UvSelect(s, command); });
        return;
    }
    // Over the meshes a click could pick, as the Mesh workspace's list offers
    // them; the walks have nothing to walk between meshes.
    const std::vector<u8> pickable = Pickable(*session);
    edit::MeshSelection& picks = session->MeshPicks();
    std::vector<u32> meshes;
    for (u32 m = 0; m < pickable.size(); ++m)
        if (pickable[m] && (command == edit::ElementCommand::All || !picks.Contains(m)))
            meshes.push_back(m);
    if (command == edit::ElementCommand::All || command == edit::ElementCommand::Invert)
        picks.SetAll(meshes);
    else if (command == edit::ElementCommand::None)
        picks.Clear();
}

void UvOverlay::HoverMesh(u32 mesh) {
    meshes_.SetListHover(mesh);
}

u32 UvOverlay::ViewMeshHover() const {
    return meshes_.Hovered();
}

bool UvOverlay::EdgeUnder(ImVec2 pointer) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || !Active())
        return false;
    return edit::PickEdge(elements_.UvTargets(*session), elements_.UvPickViewAt(pointer), false).Hit();
}

bool UvOverlay::SelectPathTo(ImVec2 pointer) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || !Active())
        return false;
    u32 mesh = ~0u;
    std::vector<u32> sides;
    if (!PathTo(*session, Scope(*session), pointer, mesh, sides))
        return false;
    edit::UvSelections& picks = session->UvPicksToChange();
    picks.Of(mesh).edges.AddAll(sides);
    picks.primaryMesh = mesh;
    picks.primaryElement = sides.back();
    return true;
}

std::string UvOverlay::NextLabel() const {
    switch (next_.kind) {
    case edit::UvNextKind::Select:
        return hotkeys::Expand(i18n::tr("uv.next.select"));
    case edit::UvNextKind::Unlock:
        return hotkeys::Expand(i18n::tr("uv.next.unlock"));
    case edit::UvNextKind::Unwrap:
        return hotkeys::Expand(i18n::tr("uv.next.unwrap"));
    case edit::UvNextKind::CutRing:
        return hotkeys::Expand(i18n::tr("uv.next.cut_ring"));
    case edit::UvNextKind::Pack:
        return hotkeys::Expand(i18n::tr("uv.next.pack"));
    case edit::UvNextKind::None:
        break;
    }
    return {};
}

void UvOverlay::RunNext() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || !Active() || !next_.Has())
        return;
    // Copied: the command it runs replaces the notice. What the notice names
    // is selected, and the button runs on that, never on whatever else was.
    const edit::UvNext next = next_;
    const edit::UvViewOptions& options = session->UvView();
    edit::SelectNext(Scope(*session), next);
    switch (next.kind) {
    case edit::UvNextKind::Unlock:
        Run([](const edit::ElementScope& s) { return edit::LockCmd(s); });
        break;
    case edit::UvNextKind::Unwrap:
        // What Live left is a slit to open where it lies: a re-solve.
        Run([](const edit::ElementScope& s) { return edit::ReSolve(s); });
        break;
    case edit::UvNextKind::Pack: {
        const wem::geom::uv::PackOptions pack = edit::PackOptionsOf(options);
        Run([pack](const edit::ElementScope& s) { return edit::PackCmd(s, pack, edit::UvPackScope::Selection); });
        break;
    }
    case edit::UvNextKind::CutRing:
        Run([](const edit::ElementScope& s) { return edit::CutRingCmd(s); });
        break;
    case edit::UvNextKind::Select:
    case edit::UvNextKind::None:
        ClearNotice();
        break;
    }
}

void UvOverlay::DrawNoticeRow() {
    if (notice_.empty())
        return;
    ui::WrappedTextColored(ui::ChromeInk(ImVec4(0.95f, 0.6f, 0.35f, 1.0f)), notice_.c_str());
    if (next_.Has()) {
        if (ImGui::SmallButton(NextLabel().c_str()))
            RunNext();
    }
}

void UvOverlay::StandDown() {
    blockFrame_ = false;
    // Leaving the workspace settles the projector, as it settles any gesture.
    projector_.StandDown(ctx_.app.Edit().Session());
    if (!active_)
        return;
    active_ = false;
    marksKey_.clear();
    hover_ = {};
    dragMesh_ = ~0u;
    dragEdges_.clear();
    dragging_ = false;
    drag_.Cancel();
    wantsMouse_ = false;
    hoverMesh_ = ~0u;
    hoverElements_.clear();
    hoverAt_ = ImVec2(-1.0f, -1.0f);
    windowHover_ = {};
    pathMesh_ = ~0u;
    pathSides_.clear();
}

void UvOverlay::Build() {
    const bool blocked = blockFrame_;
    blockFrame_ = false;
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!Active() || !session) {
        StandDown();
        return;
    }
    const bool entering = !active_;
    active_ = true;
    // Retired by any change it did not come from: an undo, another edit.
    if (!notice_.empty() && session->Generation() != noticeGeneration_)
        ClearNotice();
    const edit::ElementScope scope = Scope(*session);
    if (entering)
        edit::SeedUvSelection(scope);
    // The projector's gizmo and caddy come before the selection's clicks, and
    // stand back as they do: over a panel or the window, or orbiting with Alt.
    const ImGuiIO& io = ImGui::GetIO();
    const bool projecting =
        projector_.Build(*session, ProjectView(*session), blocked || io.WantCaptureMouse || io.KeyAlt, window_);
    if (projector_.TakeApply())
        ApplyProjector();
    Interact(*session, scope, blocked || projecting);
    Publish(*session, scope);
    DrawStatus(*session);
    DrawAdjust(*session);
    // The window says where it is again next frame, if it is still up.
    window_ = {};
}

void UvOverlay::LiveWrite(edit::EditSession& session, const edit::UvTransformGesture& gesture) {
    LiveWrite(session, gesture.edit.changes);
}

void UvOverlay::LiveWrite(edit::EditSession& session, std::span<const edit::MeshGeometryEdit::Change> changes) {
    ViewerApp& app = ctx_.app;
    const renderer::model::Actor* actor = app.Playback().FocusActor();
    const edit::ElementViews* views = session.ElementCache().Get<edit::ElementViews>();
    const DocumentState& state = app.Documents().ActiveState();
    if (!actor || !views || !state.drawn->Live(edit::LiveKind::Geometry))
        return;
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    // The second slot carries the active set when it is past 0, else set 1.
    const u32 second = session.UvView().set >= 1 ? session.UvView().set : 1u;
    // Through a map of the actor on screen only: a mesh the drag welded has
    // none until the rebuild its weld asked for lands (S6), a frame later --
    // and the maps made before the weld read the old numbering until then.
    for (const edit::MeshGeometryEdit::Change& change : changes) {
        if (!change.before)
            continue;
        const u32 mesh = change.mesh;
        if (mesh >= views->drawn.size() || mesh >= model.meshes.size() ||
            mesh >= state.drawn->ElementsTopology().size() ||
            state.drawn->ElementsTopology()[mesh] != session.TopologyNumbering(mesh))
            continue;
        for (const edit::DrawnMap& map : views->drawn[mesh]) {
            if (map.geoset >= state.drawn->Elements().size())
                continue;
            state.drawn->WriteGeometry(app.Service(), actor->handle, map.geoset, model.meshes[mesh], second);
        }
    }
}

void UvOverlay::Interact(edit::EditSession& session, const edit::ElementScope& scope, bool blocked) {
    const ImGuiIO& io = ImGui::GetIO();
    if (!notice_.empty() && !io.WantCaptureKeyboard && hotkeys::Pressed(hotkeys::Hotkey::Cancel))
        ClearNotice();
    // The Mesh level's click picks meshes, and that is the Mesh overlay's.
    if (session.UvView().meshLevel) {
        wantsMouse_ = false;
        dragging_ = false;
        drag_.Cancel();
        hover_ = {};
        hoverMesh_ = ~0u;
        hoverElements_.clear();
        hoverAt_ = ImVec2(-1.0f, -1.0f);
        pathMesh_ = ~0u;
        pathSides_.clear();
        return;
    }
    // Alt is the camera's; a panel or the UV window over the pointer has it.
    const bool free = !blocked && !io.WantCaptureMouse && !io.KeyAlt;
    wantsMouse_ = free || drag_.Pressing();
    if (!free && !drag_.Pressing()) {
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
            dragging_ = false;
        hover_ = {};
        hoverMesh_ = ~0u;
        hoverElements_.clear();
        hoverAt_ = ImVec2(-1.0f, -1.0f);
        return;
    }
    const ImVec2 pointer = io.MousePos;
    const bool pressed = free && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
    const bool released = ImGui::IsMouseReleased(ImGuiMouseButton_Left);
    const bool doubleClick = free && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
    if (session.UvView().tool == edit::UvTool::CutBrush) {
        SeamAt(session, scope, pointer, pressed, released, doubleClick);
        return;
    }
    if (PathAt(session, scope, pointer))
        return;
    // The Select tool: the Mesh levels' click, double-click, marquee and
    // lasso (R§6.4), at the level Auto picks or the one held.
    if (doubleClick) {
        drag_.Cancel();
        SelectAt(session, scope, pointer, true);
        return;
    }
    if (pressed)
        drag_.Press(pointer);
    if (!drag_.Pressing()) {
        HoverAt(session, scope, pointer);
        return;
    }
    const ui::DragSelect::Step step = drag_.Track(pointer, ImGui::IsMouseDown(ImGuiMouseButton_Left),
                                                  session.ElementToolState().lasso, ImGui::GetBackgroundDrawList());
    if (step == ui::DragSelect::Step::Click)
        SelectAt(session, scope, pointer, false);
    else if (step == ui::DragSelect::Step::Drag)
        SelectIn(session, scope, drag_.Polygon(), pointer);
}

bool UvOverlay::EdgeInReach(std::span<const edit::PickTarget> targets, const edit::PickView& view,
                            std::span<const edit::UvViewMesh> meshes) {
    const edit::ElementPick edge = edit::PickEdge(targets, view, false);
    return edge.Hit() && edge.pixels <= edit::ViewAutoEdgeReach(targets, view, meshes, edit::kUvAutoEdgePixels);
}

std::vector<edit::UvViewMesh> UvOverlay::ViewMeshes(edit::EditSession& session, const edit::ElementScope& scope) {
    const std::vector<u32> meshes = edit::UvMeshes(scope);
    // Every target made first: the cache grows as it is asked, and a pointer
    // taken before it grew would not survive it.
    for (const u32 m : meshes)
        edit::CachedUvTarget(scope, m);
    std::vector<edit::UvViewMesh> out(scope.offered.size());
    for (const u32 m : meshes) {
        const edit::PreparedMesh* prepared = scope.views.Of(m);
        if (prepared)
            out[m] = {ViewMesh(session, scope, m), &prepared->points, edit::CachedUvTarget(scope, m)};
    }
    return out;
}

void UvOverlay::SelectAt(edit::EditSession& session, const edit::ElementScope& scope, ImVec2 pointer,
                         bool doubleClick) {
    const std::vector<edit::PickTarget> targets = elements_.UvTargets(session);
    const edit::PickView view = elements_.UvPickViewAt(pointer);
    const ImGuiIO& io = ImGui::GetIO();
    edit::UvViewOptions& options = session.UvView();
    // Auto (R§14.4): an edge within reach wins, else the face; a modifier keeps
    // the kind already selected.
    const bool modifier = io.KeyCtrl || io.KeyShift;
    const std::vector<edit::UvViewMesh> meshes = ViewMeshes(session, scope);
    const bool edgeInReach = options.autoLevel && !modifier && EdgeInReach(targets, view, meshes);
    const edit::UvLevel level = edit::ClickLevel(options.level, options.autoLevel, modifier, edgeInReach);
    edit::UvPickResult pick = edit::PickUvInView(targets, view, meshes, level, doubleClick);
    const bool way = !doubleClick && AddWay(scope, level, pick, view.direction * -1.0f);
    Take(session, level, pick, way, doubleClick);
}

bool UvOverlay::AddWay(const edit::ElementScope& scope, edit::UvLevel level, edit::UvPickResult& pick,
                       const Vector3f& visible) {
    const ImGuiIO& io = ImGui::GetIO();
    if (!io.KeyShift || io.KeyCtrl || pick.empty())
        return false;
    const u32 serial = scope.session.SelectionSerial();
    const u32 generation = scope.session.Generation();
    if (way_.level != level || way_.mesh != pick.mesh || way_.to != pick.primary || way_.serial != serial ||
        way_.generation != generation || !(way_.visible == visible))
        way_ = {level, pick.mesh, pick.primary, serial, generation, visible,
                edit::UvPathTo(scope, level, pick.mesh, pick.primary, visible)};
    if (way_.elements.empty())
        return false;
    pick.elements.insert(pick.elements.end(), way_.elements.begin(), way_.elements.end());
    std::sort(pick.elements.begin(), pick.elements.end());
    pick.elements.erase(std::unique(pick.elements.begin(), pick.elements.end()), pick.elements.end());
    return true;
}

void UvOverlay::Take(edit::EditSession& session, edit::UvLevel level, const edit::UvPickResult& pick, bool way,
                     bool doubleClick) {
    const ImGuiIO& io = ImGui::GetIO();
    const edit::SelectCombine combine =
        edit::CombineOf(io.KeyCtrl, io.KeyShift, doubleClick ? edit::SelectGesture::DoubleClick : edit::SelectGesture::Click);
    const bool back = doubleClick && io.KeyShift && shiftPath_.Current(session.SelectionSerial());
    edit::UvSelections& picks = session.UvPicksToChange();
    // A double-click's first click was a click: the way that one took goes back.
    if (back)
        picks.Of(shiftPath_.mesh).At(level) = std::move(shiftPath_.before);
    shiftPath_ = {};
    if (pick.empty()) {
        // Empty space: the selection goes, and the notice with it.
        if (combine == edit::SelectCombine::Replace) {
            picks.ClearAt(session.UvView().level);
            ClearNotice();
        }
        return;
    }
    session.UvView().level = level;
    if (combine == edit::SelectCombine::Replace)
        picks.ClearAt(level);
    edit::IndexSelection& held = picks.Of(pick.mesh).At(level);
    edit::IndexSelection before = held;
    edit::CombineInto(held, edit::PerMeshCombine(combine), pick.elements);
    picks.primaryMesh = pick.mesh;
    picks.primaryElement = pick.primary;
    if (way)
        shiftPath_ = {pick.mesh, session.SelectionSerial(), std::move(before)};
}

std::vector<u32> UvOverlay::CutPathTo(const edit::ElementScope& scope, u32 mesh, u32 edge,
                                      const Vector3f& visible) const {
    if (lastMesh_ == mesh && lastEdge_ != ~0u)
        return edit::PreviewPath(scope, mesh, lastEdge_, edge, visible);
    return {edge};
}

void UvOverlay::SelectIn(edit::EditSession& session, const edit::ElementScope& scope, std::span<const ImVec2> polygon,
                         ImVec2 pointer) {
    const ImGuiIO& io = ImGui::GetIO();
    edit::UvViewOptions& options = session.UvView();
    // Auto's drag is a marquee of faces; with a modifier, of the kind selected.
    const bool modifier = io.KeyCtrl || io.KeyShift;
    const edit::UvLevel level = options.autoLevel && !modifier ? edit::UvLevel::Face : options.level;
    const std::vector<edit::UvPickResult> regions =
        edit::PickUvInViewPolygon(elements_.UvTargets(session), elements_.UvPickViewAt(pointer),
                                  ViewMeshes(session, scope), level, elements_.UvNdc(polygon));
    const edit::SelectCombine combine = edit::CombineOf(io.KeyCtrl, io.KeyShift, edit::SelectGesture::Drag);
    edit::UvSelections& picks = session.UvPicksToChange();
    options.level = level;
    if (combine == edit::SelectCombine::Replace)
        picks.ClearAt(level);
    for (const edit::UvPickResult& region : regions) {
        edit::CombineInto(picks.Of(region.mesh).At(level), edit::PerMeshCombine(combine), region.elements);
        picks.primaryMesh = region.mesh;
        picks.primaryElement = region.primary;
    }
}

void UvOverlay::HoverAt(edit::EditSession& session, const edit::ElementScope& scope, ImVec2 pointer) {
    const ImGuiIO& io = ImGui::GetIO();
    const bool modifier = io.KeyCtrl || io.KeyShift;
    const i32 modifiers = (io.KeyCtrl ? 1 : 0) | (io.KeyShift ? 2 : 0);
    const u32 serial = session.SelectionSerial() * 2654435761u ^ session.Generation();
    if (pointer.x == hoverAt_.x && pointer.y == hoverAt_.y && serial == hoverSerial_ && modifiers == hoverKeys_)
        return;
    hoverAt_ = pointer;
    hoverSerial_ = serial;
    hoverKeys_ = modifiers;
    const std::vector<edit::PickTarget> targets = elements_.UvTargets(session);
    const edit::PickView view = elements_.UvPickViewAt(pointer);
    const edit::UvViewOptions& options = session.UvView();
    const std::vector<edit::UvViewMesh> meshes = ViewMeshes(session, scope);
    const bool edgeInReach = options.autoLevel && !modifier && EdgeInReach(targets, view, meshes);
    hoverLevel_ = edit::ClickLevel(options.level, options.autoLevel, modifier, edgeInReach);
    edit::UvPickResult pick = edit::PickUvInView(targets, view, meshes, hoverLevel_, false);
    // With Shift, the way a click would take there lights with it.
    AddWay(scope, hoverLevel_, pick, view.direction * -1.0f);
    hoverMesh_ = pick.empty() ? ~0u : pick.mesh;
    hoverPrimary_ = pick.primary;
    hoverElements_ = std::move(pick.elements);
}

bool UvOverlay::PathAt(edit::EditSession& session, const edit::ElementScope& scope, ImVec2 pointer) {
    const ImGuiIO& io = ImGui::GetIO();
    const bool held = !io.WantCaptureKeyboard && hotkeys::Down(hotkeys::Hotkey::UvPath);
    if (!held && pathMesh_ == ~0u)
        return false;
    edit::UvSelections& picks = session.UvPicksToChange();
    if (!held) {
        // Let go: the path joins the selection.
        if (!pathSides_.empty()) {
            picks.Of(pathMesh_).edges.AddAll(pathSides_);
            picks.primaryMesh = pathMesh_;
            picks.primaryElement = pathSides_.back();
        }
        pathMesh_ = ~0u;
        pathSides_.clear();
        return true;
    }
    pathMesh_ = ~0u;
    pathSides_.clear();
    PathTo(session, scope, pointer, pathMesh_, pathSides_);
    return true;
}

bool UvOverlay::PathTo(edit::EditSession& session, const edit::ElementScope& scope, ImVec2 pointer, u32& mesh,
                       std::vector<u32>& sides) {
    // From the primary edge, which needs an edge selected, to the one under
    // the pointer, round the back of what the camera looks at (D§5.2).
    const edit::UvSelections& picks = session.UvPicks();
    if (session.UvView().level != edit::UvLevel::Edge || picks.primaryMesh == wem::kInvalidIndex ||
        picks.primaryElement == wem::kInvalidIndex)
        return false;
    const u32 from = picks.primaryMesh;
    const edit::UvPickTarget* target = edit::CachedUvTarget(scope, from);
    const wem::Mesh* at = ViewMesh(session, scope, from);
    const edit::PickView view = elements_.UvPickViewAt(pointer);
    const edit::ElementPick edge = edit::PickEdge(elements_.UvTargets(session), view, false);
    if (!target || !at || !at->hasConnectivity() || !edge.Hit() || edge.mesh != from ||
        picks.primaryElement >= at->topology().halfedgeCount())
        return false;
    const u32 start = geom::Topology::edge(geom::HalfedgeId(picks.primaryElement)).value();
    const std::vector<u32> path = edit::PreviewPath(scope, from, start, edge.element, view.direction * -1.0f);
    if (path.empty())
        return false;
    mesh = from;
    sides = edit::UvSidesOfEdges(*at, target->islands, path);
    return !sides.empty();
}

void UvOverlay::SeamAt(edit::EditSession& session, const edit::ElementScope& scope, ImVec2 pointer, bool pressed,
                       bool released, bool doubleClick) {
    const ImGuiIO& io = ImGui::GetIO();
    const std::vector<edit::PickTarget> targets = elements_.UvTargets(session);
    const edit::PickView view = elements_.UvPickViewAt(pointer);
    const edit::ElementPick edge = edit::PickEdge(targets, view, false);
    // Ctrl clears instead of marks, with every gesture (§5.1).
    const bool mark = !io.KeyCtrl;

    // The hover: what a click would mark.
    hover_ = {};
    if (edge.Hit()) {
        hover_.mesh = edge.mesh;
        hover_.edge = edge.element;
        // A path goes round the back of what the camera looks at (§5.2).
        hover_.edges = io.KeyShift ? CutPathTo(scope, edge.mesh, edge.element, view.direction * -1.0f)
                                   : std::vector<u32>{edge.element};
    }

    if (doubleClick && edge.Hit()) {
        const std::vector<u32> loop = edit::LoopOf(scope, edge.mesh, edge.element);
        Run([&](const edit::ElementScope& s) { return edit::MarkEdges(s, edge.mesh, loop, mark); });
        lastMesh_ = edge.mesh;
        lastEdge_ = edge.element;
        dragEdges_.clear();
        dragging_ = false;
        return;
    }
    if (pressed) {
        dragging_ = true;
        dragMesh_ = edge.Hit() ? edge.mesh : ~0u;
        dragEdges_.clear();
        if (edge.Hit())
            dragEdges_ = hover_.edges;
    }
    // A drag marks every edge the pointer crosses, on one mesh.
    if (dragging_ && ImGui::IsMouseDown(ImGuiMouseButton_Left) && edge.Hit() && !io.KeyShift) {
        if (dragMesh_ == ~0u)
            dragMesh_ = edge.mesh;
        if (edge.mesh == dragMesh_ && std::find(dragEdges_.begin(), dragEdges_.end(), edge.element) == dragEdges_.end())
            dragEdges_.push_back(edge.element);
    }
    if (released && dragging_) {
        dragging_ = false;
        if (dragMesh_ != ~0u && !dragEdges_.empty()) {
            const u32 mesh = dragMesh_;
            std::vector<u32> edges = dragEdges_;
            std::sort(edges.begin(), edges.end());
            edges.erase(std::unique(edges.begin(), edges.end()), edges.end());
            Run([&](const edit::ElementScope& s) { return edit::MarkEdges(s, mesh, edges, mark); });
            lastMesh_ = mesh;
            lastEdge_ = dragEdges_.back();
        }
        dragMesh_ = ~0u;
        dragEdges_.clear();
    }
}

void UvOverlay::Publish(edit::EditSession& session, const edit::ElementScope& scope) {
    const bool seam = session.UvView().tool == edit::UvTool::CutBrush;
    // The Mesh level's cage has no dots: the Face level's picture, with no
    // selection in it.
    const edit::UvLevel level = seam                          ? edit::UvLevel::Edge
                                : session.UvView().meshLevel ? edit::UvLevel::Face
                                                             : session.UvView().level;
    const u32 meshCount = static_cast<u32>(scope.offered.size());
    const edit::UvViewOptions& options = session.UvView();
    // Not while the viewport bar's eye is off: the heat is an overlay.
    const bool stretched = options.stretch && ctx_.app.OverlaysShown();

    // The cuts, the marks and the stretched faces, made again only when what
    // they are made from moves: the mesh's view, the set, the session, the
    // stretch toggle and its threshold.
    marksKey_.resize(meshCount, ~0ull);
    cuts_.resize(meshCount);
    marks_.resize(meshCount);
    flagged_.resize(meshCount);
    for (u32 m = 0; m < meshCount; ++m) {
        const edit::PreparedMesh* prepared = scope.views.Of(m);
        const wem::Mesh* at = ViewMesh(session, scope, m);
        // The target's serial too: an open projector re-cuts it with no
        // session change to say so.
        const edit::UvPickTarget* target = prepared && at && scope.offered[m] ? edit::CachedUvTarget(scope, m) : nullptr;
        u64 key = ~0ull;
        if (target) {
            key = (static_cast<u64>(prepared->key.topology) << 40) ^ (static_cast<u64>(prepared->key.positions) << 20) ^
                  (static_cast<u64>(session.Generation()) << 4) ^ static_cast<u64>(options.set) ^
                  (stretched ? (static_cast<u64>(options.stretchThreshold * 1000.0f) << 52) : 0ull) ^
                  (target->serial * 0x9E3779B97F4A7C15ull);
        }
        if (key == marksKey_[m])
            continue;
        marksKey_[m] = key;
        ++marksSerial_;
        cuts_[m].clear();
        marks_[m].clear();
        flagged_[m].clear();
        if (!target || !at->hasConnectivity())
            continue;
        // A mark no solve has opened is sent as a mark alone, which draws
        // dashed; one that cuts is a seam (U4).
        for (u32 e = 0; e < target->meshEdges.size(); ++e) {
            const u8 state = target->meshEdges[e];
            if ((state & edit::UvPickTarget::kEdgeCut) && !(state & edit::UvPickTarget::kEdgePending))
                cuts_[m].push_back(e);
            if ((state & edit::UvPickTarget::kEdgeMarked) && !(state & edit::UvPickTarget::kEdgeBorder))
                marks_[m].push_back(e);
        }
        if (stretched) {
            const std::vector<f32> stretch = uv::FaceStretch(*at, target->islands, options.set);
            for (u32 f = 0; f < stretch.size(); ++f)
                if (stretch[f] > options.stretchThreshold)
                    flagged_[m].push_back(f);
        }
    }
    std::vector<std::vector<u32>> selected(meshCount);
    for (u32 m = 0; m < meshCount; ++m) {
        const edit::UvSelection* picks = edit::ActiveUvPicks(session).Find(m);
        const wem::Mesh* at = ViewMesh(session, scope, m);
        if (picks && at)
            selected[m] = MeshElementsOf(*at, level, picks->At(level).Items());
    }
    // The hover, drawn before the button goes down: the Cut brush's edges,
    // `J`'s path, or what Auto would take -- an edge or a face, whichever the
    // level shows.
    u32 hoverMesh = ~0u;
    std::vector<u32> hover;
    edit::UvLevel hoverLevel = level;
    if (seam) {
        if (hover_.mesh != ~0u) {
            hoverMesh = hover_.mesh;
            hover = dragging_ && !dragEdges_.empty() ? dragEdges_ : hover_.edges;
        }
    } else if (pathMesh_ != ~0u) {
        if (const wem::Mesh* at = ViewMesh(session, scope, pathMesh_)) {
            hoverMesh = pathMesh_;
            hoverLevel = edit::UvLevel::Edge;
            hover = MeshElementsOf(*at, hoverLevel, pathSides_);
        }
    } else if (hoverMesh_ != ~0u && !drag_.Pressing()) {
        if (const wem::Mesh* at = ViewMesh(session, scope, hoverMesh_)) {
            hoverMesh = hoverMesh_;
            hoverLevel = hoverLevel_;
            hover = MeshElementsOf(*at, hoverLevel, hoverElements_);
        }
    }
    // Nothing hovered here: the island the window's pointer is over (R§6.3).
    const SharedHover shared = windowHover_;
    windowHover_ = {};
    if (hoverMesh == ~0u && shared.mesh != ~0u) {
        if (const edit::UvPickTarget* target = edit::CachedUvTarget(scope, shared.mesh)) {
            const u32 island = target->islands.islandOf(shared.face);
            if (island != wem::kInvalidIndex) {
                hoverMesh = shared.mesh;
                hoverLevel = edit::UvLevel::Face;
                const std::vector<u32> ring =
                    shared.stack ? edit::UvTwinRing(*target, edit::UvLevel::Island, shared.face) : std::vector<u32>{shared.face};
                for (const u32 face : ring)
                    for (const u32 f : target->islands.facesOf(target->islands.islandOf(face)))
                        hover.push_back(f);
            }
        }
    }
    // While By angle's amount is held, what it would cut beside what is cut.
    if (angleFrame_ >= ImGui::GetFrameCount() - 1) {
        const u32 made = (session.Generation() * 2654435761u) ^ (session.SelectionSerial() * 40503u) ^
                         (static_cast<u32>(std::lround(options.seamAngle)) << 8) ^ (options.mirror ? 1u : 0u) ^
                         (static_cast<u32>(options.level) << 2);
        if (made != previewKey_ || !previewMade_) {
            previewKey_ = made;
            previewMade_ = edit::PreviewSeamsByAngle(scope, std::round(options.seamAngle), previewSeams_);
            ++marksSerial_;
        }
    } else if (previewMade_) {
        previewMade_ = false;
        previewSeams_.clear();
        ++marksSerial_;
    }
    ElementOverlay::UvMarks decor{cuts_, marks_, flagged_};
    for (u32 m = 0; m < previewSeams_.size() && m < decor.cuts.size(); ++m) {
        std::vector<u32>& cuts = decor.cuts[m];
        cuts.insert(cuts.end(), previewSeams_[m].begin(), previewSeams_[m].end());
        std::sort(cuts.begin(), cuts.end());
        cuts.erase(std::unique(cuts.begin(), cuts.end()), cuts.end());
    }
    // Either serial moving sends everything again.
    const u32 serial = session.SelectionSerial() * 2654435761u ^ marksSerial_;
    elements_.PublishUv(session, PublishLevel(level), selected, decor, serial, hoverMesh, hover,
                        PublishLevel(hoverLevel));
}

UvOverlay::SharedHover UvOverlay::ViewHover(edit::EditSession& session) {
    SharedHover out;
    if (!active_)
        return out;
    const edit::ElementScope scope = Scope(session);
    // The Cut brush's edge, else what a click would take.
    const u32 mesh = hover_.mesh != ~0u ? hover_.mesh : hoverMesh_;
    const wem::Mesh* at = mesh != ~0u ? ViewMesh(session, scope, mesh) : nullptr;
    if (!at || !at->hasConnectivity())
        return out;
    const geom::Topology& topology = at->topology();
    const auto faceOfSide = [&](geom::HalfedgeId h) {
        if (!topology.face(h).valid())
            h = topology.opposite(h);
        return topology.face(h).valid() ? topology.face(h).value() : ~0u;
    };
    u32 face = ~0u;
    if (hover_.mesh != ~0u && hover_.edge < topology.edgeCount())
        face = faceOfSide(geom::Topology::halfedge(geom::EdgeId(hover_.edge), 0));
    else if (!hoverElements_.empty() && (hoverLevel_ == edit::UvLevel::Face || hoverLevel_ == edit::UvLevel::Island))
        face = hoverPrimary_;
    else if (!hoverElements_.empty() && hoverPrimary_ < topology.halfedgeCount())
        face = faceOfSide(geom::HalfedgeId(hoverPrimary_));
    if (face != ~0u)
        out = {mesh, face};
    return out;
}

void UvOverlay::DrawStatus(edit::EditSession& session) {
    // At the view's bottom left, where Skin's hint sits (R§6.3): a window,
    // not a line of text, because the notice's button is clicked. Over the
    // tray, which it would otherwise cover.
    const ui::Rect view = ui::ViewportRectAboveTray(ctx_.app);
    const f32 pad = ImGui::GetStyle().FramePadding.x;
    // Beside the UV window, on whichever side has more room, and wrapped short
    // of it or of the view's edge; a stretch too narrow to read is left to the
    // window's own line, which says the same.
    const f32 height = ImGui::GetFrameHeightWithSpacing() * 2.0f + pad * 2.0f;
    const auto [from, to] = window_.FreeBottom(view.min, view.max, height);
    const f32 room = to - from - pad * 6.0f;
    if (room < ImGui::GetFontSize() * 14.0f)
        return;
    ImGui::SetNextWindowPos(ImVec2(from + pad * 2.0f, view.max.y - pad * 1.5f), ImGuiCond_Always, ImVec2(0.0f, 1.0f));
    ImGui::SetNextWindowBgAlpha(ui::kViewPlateAlpha);
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                        ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove;
    if (ImGui::Begin("##uvstatus", nullptr, kFlags))
        StatusRow(session, room);
    ImGui::End();
}

void UvOverlay::StatusRow(edit::EditSession& session, f32 wrap, const char* gizmoKind, const char* gizmoHint) {
    const edit::UvViewOptions& options = session.UvView();
    const char* kind = nullptr;
    const char* hint = nullptr;
    if (options.tool == edit::UvTool::CutBrush) {
        kind = i18n::tr("uv.tool.cut_brush");
        hint = i18n::tr("uv.status.hint.cut");
    } else if (options.meshLevel) {
        kind = i18n::tr("uv.level.mesh");
        hint = i18n::tr("uv.status.hint.mesh");
    } else if (pathMesh_ != ~0u || (hotkeys::Down(hotkeys::Hotkey::UvPath) && !ImGui::GetIO().WantCaptureKeyboard)) {
        kind = i18n::tr("uv.level.edge");
        hint = i18n::tr("uv.status.hint.path");
    } else if (options.autoLevel) {
        const bool edges = options.level == edit::UvLevel::Edge;
        kind = i18n::tr(edges ? "uv.status.auto.edges" : "uv.status.auto.faces");
        hint = i18n::tr("uv.status.hint.auto");
    } else {
        static constexpr const char* kKinds[] = {"uv.level.vertex", "uv.level.edge", "uv.level.face", "uv.level.island"};
        static constexpr const char* kHints[] = {"uv.status.hint.vertex", "uv.status.hint.edge", "uv.status.hint.face",
                                                 "uv.status.hint.island"};
        kind = i18n::tr(kKinds[static_cast<u32>(options.level)]);
        hint = i18n::tr(kHints[static_cast<u32>(options.level)]);
    }
    if (gizmoKind && gizmoHint) {
        kind = gizmoKind;
        hint = gizmoHint;
    }
    // At wrap pixels from here, or not wrapped.
    const f32 wrapX = wrap > 0.0f ? ImGui::GetCursorPosX() + wrap : -1.0f;
    ui::WrappedText(kind, wrapX);
    ImGui::SameLine();
    ui::WrappedTextDisabled(hotkeys::Expand(hint).c_str(), wrapX);
    if (!notice_.empty()) {
        ui::WrappedTextColored(ui::ChromeInk(ImVec4(0.95f, 0.6f, 0.35f, 1.0f)), notice_.c_str(),
                               wrapX);
        if (next_.Has()) {
            ImGui::SameLine();
            if (ImGui::SmallButton(NextLabel().c_str()))
                RunNext();
        }
    }
}

} // namespace whiteout::flakes

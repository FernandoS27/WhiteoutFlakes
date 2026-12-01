#include "ui/workspaces/workshop/extents/extents_overlay.h"

#include "app/viewer_app.h"
#include "camera_project.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "documents/workshop_state.h"
#include "edit/anim_clip_read.h"
#include "edit/drawn_file.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/edit_space.h"
#include "edit/extent_edits.h"
#include "edit/extents_tool.h"
#include "imgui_theme.h"
#include "localization.h"
#include "renderer/core/mesh_overlay.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "ui/ui_context.h"

#include <imgui.h>

#include <cmath>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace model = renderer::model;
namespace wem = ::whiteout::models::wem;

/// @p rgba (ImGui's packing) as a colour, @p level of its brightness. The line
/// pipeline does not blend, so a line behind the model is a darker one.
Vector4f Ink(u32 rgba, f32 level = 1.0f) {
    const auto ch = [&](u32 shift) { return static_cast<f32>((rgba >> shift) & 0xFFu) / 255.0f * level; };
    return Vector4f{ch(0), ch(8), ch(16), 1.0f};
}

/// What one frame draws with.
struct Pen {
    renderer::SceneOverlay& overlay;
    const tools::CameraProjection& camera;
    const Matrix44f& toRender;

    /// @p extent's twelve edges, dark where the model hides them and two
    /// pixels wide when @p bold, and @p label @p lines above its corner
    /// @p corner.
    void Box(const wem::Extent& extent, u32 rgba, bool bold, const char* label = nullptr, i32 corner = 7,
             f32 lines = 1.0f) const {
        Vector3f c[8];
        for (i32 i = 0; i < 8; ++i)
            c[i] = transform_point(Vector3f{(i & 1) ? extent.maximum.x : extent.minimum.x,
                                            (i & 2) ? extent.maximum.y : extent.minimum.y,
                                            (i & 4) ? extent.maximum.z : extent.minimum.z},
                                   toRender);
        constexpr i32 kEdges[12][2] = {{0, 1}, {1, 3}, {3, 2}, {2, 0}, {4, 5}, {5, 7},
                                       {7, 6}, {6, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
        for (const auto& e : kEdges) {
            const Vector3f& a = c[e[0]];
            const Vector3f& b = c[e[1]];
            const Vector3f middle = (a + b) * 0.5f;
            if (bold)
                overlay.AddStroke(a, b, tools::WorldSizeForPixels(camera, middle, ImGuiDpiScale()),
                                  camera.eye - middle, Ink(rgba));
            else
                overlay.AddLine(a, b, Ink(rgba));
            overlay.AddLine(a, b, Ink(rgba, 0.4f), renderer::OverlayDepth::Behind);
        }
        ImVec2 at;
        if (!label || !tools::WorldToScreen(camera, c[corner], &at))
            return;
        ImDrawList* dl = ImGui::GetBackgroundDrawList();
        at.x += 4.0f;
        at.y -= lines * ImGui::GetTextLineHeight();
        dl->AddText(ImVec2(at.x + 1.0f, at.y + 1.0f), IM_COL32(0, 0, 0, 200), label);
        dl->AddText(at, rgba, label);
    }

    /// The sphere @p extent states: three rings of its radius about the box's
    /// centre, which is where a recompute puts it (`wem::FinishExtent`).
    void Sphere(const wem::Extent& extent, u32 rgba) const {
        constexpr i32 kSegments = 64;
        constexpr f32 kTau = 6.28318530717958647692f;
        const Vector3f centre = (extent.minimum + extent.maximum) * 0.5f;
        const f32 radius = extent.sphereRadius;
        for (i32 plane = 0; plane < 3; ++plane) {
            Vector3f last{0, 0, 0};
            for (i32 k = 0; k <= kSegments; ++k) {
                const f32 turn = kTau * static_cast<f32>(k) / static_cast<f32>(kSegments);
                const f32 u = std::cos(turn) * radius;
                const f32 v = std::sin(turn) * radius;
                const Vector3f at = transform_point(
                    centre + (plane == 0 ? Vector3f{0, u, v} : plane == 1 ? Vector3f{u, 0, v} : Vector3f{u, v, 0}),
                    toRender);
                if (k > 0) {
                    overlay.AddLine(last, at, Ink(rgba));
                    overlay.AddLine(last, at, Ink(rgba, 0.4f), renderer::OverlayDepth::Behind);
                }
                last = at;
            }
        }
    }
};

} // namespace

ExtentsOverlay::ExtentsOverlay(UiContext& ctx) : ctx_(ctx) {}

u32 ExtentsOverlay::PlayingClip(ViewerApp& app) {
    const edit::EditSession* session = app.Edit().Session();
    if (!session || !app.Playback().FocusActor())
        return wem::kInvalidIndex;
    // A sequence is one of the model's animations, in the document's order.
    const std::vector<u32> animations =
        edit::ListTimelineClips(session->Document(), session->ModelIndex()).animations;
    const i32 sequence = app.Playback().ActiveSequence();
    return sequence >= 0 && static_cast<usize>(sequence) < animations.size() ? animations[static_cast<usize>(sequence)]
                                                                             : wem::kInvalidIndex;
}

void ExtentsOverlay::Build() {
    ViewerApp& app = ctx_.app;
    const DocumentState& state = app.Documents().ActiveState();
    const edit::EditSession* session = app.Edit().Session();
    const model::Actor* actor = app.Playback().FocusActor();
    const bool shown = state.mode == ViewerMode::Edit && state.workspace == Workspace::Workshop &&
                       state.workshop->tool == WorkshopState::Tool::Extents && session && actor &&
                       session->ModelIndex() < session->Document().models.size();
    if (!shown) {
        Mark(~0u);
        return;
    }
    const wem::Document& document = session->Document();
    const u32 index = session->ModelIndex();
    const wem::Model& mdl = document.models[index];
    const edit::ExtentsToolState& tool = state.workshop->extents;
    Mark(tool.hoveredMesh);

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const tools::CameraProjection camera =
        tools::MakeCameraProjection(app.Service().Scene().Camera(), vp->Pos, vp->Size);
    const Matrix44f toRender = edit::DocumentToRender(actor->worldTransform, actor->worldScale, document.space);
    const Pen pen{app.Service().Scene().Overlay(), camera, toRender};

    // The measure, while it is of the buffer as it stands.
    const edit::ModelExtents* measured =
        tool.showMeasured &&
                edit::CurrentMeasure(tool.measure, session->Serial(), session->Revision(), tool.serial)
            ? tool.measure.extents.get()
            : nullptr;
    const f32 size = measured ? edit::LongestSide(measured->model) : 0.0f;
    // A stated box, and the measured one where the two are apart: its label a
    // line higher, for the corner the two share.
    const auto pair = [&](const wem::Extent& stated, const wem::Extent* fresh, u32 rgba, const char* label,
                          i32 corner) {
        // The model's and the animation's stand out from the geosets', and
        // they alone show their spheres.
        const bool bold = label != nullptr;
        const bool spheres = bold && tool.showSpheres;
        if (edit::HasVolume(stated)) {
            pen.Box(stated, rgba, bold, label, corner);
            if (spheres && stated.sphereRadius > 0.0f)
                pen.Sphere(stated, rgba);
        }
        if (!fresh || !edit::HasVolume(*fresh))
            return;
        const bool apart = edit::GapMatters(edit::ExtentGap(stated, *fresh), size);
        if (apart)
            pen.Box(*fresh, kExtentsMeasuredRgba, bold, label ? i18n::tr("extents.measured") : nullptr, corner,
                    2.0f);
        // A shipped model states a radius of 0 round a box that is right.
        if (spheres && fresh->sphereRadius > 0.0f &&
            (apart || edit::GapMatters(std::abs(stated.sphereRadius - fresh->sphereRadius), size)))
            pen.Sphere(*fresh, kExtentsMeasuredRgba);
    };

    // The mesh the panel points at, whether the geosets' boxes are up or not.
    if (tool.hoveredMesh < mdl.meshes.size() && edit::HasVolume(mdl.meshes[tool.hoveredMesh].bounds))
        pen.Box(mdl.meshes[tool.hoveredMesh].bounds, kExtentsGeosetRgba, true);
    if (tool.showGeosets)
        for (u32 m = 0; m < mdl.meshes.size(); ++m) {
            const wem::Mesh& mesh = mdl.meshes[m];
            const bool known = measured && m < measured->meshes.size() && m < measured->sections.size();
            if (mesh.sections.empty())
                pair(mesh.bounds, known ? &measured->meshes[m] : nullptr, kExtentsGeosetRgba, nullptr, 0);
            for (u32 s = 0; s < mesh.sections.size(); ++s)
                pair(mesh.sections[s].bounds,
                     known && s < measured->sections[m].size() ? &measured->sections[m][s] : nullptr,
                     kExtentsGeosetRgba, nullptr, 0);
        }
    // Named at opposite corners: an animation's box often shares the model's.
    if (tool.showModel)
        pair(mdl.bounds, measured ? &measured->model : nullptr, kExtentsModelRgba, i18n::tr("extents.model"),
             7);
    if (const u32 clip = PlayingClip(app); tool.showAnimation && clip < document.clips.size())
        pair(document.clips[clip].bounds, measured && clip < measured->clips.size() ? &measured->clips[clip] : nullptr,
             kExtentsAnimationRgba, document.clips[clip].name.c_str(), 4);
}

void ExtentsOverlay::Mark(u32 mesh) {
    ViewerApp& app = ctx_.app;
    renderer::RenderService& service = app.Service();
    const model::Actor* actor = app.Playback().FocusActor();
    const u32 handle = actor ? actor->handle : 0;
    const DocumentState& state = app.Documents().ActiveState();
    const bool pointed = handle != 0 && mesh < state.drawn->Parts().size();
    if (markedActor_ != 0 && (markedActor_ != handle || !pointed)) {
        service.SetGeosetMarks(markedActor_, {});
        markedActor_ = 0;
    }
    if (!pointed)
        return;
    std::vector<renderer::core::GeosetMark> marks;
    for (const u32 geoset : state.drawn->Parts()[mesh])
        marks.push_back({static_cast<i32>(geoset), renderer::core::kMeshElementHovered});
    service.SetGeosetMarks(handle, marks);
    markedActor_ = handle;
}

} // namespace whiteout::flakes
